/*
 * carplayd - CarPlay on the MIB1 High with a Carlinkit CPC200 dongle.
 *
 *   dongle (USB, cp_usb + cp_session)  ->  H.264  ->  NVIDIA OMX decoder
 *        -> GLES window on our own displayable (99) in our own display
 *           context (250), switched with DMRCClient (-o), or on displayable
 *           56 shown by the HMI's MirrorLink app (old mode)
 *   HMI hook (mibcp.jar, TCP 127.0.0.1:7655): touch (KP_GESTURE), keys
 *        (KP_KEY), active display context (DM_ACTIVE_CONTEXT), RCC audio
 *        connections (AM_*)
 *   audio PCM  ->  pcm_conv  ->  nvaudio ANN1/ANN2, io-media mixer (audio_out)
 *   car mic (nvaudio SSE_REC ch 0, mic_in) -> 16 kHz -> dongle (calls, Siri)
 *
 * The logic lives in src/carplay_ctl.c (PC-tested); this file is the glue.
 *
 *   carplayd -o 250 [-i 99] [-u /dev/io-usb/io-usb] [-W 800] [-H 480] [-f 30]
 *            [-p 7655] [-A stream=spec]... [-L stream=label]... [-M DMRCClient]
 *            [-t secs] [-l libnvomx.so] [-c component] [-D demo.h264]
 *   -o ctx: own screen in display context ctx (window on -i, default 99):
 *       shown when the phone connects; a key beside the screen goes back to
 *       the car screen; holding > on the steering wheel 2 s always shows
 *       CarPlay, holding < the car's screen
 *   -D: no dongle - a simulated phone plays demo.h264 (looped, 30 fps); own
 *       screen: a red square follows the finger and a navigation beep plays
 *       every -b seconds (default 5, 0 = none); MirrorLink mode: a quiet
 *       440 Hz tone as media audio
 *   streams: media nav call siri alert; spec: see target/audio_out.h
 *   -m mic source (target/mic_in.h; -o default nv:SSE_REC:0), -G mic gain dB
 *   -R raw.bin: keep the first 6 MB the dongle sends (replay on the PC)
 *   -g stream=dB: gain for a sound with a soft limit (own screen default:
 *         siri=6 - ride 1: Siri too quiet on the voice channel); levels logged
 *   -k 1: voice/PHONE/MEDIA are CarPlay's while the phone is connected (the
 *         hook's Keys filter, keys.takeover=1 in hook.properties)
 *   -K dir: record the mic sent to the dongle and the phone's Siri/call audio
 *         there as mcp_mic_*.raw / mcp_voice_*.raw (RAM; S16LE, 4 MB each at
 *         most; the MIB's /tmp holds no folders - run 22: give /tmp itself)
 *   -E 0: no zero-copy (default 1 with the display thread: the decoder writes
 *         into GL textures, EGL images; refused -> the copy path by itself)
 *   -Z 0: keep the stream's pic_order_cnt_type (default: 0 -> 2, run 18: the
 *       Tegra decoder held ~12 frames of the real CarPlay stream with type 0)
 *   -X music.wav (with -D -o): the simulated phone also plays this 48 kHz
 *       stereo WAV as CarPlay music (MEDIA_START + PCM, as the dongle sends it)
 */
#define OMXDEC_NO_MAIN
#define VIDPLAY_NO_MAIN
#include "cpustat.h"
#include "vidplay.c"

#include <arpa/inet.h>
#include <math.h>
#include <spawn.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include "audio_out.h"
#include "carplay_ctl.h"
#include "cltext.h"
#include "cp_session.h"
#include "cp_usb.h"
#include "mic_in.h"

static volatile int g_quit;
static double g_log_t0; /* carplayd's start: the "@seconds" in its log */

/* ---- our address space (run 21: the decoder's copy path leaks mappings) ----
 * QNX: DCMD_PROC_MAPINFO on /proc/self/as; Linux (PC tests): /proc/self/maps.
 * 0 = done: the number of mappings and their total size. */
#ifdef __QNX__
#include <devctl.h>
#include <fcntl.h>
#include <sys/procfs.h>
static int vm_usage(unsigned long *count, double *mb)
{
    static procfs_mapinfo *m;
    static int cap;
    int fd = open("/proc/self/as", O_RDONLY), n = 0, i;
    double sum = 0;
    if (fd < 0)
        return -1;
    if (devctl(fd, DCMD_PROC_MAPINFO, NULL, 0, &n) != EOK || n <= 0) {
        close(fd);
        return -1;
    }
    if (n + 64 > cap) {
        procfs_mapinfo *nm = realloc(m, (size_t)(n + 256) * sizeof(*m));
        if (!nm) {
            close(fd);
            return -1;
        }
        m = nm;
        cap = n + 256;
    }
    if (devctl(fd, DCMD_PROC_MAPINFO, m, (int)((size_t)cap * sizeof(*m)), &n) != EOK) {
        close(fd);
        return -1;
    }
    close(fd);
    if (n > cap)
        n = cap;
    for (i = 0; i < n; i++)
        sum += (double)m[i].size;
    *count = (unsigned long)n;
    *mb = sum / (1024.0 * 1024.0);
    return 0;
}
#else
static int vm_usage(unsigned long *count, double *mb)
{
    FILE *fp = fopen("/proc/self/maps", "r");
    char line[512];
    unsigned long n = 0, a, b;
    double sum = 0;
    if (!fp)
        return -1;
    while (fgets(line, sizeof(line), fp))
        if (sscanf(line, "%lx-%lx", &a, &b) == 2) {
            n++;
            sum += (double)(b - a);
        }
    fclose(fp);
    *count = n;
    *mb = sum / (1024.0 * 1024.0);
    return 0;
}
#endif
/* the copy path's leak would end in a memory fault: stop cleanly (screen
 * back to the car) once this much more is mapped than at the start */
#define VM_STOP_GROWTH_MB 1100.0
static unsigned long g_vm_n0;
static double g_vm_mb0 = -1, g_vm_mb_max;
static pthread_mutex_t c_mx = PTHREAD_MUTEX_INITIALIZER; /* controller + session */
static cpc g_ctl;
static cp_session g_sess;
static int g_sess_up;
static cp_usb *g_usb;
static int g_hook_fd = -1;
static audio_out *g_audio[CPC_STREAMS];
static int g_screen_req = -1;          /* own screen: context to switch to (c_mx) */
static const char *g_dmrc = "/eso/bin/apps/DMRCClient";
static int g_own_ctx = -1, g_disp_id;
static int g_ctx_defined;
static int g_beep_s = 5;               /* own-screen demo: navigation beep interval (0 = none) */
/* own screen: our window exists only while CarPlay is on screen. The decoder
 * thread (it owns the GL context) opens/closes it; the tick thread waits for
 * that before switching the display (run 8: DMRCClient -sc hung while the
 * window was drawing) */
static volatile int g_win_req = 1, g_win_state = 1;
static unsigned long g_touch_log;
/* -R file: the first RAW_MAX bytes the dongle sends (RAM file; the plan copies
 * it to the card) - replayed on the PC with tests/replay_ctl / replay_real */
#define RAW_MAX (6u * 1024 * 1024)
static FILE *g_raw;
static int g_poc2 = 1;   /* -Z: h264wp pic_order_cnt_type 0 -> 2 */
static int g_release;    /* -r: REL_* (the decoder options' copy, for the stats) */
static size_t g_raw_bytes;
extern char **environ;

/* ---- access unit queue (USB thread -> decoder) ---- */
/* run 18: 12 overflowed during page swipes while the decoder held frames;
 * drives 11-13 (2026-11-10): 32 overflowed 2-5 times a drive - the car's
 * decoder paused about 1 s while the unit was busy (just after the start, a
 * route starting): a skipped second + a wait for a keyframe. ~3 s now: a
 * pause like that is caught up afterwards (the decoder runs as fast as it
 * can, the screen shows the newest picture) instead of skipped. AUQ_BYTES
 * bounds the memory; slots above AUQ_KEEP bytes are freed once used (only
 * keyframes are that big), so the queue stays small between pauses. */
#define AUQ 96
#define AUQ_BYTES (8u << 20)
#define AUQ_KEEP (128u << 10)
/* Drives 17-29 (2026-11-15): with a moving map (Waze) the phone sent a steady
 * 30/s and the decoder managed ~22/s with the unit's 2 cores full: the queue
 * grew to 96 (3+ s behind), then everything was dropped and the screen froze
 * until a keyframe - up to 732 times a drive; the frozen picture is what the
 * owner saw as "the previous song" and as frame drops. Now the phone is asked
 * for fewer pictures (-F, ride.conf VIDEO_FPS, default 20; the iPhone treats it
 * as a ceiling) and the queue holds at most ~1.5 s of them (g_auq_max). */
static int g_auq_max = AUQ;
static unsigned g_phone_fps;          /* -F: asked from the phone (0: the -f rate) */
static double g_freeze_t;             /* when the queue was dropped (waiting for a keyframe) */
static unsigned long g_freezes;
static double g_freeze_sum, g_freeze_max;
static struct {
    pthread_mutex_t mx;
    unsigned char *buf[AUQ];
    size_t len[AUQ], cap[AUQ];
    int r, n;
    unsigned char *cur;
    size_t cur_cap;
    unsigned long dropped;
    size_t bytes;      /* queued now */
    int most;          /* the most frames queued at once this drive */
    double last_pop;   /* when the decoder last took a frame */
} q = { PTHREAD_MUTEX_INITIALIZER, {0}, {0}, {0}, 0, 0, NULL, 0, 0, 0, 0, 0.0 };

static void auq_push(const unsigned char *d, size_t len)
{
    int w;
    pthread_mutex_lock(&q.mx);
    if (q.n >= g_auq_max || q.bytes + len > AUQ_BYTES) { /* decoder behind: drop everything, wait for the next IDR */
        static double said;
        if (now_s() - said > 2.0) { /* ride 1: "frames missing" - when exactly (at most every 2 s) */
            said = now_s();
            printf("video: decoder behind - %d frames (%lu KB) dropped, it took none for %.1f s, picture waits for a keyframe  @%.2f\n",
                   q.n, (unsigned long)(q.bytes >> 10), q.last_pop > 0 ? now_s() - q.last_pop : 0.0, now_s() - g_log_t0);
        }
        q.dropped += (unsigned long)q.n;
        q.n = 0;
        q.bytes = 0;
        if (g_freeze_t <= 0)
            g_freeze_t = now_s();
        g_ctl.wait_idr = 1; /* c_mx is held by the caller (session callback) */
        if (g_sess_up)
            cp_session_request_keyframe(&g_sess);
        pthread_mutex_unlock(&q.mx);
        return;
    }
    w = (q.r + q.n) % AUQ;
    if (q.cap[w] < len) {
        unsigned char *b = realloc(q.buf[w], len);
        if (!b) {
            pthread_mutex_unlock(&q.mx);
            return;
        }
        q.buf[w] = b;
        q.cap[w] = len;
    }
    memcpy(q.buf[w], d, len);
    q.len[w] = len;
    q.n++;
    q.bytes += len;
    if (q.n > q.most)
        q.most = q.n;
    pthread_mutex_unlock(&q.mx);
}

static void auq_clear(void)
{
    pthread_mutex_lock(&q.mx);
    q.n = 0;
    q.bytes = 0;
    pthread_mutex_unlock(&q.mx);
}

/* ---- display thread (-V 1, the default) ----
 * Run 14: drawing in the decoder thread held the decoder (upload + swap per
 * frame): 19.5 of 30 fps on screen, 412 ms from the phone to the screen, and
 * 12 % of the phone's frames dropped as access units (artifacts until the next
 * keyframe). Now the decoder hands each frame over as a copy (~0.6 MB, ~1 ms)
 * and goes on; this thread owns the window and GL, draws the newest frame and
 * skips older ones, and opens/closes the window at once when asked. */
static int g_disp_thread = 1;
static struct {
    pthread_mutex_t mx;
    pthread_cond_t cv;
    unsigned char *buf[2];
    size_t cap[2], len[2];
    long n[2];
    double t[2];               /* when the decoder gave it */
    int fresh, drawing;        /* slot not drawn yet / slot being drawn, -1 none */
    int init;                  /* window: 1 open, -1 failed, 0 not yet */
    unsigned long posted, skipped, drawn;
    double up_sum, swap_sum, lat_sum, swap_max;
} d = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, {NULL, NULL}, {0, 0}, {0, 0}, {0, 0}, {0, 0},
        -1, -1, 0, 0, 0, 0, 0, 0, 0, 0 };

/* g_frame_hook with the display thread: decoder thread, keep a copy, go on */
static void post_frame(long n, const unsigned char *p, size_t len)
{
    int w;
    pthread_mutex_lock(&d.mx);
    w = d.drawing == 0 ? 1 : 0;
    if (d.fresh == w)
        d.skipped++; /* not drawn in time: the newer one replaces it */
    if (d.cap[w] < len) {
        unsigned char *b = realloc(d.buf[w], len);
        if (!b) {
            pthread_mutex_unlock(&d.mx);
            return;
        }
        d.buf[w] = b;
        d.cap[w] = len;
    }
    memcpy(d.buf[w], p, len);
    d.len[w] = len;
    d.n[w] = n;
    d.t[w] = now_s();
    d.fresh = w;
    d.posted++;
    pthread_cond_signal(&d.cv);
    pthread_mutex_unlock(&d.mx);
}

/* ---- zero-copy (-E 1, the default with the display thread) ----
 * Run 19 (h04, the real decoder): with EGL images the decoder's 2D engine
 * writes each picture into a GL texture - no NvRmMemRead/memcpy into our
 * buffer, no copy for this thread, no texture upload; 26 vs 23 fps on the
 * real stream, 373 vs 449 ms, the same picture. The display thread owns GL:
 * it makes the textures/images when the decoder asks (zc.req), draws the
 * newest picture and only then gives its buffer back to the decoder; an older
 * undrawn one goes back at once. Before the decoder takes its buffers back
 * (port change, end) zc_quiesce() stops all giving back. Refused images ->
 * the copy path (omxdec). Everything counted for the log. (d.mx) */
static struct {
    int req, req_done, req_rc;  /* 1 create, 2 destroy: done by the display thread (rc 0 ok, 1 later, -1 failed) */
    OMX_U32 n, w, h;
    int nimg, blocked, fresh, drawing;
    long fresh_n;
    double fresh_t;
    unsigned long frames, drawn, skipped, hidden, refills, checks, later;
    double draw_sum, draw_max, lat_sum;
} zc = { 0, 0, 0, 0, 0, 0, 0, 1, -1, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

static void zc_give_back(int i) /* d.mx held */
{
    if (zc.blocked || i < 0 || i >= g_nout)
        return;
    zc.refills++;
    fill_buffer(g_out[i]);
}

/* decoder thread: ask the display thread and wait for it (d.mx) */
static int zc_request(int what, OMX_U32 n, OMX_U32 w, OMX_U32 h)
{
    double end = now_s() + 5.0;
    zc.req = what;
    zc.n = n;
    zc.w = w;
    zc.h = h;
    zc.req_done = 0;
    pthread_cond_broadcast(&d.cv);
    while (!zc.req_done && now_s() < end) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 20 * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&d.cv, &d.mx, &ts);
    }
    if (!zc.req_done) {
        zc.req = 0;
        printf("zero-copy: the display thread did not answer (request %d)\n", what);
        return -1;
    }
    return zc.req_rc;
}

static int zc_use(OMX_U32 n, OMX_U32 w, OMX_U32 h, OMX_BUFFERHEADERTYPE **arr, int *count)
{
    int rc;
    *count = 0;
    pthread_mutex_lock(&d.mx);
    rc = zc_request(1, n, w, h);
    pthread_mutex_unlock(&d.mx);
    if (rc > 0) { /* no GL surface now: normal buffers, asked again at the next port setup */
        zc.later++;
        printf("zero-copy: later (%lux%lu now with normal buffers)\n", (unsigned long)w, (unsigned long)h);
        return 1;
    }
    if (rc == 0)
        rc = egl_images_register(n, arr, count);
    pthread_mutex_lock(&d.mx);
    if (rc == 0) {
        zc.nimg = (int)n;
        zc.fresh = -1;
        zc.blocked = 0;
    }
    pthread_mutex_unlock(&d.mx);
    printf("zero-copy: %s %lu EGL image buffers %lux%lu\n", rc == 0 ? "decoder writes into" : "FAILED to set up",
           (unsigned long)n, (unsigned long)w, (unsigned long)h);
    return rc;
}

static void zc_unuse(void) /* after OMX_FreeBuffer of every image buffer */
{
    pthread_mutex_lock(&d.mx);
    zc.blocked = 1;
    zc.fresh = -1;
    if (zc_request(2, 0, 0, 0) == 0)
        zc.nimg = 0;
    pthread_mutex_unlock(&d.mx);
}

static void zc_quiesce(void)
{
    double end = now_s() + 2.0;
    pthread_mutex_lock(&d.mx);
    zc.blocked = 1; /* the decoder takes its buffers back: none given any more */
    zc.fresh = -1;
    while (zc.drawing >= 0 && now_s() < end) { /* the texture being drawn */
        pthread_mutex_unlock(&d.mx);
        { struct timespec ts = { 0, 5 * 1000000L }; nanosleep(&ts, NULL); }
        pthread_mutex_lock(&d.mx);
    }
    pthread_mutex_unlock(&d.mx);
}

/* g_frame_buf_hook: decoder thread; the buffer is ours until drawn (returns 1) */
static int zc_frame(long n, OMX_BUFFERHEADERTYPE *b)
{
    int i;
    for (i = 0; i < g_nout && g_out[i] != b; i++)
        ;
    if (i >= g_nout || i >= zc.nimg)
        return 0; /* not one of the images: refilled at once */
    pthread_mutex_lock(&d.mx);
    zc.frames++;
    if (zc.fresh >= 0) { /* not drawn in time: the newer one replaces it */
        zc.skipped++;
        zc_give_back(zc.fresh);
    }
    zc.fresh = i;
    zc.fresh_n = n;
    zc.fresh_t = now_s();
    d.posted++;
    pthread_cond_signal(&d.cv);
    pthread_mutex_unlock(&d.mx);
    return 1;
}

/* display thread: the picture of image k on the screen, then a check now and then */
static void zc_draw(int k, long n)
{
    double t0 = now_s(), dt;
    f.glUseProgram(g_prog_rgb);
    f.glActiveTexture(GL_TEXTURE0);
    f.glBindTexture(GL_TEXTURE_2D, g_img_tex[k]);
    f.glClear(GL_COLOR_BUFFER_BIT);
    f.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    f.glFinish(); /* the GPU has read the texture before the decoder writes it again */
    if (zc.drawn == 0 || zc.drawn % 900 == 0) { /* about every 30 s of video */
        static unsigned char row[4 * 2048];
        unsigned long sum[3] = { 0, 0, 0 };
        unsigned w = g_win_w && g_win_w <= 2048 ? g_win_w : 0, x;
        if (w) {
            f.glReadPixels(0, (GLint)(g_win_h * 3 / 4), (GLsizei)w, 1, GL_RGBA, GL_UNSIGNED_BYTE, row);
            for (x = 0; x < w; x++) {
                sum[0] += row[4 * x];
                sum[1] += row[4 * x + 1];
                sum[2] += row[4 * x + 2];
            }
            zc.checks++;
            printf("zero-copy: picture check %lu (frame %ld): upper row mean %lu %lu %lu, GL error 0x%x\n", zc.checks, n,
                   sum[0] / w, sum[1] / w, sum[2] / w, f.glGetError());
        }
    }
    g_up_dt = now_s() - t0;
    if (!f.eglSwapBuffers(g_dpy, g_surf))
        printf("  eglSwapBuffers failed: 0x%x\n", f.eglGetError());
    dt = now_s() - t0;
    g_swap_dt = dt - g_up_dt;
    if (!g_shown)
        g_t_first_shown = now_s() - g_t_start;
    g_shown++;
}

/* display thread: requests from the decoder (d.mx held) */
static void zc_serve(void)
{
    if (!zc.req)
        return;
    if (zc.req == 1) {
        int rc = egl_images_create(zc.n, zc.w, zc.h);
        zc.req_rc = rc > 0 ? 1 : rc < 0 ? -1 : 0;
    } else {
        egl_unuse();
        zc.req_rc = 0;
    }
    zc.req = 0;
    zc.req_done = 1;
    pthread_cond_broadcast(&d.cv);
}

static void win_follow(void)
{
    if (g_win_req != g_win_state) { /* GL context owner */
        if (g_win_req) {
            if (vp_show() == 0)
                g_win_state = 1;
        } else {
            vp_hide();
            g_win_state = 0;
        }
    }
}

static void *display_thread(void *arg)
{
    const unsigned *wh = arg;
    cpu_name_thread("video");
    int ok = vp_open(g_disp_id, wh[0], wh[1]) == 0;
    pthread_mutex_lock(&d.mx);
    d.init = ok ? 1 : -1;
    pthread_cond_broadcast(&d.cv);
    pthread_mutex_unlock(&d.mx);
    if (!ok)
        return NULL;
    /* at the end: until the decoder has let go of the images (5 s at most) */
    for (;;) {
        int k;
        if (g_quit) {
            static double quit_t;
            int busy;
            if (quit_t == 0)
                quit_t = now_s();
            pthread_mutex_lock(&d.mx);
            zc_serve();
            busy = zc.nimg > 0;
            pthread_mutex_unlock(&d.mx);
            if (!busy || now_s() - quit_t > 5.0) {
                if (busy)
                    printf("zero-copy: the decoder still had the images at the end\n");
                break;
            }
        }
        win_follow();
        pthread_mutex_lock(&d.mx);
        zc_serve();
        if (zc.fresh >= 0) { /* zero-copy: draw the newest picture, then give it back */
            int z = zc.fresh;
            long zn = zc.fresh_n;
            double zt = zc.fresh_t;
            zc.fresh = -1;
            zc.drawing = z;
            pthread_mutex_unlock(&d.mx);
            if (g_win_alive)
                zc_draw(z, zn);
            pthread_mutex_lock(&d.mx);
            if (g_win_alive) {
                zc.drawn++;
                d.drawn++;
                zc.draw_sum += g_up_dt + g_swap_dt;
                if (g_up_dt + g_swap_dt > zc.draw_max)
                    zc.draw_max = g_up_dt + g_swap_dt;
                zc.lat_sum += now_s() - zt;
                d.up_sum += g_up_dt;
                d.swap_sum += g_swap_dt;
                if (g_swap_dt > d.swap_max)
                    d.swap_max = g_swap_dt;
                d.lat_sum += now_s() - zt;
            } else
                zc.hidden++;
            zc.drawing = -1;
            zc_give_back(z);
            pthread_mutex_unlock(&d.mx);
            continue;
        }
        if (d.fresh < 0 && zc.fresh < 0 && !zc.req && !g_quit && g_win_req == g_win_state) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 50 * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&d.cv, &d.mx, &ts);
        }
        k = d.fresh;
        d.fresh = -1;
        d.drawing = k;
        pthread_mutex_unlock(&d.mx);
        if (k < 0)
            continue;
        if (g_win_alive) {
            show_frame(d.n[k], d.buf[k], d.len[k]);
            pthread_mutex_lock(&d.mx);
            d.drawn++;
            d.up_sum += g_up_dt;
            d.swap_sum += g_swap_dt;
            if (g_swap_dt > d.swap_max)
                d.swap_max = g_swap_dt;
            d.lat_sum += now_s() - d.t[k];
            pthread_mutex_unlock(&d.mx);
        }
        pthread_mutex_lock(&d.mx);
        d.drawing = -1;
        pthread_mutex_unlock(&d.mx);
    }
    if (g_win_alive)
        vp_hide(); /* before the display switches back (main, after this thread) */
    vp_close();
    return NULL;
}

/* g_au_source for omxdec: one AU, 0 if none yet, -1 to stop */
static int au_source(const unsigned char **au, size_t *len)
{
    int got = 0;
    if (!g_disp_thread)
        win_follow(); /* -V 0: the decoder thread owns the window */
    if (g_quit)
        return -1;
    pthread_mutex_lock(&q.mx);
    if (q.n) {
        size_t l = q.len[q.r];
        if (q.cur_cap < l) {
            unsigned char *b = realloc(q.cur, l);
            if (b) {
                q.cur = b;
                q.cur_cap = l;
            }
        }
        if (q.cur_cap >= l) {
            memcpy(q.cur, q.buf[q.r], l);
            *au = q.cur;
            *len = l;
            got = 1;
        }
        q.bytes -= l <= q.bytes ? l : q.bytes;
        if (q.cap[q.r] > AUQ_KEEP) { /* a keyframe's slot: not kept that big */
            free(q.buf[q.r]);
            q.buf[q.r] = NULL;
            q.cap[q.r] = 0;
        }
        q.r = (q.r + 1) % AUQ;
        q.n--;
        q.last_pop = now_s();
    }
    pthread_mutex_unlock(&q.mx);
    return got;
}

/* ---- controller outputs (called with c_mx held) ---- */

/* MIBCP_FAKE_HOOK=1 (the QEMU car rehearsal only - QEMU's QNX has no TCP):
 * the hook's audio answers come from here, as the car's hook gives them
 * (AM_REQ -> AM_START, AM_FADE -> AM_FADEDIN, AM_REL -> AM_STOP), so the
 * audio paths run under QNX too. Never set on the car. */
static int g_fake_hook;
static char g_fake_q[16][64];
static int g_fake_n;

static void o_hook(void *u, const char *line)
{
    char buf[300];
    int n = snprintf(buf, sizeof(buf), "%s\n", line);
    (void)u;
    if (g_fake_hook) {
        int label;
        const char *ev = !strncmp(line, "AM_REQ ", 7) ? "AM_START" : !strncmp(line, "AM_FADE ", 8) ? "AM_FADEDIN"
                         : !strncmp(line, "AM_REL ", 7) ? "AM_STOP" : NULL;
        if (ev && sscanf(strchr(line, ' ') + 1, "%d", &label) == 1 && g_fake_n < 16)
            snprintf(g_fake_q[g_fake_n++], sizeof(g_fake_q[0]), "EV %s %d 1\n", ev, label);
        return;
    }
    if (g_hook_fd >= 0 && n > 0 && send(g_hook_fd, buf, (size_t)n, 0) != n)
        printf("hook: send failed\n");
}

static void o_touch(void *u, uint32_t action, uint32_t x, uint32_t y)
{
    (void)u;
    if (g_sess_up) {
        cp_session_send_touch(&g_sess, action, x, y);
        return;
    }
    if (g_touch_log++ < 6) /* every line is an SD card write (run 8: touch felt slow) */
        printf("touch %s %lu %lu (0..10000)\n", action == CP_TOUCH_DOWN ? "down" : action == CP_TOUCH_UP ? "up" : "move",
               (unsigned long)x, (unsigned long)y);
    /* demo: show where the finger is */
    g_mark_x = (int)((x * (g_ctl.screen_w - 1) + 5000) / CP_TOUCH_MAX);
    g_mark_y = (int)((y * (g_ctl.screen_h - 1) + 5000) / CP_TOUCH_MAX);
    g_mark_on = 1;
}

static void o_screen(void *u, int ctx)
{
    (void)u;
    g_screen_req = ctx; /* the tick thread switches (DMRCClient takes ~0.1 s) */
}

/* run DMRCClient with c_mx released, at most 4 s (run 8: "-sc" hung while
 * our window was drawing); 0 = ok, -2 = killed after the time limit */
static int dmrc(const char *args)
{
    char buf[200], *argv[12], *p;
    int n = 0, st = 0, i, rc;
    pid_t pid;
    snprintf(buf, sizeof(buf), "%s", args);
    argv[n++] = (char *)g_dmrc;
    for (p = strtok(buf, " "); p && n < 11; p = strtok(NULL, " "))
        argv[n++] = p;
    argv[n] = NULL;
    if (posix_spawnp(&pid, g_dmrc, NULL, NULL, argv, environ) != 0) {
        printf("screen: DMRCClient %s -> cannot start\n", args);
        return -1;
    }
    for (i = 0; i < 200; i++) { /* 200 x 20 ms */
        struct timespec ts = { 0, 20 * 1000000L };
        if (waitpid(pid, &st, WNOHANG) == pid)
            break;
        nanosleep(&ts, NULL);
    }
    if (i == 200) {
        kill(pid, SIGKILL);
        waitpid(pid, &st, 0);
        printf("screen: DMRCClient %s -> TIMEOUT (killed after 4 s)\n", args);
        return -2;
    }
    rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    printf("screen: DMRCClient %s -> %d\n", args, rc);
    return rc;
}

/* tick thread, c_mx released: wait until the decoder thread opened (1) or
 * closed (0) our window; 0 = done */
static int wait_window(int want)
{
    int i;
    g_win_req = want;
    for (i = 0; i < 100 && g_win_state != want && !g_quit; i++) { /* 2 s */
        struct timespec ts = { 0, 20 * 1000000L };
        nanosleep(&ts, NULL);
    }
    if (g_win_state != want)
        printf("screen: window %s not confirmed\n", want ? "open" : "close");
    return g_win_state == want ? 0 : -1;
}

/* 1 if the display manager already has context ctx ("DMRCClient -gcs": lines
 * "<index> <id>"), e.g. defined by an earlier carplayd in this start: it is
 * not defined twice (never tried on the car) */
static int ctx_exists(int ctx)
{
    char cmd[300], line[200];
    int found = 0;
    FILE *p;
    snprintf(cmd, sizeof(cmd), "%s -gcs 2>/dev/null", g_dmrc);
    p = popen(cmd, "r");
    if (!p)
        return 0;
    while (fgets(line, sizeof(line), p)) {
        int idx, id;
        if (sscanf(line, " %d %d", &idx, &id) == 2 && id == ctx)
            found = 1;
    }
    pclose(p);
    return found;
}

/* own screen: do the switch the controller asked for (tick thread, c_mx held) */
static void do_screen_switch(void)
{
    int ctx = g_screen_req, rc = 0, on_own = g_ctl.active_ctx == g_own_ctx;
    char args[64];
    g_screen_req = -1;
    if (ctx < 0)
        return;
    if (ctx == g_ctl.active_ctx) { /* already there: never switch to the active context (run 4 crash) */
        pthread_mutex_unlock(&c_mx);
        wait_window(ctx == g_own_ctx); /* run 9: window left closed on our own context = black screen */
        pthread_mutex_lock(&c_mx);
        cpc_context(&g_ctl, ctx);
        return;
    }
    pthread_mutex_unlock(&c_mx);
    if (ctx == g_own_ctx)
        rc = wait_window(1); /* our window must exist before the display shows it */
    else
        wait_window(0);      /* and be closed before the display leaves it */
    if (rc == 0 && ctx == g_own_ctx && !g_ctx_defined) {
        if (ctx_exists(g_own_ctx)) {
            printf("screen: context %d already defined\n", g_own_ctx);
            g_ctx_defined = 1;
        } else {
            snprintf(args, sizeof(args), "-dc %d %d", g_own_ctx, g_disp_id); /* our context = our displayable */
            rc = dmrc(args);
            g_ctx_defined = rc == 0;
        }
    }
    if (rc == 0) {
        snprintf(args, sizeof(args), "-sc %d", ctx);
        rc = dmrc(args);
    }
    if (rc != 0 && ctx != g_own_ctx && on_own)
        wait_window(1); /* still on our context: never leave it black (run 9) */
    pthread_mutex_lock(&c_mx);
    if (rc == 0)
        cpc_context(&g_ctl, ctx);
    else
        cpc_context_failed(&g_ctl, ctx);
}

static void o_command(void *u, uint32_t cmd)
{
    (void)u;
    if (g_sess_up)
        cp_session_send_command(&g_sess, cmd);
}

/* -J file: the screen the person last chose (phone / car), for "start on:
 * last used" at the next start; written by the stats thread outside c_mx.
 * A switch for the rear camera or because the phone left is no choice. */
static const char *g_last_file;
static volatile int g_last_want = -1, g_last_done = -1;
/* the dongle's own temperature (BoxSettings "cpuTemp"), in the stats */
static int g_dtemp = -1000, g_dtemp_max = -1000;

static void o_show(void *u, int on)
{
    (void)u;
    if (g_last_file && g_ctl.phone && !g_ctl.camera_on)
        g_last_want = on != 0;
    if (!on) {
        auq_clear();
        if (g_own_ctx >= 0)
            g_win_req = 0; /* the HMI switched away: the decoder thread closes our window */
    }
}

/* -K dir (RAM): the voice audio of a session for the PC - what the car mic
 * sent to the dongle (mic_<rate>.raw) and what the phone sent for Siri and
 * calls (voice_<stream>_<rate>_<ch>.raw), S16LE, 4 MB each at most (run 21:
 * Siri listened, never answered - which side was silent?) */
#define VOICE_REC_MAX (4u << 20)
static const char *g_voice_dir;
struct vrec { FILE *f; size_t bytes; char name[64]; };
static struct vrec g_vrec_mic, g_vrec_out[CPC_STREAMS];

static void vrec_write(struct vrec *r, const char *name, const void *pcm, size_t bytes)
{
    char path[512];
    if (!g_voice_dir || r->bytes >= VOICE_REC_MAX)
        return;
    if (!r->f || strcmp(r->name, name)) { /* a new format: a new file */
        if (r->f)
            fclose(r->f);
        snprintf(r->name, sizeof(r->name), "%s", name);
        snprintf(path, sizeof(path), "%s/%s", g_voice_dir, name);
        r->f = fopen(path, "ab");
        if (!r->f)
            return;
    }
    if (bytes > VOICE_REC_MAX - r->bytes)
        bytes = VOICE_REC_MAX - r->bytes;
    r->bytes += fwrite(pcm, 1, bytes, r->f);
}

/* -g stream=dB: a gain for one sound (ride 1: Siri was too quiet on the car's
 * voice channel), with a soft limit above -2 dBFS so a boost never clips
 * hard; every period's level is logged when the sound ends. (c_mx) */
static double g_gain_db[CPC_STREAMS];
static struct { double sumsq; unsigned long n, limited; int peak; } g_lvl[CPC_STREAMS];

static int16_t gain_sample(double v, unsigned long *limited)
{
    const double knee = 26000.0; /* -2 dBFS */
    double a = v < 0 ? -v : v;
    if (a > knee) { /* soft: the part above the knee at a quarter, then a hard stop */
        a = knee + (a - knee) * 0.25;
        if (a > 32767.0)
            a = 32767.0;
        (*limited)++;
        v = v < 0 ? -a : a;
    }
    return (int16_t)(v < 0 ? v - 0.5 : v + 0.5);
}

static void o_pcm(void *u, int s, const int16_t *pcm, size_t frames, const cp_audio_fmt *fmt)
{
    static int16_t buf[8192];
    size_t i, n = frames * fmt->channels;
    (void)u;
    if (g_gain_db[s] != 0.0 && n <= sizeof(buf) / sizeof(buf[0])) {
        double g = pow(10.0, g_gain_db[s] / 20.0);
        for (i = 0; i < n; i++)
            buf[i] = gain_sample(pcm[i] * g, &g_lvl[s].limited);
        pcm = buf;
    }
    for (i = 0; i < n; i++) { /* the level as played */
        int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
        g_lvl[s].sumsq += (double)pcm[i] * pcm[i];
        if (v > g_lvl[s].peak)
            g_lvl[s].peak = v;
    }
    g_lvl[s].n += n;
    if (g_voice_dir && (s == CPC_SIRI || s == CPC_CALL)) {
        char name[64];
        snprintf(name, sizeof(name), "mcp_voice_%s_%u_%u.raw", cpc_stream_name(s), fmt->rate, fmt->channels);
        vrec_write(&g_vrec_out[s], name, pcm, frames * 2u * fmt->channels);
    }
    audio_out_write(g_audio[s], pcm, frames, fmt->rate, fmt->channels);
}

static void o_audio_state(void *u, int s, int on)
{
    (void)u;
    if (!on && g_lvl[s].n && s != CPC_MEDIA) { /* how loud Siri/calls/nav came out (media: too often) */
        double rms = sqrt(g_lvl[s].sumsq / (double)g_lvl[s].n);
        printf("audio %s: level %.1f dBFS rms, peak %d, gain %+.1f dB, %lu samples softly limited\n", cpc_stream_name(s),
               rms > 0 ? 20.0 * log10(rms / 32768.0) : -99.0, g_lvl[s].peak, g_gain_db[s], g_lvl[s].limited);
        memset(&g_lvl[s], 0, sizeof(g_lvl[s]));
    }
    audio_out_enable(g_audio[s], on);
}

/* ---- microphone: mic_in thread -> dongle ---- */

static mic_in *g_mic;
static volatile uint32_t g_mic_dt = 5;
/* run 21: the mic packets of each mic period (c_mx) */
static unsigned long g_mic_pk, g_mic_pk_fail, g_mic_frames;
static double g_mic_t0;
static unsigned g_mic_rate;

static void o_mic(void *u, int on, unsigned rate, uint32_t decode_type)
{
    (void)u;
    g_mic_dt = decode_type;
    if (on) {
        g_mic_pk = g_mic_pk_fail = g_mic_frames = 0;
        g_mic_t0 = now_s();
        g_mic_rate = rate;
        mic_in_start(g_mic, rate); /* both never block (c_mx is held here) */
    } else {
        mic_in_stop(g_mic);
        printf("mic: %lu packets (%.1f s of audio at %u Hz) sent to the dongle in %.1f s, %lu not sent%s\n", g_mic_pk,
               g_mic_rate ? (double)g_mic_frames / g_mic_rate : 0.0, g_mic_rate, now_s() - g_mic_t0, g_mic_pk_fail,
               g_sess_up ? "" : " (no dongle session)");
    }
}

static void mic_pcm(void *u, const int16_t *pcm, size_t frames, unsigned rate)
{
    static int said;
    (void)u;
    (void)rate;
    pthread_mutex_lock(&c_mx);
    if (g_ctl.mic_on) {
        if (g_sess_up && cp_session_send_mic(&g_sess, g_mic_dt, (const uint8_t *)pcm, frames * 2) == CP_OK) {
            g_mic_pk++;
            g_mic_frames += frames;
        } else {
            g_mic_pk_fail++;
            if (!said++)
                printf("mic: send to the dongle failed\n");
        }
        if (g_voice_dir) {
            char name[64];
            snprintf(name, sizeof(name), "mcp_mic_%u.raw", rate);
            vrec_write(&g_vrec_mic, name, pcm, frames * 2);
        }
    }
    pthread_mutex_unlock(&c_mx);
}

/* music fell back from io-media to ANN2: that channel is heard with 112 */
static void media_failover(void *u, const char *spec)
{
    (void)u;
    pthread_mutex_lock(&c_mx);
    if (!strncmp(spec, "nv:ANN2", 7))
        cpc_set_label(&g_ctl, CPC_MEDIA, 112);
    else if (!strncmp(spec, "nv:ANN1", 7))
        cpc_set_label(&g_ctl, CPC_MEDIA, 117);
    pthread_mutex_unlock(&c_mx);
}

static void o_log(void *u, const char *line)
{
    (void)u;
    printf("ctl: %s  @%.2f\n", line, now_s() - g_log_t0); /* seconds since carplayd started */
}

static void report_line(void *u, const char *text)
{
    printf("%s%s\n", (const char *)u, text);
}

/* ---- dongle session callbacks (reader thread, c_mx held) ---- */

/* the keyframe after a drop came: how long the picture stood still */
static void freeze_over(void)
{
    double w;
    if (g_freeze_t <= 0 || g_ctl.wait_idr)
        return;
    w = now_s() - g_freeze_t;
    g_freeze_t = 0;
    g_freezes++;
    g_freeze_sum += w;
    if (w > g_freeze_max)
        g_freeze_max = w;
}

static void cb_video(void *u, const cp_video *v)
{
    (void)u;
    if (cpc_video(&g_ctl, v)) {
        freeze_over();
        auq_push(v->data, v->data_len);
    }
}

static void cb_audio(void *u, const cp_audio *a) { (void)u; cpc_audio(&g_ctl, a); }
static void cb_plugged(void *u, uint32_t t) { (void)u; cpc_phone(&g_ctl, 1, t); }
static void cb_unplugged(void *u) { (void)u; cpc_phone(&g_ctl, 0, 0); }
static void cb_command(void *u, uint32_t c) { (void)u; cpc_command(&g_ctl, c); }
static void cb_text(void *u, uint32_t type, const char *s)
{
    (void)u;
    if (type == CP_MSG_SW_VERSION || type == CP_MSG_BOX_SETTINGS)
        printf("dongle %s: %s\n", cp_msg_name(type), s);
    if (type == CP_MSG_BOX_SETTINGS) {
        const char *t = strstr(s, "\"cpuTemp\":");
        if (t) {
            g_dtemp = atoi(t + 10);
            if (g_dtemp > g_dtemp_max)
                g_dtemp_max = g_dtemp;
        }
    }
}
/* run 23 (cluster): the song for the car's instrument cluster (Latin text,
 * cltext), kept from the phone's now-playing; the main loop hands it to the
 * hook (CL_SONG / CL_CLEAR) while CarPlay music is the car's source. (c_mx) */
static struct {
    cl_song s;
    int changed, sent;
    double sent_t, off_t;
    unsigned long sends, clears;
} g_song;

/* drive 12 (2026-11-10): the phone's call (MediaData 100) for the cluster's
 * phone page - "CL_CALL state|name|number" (BAP CallState: 1 ringing,
 * 2 active, 3 dialing) on every change and every 10 s, "CL_CALL_END" when it
 * is over. (c_mx) */
static struct {
    cl_call c;
    int changed, sent, last_state;
    double sent_t;
    unsigned long sends;
} g_call;

/* main loop, c_mx held */
static void call_tick(void)
{
    char line[200];
    int talking = g_ctl.audible[CPC_CALL];
    int state = g_ctl.phone ? cl_call_state(&g_call.c, talking) : 0;
    double now = now_s();
    if (state) {
        if (g_call.changed || !g_call.sent || state != g_call.last_state || now - g_call.sent_t > 10.0) {
            snprintf(line, sizeof(line), "CL_CALL %d|%s|%s", state, g_call.c.name, g_call.c.number);
            o_hook(NULL, line);
            if (g_call.changed || state != g_call.last_state)
                printf("cluster: call state %d \"%s\" %s\n", state, g_call.c.name, g_call.c.number);
            g_call.changed = 0;
            g_call.sent = 1;
            g_call.last_state = state;
            g_call.sent_t = now;
            g_call.sends++;
        }
    } else if (g_call.sent) {
        o_hook(NULL, "CL_CALL_END");
        printf("cluster: call ended\n");
        g_call.sent = 0;
        g_call.last_state = 0;
    }
}

/* main loop, c_mx held */
static void song_tick(void)
{
    char line[400];
    int on = g_ctl.phone && g_ctl.audible[CPC_MEDIA] && g_song.s.title[0];
    double now = now_s();
    if (on) {
        g_song.off_t = 0;
        if (g_song.changed || !g_song.sent || now - g_song.sent_t > 20.0) { /* again now and then: the HMI may overwrite */
            /* 4th field: the source name the cluster shows (older hooks read 3 fields) */
            snprintf(line, sizeof(line), "CL_SONG %s|%s|%s|%s", g_song.s.title, g_song.s.artist, g_song.s.album,
                     cpc_phone_name(g_ctl.phone_type));
            o_hook(NULL, line);
            if (g_song.changed || !g_song.sent)
                printf("cluster: song \"%s\" / \"%s\" / \"%s\"\n", g_song.s.title, g_song.s.artist, g_song.s.album);
            g_song.changed = 0;
            g_song.sent = 1;
            g_song.sent_t = now;
            g_song.sends++;
        }
    } else if (g_song.sent) {
        if (g_song.off_t == 0)
            g_song.off_t = now;
        if (now - g_song.off_t > 3.0 || g_quit) { /* music off (or the car's own source) for 3 s */
            o_hook(NULL, "CL_CLEAR");
            printf("cluster: song cleared\n");
            g_song.sent = 0;
            g_song.clears++;
        }
    }
}

/* run 23 (cluster): the phone's now-playing (MediaData subtype 1), cover (3),
 * call state (100) and route guidance (200, NaviJSON; DashboardInfo bit 2)
 * logged as they come - what the cluster could show. Play-time and
 * distance-only ticks (~1/s) every 30th. */
static void cb_raw(void *u, const cp_hdr *h, const uint8_t *p)
{
    static unsigned long ticks, covers;
    uint32_t st;
    size_t n;
    char txt[400];
    (void)u;
    if (h->type != CP_MSG_MEDIA_DATA || h->length < 4 || !p)
        return;
    st = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    if (st == 3) {
        if (++covers <= 20)
            printf("phone media: cover picture, %lu bytes\n", (unsigned long)(h->length - 4));
        return;
    }
    n = h->length - 4 < sizeof(txt) - 1 ? h->length - 4 : sizeof(txt) - 1;
    memcpy(txt, p + 4, n);
    txt[n] = 0;
    if (st == 1) { /* the song for the cluster (before control characters are blanked) */
        if (cl_song_update(&g_song.s, txt))
            g_song.changed = 1;
    }
    if (st == 100 && cl_call_update(&g_call.c, txt)) /* the call for the cluster's phone page */
        g_call.changed = 1;
    while (n && (txt[n - 1] == 0 || txt[n - 1] == '\n'))
        txt[--n] = 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)txt[i] < 0x20)
            txt[i] = ' ';
    if ((st == 1 && !strncmp(txt, "{\"MediaSongPlayTime\":", 21) && !strchr(txt + 21, ',')) ||
        (st == 200 && !strncmp(txt, "{\"NaviRemainDistance\":", 22) && !strchr(txt + 22, ','))) {
        if (++ticks % 30 != 1)
            return;
    }
    printf("phone %s: %s\n", st == 1 ? "media" : st == 100 ? "call" : st == 200 ? "route" : "data", txt);
    if (st != 1 && st != 100 && st != 200)
        printf("phone data: subtype %lu\n", (unsigned long)st);
}

static void cb_note(void *u, const char *t)
{
    (void)u;
    printf("dongle: %s  @%.2f\n", t, now_s() - g_log_t0);
}

static void cb_error(void *u, int st)
{
    static unsigned long n;
    (void)u;
    if (++n <= 5 || n % 100 == 0) /* one break gives a burst while resyncing */
        printf("dongle: framing error %d (resync, %lu so far)\n", st, n);
}

static int usb_write(void *ctx, const uint8_t *b, size_t n)
{
    (void)ctx;
    return g_usb ? cp_usb_write(g_usb, b, n) : -1;
}

static uint32_t now_ms(void) { return (uint32_t)(now_s() * 1000.0); }

typedef struct {
    const char *path;
    cp_config cfg;
} usb_args;

static void *usb_thread(void *arg)
{
    usb_args *a = (usb_args *)arg;
    cpu_name_thread("usb");
    set_thread_priority(12); /* little CPU, but the dongle must never wait on us */
    cp_callbacks cb;
    memset(&cb, 0, sizeof(cb));
    cb.on_video = cb_video;
    cb.on_audio = cb_audio;
    cb.on_plugged = cb_plugged;
    cb.on_unplugged = cb_unplugged;
    cb.on_command = cb_command;
    cb.on_text = cb_text;
    cb.on_raw = cb_raw;
    cb.on_error = cb_error;
    cb.on_note = cb_note;

    while (!g_quit) {
        cp_usb *u = cp_usb_open(a->path, -1, &g_quit);
        int errors = 0;
        if (!u) {
            struct timespec ts = { 2, 0 };
            nanosleep(&ts, NULL);
            continue;
        }
        pthread_mutex_lock(&c_mx);
        g_usb = u;
        cp_session_init(&g_sess, usb_write, NULL, &cb);
        a->cfg.sync_time_s = (uint32_t)time(NULL);
        g_sess_up = 1;
        cp_session_start(&g_sess, &a->cfg, now_ms());
        pthread_mutex_unlock(&c_mx);
        printf("dongle: session started\n");
        while (!g_quit && !cp_usb_removed(u)) {
            const uint8_t *data;
            /* no timeout (run 18: a read ending while a header arrived lost
             * it); ended by cp_usb_cancel at the end or by the removal */
            long n = cp_usb_read(u, &data, 0);
            if (n < 0) {
                if (++errors >= 10)
                    break;
                continue;
            }
            errors = 0;
            if (n > 0 && g_raw && g_raw_bytes < RAW_MAX) { /* -R: the dongle's bytes for replays on the PC */
                size_t k = (size_t)n < RAW_MAX - g_raw_bytes ? (size_t)n : RAW_MAX - g_raw_bytes;
                g_raw_bytes += fwrite(data, 1, k, g_raw);
            }
            if (n > 0) {
                pthread_mutex_lock(&c_mx);
                cp_session_feed(&g_sess, data, (size_t)n);
                pthread_mutex_unlock(&c_mx);
            }
        }
        printf("dongle: %s\n", cp_usb_removed(u) ? "removed" : g_quit ? "stopping" : "bulk IN failing - reconnecting");
        pthread_mutex_lock(&c_mx);
        cpc_phone(&g_ctl, 0, 0);
        g_sess_up = 0;
        cp_session_free(&g_sess);
        g_usb = NULL;
        pthread_mutex_unlock(&c_mx);
        cp_usb_close(u);
    }
    return NULL;
}

/* ---- -Q: hold the dongle quiet (no CarPlay) ----
 * Without a host the dongle restarts about every 10 s (laptop 2026-11-05: 11
 * re-enumerations in 150 s) and the car shows a USB error each time. Only
 * heartbeats, no Open/settings: it stayed on 150 s, sent nothing and the
 * phone did not connect to it (stays on the car's Bluetooth). The ride
 * supervisor runs this when CarPlay has given up for the drive. No display,
 * audio or hook; secs > 0 ends it (tests). */
static int hold_dongle(const char *path, int secs)
{
    double t0 = now_s();
    unsigned beats = 0, opens = 0;

    printf("hold: keeping the dongle quiet with heartbeats only (no CarPlay)\n");
    while (!g_quit && (secs <= 0 || now_s() - t0 < secs)) {
        cp_usb *u = cp_usb_open(path, secs > 0 ? secs : -1, &g_quit);
        double last = 0;
        if (!u) {
            struct timespec ts = { 2, 0 };
            nanosleep(&ts, NULL);
            continue;
        }
        opens++;
        printf("hold: dongle open (%u) @%.1f\n", opens, now_s() - g_log_t0);
        while (!g_quit && !cp_usb_removed(u) && (secs <= 0 || now_s() - t0 < secs)) {
            const uint8_t *data;
            if (now_s() - last >= 2.0) {
                uint8_t m[CP_HDR_LEN];
                if (cp_usb_write(u, m, cp_build_simple(m, sizeof(m), CP_MSG_HEARTBEAT)) != 0) {
                    printf("hold: heartbeat not sent - opening again\n");
                    break;
                }
                last = now_s();
                beats++;
            }
            /* nothing is expected; whatever comes is dropped (a timeout may
             * cut a message - harmless here, no session) */
            if (cp_usb_read(u, &data, 500) < 0) {
                struct timespec ts = { 0, 500000000 };
                nanosleep(&ts, NULL);
            }
        }
        cp_usb_close(u);
    }
    printf("RESULT hold: %u heartbeats, dongle opened %u time(s), %.0f s\n", beats, opens, now_s() - t0);
    return 0;
}

/* ---- demo: simulated phone (no dongle) ---- */

static const char *g_demo_music; /* -X: a 48 kHz stereo WAV the simulated phone plays as music */

/* the PCM of a 16-bit 48 kHz stereo WAV in d (NULL if it is not one) */
static const int16_t *wav_pcm(const unsigned char *d, size_t n, size_t *frames)
{
    size_t pos = 12;
    unsigned ch = 0, rate = 0, bits = 0;
    while (pos + 8 <= n) {
        unsigned len = d[pos + 4] | d[pos + 5] << 8 | d[pos + 6] << 16 | (unsigned)d[pos + 7] << 24;
        if (!memcmp(d + pos, "fmt ", 4) && len >= 16) {
            ch = d[pos + 10] | d[pos + 11] << 8;
            rate = d[pos + 12] | d[pos + 13] << 8 | d[pos + 14] << 16 | (unsigned)d[pos + 15] << 24;
            bits = d[pos + 22] | d[pos + 23] << 8;
        } else if (!memcmp(d + pos, "data", 4)) {
            if (ch != 2 || rate != 48000 || bits != 16)
                return NULL;
            *frames = (len < n - pos - 8 ? len : n - pos - 8) / 4;
            return (const int16_t *)(d + pos + 8);
        }
        pos += 8 + len + (len & 1);
    }
    return NULL;
}

static void *demo_thread(void *arg)
{
    const char *file = (const char *)arg;
    size_t size;
    cpu_name_thread("demo");
    unsigned char *data = read_file(file, &size);
    au_reader rd;
    double next = now_s(), tone_t = 0;
    int16_t tone[533 * 2];
    cp_audio a;
    int i;

    if (!data) {
        printf("demo: cannot read %s\n", file);
        return NULL;
    }
    rd.d = data;
    rd.n = size;
    rd.pos = 0;
    int own = g_ctl.screen_mode == CPC_SCREEN_OWN;
    size_t music_size = 0, music_frames = 0, music_pos = 0;
    unsigned char *music_data = g_demo_music ? read_file(g_demo_music, &music_size) : NULL;
    const int16_t *music = music_data ? wav_pcm(music_data, music_size, &music_frames) : NULL;
    if (g_demo_music && !music)
        printf("demo: %s %s - no music\n", g_demo_music,
               music_data ? "is not a 48 kHz stereo 16-bit WAV" : "cannot be read");
    double next_beep = g_beep_s > 0 ? now_s() + 3 : 1e18, beep_end = 0;

    pthread_mutex_lock(&c_mx);
    cpc_phone(&g_ctl, 1, CP_PHONE_CARPLAY);
    memset(&a, 0, sizeof(a));
    a.kind = CP_AUDIO_KIND_COMMAND;
    a.command = own ? CP_AUDIO_NAVI_START : CP_AUDIO_MEDIA_START;
    if (!own)
        cpc_audio(&g_ctl, &a);
    if (music) { /* as the dongle does: MEDIA_START (48 kHz stereo), then PCM */
        a.command = CP_AUDIO_MEDIA_START;
        a.decode_type = 4;
        a.audio_type = 1;
        cpc_audio(&g_ctl, &a);
        printf("demo: music %s (%.0f s, looped)\n", g_demo_music, music_frames / 48000.0);
    }
    pthread_mutex_unlock(&c_mx);
    if (own && g_beep_s > 0)
        printf("demo: phone simulated with %s, navigation beep every %d s\n", file, g_beep_s);
    else
        printf("demo: phone simulated with %s\n", file);
    while (!g_quit) {
        const unsigned char *au;
        size_t len;
        cp_video v;
        struct timespec ts;
        if (!next_au(&rd, &au, &len)) {
            rd.pos = 0; /* loop; the file starts with SPS/PPS/IDR */
            continue;
        }
        next += 1.0 / 30;
        while (now_s() < next && !g_quit) {
            ts.tv_sec = 0;
            ts.tv_nsec = 2 * 1000000L;
            nanosleep(&ts, NULL);
        }
        memset(&v, 0, sizeof(v));
        v.width = 800;
        v.height = 480;
        v.data = au;
        v.data_len = len;
        if (own) {
            /* like a CarPlay navigation prompt: NAVI_START, 0.5 s of 880 Hz
             * (16 kHz mono, the phone's prompt format), NAVI_STOP */
            int beeping = now_s() < beep_end;
            if (!beeping && now_s() >= next_beep) {
                next_beep = now_s() + g_beep_s;
                beep_end = now_s() + 0.6;
                memset(&a, 0, sizeof(a));
                a.kind = CP_AUDIO_KIND_COMMAND;
                a.command = CP_AUDIO_NAVI_START;
                pthread_mutex_lock(&c_mx);
                cpc_audio(&g_ctl, &a);
                pthread_mutex_unlock(&c_mx);
                beeping = 1;
            }
            memset(&a, 0, sizeof(a));
            a.kind = CP_AUDIO_KIND_PCM;
            a.decode_type = 5; /* 16 kHz mono */
            a.audio_type = 2;  /* navigation channel */
            for (i = 0; i < 533; i++) { /* 33 ms */
                double env = now_s() < beep_end - 0.1 ? 1.0 : 0.0;
                tone[i] = (int16_t)(env * 8000 * sin(tone_t));
                tone_t += 2 * M_PI * 880 / 16000;
            }
            a.pcm = (const uint8_t *)tone;
            a.pcm_bytes = 533 * 2;
            pthread_mutex_lock(&c_mx);
            if (music) { /* 1600 frames per video frame = 48 kHz */
                cp_audio m;
                size_t k = music_frames - music_pos < 1600 ? music_frames - music_pos : 1600;
                memset(&m, 0, sizeof(m));
                m.kind = CP_AUDIO_KIND_PCM;
                m.decode_type = 4;
                m.audio_type = 1;
                m.pcm = (const uint8_t *)(music + music_pos * 2);
                m.pcm_bytes = k * 4;
                cpc_audio(&g_ctl, &m);
                music_pos = music_pos + k >= music_frames ? 0 : music_pos + k;
            }
            if (cpc_video(&g_ctl, &v)) {
                freeze_over();
                auq_push(au, len);
            }
            if (beeping)
                cpc_audio(&g_ctl, &a);
            if (beeping && now_s() >= beep_end) {
                memset(&a, 0, sizeof(a));
                a.kind = CP_AUDIO_KIND_COMMAND;
                a.command = CP_AUDIO_NAVI_STOP;
                cpc_audio(&g_ctl, &a);
            }
            pthread_mutex_unlock(&c_mx);
            continue;
        }
        /* 10 ms of 440 Hz at -26 dBFS per 10 ms of wall time (48 kHz stereo) */
        for (i = 0; i < 480; i++) {
            int16_t x = (int16_t)(1600 * sin(tone_t));
            tone[2 * i] = tone[2 * i + 1] = x;
            tone_t += 2 * M_PI * 440 / 48000;
        }
        memset(&a, 0, sizeof(a));
        a.kind = CP_AUDIO_KIND_PCM;
        a.decode_type = 4; /* 48 kHz stereo */
        a.audio_type = 1;
        a.pcm = (const uint8_t *)tone;
        a.pcm_bytes = sizeof(tone);
        pthread_mutex_lock(&c_mx);
        if (cpc_video(&g_ctl, &v)) {
            freeze_over();
            auq_push(au, len);
        }
        for (i = 0; i < 3; i++) /* ~33 ms of audio per frame */
            cpc_audio(&g_ctl, &a);
        pthread_mutex_unlock(&c_mx);
    }
    pthread_mutex_lock(&c_mx);
    cpc_phone(&g_ctl, 0, 0);
    pthread_mutex_unlock(&c_mx);
    free(data);
    free(music_data);
    return NULL;
}

/* ---- hook bridge client ---- */

/* finger moves (KP_GESTURE 13 5/6) as they arrive here: the car reports one
 * every ~40 ms (run 18); bunched (< 8 ms apart) or late (> 120 ms) ones mean
 * the bridge held them back. (c_mx) */
static struct { unsigned long n, bunched, late; double sum, max, last; } g_drag;

static void drag_arrivals(const char *buf, size_t n, double t)
{
    const char *p = buf, *end = buf + n;
    while (p < end && (p = memchr(p, 'K', (size_t)(end - p))) != NULL) {
        if ((size_t)(end - p) >= 15 && (!memcmp(p, "KP_GESTURE 13 5", 15) || !memcmp(p, "KP_GESTURE 13 6", 15))) {
            if (g_drag.last > 0 && t - g_drag.last < 1.0) {
                double gap = 1000.0 * (t - g_drag.last);
                g_drag.n++;
                g_drag.sum += gap;
                if (gap > g_drag.max)
                    g_drag.max = gap;
                g_drag.bunched += gap < 8.0;
                g_drag.late += gap > 120.0;
            }
            g_drag.last = t;
        } else if ((size_t)(end - p) >= 15 && !memcmp(p, "KP_GESTURE 13 ", 14)) {
            g_drag.last = p[14] == '4' ? t : 0; /* a new touch starts the timing, an end stops it */
        }
        p++;
    }
}

static void *hook_thread(void *arg)
{
    int port = *(int *)arg;
    cpu_name_thread("hook");
    while (!g_quit) {
        struct sockaddr_in sa;
        char buf[1024];
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_port = htons((unsigned short)port);
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (fd < 0 || connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
            struct timespec ts = { 2, 0 };
            if (fd >= 0)
                close(fd);
            nanosleep(&ts, NULL);
            continue;
        }
        {
            int one = 1; /* our commands (screen, audio) are small lines too */
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        }
        pthread_mutex_lock(&c_mx);
        g_hook_fd = fd;
        cpc_hook_up(&g_ctl, 1);
        pthread_mutex_unlock(&c_mx);
        for (;;) {
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0)
                break;
            pthread_mutex_lock(&c_mx);
            drag_arrivals(buf, (size_t)n, now_s());
            cpc_hook_bytes(&g_ctl, buf, (size_t)n);
            pthread_mutex_unlock(&c_mx);
        }
        pthread_mutex_lock(&c_mx);
        g_hook_fd = -1;
        cpc_hook_up(&g_ctl, 0);
        pthread_mutex_unlock(&c_mx);
        close(fd);
    }
    return NULL;
}

/* ---- heartbeat + stats ---- */

/* After CarPlay is shown: a keyframe every PIC_NUDGE_MS until a picture is on
 * the screen. The real stream (laptop test) has pic_order_cnt_type 0 and up to
 * 4 frames in the decoder; our car tests only had type 2 (frames out at once).
 * Video before the screen switch is dropped and only one keyframe is asked
 * for: a decoder that holds frames would keep that one - a black screen until
 * the phone's picture changes. The log says how many were needed. (c_mx held) */
#define PIC_NUDGE_MS 400
#define PIC_NUDGE_MAX 15
static void picture_nudge(void)
{
    static int was_visible, asked, done;
    static long shown_at_show;
    static uint32_t last_t;
    uint32_t t = now_ms();
    if (!g_ctl.visible || !g_ctl.phone || !g_sess_up) {
        was_visible = 0;
        return;
    }
    if (!was_visible) { /* just shown: count from here */
        was_visible = 1;
        asked = done = 0;
        shown_at_show = g_shown;
        last_t = t;
        return;
    }
    if (done)
        return;
    if (g_shown > shown_at_show) {
        printf("picture: on screen %u ms after CarPlay was shown, %d extra keyframe request(s)\n",
               (unsigned)(t - last_t + (uint32_t)asked * PIC_NUDGE_MS), asked);
        done = 1;
        return;
    }
    if ((uint32_t)(t - last_t) >= PIC_NUDGE_MS && asked < PIC_NUDGE_MAX) {
        cp_session_request_keyframe(&g_sess);
        asked++;
        last_t = t;
        if (asked == PIC_NUDGE_MAX)
            printf("picture: still none after %d keyframe requests\n", asked);
    }
}

static void *tick_thread(void *arg)
{
    int stats_s = *(int *)arg;
    double last = now_s(), vm_last = 0;
    static char cpu_line[1024]; /* who uses the processor (run 23: 95 % of one core) */
    int cpu_ok = 0;
    cpu_name_thread("stats");
    cpu_report(cpu_line, sizeof(cpu_line)); /* the starting point */
    while (!g_quit) {
        struct timespec ts = { 0, 100 * 1000000L };
        nanosleep(&ts, NULL);
        if (stats_s > 0 && now_s() - last >= stats_s) /* outside c_mx: /proc reads */
            cpu_ok = cpu_report(cpu_line, sizeof(cpu_line)) == 0;
        if (g_last_file && g_last_want >= 0 && g_last_want != g_last_done) { /* outside c_mx: a card write */
            int w = g_last_want;
            FILE *lf = fopen(g_last_file, "w");
            if (lf) {
                fprintf(lf, "%s\n", w ? "phone" : "car");
                fclose(lf);
                printf("start on: the screen last chosen is now the %s's\n", w ? "phone" : "car");
            }
            g_last_done = w;
        }
        pthread_mutex_lock(&c_mx);
        if (g_sess_up)
            cp_session_tick(&g_sess, now_ms());
        cpc_tick(&g_ctl, now_ms());
        picture_nudge();
        if (g_fake_hook && g_fake_n) { /* answers queued by o_hook, given outside it */
            char q[16][64];
            int i, n = g_fake_n;
            memcpy(q, g_fake_q, sizeof(q));
            g_fake_n = 0;
            for (i = 0; i < n; i++)
                cpc_hook_bytes(&g_ctl, q[i], strlen(q[i]));
        }
        if (g_screen_req >= 0)
            do_screen_switch();
        song_tick();
        call_tick();
        if (now_s() - vm_last >= 5.0) { /* our address space, every 5 s */
            unsigned long vn;
            double vmb;
            vm_last = now_s();
            if (vm_usage(&vn, &vmb) == 0) {
                if (g_vm_mb0 < 0) {
                    g_vm_mb0 = vmb;
                    g_vm_n0 = vn;
                    printf("memory: address space at the start: %lu mappings, %.0f MB\n", vn, vmb);
                }
                if (vmb > g_vm_mb_max)
                    g_vm_mb_max = vmb;
                if (vmb - g_vm_mb0 > (getenv("MIBCP_VM_STOP_MB") ? atof(getenv("MIBCP_VM_STOP_MB")) /* tests */
                                                                 : VM_STOP_GROWTH_MB) && !g_quit) {
                    printf("RESULT memory: %.0f MB more mapped than at the start (%lu mappings, %s) - "
                           "carplayd stops cleanly before it runs out\n", vmb - g_vm_mb0, vn,
                           g_out_egl ? "zero-copy on: not the known copy-path leak"
                                     : "the decoder's copy path (NVIDIA leak)");
                    g_quit = 1;
                }
            }
        }
        if (stats_s > 0 && now_s() - last >= stats_s) {
            unsigned long vn;
            double vmb;
            last = now_s();
            if (cpu_ok)
                printf("stats: cpu: %s\n", cpu_line);
            if (g_dtemp > -1000)
                printf("stats: dongle temperature %d C (highest this drive %d C)\n", g_dtemp, g_dtemp_max);
            cpu_ok = 0;
            if (g_vm_mb0 >= 0 && vm_usage(&vn, &vmb) == 0)
                printf("stats: address space %lu mappings (%+ld), %.0f MB (%+.0f) | video buffers: %s\n", vn,
                       (long)vn - (long)g_vm_n0, vmb, vmb - g_vm_mb0,
                       g_out_egl ? "EGL images (zero-copy)" : "copies (NVIDIA copy path)");
            printf("stats: phone %d visible %d ctx %d hook %d | video in %lu fed %lu queue-drops %lu shown %ld | "
                   "touches %lu keys %lu | pcm played %lu dropped %lu | video queue most %d of %d\n",
                   g_ctl.phone, g_ctl.visible, g_ctl.active_ctx, g_ctl.hook_up, g_ctl.video_in, g_ctl.video_fed,
                   q.dropped, g_shown, g_ctl.touches, g_ctl.keys, g_ctl.pcm_frames, g_ctl.pcm_dropped, q.most, g_auq_max);
            printf("stats: picture rate asked %u/s | freezes %lu (the picture waited for a keyframe: avg %.0f ms, max %.0f ms)"
                   " | fresh keyframes %lu | dongle set up again %u, scans %u\n",
                   g_phone_fps, g_freezes, g_freezes ? 1000 * g_freeze_sum / g_freezes : 0.0, 1000 * g_freeze_max,
                   g_ctl.idr_periodic, g_sess.restarts, g_sess.rescans);
            if (g_out_use) {
                pthread_mutex_lock(&d.mx);
                printf("stats: zero-copy pictures %lu, drawn %lu (draw+GPU %.1f ms, max %.1f, decoder->screen %.1f ms), "
                       "newer-replaced %lu, while hidden %lu, given back %lu, picture checks %lu\n",
                       zc.frames, zc.drawn, zc.drawn ? 1000 * zc.draw_sum / zc.drawn : 0.0, 1000 * zc.draw_max,
                       zc.drawn ? 1000 * zc.lat_sum / zc.drawn : 0.0, zc.skipped, zc.hidden, zc.refills, zc.checks);
                pthread_mutex_unlock(&d.mx);
            }
            {
                long dn, sent, back, fail, inside;
                double davg, dmax;
                dec_delay_take(&dn, &davg, &dmax);
                pthread_mutex_lock(&g_mx);
                sent = g_rel_sent; back = g_rel_pics; fail = g_rel_fail; inside = g_dec_inside;
                pthread_mutex_unlock(&g_mx);
                if (dn)
                    printf("stats: picture delay avg %.0f ms, max %.0f ms (%ld pictures), in the decoder now %ld"
                           " | release %s: %ld sent, %ld back, %ld not possible\n",
                           davg, dmax, dn, inside, g_rel_names[g_release], sent, back, fail);
            }
            cpc_audio_report(&g_ctl, report_line, "stats: "); /* c_mx is held in this loop */
            if (g_drag.n)
                printf("stats: touch drag steps %lu, %.0f ms apart (max %.0f), bunched %lu, late %lu | knob steps %lu\n",
                       g_drag.n, g_drag.sum / g_drag.n, g_drag.max, g_drag.bunched, g_drag.late, g_ctl.knob_steps);
            if (g_disp_thread) {
                pthread_mutex_lock(&d.mx);
                if (d.drawn)
                    printf("stats: display drawn %lu skipped %lu | upload+draw %.1f ms, swap %.1f ms (max %.1f), "
                           "decoder->screen %.1f ms\n", d.drawn, d.skipped, 1000 * d.up_sum / d.drawn,
                           1000 * d.swap_sum / d.drawn, 1000 * d.swap_max, 1000 * d.lat_sum / d.drawn);
                pthread_mutex_unlock(&d.mx);
            }
        }
        pthread_mutex_unlock(&c_mx);
    }
    pthread_mutex_lock(&c_mx);
    if (g_call.sent) {
        o_hook(NULL, "CL_CALL_END");
        g_call.sent = 0;
    }
    if (g_song.sent) { /* best effort: the car's own source change at the end overwrites it anyway */
        o_hook(NULL, "CL_CLEAR");
        g_song.sent = 0;
        g_song.clears++;
    }
    printf("RESULT cluster: song sent %lu times, cleared %lu times\n", g_song.sends, g_song.clears);
    pthread_mutex_unlock(&c_mx);
    return NULL;
}

static void on_signal(int s)
{
    (void)s;
    g_quit = 1;
}

static void *stop_after(void *arg)
{
    int secs = *(int *)arg;
    double end = now_s() + secs;
    cpu_name_thread("timer");
    while (!g_quit && now_s() < end) {
        struct timespec ts = { 0, 200 * 1000000L };
        nanosleep(&ts, NULL);
    }
    g_quit = 1;
    return NULL;
}

int main(int argc, char **argv)
{
    const char *path = "/dev/io-usb/io-usb", *lib = "libnvomx.so", *comp = DEFAULT_COMPONENT;
    const char *specs[CPC_STREAMS] = {"pcm:pref:48000:2", "none", "none", "none", "none"};
    /* own screen on the MIB: music in stereo through our io-media graph into the
     * car's music path (MPL1; run 9: MPL2 does not exist), the rest on the
     * announcement channels heard in runs 7-9 (ANN1 with 117, ANN2 with 112) */
    static const char *own_specs[CPC_STREAMS];
    int spec_set[CPC_STREAMS] = {0};
    const char *demo = NULL;
    const char *prio = NULL, *mic_spec = NULL;
    double mic_gain = 0;
    int id = -1, port = 7655, secs = 0, stats_s = 10, mode = CPC_AUDIO_ML, opt, s, rc = 1, own = -1, leave_ms = 0, zc_want = 1;

    int keys_owned = 0, hold = 0, settle_ms = 0, show_on_connect = 1, refresh_s = 0;
    const char *phones = "both";
    int gain_set[CPC_STREAMS] = {0};

    g_log_t0 = now_s();
    int disp_started = 0;
    unsigned disp_wh[2];
    pthread_t t_disp;
    int labels[CPC_STREAMS];
    dec_opts o = { NULL, 0, 0, 800, 480, 30, 0, 1, 1, REL_OFF, 40 }; /* live: unpaced, h264wp on */
    usb_args ua;
    cpc_out out = {NULL, o_hook, o_touch, o_command, o_show, o_pcm, o_audio_state, o_log, o_screen, o_mic};
    pthread_t t_usb, t_hook, t_tick, t_stop;
    OMX_ERRORTYPE e;

    setvbuf(stdout, NULL, _IOLBF, 0);
    cpu_name_thread("main");
    cp_config_defaults(&ua.cfg);
    for (s = 0; s < CPC_STREAMS; s++)
        labels[s] = -1;
    while ((opt = getopt(argc, argv, "u:i:W:H:f:F:I:p:a:A:L:M:o:b:t:l:c:s:D:P:m:G:X:V:w:R:Z:E:K:k:g:Qy:e:j:J:r:d:")) != -1) {
        switch (opt) {
        case 'u': path = optarg; break;
        case 'i': id = atoi(optarg); break;
        case 'W': o.w = (unsigned)atoi(optarg); break;
        case 'H': o.h = (unsigned)atoi(optarg); break;
        case 'f': o.fps = (unsigned)atoi(optarg); break;
        case 'F': g_phone_fps = (unsigned)atoi(optarg); break;
        case 'p': port = atoi(optarg); break;
        case 'a': mode = !strcmp(optarg, "direct") ? CPC_AUDIO_DIRECT : CPC_AUDIO_ML; break;
        case 'g': { /* stream=dB */
            char *eq = strchr(optarg, '=');
            for (s = 0; eq && s < CPC_STREAMS; s++)
                if ((size_t)(eq - optarg) == strlen(cpc_stream_name(s)) &&
                    !strncmp(optarg, cpc_stream_name(s), (size_t)(eq - optarg))) {
                    g_gain_db[s] = atof(eq + 1);
                    gain_set[s] = 1;
                }
            break;
        }
        case 'A': {
            char *eq = strchr(optarg, '=');
            for (s = 0; eq && s < CPC_STREAMS; s++)
                if ((size_t)(eq - optarg) == strlen(cpc_stream_name(s)) &&
                    !strncmp(optarg, cpc_stream_name(s), (size_t)(eq - optarg)))
                    specs[s] = eq + 1, spec_set[s] = 1;
            break;
        }
        case 'L': {
            char *eq = strchr(optarg, '=');
            for (s = 0; eq && s < CPC_STREAMS; s++)
                if ((size_t)(eq - optarg) == strlen(cpc_stream_name(s)) &&
                    !strncmp(optarg, cpc_stream_name(s), (size_t)(eq - optarg)))
                    labels[s] = atoi(eq + 1);
            break;
        }
        case 'M': g_dmrc = optarg; break;
        case 'o': own = atoi(optarg); break;
        case 'b': g_beep_s = atoi(optarg); break;
        case 't': secs = atoi(optarg); break;
        case 'l': lib = optarg; break;
        case 'c': comp = optarg; break;
        case 's': stats_s = atoi(optarg); break;
        case 'D': demo = optarg; break;
        case 'P': prio = optarg; break;
        case 'm': mic_spec = optarg; break;
        case 'G': mic_gain = atof(optarg); break;
        case 'X': g_demo_music = optarg; break;
        case 'V': g_disp_thread = atoi(optarg) != 0; break;
        case 'w': leave_ms = atoi(optarg); break;
        case 'Z': g_poc2 = atoi(optarg) != 0; break;
        case 'E': zc_want = atoi(optarg) != 0; break;
        case 'K': g_voice_dir = optarg; break;
        case 'k': keys_owned = atoi(optarg) != 0; break;
        case 'I': refresh_s = atoi(optarg); break;
        case 'y': /* the launcher's Phones setting: both, carplay or android */
            if (cp_config_phones(&ua.cfg, optarg) != CP_OK) {
                printf("-y: both, carplay or android (not %s)\n", optarg);
                return 2;
            }
            phones = optarg;
            break;
        case 'Q': hold = 1; break;
        case 'r': /* release the picture the decoder holds (docs/NVDEC_RESEARCH.md) */
            if ((o.release = rel_mode(optarg)) < 0) {
                printf("-r: off, aud, eoseq, eos or skip (not %s)\n", optarg);
                return 2;
            }
            break;
        case 'd': o.release_ms = atoi(optarg); break;
        case 'e': settle_ms = atoi(optarg); break; /* the HMI's start-up after its hook answered */
        case 'j': show_on_connect = atoi(optarg) != 0; break;
        case 'J': g_last_file = optarg; break;
        case 'R':
            g_raw = fopen(optarg, "wb");
            if (!g_raw)
                printf("cannot write %s\n", optarg);
            break;
        default:
            printf("usage: carplayd [-o context] [-u io-usb] [-i displayable] [-W w] [-H h] [-f fps] [-F phone_fps] [-p hookport]\n"
                   "                [-a ml|direct] [-A stream=spec]... [-L stream=label]... [-M DMRCClient]\n"
                   "                [-t secs] [-l lib] [-c comp] [-s stats_s] [-D demo.h264 [-b beep_s]]\n"
                   "                [-P prio|-n]  (all threads; -n = n below the inherited one)\n"
                   "                [-y both|carplay|android]  (which phones the dongle accepts)\n"
                   "                [-e settle_ms] [-j 0|1] [-J last_screen_file]  (faster start, start on)\n"
                   "                [-r off|aud|eoseq|eos|skip] [-d ms]  (release the held picture after ms, 40)\n"
                   "                [-I secs]  (CarPlay shown: a fresh keyframe every secs; 0 off)\n"
                   "       carplayd -Q [-u io-usb] [-t secs]  (hold the dongle quiet, no CarPlay)\n");
            return 2;
        }
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);
    if (hold)
        return hold_dongle(path, secs);
    /* run 12: at the inherited 13 carplayd's video (a whole core) starved the
     * HMI's touch events; at 10 they came as smoothly as on the car's own
     * screens. Video/GL at 10, the USB reader at 12, audio and mic at 15 */
    if (!prio && own >= 0)
        prio = "10";
    audio_out_thread_priority(15);
    mic_in_thread_priority(15);
    { /* every thread inherits this unless set above */
        struct sched_param sp;
        int pol, was;
        pthread_getschedparam(pthread_self(), &pol, &sp);
        was = sp.sched_priority;
        if (prio) {
            sp.sched_priority = prio[0] == '-' ? was + atoi(prio) : atoi(prio);
            rc = pthread_setschedparam(pthread_self(), pol, &sp);
            printf("priority %d -> %d: %s\n", was, sp.sched_priority, rc ? strerror(rc) : "ok");
            rc = 1;
        } else {
            printf("priority %d\n", was);
        }
    }
    if (own >= 0) {
        /* stereo only, the car's own music path (mme: "defaultoutput"); no mono
         * fallback (owner's wish): a graph that does not play is set up again */
        own_specs[CPC_MEDIA] = "iom:MIX_MP1_O";
        own_specs[CPC_NAV] = own_specs[CPC_ALERT] = "nv:ANN1";
        own_specs[CPC_CALL] = own_specs[CPC_SIRI] = "nv:ANN2";
        for (s = 0; s < CPC_STREAMS; s++)
            if (!spec_set[s])
                specs[s] = own_specs[s];
        mode = CPC_AUDIO_DIRECT; /* no MirrorLink: we ask the RCC for the audio connections */
        if (id < 0)
            id = 99;
    } else if (id < 0) {
        id = 56;
    }
    g_own_ctx = own;
    g_disp_id = id;
    ua.path = path;
    ua.cfg.width = o.w;
    ua.cfg.height = o.h;
    /* -F: what the phone is asked for (the dongle's 0 / 20-60; the decoder's -f stays) */
    if (g_phone_fps && (g_phone_fps < 20 || g_phone_fps > 60)) {
        printf("-F %u: the dongle takes 20-60 pictures/s - %u used\n", g_phone_fps, g_phone_fps < 20 ? 20u : 60u);
        g_phone_fps = g_phone_fps < 20 ? 20 : 60;
    }
    if (!g_phone_fps)
        g_phone_fps = o.fps;
    ua.cfg.fps = g_phone_fps;
    g_auq_max = (int)(g_phone_fps * 3 / 2); /* ~1.5 s: a 1 s decoder pause is still caught up */
    if (g_auq_max < 24)
        g_auq_max = 24;
    if (g_auq_max > AUQ)
        g_auq_max = AUQ;
    printf("carplayd: dongle %s, window on displayable %d %ux%u@%u, %s, hook port %d, audio %s\n", path, id, o.w,
           o.h, g_phone_fps, own >= 0 ? "own screen" : "MirrorLink screen", port,
           mode == CPC_AUDIO_ML ? "via MirrorLink" : "direct labels");

    cpc_init(&g_ctl, &out, (int)o.w, (int)o.h, mode);
    cpc_set_phones(&g_ctl, !strcmp(phones, "carplay") ? CPC_PHONES_CARPLAY
                           : !strcmp(phones, "android") ? CPC_PHONES_ANDROID : CPC_PHONES_BOTH);
    printf("phones: %s (dongle: iPhone side %lu, Android side %lu)\n", phones,
           (unsigned long)ua.cfg.phone_mode, (unsigned long)ua.cfg.android_mode);
    g_fake_hook = getenv("MIBCP_FAKE_HOOK") && atoi(getenv("MIBCP_FAKE_HOOK")) == 1;
    if (own >= 0) {
        cpc_set_screen(&g_ctl, CPC_SCREEN_OWN, own);
        if (leave_ms > 0)
            g_ctl.leave_ms = leave_ms;
        g_win_req = 0; /* closed until CarPlay is shown (the window's thread closes it) */
    }
    if (own >= 0) {
        g_ctl.hook_settle_ms = (unsigned)(settle_ms > 0 ? settle_ms : 0);
        g_ctl.auto_show = show_on_connect;
        printf("start: %s when a phone connects%s\n", show_on_connect ? "the phone screen" : "the car's screen stays",
               settle_ms > 0 ? " (after the HMI is up)" : "");
    }
    if (own >= 0 && !gain_set[CPC_SIRI])
        g_gain_db[CPC_SIRI] = 6.0; /* ride 1: too quiet */
    for (s = 0; s < CPC_STREAMS; s++)
        if (g_gain_db[s] != 0.0)
            printf("audio %s: gain %+.1f dB (soft limit)\n", cpc_stream_name(s), g_gain_db[s]);
    if (keys_owned) {
        cpc_set_keys_owned(&g_ctl, 1);
        printf("keys: voice/PHONE/MEDIA are CarPlay's while the phone is connected (-k 1)\n");
    }
    if (refresh_s > 0) {
        cpc_set_idr_period(&g_ctl, (uint32_t)refresh_s * 1000u);
        printf("video: a fresh keyframe every %d s while CarPlay is shown\n", refresh_s);
    }
    if (g_fake_hook) {
        static const char ctx0[] = "EV DM_ACTIVE_CONTEXT 0 0 0\n";
        printf("hook: MIBCP_FAKE_HOOK - the rehearsal's own audio answers, no HMI\n");
        cpc_hook_up(&g_ctl, 1);
        cpc_hook_bytes(&g_ctl, ctx0, strlen(ctx0));
    }
    for (s = 0; s < CPC_STREAMS; s++) {
        if (labels[s] >= 0)
            g_ctl.labels[s] = labels[s];
        if (mode == CPC_AUDIO_DIRECT)
            printf("audio %s: label %d\n", cpc_stream_name(s), g_ctl.labels[s]);
    }
    if (!mic_spec)
        mic_spec = own >= 0 ? "nv:SSE_REC:0" : "none";
    g_mic = mic_in_create(mic_spec, mic_gain, mic_pcm, NULL);
    printf("mic -> %s%s, gain %.1f dB\n", mic_spec, g_mic ? "" : " (bad source: no mic)", mic_gain);
    for (s = 0; s < CPC_STREAMS; s++) {
        g_audio[s] = audio_out_create(cpc_stream_name(s), specs[s]);
        if (s == CPC_MEDIA)
            audio_out_on_failover(g_audio[s], media_failover, NULL);
        printf("audio %s -> %s\n", cpc_stream_name(s), g_audio[s] ? specs[s] : "none (bad spec)");
    }

    g_au_source = au_source;
    g_t_start = now_s();

    if (demo)
        pthread_create(&t_usb, NULL, demo_thread, (void *)demo);
    else
        pthread_create(&t_usb, NULL, usb_thread, &ua);
    pthread_create(&t_hook, NULL, hook_thread, &port);
    pthread_create(&t_tick, NULL, tick_thread, &stats_s);
    if (secs > 0)
        pthread_create(&t_stop, NULL, stop_after, &secs);

    /* ride mode (-e): the decoder only once the HMI is up + its settle time.
     * Opened while the HMI starts, the car's decoder answered
     * InsufficientResources and never ran (drives 4-7, 2026-11-06: black
     * screen); the dongle and the phone connect meanwhile as before */
    if (own >= 0 && settle_ms > 0 && !g_fake_hook) {
        int ready = 0;
        while (!g_quit && !ready) {
            struct timespec ts = { 0, 200000000L };
            pthread_mutex_lock(&c_mx);
            ready = g_ctl.hook_up && (uint32_t)(now_ms() - g_ctl.hook_up_t) >= (uint32_t)settle_ms;
            pthread_mutex_unlock(&c_mx);
            if (!ready)
                nanosleep(&ts, NULL);
        }
        printf("video: window and decoder set up now (the HMI is up)  @%.2f\n", now_s() - g_t_start);
    }
    printf("video: %s, MENU wait %d ms\n", g_disp_thread ? "display thread (newest frame)" : "drawn in the decoder thread",
           g_ctl.leave_ms);
    g_zero_copy = zc_want && g_disp_thread; /* read by the display thread's GL setup */
    if (g_disp_thread) {
        disp_wh[0] = o.w;
        disp_wh[1] = o.h;
        if (pthread_create(&t_disp, NULL, display_thread, disp_wh) != 0)
            goto no_video;
        disp_started = 1;
        pthread_mutex_lock(&d.mx);
        while (!d.init)
            pthread_cond_wait(&d.cv, &d.mx);
        pthread_mutex_unlock(&d.mx);
        if (d.init < 0) { /* the window from another thread failed: the proven way (runs 8-14) */
            pthread_join(t_disp, NULL);
            disp_started = 0;
            g_disp_thread = 0;
            printf("video: no window from the display thread - drawn in the decoder thread\n");
        }
    }
    if (!g_disp_thread && vp_open(id, o.w, o.h))
        goto no_video;
    h264wp_init(&g_wp);
    g_wp.poc2 = g_poc2;
    printf("video: pic_order_cnt_type 0 -> 2 %s\n", g_poc2 ? "on" : "off");
    if (o.release_ms <= 0)
        o.release_ms = 40;
    printf("video: held picture released %s%s\n", o.release ? "after a pause, by " : "", g_rel_names[o.release]);
    g_release = o.release;
    if (load_omx(lib))
        goto no_video;
    e = omx.init();
    if (e == OMX_ErrorNone)
        e = omx.get_handle(&g_h, (OMX_STRING)comp, NULL, &g_cbs);
    if (e != OMX_ErrorNone) {
        printf("RESULT FAIL step=omx 0x%08x %s\n", (unsigned)e, err_name(e));
        goto no_video;
    }
    detect_version();
    g_frame_hook = g_disp_thread ? post_frame : show_frame;
    if (g_disp_thread && g_zero_copy) { /* still on after the GL setup (shader, eglCreateImageKHR) */
        g_out_use = zc_use;
        g_out_unuse = zc_unuse;
        g_frame_buf_hook = zc_frame;
        g_out_quiesce = zc_quiesce;
    }
    printf("video: zero-copy %s\n", g_out_use ? "on (decoder -> EGL image textures)"
                                              : zc_want ? "off (not available: copy path)" : "off (-E 0)");
    /* the decoder runs here (the GL context belongs to this thread) until stopped */
    rc = decode(NULL, &o);
no_video:
    if (!g_dec_running && !g_quit) {
        printf("video: the decoder did not start - carplayd ends (exit 4) to be started again\n");
        rc = 4;
        g_quit = 1;
    }
    while (!g_quit) { /* decoder ended on its own (error): keep the rest alive for the log */
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);
    }
    g_quit = 1;
    /* the phone thread ends first: its "phone gone" releases the RCC audio
     * connections (AM_REL) through the hook, which must still be connected;
     * its read waits without a timeout - end it */
    pthread_mutex_lock(&c_mx);
    if (g_usb)
        cp_usb_cancel(g_usb);
    pthread_mutex_unlock(&c_mx);
    pthread_join(t_usb, NULL);
    pthread_mutex_lock(&c_mx);
    if (g_hook_fd >= 0)
        shutdown(g_hook_fd, SHUT_RDWR);
    pthread_mutex_unlock(&c_mx);
    pthread_join(t_hook, NULL);
    pthread_join(t_tick, NULL);
    if (secs > 0)
        pthread_join(t_stop, NULL);
    if (disp_started) { /* it closes the window and GL */
        pthread_mutex_lock(&d.mx);
        pthread_cond_signal(&d.cv);
        pthread_mutex_unlock(&d.mx);
        pthread_join(t_disp, NULL);
        disp_started = 0;
    }
    if (own >= 0 && g_ctl.active_ctx == own && g_ctl.return_ctx != own) {
        char args[32];
        if (!g_disp_thread)
            vp_hide(); /* this thread owns the GL context again (decoder finished) */
        snprintf(args, sizeof(args), "-sc %d", g_ctl.return_ctx); /* never leave the car on our screen */
        dmrc(args);
    }
    printf("RESULT carplayd: video in %lu fed %lu shown %ld, touches %lu, keys %lu, pcm played %lu dropped %lu\n",
           g_ctl.video_in, g_ctl.video_fed, g_shown, g_ctl.touches, g_ctl.keys, g_ctl.pcm_frames, g_ctl.pcm_dropped);
    pthread_mutex_lock(&c_mx);
    cpc_audio_report(&g_ctl, report_line, "RESULT ");
    {
        int k;
        for (k = 0; k < CPC_STREAMS; k++)
            if (g_vrec_out[k].f) {
                fclose(g_vrec_out[k].f);
                printf("RESULT voice recording: %s, %lu bytes\n", g_vrec_out[k].name, (unsigned long)g_vrec_out[k].bytes);
                g_vrec_out[k].f = NULL;
            }
        if (g_vrec_mic.f) {
            fclose(g_vrec_mic.f);
            printf("RESULT voice recording: %s, %lu bytes\n", g_vrec_mic.name, (unsigned long)g_vrec_mic.bytes);
            g_vrec_mic.f = NULL;
        }
    }
    pthread_mutex_unlock(&c_mx);
    if (g_disp_thread && d.drawn)
        printf("RESULT display: %lu frames drawn, %lu skipped, upload+draw avg %.1f ms, swap avg %.1f ms (max %.1f), "
               "decoder->screen avg %.1f ms\n", d.drawn, d.skipped, 1000 * d.up_sum / d.drawn,
               1000 * d.swap_sum / d.drawn, 1000 * d.swap_max, 1000 * d.lat_sum / d.drawn);
    if (zc_want)
        printf("RESULT zero-copy: %s, %lu pictures, %lu drawn, %lu replaced by newer, %lu while hidden, %lu given back"
               ", %lu set-ups postponed\n", zc.frames ? "used" : "not used", zc.frames, zc.drawn, zc.skipped, zc.hidden,
               zc.refills, zc.later);
    {
        unsigned long vn;
        double vmb;
        if (g_vm_mb0 >= 0 && vm_usage(&vn, &vmb) == 0)
            printf("RESULT memory: address space %lu mappings (%+ld since the start), %.0f MB (%+.0f, most %.0f), "
                   "%lu frames shown\n", vn, (long)vn - (long)g_vm_n0, vmb, vmb - g_vm_mb0, g_vm_mb_max, g_shown);
    }
    if (g_dec_running) /* a decoder stuck between states may not let go: the exit frees it */
        omx.free_handle(g_h);
    if (omx.deinit && g_dec_running)
        omx.deinit();
    if (disp_started) {
        g_quit = 1;
        pthread_mutex_lock(&d.mx);
        pthread_cond_signal(&d.cv);
        pthread_mutex_unlock(&d.mx);
        pthread_join(t_disp, NULL);
        disp_started = 0;
    }
    mic_in_destroy(g_mic);
    for (s = 0; s < CPC_STREAMS; s++)
        audio_out_destroy(g_audio[s]);
    if (!g_disp_thread)
        vp_close();
    if (g_raw) {
        printf("raw: %lu bytes from the dongle kept\n", (unsigned long)g_raw_bytes);
        fclose(g_raw);
    }
    return rc;
}
