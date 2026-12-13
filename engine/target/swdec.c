/*
 * swdec - software H.264 decode benchmark (FFmpeg libavcodec, no NEON) for
 * the MIB1 High MMX. Answers: if the NVIDIA hardware path cannot decode
 * CarPlay's High-profile/CABAC stream, can the two Cortex-A9 cores?
 *
 *   swdec [-j threads] [-p] [-f fps] [-k N] [-T secs] file.h264
 *     -j n   decoder threads (default 2; 1 = single core)
 *     -p     paced: feed at real time (fps) and report late frames
 *     -f fps stream frame rate for -p (default 30)
 *     -k N   print framecrc-compatible Adler-32 for the first N frames
 *            (compare with: ffmpeg -i file.h264 -f framecrc -)
 *     -T s   watchdog (default 180)
 *
 * Exit 0 = all frames decoded without errors.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#include <errno.h>
#include <malloc.h>

#include <libavcodec/avcodec.h>
#include <libavutil/adler32.h>
#include <libavutil/imgutils.h>

/* FFmpeg allocates with posix_memalign, which the toolchain's libc has but the
 * MIB's own (older) libc.so.3 does not - the binary would not start on the
 * car. Defined here on top of memalign (present on the MIB), it takes
 * precedence over libc for the statically linked libavutil. */
int posix_memalign(void **memptr, size_t alignment, size_t size)
{
    void *p;

    if (alignment < sizeof(void *) || (alignment & (alignment - 1)) != 0)
        return EINVAL;
    p = memalign(alignment, size);
    if (!p)
        return ENOMEM;
    *memptr = p;
    return 0;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static double cpu_s(void)
{
    struct tms t;
    long hz = sysconf(_SC_CLK_TCK);
    times(&t);
    return hz > 0 ? (double)(t.tms_utime + t.tms_stime) / (double)hz : 0.0;
}

static void on_watchdog(int sig)
{
    static const char msg[] = "RESULT WATCHDOG: swdec exceeded its time limit\n";
    (void)sig;
    if (write(1, msg, sizeof(msg) - 1) < 0) { /* nothing */ }
    _exit(4);
}

/* Adler-32 over the packed planes, exactly what FFmpeg's framecrc prints for
 * rawvideo yuv420p output (rows without padding, Y then U then V). */
static unsigned long frame_crc(const AVFrame *fr)
{
    unsigned long crc = 0;
    int plane, y;
    for (plane = 0; plane < 3; plane++) {
        int w = plane ? (fr->width + 1) / 2 : fr->width;
        int h = plane ? (fr->height + 1) / 2 : fr->height;
        for (y = 0; y < h; y++)
            crc = av_adler32_update(crc, fr->data[plane] + (size_t)y * fr->linesize[plane], (size_t)w);
    }
    return crc;
}

typedef struct {
    AVCodecContext *ctx;
    AVFrame *fr;
    double t0, worst_late;
    int fps, paced, crc_frames;
    long frames, late, errors, fed;
} dec_state;

/* Send one packet (NULL = flush) and drain all frames it produces. */
static void decode_packet(dec_state *st, AVPacket *pkt)
{
    int rc;

    if (pkt && st->paced) {
        double due = st->t0 + (double)st->fed / st->fps, t = now_s();
        if (t < due) {
            struct timespec ts;
            double d = due - t;
            ts.tv_sec = (time_t)d;
            ts.tv_nsec = (long)((d - (double)ts.tv_sec) * 1e9);
            nanosleep(&ts, NULL);
        }
    }
    if (pkt)
        st->fed++;
    rc = avcodec_send_packet(st->ctx, pkt);
    if (rc < 0 && rc != AVERROR_EOF)
        st->errors++;
    while ((rc = avcodec_receive_frame(st->ctx, st->fr)) == 0) {
        if (st->frames < st->crc_frames)
            printf("FRAME %ld %dx%d adler32 0x%08lx\n", st->frames, st->fr->width, st->fr->height,
                   frame_crc(st->fr));
        if (st->paced) {
            double lateness = now_s() - (st->t0 + (double)(st->frames + 1) / st->fps);
            if (lateness > 0.010) {
                st->late++;
                if (lateness > st->worst_late)
                    st->worst_late = lateness;
            }
        }
        st->frames++;
    }
    if (rc != AVERROR(EAGAIN) && rc != AVERROR_EOF)
        st->errors++;
}

int main(int argc, char **argv)
{
    int threads = 2, paced = 0, fps = 30, crc_frames = 0, watchdog = 180, opt;
    long frames = 0, late = 0, errors = 0, fed = 0;
    double t0, cpu0, worst_late = 0;
    const AVCodec *codec;
    AVCodecContext *ctx;
    AVCodecParserContext *parser;
    AVPacket *pkt;
    AVFrame *fr;
    unsigned char *data;
    size_t size, pos = 0;
    FILE *f;
    dec_state st;

    memset(&st, 0, sizeof(st));
    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "j:pf:k:T:")) != -1) {
        switch (opt) {
        case 'j': threads = atoi(optarg); break;
        case 'p': paced = 1; break;
        case 'f': fps = atoi(optarg); break;
        case 'k': crc_frames = atoi(optarg); break;
        case 'T': watchdog = atoi(optarg); break;
        default:
            printf("usage: swdec [-j threads] [-p] [-f fps] [-k N] [-T secs] file.h264\n");
            return 2;
        }
    }
    if (optind >= argc) {
        printf("usage: swdec [-j threads] [-p] [-f fps] [-k N] [-T secs] file.h264\n");
        return 2;
    }
    signal(SIGALRM, on_watchdog);
    alarm((unsigned)watchdog);

    f = fopen(argv[optind], "rb");
    if (!f) { perror(argv[optind]); return 1; }
    fseek(f, 0, SEEK_END);
    size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    data = av_malloc(size + AV_INPUT_BUFFER_PADDING_SIZE);
    if (!data || fread(data, 1, size, f) != size) { printf("read failed\n"); return 1; }
    memset(data + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    fclose(f);

    codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    parser = av_parser_init(AV_CODEC_ID_H264);
    ctx = avcodec_alloc_context3(codec);
    if (!codec || !parser || !ctx) { printf("RESULT FAIL codec init\n"); return 1; }
    ctx->thread_count = threads;
    ctx->thread_type = threads > 1 ? FF_THREAD_SLICE | FF_THREAD_FRAME : 0;
    if (avcodec_open2(ctx, codec, NULL) < 0) { printf("RESULT FAIL avcodec_open2\n"); return 1; }
    pkt = av_packet_alloc();
    fr = av_frame_alloc();
    printf("swdec: %s, %d thread(s), %s, libavcodec %s\n", argv[optind], threads,
           paced ? "paced" : "max speed", LIBAVCODEC_IDENT);

    t0 = now_s();
    cpu0 = cpu_s();
    st.ctx = ctx; st.fr = fr; st.t0 = t0; st.fps = fps; st.paced = paced; st.crc_frames = crc_frames;
    while (pos < size) {
        int used = av_parser_parse2(parser, ctx, &pkt->data, &pkt->size, data + pos, (int)(size - pos),
                                    AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        if (used < 0) { st.errors++; break; }
        pos += (size_t)used;
        if (pkt->size)
            decode_packet(&st, pkt);
    }
    av_parser_parse2(parser, ctx, &pkt->data, &pkt->size, NULL, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
    if (pkt->size)
        decode_packet(&st, pkt);
    decode_packet(&st, NULL); /* flush the decoder */
    frames = st.frames; late = st.late; errors = st.errors; fed = st.fed; worst_late = st.worst_late;

    {
        double el = now_s() - t0, cpu = cpu_s() - cpu0;
        printf("RESULT fed %ld packets, decoded %ld frames, %ld errors\n", fed, frames, errors);
        printf("RESULT time %.2f s, %.1f fps, process CPU %.0f%% of one core\n", el,
               el > 0 ? frames / el : 0.0, el > 0 ? 100.0 * cpu / el : 0.0);
        if (paced)
            printf("RESULT paced at %d fps: %ld late frames (>10 ms), worst %.0f ms\n", fps, late,
                   1000.0 * worst_late);
        printf("RESULT verdict: %s\n", errors == 0 && frames > 0 ? "DECODED_OK" : frames > 0 ? "PARTIAL" : "FAILED");
    }
    av_parser_close(parser);
    avcodec_free_context(&ctx);
    av_frame_free(&fr);
    av_packet_free(&pkt);
    av_free(data);
    return errors == 0 && frames > 0 ? 0 : 3;
}
