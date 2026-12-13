/*
 * cpdongle - Carlinkit CPC200 session on the MIB (QNX libusbdi transport).
 *
 * Waits for the dongle (VID 0x1314) on the given io-usb stack, claims its
 * vendor-specific interface, runs cp_session (init sequence + heartbeat)
 * and records what arrives:
 *   <dir>/raw_in.bin     all bytes from bulk IN (replay on the PC: cpcapture -r)
 *   <dir>/video.h264     Annex-B video
 *   <dir>/messages.log   decoded message log
 *   <dir>/audio.pcm      PCM (all streams, see messages.log for formats)
 *
 *   cpdongle [-u /dev/io-usb/io-usb] [-o dir] [-t secs] [-w wait_secs]
 *            [-W 800] [-H 480] [-f 30] [-k keyframe_ms]
 */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "cp_proto.h"
#include "cp_session.h"
#include "cp_usb.h"

#define IO_TIMEOUT_MS 200

static volatile int g_stop;

static void on_sig(int s) { (void)s; g_stop = 1; }

/* ---------------- capture + session plumbing ---------------- */

typedef struct {
    FILE *log, *video, *audio, *raw;
    double t0;
    unsigned long video_bytes, audio_bytes;
    int plugged;
} capture;

static capture cap;
static pthread_mutex_t g_sess_mx = PTHREAD_MUTEX_INITIALIZER;
static cp_usb *g_usb;

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static uint32_t now_ms(void) { return (uint32_t)(now_s() * 1000.0); }

static void logmsg(const char *fmt, ...)
{
    va_list ap;
    fprintf(cap.log, "%8.3f ", now_s() - cap.t0);
    va_start(ap, fmt);
    vfprintf(cap.log, fmt, ap);
    va_end(ap);
    fputc('\n', cap.log);
    fflush(cap.log);
}

static int usb_write(void *ctx, const uint8_t *b, size_t n)
{
    (void)ctx;
    if (cp_usb_write(g_usb, b, n)) {
        logmsg("bulk OUT failed (%lu bytes)", (unsigned long)n);
        return -1;
    }
    return 0;
}

static void cb_video(void *u, const cp_video *v)
{
    (void)u;
    fwrite(v->data, 1, v->data_len, cap.video);
    cap.video_bytes += v->data_len;
}

static void cb_audio(void *u, const cp_audio *a)
{
    (void)u;
    if (a->kind == CP_AUDIO_KIND_COMMAND)
        logmsg("audio cmd %d (decode %lu, stream %lu)", a->command, (unsigned long)a->decode_type,
               (unsigned long)a->audio_type);
    else if (a->kind == CP_AUDIO_KIND_PCM && a->pcm_bytes) {
        fwrite(a->pcm, 1, a->pcm_bytes, cap.audio);
        cap.audio_bytes += a->pcm_bytes;
    }
}

static void cb_plugged(void *u, uint32_t t)
{
    (void)u;
    cap.plugged = 1;
    logmsg("PLUGGED phone type %lu", (unsigned long)t);
    printf("phone connected (type %lu%s)\n", (unsigned long)t, t == CP_PHONE_CARPLAY ? " = CarPlay" : "");
}

static void cb_unplugged(void *u) { (void)u; cap.plugged = 0; logmsg("UNPLUGGED"); printf("phone disconnected\n"); }
static void cb_command(void *u, uint32_t c) { (void)u; logmsg("command %lu", (unsigned long)c); }
static void cb_phase(void *u, uint32_t p) { (void)u; logmsg("phase %lu", (unsigned long)p); }
static void cb_error(void *u, int st) { (void)u; logmsg("framing error %d (resync)", st); }

static void cb_text(void *u, uint32_t type, const char *s)
{
    (void)u;
    logmsg("%s: %s", cp_msg_name(type), s);
    if (type == CP_MSG_SW_VERSION)
        printf("dongle firmware: %s\n", s);
}

static void cb_raw(void *u, const cp_hdr *h, const uint8_t *p)
{
    (void)u; (void)p;
    if (h->type != CP_MSG_VIDEO && h->type != CP_MSG_AUDIO)
        logmsg("<- %s (0x%02lx) len %lu", cp_msg_name(h->type), (unsigned long)h->type,
               (unsigned long)h->length);
}

static FILE *open_out(const char *dir, const char *name)
{
    char path[512];
    FILE *f;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "wb");
    if (!f) {
        printf("cannot open %s: %s\n", path, strerror(errno));
        exit(1);
    }
    return f;
}

typedef struct {
    cp_session *s;
    unsigned long reads, errors;
} reader_ctx;

static void *reader(void *arg)
{
    reader_ctx *r = (reader_ctx *)arg;
    int consecutive_err = 0;

    while (!g_stop) {
        const uint8_t *data;
        long n = cp_usb_read(g_usb, &data, IO_TIMEOUT_MS);
        if (cp_usb_removed(g_usb)) {
            printf("dongle removed\n");
            g_stop = 1;
            break;
        }
        if (n < 0) {
            r->errors++;
            if (++consecutive_err >= 10) {
                printf("bulk IN failing repeatedly - stopping\n");
                g_stop = 1;
            }
            continue;
        }
        consecutive_err = 0;
        if (n > 0) {
            r->reads++;
            fwrite(data, 1, (size_t)n, cap.raw);
            pthread_mutex_lock(&g_sess_mx);
            cp_session_feed(r->s, data, (size_t)n);
            pthread_mutex_unlock(&g_sess_mx);
        }
    }
    return NULL;
}

int main(int argc, char **argv)
{
    const char *path = "/dev/io-usb/io-usb", *dir = "cpdongle_capture";
    int secs = 60, wait_secs = 30, opt;
    unsigned key_ms = 0;
    reader_ctx rctx;
    pthread_t th;
    cp_session s;
    cp_callbacks cb;
    cp_config cfg;
    double start, last_key;
    int rc;

    setvbuf(stdout, NULL, _IOLBF, 0);
    cp_config_defaults(&cfg);
    cfg.sync_time_s = (uint32_t)time(NULL);
    while ((opt = getopt(argc, argv, "u:o:t:w:W:H:f:k:")) != -1) {
        switch (opt) {
        case 'u': path = optarg; break;
        case 'o': dir = optarg; break;
        case 't': secs = atoi(optarg); break;
        case 'w': wait_secs = atoi(optarg); break;
        case 'W': cfg.width = (uint32_t)atoi(optarg); break;
        case 'H': cfg.height = (uint32_t)atoi(optarg); break;
        case 'f': cfg.fps = (uint32_t)atoi(optarg); break;
        case 'k': key_ms = (unsigned)atoi(optarg); break;
        default:
            printf("usage: cpdongle [-u io-usb] [-o dir] [-t secs] [-w wait] [-W w] [-H h] [-f fps] [-k ms]\n");
            return 2;
        }
    }
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    g_usb = cp_usb_open(path, wait_secs, &g_stop);
    if (!g_usb)
        return 1;

    mkdir(dir, 0755);
    cap.log = open_out(dir, "messages.log");
    cap.video = open_out(dir, "video.h264");
    cap.audio = open_out(dir, "audio.pcm");
    cap.raw = open_out(dir, "raw_in.bin");
    cap.t0 = now_s();

    memset(&cb, 0, sizeof(cb));
    cb.on_video = cb_video;
    cb.on_audio = cb_audio;
    cb.on_plugged = cb_plugged;
    cb.on_unplugged = cb_unplugged;
    cb.on_command = cb_command;
    cb.on_phase = cb_phase;
    cb.on_text = cb_text;
    cb.on_raw = cb_raw;
    cb.on_error = cb_error;
    cp_session_init(&s, usb_write, NULL, &cb);
    rctx.s = &s;
    rctx.reads = rctx.errors = 0;
    if (pthread_create(&th, NULL, reader, &rctx) != 0) {
        printf("RESULT FAIL pthread_create\n");
        cp_usb_close(g_usb);
        return 1;
    }

    pthread_mutex_lock(&g_sess_mx);
    rc = cp_session_start(&s, &cfg, now_ms());
    pthread_mutex_unlock(&g_sess_mx);
    printf("session %s - connect the iPhone (running %d s)\n", rc == CP_OK ? "started" : "start had write errors", secs);

    start = last_key = now_s();
    while (!g_stop && now_s() - start < secs) {
        struct timespec ts = { 0, 100 * 1000000L };
        nanosleep(&ts, NULL);
        pthread_mutex_lock(&g_sess_mx);
        cp_session_tick(&s, now_ms());
        if (key_ms && cap.plugged && (now_s() - last_key) * 1000 >= key_ms) {
            cp_session_request_keyframe(&s);
            last_key = now_s();
        }
        pthread_mutex_unlock(&g_sess_mx);
    }
    g_stop = 1;
    pthread_join(th, NULL);

    printf("RESULT frames %lu (video %lu, audio %lu), resyncs %lu, write errors %lu, "
           "IN reads %lu / errors %lu, video %lu B, audio %lu B%s\n",
           s.stats.frames, s.stats.video_frames, s.stats.audio_frames, s.stats.resyncs,
           s.stats.write_errors, rctx.reads, rctx.errors, cap.video_bytes, cap.audio_bytes,
           cp_usb_removed(g_usb) ? ", dongle removed" : "");
    printf("RESULT verdict: %s\n", s.stats.video_frames > 0 ? "VIDEO_RECEIVED"
                                  : s.stats.frames > 0 ? "TALKING_NO_VIDEO" : "NO_DATA");
    cp_session_free(&s);
    fclose(cap.log);
    fclose(cap.video);
    fclose(cap.audio);
    fclose(cap.raw);
    cp_usb_close(g_usb);
    return 0;
}
