/* mic_in.c - see mic_in.h */
#include "mic_in.h"
#include "cpustat.h"

#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "pcm_conv.h"

#define MAX_FRAG (4096 * 8) /* samples, all channels */
#define STACK_BYTES (128 * 1024) /* explicit, so PC tests see what the MIB gives a thread
                                   * (run 10: 159 KB of locals here crashed on the car) */

enum { SRC_NONE, SRC_NV, SRC_WAV };

/* libnvaudio capture, as /armle/sbin/nvaudio_rec uses it:
 *   nvaudio_pcm_open(&h, "SSE_REC"); nvaudio_pcm_info(h, info) (info[0]
 *   frames per fragment, [1] channels, [4] rate);
 *   nvaudio_pcm_read(h, buf, one fragment in bytes, 15) 0 = ok; close */
typedef int (*nv_open_fn)(void **h, const char *dev);
typedef int (*nv_info_fn)(void *h, void *info);
typedef int (*nv_read_fn)(void *h, void *buf, int bytes, int arg);
typedef int (*nv_close_fn)(void *h);

struct mic_in {
    int type;
    char path[256];
    unsigned ch;                /* channel to take */
    double gain;
    mic_in_cb cb;
    void *user;
    int prio;

    pthread_t th;
    pthread_mutex_t mx;
    pthread_cond_t cv;
    int running, want;
    unsigned want_rate;

    nv_open_fn nv_open;
    nv_info_fn nv_info;
    nv_read_fn nv_read;
    nv_close_fn nv_close;
};

/* one open capture: fragments of frag frames x chans at rate */
typedef struct {
    void *nvh;
    FILE *wav;
    long wav_data, wav_len;
    unsigned rate, chans, frag;
    double t0, played;
} src_state;

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static unsigned le(const unsigned char *p, int n)
{
    unsigned v = 0;
    while (n--)
        v = (v << 8) | p[n];
    return v;
}

static int nv_load(mic_in *m)
{
    const char *lib = getenv("NVAUDIO_LIB") ? getenv("NVAUDIO_LIB") : "libnvaudio.so";
    void *h = dlopen(lib, RTLD_NOW);
    if (h) {
        m->nv_open = (nv_open_fn)dlsym(h, "nvaudio_pcm_open");
        m->nv_info = (nv_info_fn)dlsym(h, "nvaudio_pcm_info");
        m->nv_read = (nv_read_fn)dlsym(h, "nvaudio_pcm_read");
        m->nv_close = (nv_close_fn)dlsym(h, "nvaudio_pcm_close");
    }
    if (!m->nv_open || !m->nv_info || !m->nv_read || !m->nv_close) {
        printf("mic: %s not usable: %s\n", lib, h ? "symbols missing" : dlerror());
        return -1;
    }
    return 0;
}

static int src_open(mic_in *m, src_state *s)
{
    memset(s, 0, sizeof(*s));
    if (m->type == SRC_NV) {
        uint32_t info[64];
        if (!m->nv_open && nv_load(m))
            return -1;
        if (m->nv_open(&s->nvh, m->path) != 0 || !s->nvh) {
            printf("mic: nvaudio %s open failed\n", m->path);
            s->nvh = NULL;
            return -1;
        }
        memset(info, 0, sizeof(info));
        m->nv_info(s->nvh, info);
        s->frag = info[0] > 0 && info[0] <= 4096 ? info[0] : 512;
        s->chans = info[1] > 0 && info[1] <= 8 ? info[1] : 1;
        s->rate = info[4] >= 8000 && info[4] <= 192000 ? info[4] : 48000;
    } else {
        unsigned char h[12], ck[8], fmt[16];
        unsigned bits = 0;
        s->wav = fopen(m->path, "rb");
        if (!s->wav || fread(h, 1, 12, s->wav) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
            printf("mic: cannot read WAV %s\n", m->path);
            if (s->wav)
                fclose(s->wav);
            s->wav = NULL;
            return -1;
        }
        while (fread(ck, 1, 8, s->wav) == 8) { /* RIFF chunks */
            unsigned len = le(ck + 4, 4);
            if (!memcmp(ck, "fmt ", 4) && len >= 16 && fread(fmt, 1, 16, s->wav) == 16) {
                s->chans = le(fmt + 2, 2);
                s->rate = le(fmt + 4, 4);
                bits = le(fmt + 14, 2);
                fseek(s->wav, (long)(len - 16 + (len & 1)), SEEK_CUR);
            } else if (!memcmp(ck, "data", 4)) {
                s->wav_data = ftell(s->wav);
                s->wav_len = (long)len;
                break;
            } else {
                fseek(s->wav, (long)(len + (len & 1)), SEEK_CUR);
            }
        }
        if (!s->wav_data || bits != 16 || !s->chans || s->chans > 8 || !s->rate) {
            printf("mic: %s: need 16-bit PCM\n", m->path);
            fclose(s->wav);
            s->wav = NULL;
            return -1;
        }
        s->frag = 512;
        s->t0 = now_s();
    }
    if (m->ch >= s->chans) {
        printf("mic: %s has %u channels, no channel %u\n", m->path, s->chans, m->ch);
        return -1;
    }
    printf("mic: %s open, %u Hz %u ch, channel %u, %u frames/fragment\n", m->path, s->rate, s->chans, m->ch,
           s->frag);
    return 0;
}

/* one fragment of interleaved samples into buf; 0 = ok */
static int src_read(mic_in *m, src_state *s, int16_t *buf)
{
    size_t bytes = (size_t)s->frag * s->chans * 2;
    if (s->nvh)
        return m->nv_read(s->nvh, buf, (int)bytes, 15) == 0 ? 0 : -1;
    if (s->wav) {
        size_t got = 0;
        double ahead;
        while (got < bytes) { /* loop the file */
            long pos = ftell(s->wav) - s->wav_data;
            size_t n = bytes - got;
            if (pos >= s->wav_len) {
                fseek(s->wav, s->wav_data, SEEK_SET);
                pos = 0;
            }
            if ((long)n > s->wav_len - pos)
                n = (size_t)(s->wav_len - pos);
            n = fread((char *)buf + got, 1, n, s->wav);
            if (!n)
                return -1;
            got += n;
        }
        s->played += (double)s->frag / s->rate; /* real time, like a device */
        ahead = s->played - (now_s() - s->t0);
        if (ahead > 0) {
            struct timespec ts = { (time_t)ahead, (long)((ahead - (double)(time_t)ahead) * 1e9) };
            nanosleep(&ts, NULL);
        }
        return 0;
    }
    return -1;
}

static void src_close(mic_in *m, src_state *s)
{
    if (s->nvh)
        m->nv_close(s->nvh);
    if (s->wav)
        fclose(s->wav);
    s->nvh = NULL;
    s->wav = NULL;
}

/* the thread's buffers: on the heap (pcm_conv alone is ~150 KB) */
typedef struct {
    int16_t frag[MAX_FRAG];
    int16_t mono[4096], conv[4096 + 64], pkt[960];
    pcm_conv pc;
} work;

static int g_mic_prio;

void mic_in_thread_priority(int prio)
{
    g_mic_prio = prio;
}

static void *run(void *arg)
{
    mic_in *m = (mic_in *)arg;
    work *w = malloc(sizeof(*w));
    cpu_name_thread("mic");
    int16_t *frag, *mono, *conv, *pkt;
    size_t npkt = 0;
    src_state s;

    if (!w) {
        printf("mic: out of memory\n");
        return NULL;
    }
#ifdef __QNX__
    if (m->prio > 0) {
        struct sched_param sp;
        int pol;
        if (pthread_getschedparam(pthread_self(), &pol, &sp) == 0) {
            sp.sched_priority = m->prio;
            pthread_setschedparam(pthread_self(), pol, &sp);
        }
    }
#endif
    frag = w->frag;
    mono = w->mono;
    conv = w->conv;
    pkt = w->pkt;

    pthread_mutex_lock(&m->mx);
    while (m->running) {
        unsigned rate;
        double sum = 0, t_start;
        unsigned long frames = 0;
        int peak = 0, open_ok;
        if (!m->want) {
            pthread_cond_wait(&m->cv, &m->mx);
            continue;
        }
        rate = m->want_rate;
        pthread_mutex_unlock(&m->mx);

        open_ok = src_open(m, &s) == 0;
        if (open_ok && (size_t)s.frag * s.chans > MAX_FRAG) {
            printf("mic: fragment too big (%u x %u)\n", s.frag, s.chans);
            open_ok = 0;
        }
        if (!open_ok) {
            struct timespec ts = { 1, 0 };
            src_close(m, &s);
            nanosleep(&ts, NULL);
            pthread_mutex_lock(&m->mx);
            continue;
        }
        pcm_conv_init(&w->pc, s.rate, 1, rate, 1);
        npkt = 0;
        t_start = now_s();
        printf("mic: on, %u Hz to the dongle\n", rate);
        for (;;) {
            unsigned i;
            size_t n, k;
            int stop;
            pthread_mutex_lock(&m->mx);
            stop = !m->running || !m->want || m->want_rate != rate;
            pthread_mutex_unlock(&m->mx);
            if (stop)
                break;
            if (src_read(m, &s, frag) != 0) {
                printf("mic: read failed\n");
                break;
            }
            for (i = 0; i < s.frag; i++) {
                double v = frag[i * s.chans + m->ch] * m->gain;
                int x = (int)(v < 0 ? v - 0.5 : v + 0.5);
                if (x > 32767)
                    x = 32767;
                if (x < -32768)
                    x = -32768;
                mono[i] = (int16_t)x;
                sum += (double)x * x;
                if (abs(x) > peak)
                    peak = abs(x);
            }
            frames += s.frag;
            n = pcm_conv_run(&w->pc, mono, s.frag, conv, sizeof(w->conv) / sizeof(w->conv[0]));
            for (k = 0; k < n; k++) { /* 20 ms packets */
                pkt[npkt++] = conv[k];
                if (npkt == rate / 50) {
                    m->cb(m->user, pkt, npkt, rate);
                    npkt = 0;
                }
            }
        }
        src_close(m, &s);
        printf("mic: off after %.1f s, level %.1f dBFS rms, peak %d\n", now_s() - t_start,
               frames ? 10 * log10(sum / frames / (32768.0 * 32768.0) + 1e-12) : -120.0, peak);
        pthread_mutex_lock(&m->mx);
    }
    pthread_mutex_unlock(&m->mx);
    free(w);
    return NULL;
}

mic_in *mic_in_create(const char *spec, double gain_db, mic_in_cb cb, void *user)
{
    mic_in *m;
    char buf[300], *f[4];
    int n = 0;
    char *p;
    if (!cb)
        return NULL;
    m = calloc(1, sizeof(*m));
    if (!m)
        return NULL;
    snprintf(buf, sizeof(buf), "%s", spec ? spec : "none");
    for (p = strtok(buf, ":"); p && n < 4; p = strtok(NULL, ":"))
        f[n++] = p;
    if (n >= 2 && !strcmp(f[0], "nv")) {
        char *c;
        m->type = SRC_NV;
        snprintf(m->path, sizeof(m->path), "%s", f[1]);
        for (c = m->path; *c; c++)
            if (*c >= 'a' && *c <= 'z')
                *c = (char)(*c - 'a' + 'A');
    } else if (n >= 2 && !strcmp(f[0], "wav")) {
        m->type = SRC_WAV;
        snprintf(m->path, sizeof(m->path), "%s", f[1]);
    } else if (n >= 1 && !strcmp(f[0], "none")) {
        m->type = SRC_NONE;
    } else {
        printf("mic: bad source '%s'\n", spec ? spec : "");
        free(m);
        return NULL;
    }
    m->ch = n >= 3 ? (unsigned)atoi(f[2]) : 0;
    m->gain = pow(10.0, gain_db / 20.0);
    m->cb = cb;
    m->user = user;
    m->prio = g_mic_prio;
    m->running = 1;
    pthread_mutex_init(&m->mx, NULL);
    pthread_cond_init(&m->cv, NULL);
    if (m->type != SRC_NONE) {
        pthread_attr_t at;
        int rc;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, STACK_BYTES);
        rc = pthread_create(&m->th, &at, run, m);
        pthread_attr_destroy(&at);
        if (rc) {
            free(m);
            return NULL;
        }
    }
    return m;
}

void mic_in_start(mic_in *m, unsigned rate)
{
    if (!m || m->type == SRC_NONE)
        return;
    pthread_mutex_lock(&m->mx);
    m->want = 1;
    m->want_rate = rate;
    pthread_cond_signal(&m->cv);
    pthread_mutex_unlock(&m->mx);
}

void mic_in_stop(mic_in *m)
{
    if (!m || m->type == SRC_NONE)
        return;
    pthread_mutex_lock(&m->mx);
    m->want = 0;
    pthread_cond_signal(&m->cv);
    pthread_mutex_unlock(&m->mx);
}

void mic_in_destroy(mic_in *m)
{
    if (!m)
        return;
    if (m->type != SRC_NONE) {
        pthread_mutex_lock(&m->mx);
        m->running = 0;
        m->want = 0;
        pthread_cond_signal(&m->cv);
        pthread_mutex_unlock(&m->mx);
        pthread_join(m->th, NULL);
    }
    free(m);
}
