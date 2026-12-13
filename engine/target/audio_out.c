/* audio_out.c - see audio_out.h */
#include "audio_out.h"
#include "cpustat.h"

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "iom.h"
#include "pcm_conv.h"
#include "pcmfs.h"

#ifdef __QNX__
#include <sys/asoundlib.h>
#endif

#define QUEUE_FRAMES (48000 * 2) /* 2 s at 48 kHz (per channel) */
#define CHUNK_FRAMES 1024

/* io-media music: playing starts once IOM_TARGET_MS are queued (absorbs the
 * dongle's 60 ms packets and WiFi jitter). The clocks of phone and car differ
 * a little: after IOM_SETTLE_S the queue level is taken as the reference
 * (io-media's own read-ahead decides how much stays with us), and when the
 * averaged level drifts IOM_HYST_MS away from it one frame is dropped or
 * repeated, at most every IOM_FIX_EVERY frames (<= 208 ppm, inaudible),
 * instead of the queue overflowing or running dry. A gap longer than
 * IOM_GAP_MS is filled with silence so io-media's reader never times out. */
#define IOM_TARGET_MS 200
#define IOM_HYST_MS 80
#define IOM_SETTLE_S 3
#define IOM_FIX_EVERY 4800
#define IOM_LEVEL_S 2           /* the level is averaged over ~2 s: drift is slow, packets and the stream's start/end are not */
#define IOM_GAP_MS 300
#define IOM_STALL_MS 3000 /* io-media takes nothing for this long: drop */
/* WAV data size: what fits in the size pcmfs reports (0x7FFFFFF0, a signed
 * 32-bit size for io-media's player); 3.1 h at 48 kHz stereo, then a new graph */
#define IOM_DATA_BYTES (0x7FFFFFF0u - 44u)
/* $MIBCP_IOM_DATA_BYTES: a shorter one for tests of the new graph */
static unsigned iom_data_bytes(void)
{
    const char *e = getenv("MIBCP_IOM_DATA_BYTES");
    return e && atol(e) > 0 ? (unsigned)atol(e) : IOM_DATA_BYTES;
}
#define STACK_BYTES (128 * 1024) /* explicit, so PC tests see what the MIB gives a thread */

/* where the stream io-media reads lives: on QNX our own resource manager
 * (target/pcmfs.c - run 12: io-media seeks back after its sniff, which a
 * FIFO cannot do), on the PC a FIFO; $MIBCP_STREAM_DIR overrides */
#ifdef __QNX__
#define STREAM_DIR "/dev/mibcp"
#else
#define STREAM_DIR "/tmp"
#endif

enum { OUT_NONE, OUT_PCM, OUT_WAV, OUT_NV, OUT_IOM };

struct audio_out {
    char name[16];
    int type;
    int card, dev, preferred;
    char path[256];             /* WAV path, nvaudio device or io-media output device */
    unsigned rate, ch;          /* output format */

    pthread_t th;
    pthread_mutex_t mx;
    pthread_cond_t cv;
    int running, enabled;
    int16_t *q;                 /* ring of output-format frames */
    size_t qcap, qr, qw, qn;    /* in frames */
    pcm_conv conv;
    unsigned conv_rate, conv_ch;
    int16_t *tmp;
    size_t tmpcap;

    unsigned long written, dropped, underruns;
    unsigned long fix_dup, fix_drop, gaps; /* io-media clock correction, filled gaps */
    unsigned long iom_retries;          /* io-media graphs set up again (no fallback) */
    unsigned iom_fail_run;              /* failed set-ups in a row (0 after one played) */

    char fallback[200];         /* "a|b": b when a (io-media) takes no audio at all */
    void (*on_failover)(void *user, const char *spec);
    void *fo_user;
    int prio;                   /* the thread's priority (0 = inherited) */
};

static int parse_spec(audio_out *a, const char *spec)
{
    char buf[300], *f[6];
    int n = 0;
    char *p;
    a->rate = 48000;
    a->ch = 2;
    snprintf(buf, sizeof(buf), "%s", spec ? spec : "none");
    for (p = strtok(buf, ":"); p && n < 6; p = strtok(NULL, ":"))
        f[n++] = p;
    if (n == 0 || !strcmp(f[0], "none")) {
        a->type = OUT_NONE;
        return 0;
    }
    if (!strcmp(f[0], "pcm") && n >= 2) {
        int i = 2;
        a->type = OUT_PCM;
        if (!strcmp(f[1], "pref")) {
            a->preferred = 1;
        } else if (n >= 3) {
            a->card = atoi(f[1]);
            a->dev = atoi(f[2]);
            i = 3;
        } else {
            return -1;
        }
        if (n >= i + 2) {
            a->rate = (unsigned)atoi(f[i]);
            a->ch = (unsigned)atoi(f[i + 1]);
        }
        return a->rate && (a->ch == 1 || a->ch == 2) ? 0 : -1;
    }
    if (!strcmp(f[0], "nv") && n >= 2) {
        char *c;
        a->type = OUT_NV;
        a->ch = 1;
        snprintf(a->path, sizeof(a->path), "%s", f[1]);
        for (c = a->path; *c; c++)
            if (*c >= 'a' && *c <= 'z')
                *c = (char)(*c - 'a' + 'A'); /* nvaudio_play upper-cases the name too */
        if (n >= 4) {
            a->rate = (unsigned)atoi(f[2]);
            a->ch = (unsigned)atoi(f[3]);
        }
        return a->rate && (a->ch == 1 || a->ch == 2) ? 0 : -1;
    }
    if (!strcmp(f[0], "iom") && n >= 2) { /* iom:MIX_MP1_O[:RATE:CH] = io-media output mixer:MIX_MP1_O */
        a->type = OUT_IOM;
        snprintf(a->path, sizeof(a->path), "mixer:%s", f[1]);
        if (n >= 4) {
            a->rate = (unsigned)atoi(f[2]);
            a->ch = (unsigned)atoi(f[3]);
        }
        return a->rate && (a->ch == 1 || a->ch == 2) ? 0 : -1;
    }
    if (!strcmp(f[0], "wav") && n >= 2) {
        a->type = OUT_WAV;
        snprintf(a->path, sizeof(a->path), "%s", f[1]);
        if (n >= 4) {
            a->rate = (unsigned)atoi(f[2]);
            a->ch = (unsigned)atoi(f[3]);
        }
        return a->rate && (a->ch == 1 || a->ch == 2) ? 0 : -1;
    }
    return -1;
}

/* ---- NVIDIA nvaudio (libnvaudio.so), as used by /armle/sbin/nvaudio_play ----
 * Reconstructed from nvaudio_play (2013, NVIDIA 12.0176):
 *   nvaudio_pcm_open(&h, "ANN1")             0 = ok
 *   nvaudio_pcm_info(h, &info)              info[0] = frames per fragment
 *   nvaudio_create_metadata(h, &fmt, &meta)  MPL1 only (fmt: see nv_open)
 *   nvaudio_pcm_write(h, buf, bytes, &meta, 15)   one whole fragment, 0 = ok
 *   nvaudio_pcm_close(h) */
typedef int (*nv_open_fn)(void **h, const char *dev);
typedef int (*nv_info_fn)(void *h, void *info);
typedef int (*nv_meta_fn)(void *h, void *fmt, void *meta);
typedef int (*nv_write_fn)(void *h, const void *buf, int bytes, void *meta, int arg);
typedef int (*nv_close_fn)(void *h);

static struct {
    int tried;
    nv_open_fn open;
    nv_info_fn info;
    nv_meta_fn meta;
    nv_write_fn write;
    nv_close_fn close;
} nv;
static pthread_mutex_t nv_mx = PTHREAD_MUTEX_INITIALIZER;

static int nv_load(void)
{
    pthread_mutex_lock(&nv_mx);
    if (!nv.tried) {
        const char *lib = getenv("NVAUDIO_LIB") ? getenv("NVAUDIO_LIB") : "libnvaudio.so";
        void *h = dlopen(lib, RTLD_NOW);
        nv.tried = 1;
        if (h) {
            nv.open = (nv_open_fn)dlsym(h, "nvaudio_pcm_open");
            nv.info = (nv_info_fn)dlsym(h, "nvaudio_pcm_info");
            nv.meta = (nv_meta_fn)dlsym(h, "nvaudio_create_metadata");
            nv.write = (nv_write_fn)dlsym(h, "nvaudio_pcm_write");
            nv.close = (nv_close_fn)dlsym(h, "nvaudio_pcm_close");
        }
        if (!nv.open || !nv.info || !nv.write || !nv.close)
            printf("audio: %s not usable: %s\n", lib, h ? "symbols missing" : dlerror());
    }
    pthread_mutex_unlock(&nv_mx);
    return nv.open && nv.info && nv.write && nv.close ? 0 : -1;
}

/* ---- output devices ------------------------------------------------- */

typedef struct {
    FILE *wav;
    unsigned long wav_frames;
    void *nvh;                  /* nvaudio handle */
    unsigned char nvmeta[64];
    int16_t *frag;              /* one nvaudio fragment */
    size_t frag_frames, frag_n;
    unsigned long nv_errors;
    /* io-media */
    pcmfs *pf;
    int graph, outid, setup_th;
    volatile int setup;         /* 0 running, 1 playing, -1 failed */
    pthread_t setup_t;
    char stream_path[96];
    unsigned long long iom_bytes;
    int iom_failed_said, iom_stalled;
#ifdef __QNX__
    snd_pcm_t *pcm;
#endif
} dev_state;

static int nv_open(audio_out *a, dev_state *d)
{
    uint32_t info[64];
    if (nv_load())
        return -1;
    if (nv.open(&d->nvh, a->path) != 0 || !d->nvh) {
        printf("audio %s: nvaudio %s open failed\n", a->name, a->path);
        d->nvh = NULL;
        return -1;
    }
    memset(info, 0, sizeof(info));
    if (nv.info(d->nvh, info) != 0) {
        printf("audio %s: nvaudio %s info failed\n", a->name, a->path);
        nv.close(d->nvh);
        d->nvh = NULL;
        return -1;
    }
    d->frag_frames = info[0] > 0 && info[0] <= 16384 ? info[0] : 512;
    printf("audio %s: nvaudio %s open, %lu frames/fragment, %u Hz %u ch (info %lu %lu %lu %lu %lu)\n", a->name,
           a->path, (unsigned long)d->frag_frames, a->rate, a->ch, (unsigned long)info[0], (unsigned long)info[1],
           (unsigned long)info[2], (unsigned long)info[3], (unsigned long)info[4]);
    memset(d->nvmeta, 0, sizeof(d->nvmeta));
    if (!strncmp(a->path, "MPL", 3)) {
        /* the media paths need a format description (nvaudio_play for MPL1: 48 kHz,
         * 16 bit, channel mask 0x20 mono / 0xC0 stereo; MPL2 assumed the same) */
        unsigned char fmt[32];
        uint32_t r = a->rate;
        int rc;
        memset(fmt, 0, sizeof(fmt));
        fmt[1] = a->ch == 1 ? 0x20 : 0xC0;
        fmt[3] = 1;
        fmt[4] = fmt[5] = 16;
        memcpy(fmt + 8, &r, 4);
        rc = nv.meta ? nv.meta(d->nvh, fmt, d->nvmeta) : -1;
        if (rc != 0) {
            printf("audio %s: nvaudio %s metadata failed (%d)\n", a->name, a->path, rc);
            nv.close(d->nvh);
            d->nvh = NULL;
            return -1;
        }
    }
    d->frag = calloc(d->frag_frames, 2 * a->ch);
    d->frag_n = 0;
    if (!d->frag) {
        nv.close(d->nvh);
        d->nvh = NULL;
        return -1;
    }
    return 0;
}

static void nv_flush(audio_out *a, dev_state *d)
{
    int rc = nv.write(d->nvh, d->frag, (int)(d->frag_frames * 2 * a->ch), d->nvmeta, 15);
    if (rc != 0 && d->nv_errors++ < 5)
        printf("audio %s: nvaudio write failed (%d)\n", a->name, rc);
    d->frag_n = 0;
}

static void put_le(unsigned char *p, unsigned v, int n)
{
    int i;
    for (i = 0; i < n; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}

static void wav_header_bytes(unsigned char *h, unsigned rate, unsigned ch, unsigned bytes)
{
    memcpy(h, "RIFF", 4);
    put_le(h + 4, 36 + bytes, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le(h + 16, 16, 4);
    put_le(h + 20, 1, 2);
    put_le(h + 22, ch, 2);
    put_le(h + 24, rate, 4);
    put_le(h + 28, rate * ch * 2, 4);
    put_le(h + 32, ch * 2, 2);
    put_le(h + 34, 16, 2);
    memcpy(h + 36, "data", 4);
    put_le(h + 40, bytes, 4);
}

static void wav_header(FILE *f, unsigned rate, unsigned ch, unsigned long frames)
{
    unsigned char h[44];
    wav_header_bytes(h, rate, ch, (unsigned)(frames * ch * 2));
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
    fseek(f, 0, SEEK_END);
}

/* ---- io-media (target/iom.c): our own trackplayer graph into the mixer ----
 * The graph is set up in its own thread: attaching the input makes io-media
 * open and sniff the FIFO, which needs our data flowing at the same time. */

static void *iom_setup(void *arg)
{
    audio_out *a = ((void **)arg)[0];
    dev_state *d = ((void **)arg)[1];
    char name[48];
    cpu_name_thread("audio setup");
    free(arg);
    snprintf(name, sizeof(name), "mibcp_%s_%d", a->name, (int)getpid());
    d->graph = iom_graph_create("trackplayer", name);
    if (d->graph < 0) {
        printf("audio %s: io-media graph %s: %s\n", a->name, name, strerror(errno));
        d->setup = -1;
        return NULL;
    }
    d->outid = iom_attach_output(d->graph, a->path, IOM_OUT_AUDIO);
    if (d->outid < 0 && errno == EIO && iom_remove_stale("trackplayer", "mibcp_", name) > 0) {
        /* run 15: a graph of ours left by a killed program still had the output */
        printf("audio %s: io-media output taken by a leftover graph of ours - removed, again\n", a->name);
        d->outid = iom_attach_output(d->graph, a->path, IOM_OUT_AUDIO);
    }
    if (d->outid < 0) {
        printf("audio %s: io-media output %s: %s\n", a->name, a->path, strerror(errno));
        d->setup = -1;
        return NULL;
    }
    {
        /* the name io-media sees: our root + the path (run 13: started through
         * "on -f mmx" our root is /net/mmx.mibhigh.net, and io-media could not
         * find the plain /dev/mibcp/... name); then the likely others */
        char cand[4][160];
        int nc = 0, i, ok = 0;
        if (pcmfs_global_path(d->stream_path, cand[nc], sizeof(cand[0])) == 0)
            nc++;
        snprintf(cand[nc++], sizeof(cand[0]), "%s", d->stream_path);
        snprintf(cand[nc++], sizeof(cand[0]), "/net/mmx.mibhigh.net%s", d->stream_path);
        snprintf(cand[nc++], sizeof(cand[0]), "/net/mmx%s", d->stream_path);
        for (i = 0; i < nc && !ok; i++) {
            if (i > 0 && !strcmp(cand[i], cand[0]))
                continue;
            if (iom_attach_input(d->graph, cand[i], 1) == 0) {
                printf("audio %s: io-media input %s\n", a->name, cand[i]);
                ok = 1;
            } else {
                printf("audio %s: io-media input %s: %s\n", a->name, cand[i], strerror(errno));
            }
        }
        if (!ok) {
            d->setup = -1;
            return NULL;
        }
    }
    if (iom_play(d->graph) < 0) {
        printf("audio %s: io-media play: %s\n", a->name, strerror(errno));
        d->setup = -1;
        return NULL;
    }
    printf("audio %s: io-media playing, %u Hz %u ch -> %s\n", a->name, a->rate, a->ch, a->path);
    a->iom_fail_run = 0;
    d->setup = 1;
    return NULL;
}

/* everything to the stream; io-media's reading paces us. 0 = written */
static int iom_put(audio_out *a, dev_state *d, const void *buf, size_t len)
{
    const unsigned char *p = buf;
    int waited = 0;
    while (len) {
        long w;
        if (d->setup < 0) {
            if (!d->iom_failed_said++)
                printf("audio %s: io-media not playing - music dropped\n", a->name);
            return -1;
        }
        w = pcmfs_write(d->pf, p, len, 100);
        if (w > 0) {
            p += w;
            len -= (size_t)w;
            d->iom_bytes += (unsigned long long)w;
            waited = 0;
            d->iom_stalled = 0;
            continue;
        }
        /* after one stall, drop at once until io-media reads again, so a dead
         * graph never holds the caller (it still releases its audio channel) */
        if ((waited += 100) >= (d->iom_stalled ? 100 : IOM_STALL_MS)) {
            if (!d->iom_stalled)
                printf("audio %s: io-media took nothing for %d s - dropping\n", a->name, IOM_STALL_MS / 1000);
            d->iom_stalled = 1;
            if (d->setup == 0)
                d->setup = -1; /* it never started reading */
            a->underruns++;
            return -1;
        }
    }
    return 0;
}

static int iom_open(audio_out *a, dev_state *d)
{
    unsigned char h[44];
    void **arg;
    const char *dir = getenv("MIBCP_STREAM_DIR") ? getenv("MIBCP_STREAM_DIR") : STREAM_DIR;
    d->graph = d->outid = -1;
    snprintf(d->stream_path, sizeof(d->stream_path), "%s/mibcp_%s_%d.wav", dir, a->name, (int)getpid());
    d->pf = pcmfs_open(d->stream_path);
    if (!d->pf) {
        printf("audio %s: cannot serve the stream %s\n", a->name, d->stream_path);
        return -1;
    }
    wav_header_bytes(h, a->rate, a->ch, iom_data_bytes());
    d->setup = 0;
    iom_put(a, d, h, sizeof(h));
    arg = malloc(2 * sizeof(void *));
    if (!arg) {
        pcmfs_close(d->pf);
        return -1;
    }
    arg[0] = a;
    arg[1] = d;
    d->setup_th = pthread_create(&d->setup_t, NULL, iom_setup, arg) == 0;
    if (!d->setup_th) {
        free(arg);
        pcmfs_close(d->pf);
        return -1;
    }
    return 0;
}

static void iom_close(audio_out *a, dev_state *d)
{
    /* end of file first: io-media's player waits for its next 32 KB, and its
     * STOP waits for that read (run 15: the stop hung, the graph kept
     * mixer:MIX_MP1_O, the next test's music got EIO) */
    pcmfs_finish(d->pf);
    if (d->graph >= 0 && d->setup == 1 && iom_stop(d->graph) < 0)
        printf("audio %s: io-media stop: %s\n", a->name, strerror(errno));
    pcmfs_report(d->pf, a->name); /* how io-media read: the evidence if it did not play */
    pcmfs_close(d->pf); /* the reader sees the end: a hanging attach returns */
    d->pf = NULL;
    if (d->setup_th)
        pthread_join(d->setup_t, NULL);
    d->setup_th = 0;
    if (d->graph >= 0) {
        iom_detach_input(d->graph);
        if (d->outid >= 0)
            iom_detach_output(d->graph, d->outid);
        iom_graph_destroy(d->graph);
    }
    d->graph = -1;
}

static int dev_open(audio_out *a, dev_state *d)
{
    memset(d, 0, sizeof(*d));
    if (a->type == OUT_NV)
        return nv_open(a, d);
    if (a->type == OUT_IOM)
        return iom_open(a, d);
    if (a->type == OUT_WAV) {
        d->wav = fopen(a->path, "wb");
        if (!d->wav) {
            printf("audio %s: cannot open %s: %s\n", a->name, a->path, strerror(errno));
            return -1;
        }
        wav_header(d->wav, a->rate, a->ch, 0);
        return 0;
    }
#ifdef __QNX__
    if (a->type == OUT_PCM) {
        snd_pcm_channel_info_t ci;
        snd_pcm_channel_params_t pp;
        int card = a->card, dev = a->dev, rc;
        rc = a->preferred ? snd_pcm_open_preferred(&d->pcm, &card, &dev, SND_PCM_OPEN_PLAYBACK)
                          : snd_pcm_open(&d->pcm, card, dev, SND_PCM_OPEN_PLAYBACK);
        if (rc < 0) {
            printf("audio %s: open card %d dev %d failed: %s\n", a->name, card, dev, snd_strerror(rc));
            d->pcm = NULL;
            return -1;
        }
        snd_pcm_plugin_set_disable(d->pcm, PLUGIN_DISABLE_MMAP);
        memset(&ci, 0, sizeof(ci));
        ci.channel = SND_PCM_CHANNEL_PLAYBACK;
        snd_pcm_plugin_info(d->pcm, &ci);
        memset(&pp, 0, sizeof(pp));
        pp.mode = SND_PCM_MODE_BLOCK;
        pp.channel = SND_PCM_CHANNEL_PLAYBACK;
        pp.start_mode = SND_PCM_START_FULL;
        pp.stop_mode = SND_PCM_STOP_STOP;
        pp.buf.block.frag_size = ci.max_fragment_size > 4096 ? 4096 : ci.max_fragment_size;
        pp.buf.block.frags_max = 4;
        pp.buf.block.frags_min = 1;
        pp.format.interleave = 1;
        pp.format.rate = (int)a->rate;
        pp.format.voices = (int)a->ch;
        pp.format.format = SND_PCM_SFMT_S16_LE;
        if ((rc = snd_pcm_plugin_params(d->pcm, &pp)) < 0) {
            printf("audio %s: params %u Hz %u ch failed: %s\n", a->name, a->rate, a->ch, snd_strerror(rc));
            snd_pcm_close(d->pcm);
            d->pcm = NULL;
            return -1;
        }
        snd_pcm_plugin_prepare(d->pcm, SND_PCM_CHANNEL_PLAYBACK);
        printf("audio %s: card %d dev %d open, %u Hz %u ch\n", a->name, card, dev, a->rate, a->ch);
        return 0;
    }
#endif
    return a->type == OUT_NONE ? 0 : -1;
}

static void dev_write(audio_out *a, dev_state *d, const int16_t *p, size_t frames)
{
    if (a->type == OUT_IOM) {
        iom_put(a, d, p, frames * 2 * a->ch);
        return;
    }
    while (d->nvh && frames) { /* nvaudio takes whole fragments only */
        size_t n = d->frag_frames - d->frag_n < frames ? d->frag_frames - d->frag_n : frames;
        memcpy(d->frag + d->frag_n * a->ch, p, n * 2 * a->ch);
        d->frag_n += n;
        p += n * a->ch;
        frames -= n;
        if (d->frag_n == d->frag_frames)
            nv_flush(a, d);
    }
    if (d->wav) {
        fwrite(p, 2 * a->ch, frames, d->wav);
        d->wav_frames += frames;
    }
#ifdef __QNX__
    if (d->pcm) {
        int bytes = (int)(frames * 2 * a->ch), w = snd_pcm_plugin_write(d->pcm, p, bytes);
        if (w < bytes) {
            snd_pcm_channel_status_t st;
            memset(&st, 0, sizeof(st));
            st.channel = SND_PCM_CHANNEL_PLAYBACK;
            snd_pcm_plugin_status(d->pcm, &st);
            if (st.status == SND_PCM_STATUS_READY || st.status == SND_PCM_STATUS_UNDERRUN) {
                a->underruns++;
                snd_pcm_plugin_prepare(d->pcm, SND_PCM_CHANNEL_PLAYBACK);
            }
        }
    }
#endif
}

static void dev_close(audio_out *a, dev_state *d)
{
    if (a->type == OUT_IOM) {
        iom_close(a, d);
        return;
    }
    if (d->nvh) {
        if (d->frag_n) { /* the tail, padded with silence like nvaudio_play does */
            memset(d->frag + d->frag_n * a->ch, 0, (d->frag_frames - d->frag_n) * 2 * a->ch);
            nv_flush(a, d);
        }
        nv.close(d->nvh);
        d->nvh = NULL;
        free(d->frag);
        d->frag = NULL;
    }
    if (d->wav) {
        wav_header(d->wav, a->rate, a->ch, d->wav_frames);
        fclose(d->wav);
        d->wav = NULL;
    }
#ifdef __QNX__
    if (d->pcm) {
        snd_pcm_plugin_flush(d->pcm, SND_PCM_CHANNEL_PLAYBACK);
        snd_pcm_close(d->pcm);
        d->pcm = NULL;
    }
#endif
}

/* ---- thread ------------------------------------------------------------ */

static void timed_wait(audio_out *a, long ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += ms * 1000000L;
    ts.tv_sec += ts.tv_nsec / 1000000000L;
    ts.tv_nsec %= 1000000000L;
    pthread_cond_timedwait(&a->cv, &a->mx, &ts);
}

static int g_thread_prio;

void audio_out_thread_priority(int prio)
{
    g_thread_prio = prio;
}

int set_thread_priority(int prio)
{
#ifdef __QNX__
    struct sched_param sp;
    int pol;
    if (prio <= 0 || pthread_getschedparam(pthread_self(), &pol, &sp) != 0)
        return -1;
    sp.sched_priority = prio;
    return pthread_setschedparam(pthread_self(), pol, &sp);
#else
    (void)prio; /* Linux: SCHED_OTHER has no priorities to set */
    return 0;
#endif
}

static void iom_report(audio_out *a)
{
    if (a->type == OUT_IOM)
        printf("audio %s: io-media closed, %lu frames, %lu repeated, %lu dropped for the clock, %lu gaps filled\n",
               a->name, a->written, a->fix_dup, a->fix_drop, a->gaps);
}

static void *run(void *arg)
{
    audio_out *a = (audio_out *)arg;
    dev_state d;
    int open = 0, iom = a->type == OUT_IOM;
    {
        char tn[24];
        snprintf(tn, sizeof(tn), "audio %s", a->name);
        cpu_name_thread(tn);
    }
    struct timespec retry_at = { 0, 0 };
    int open_failed = 0;        /* io-media output could not even be set up (no FIFO) */
    int en;
    int started = 0;            /* io-media: prebuffered, playing from the queue */
    double level = 0, ref = 0;  /* io-media: smoothed queue level, its settled value (frames) */
    size_t since_fix = 0, settle = 0;
    size_t target = (size_t)a->rate * IOM_TARGET_MS / 1000, hyst = (size_t)a->rate * IOM_HYST_MS / 1000;
    int16_t chunk[(CHUNK_FRAMES + 1) * 2];

    memset(&d, 0, sizeof(d));
    if (a->prio)
        set_thread_priority(a->prio);
    pthread_mutex_lock(&a->mx);
    while (a->running) {
        size_t n;
        int dup = 0;
        if (iom && a->fallback[0] &&
            (open_failed || (open && (d.setup < 0 || (d.iom_stalled && pcmfs_read_pos(d.pf) < 64 * 1024))))) {
            /* io-media never took our audio: the fallback output from now on */
            char spec[200];
            void (*cb)(void *, const char *) = a->on_failover;
            snprintf(spec, sizeof(spec), "%s", a->fallback);
            a->fallback[0] = 0;
            if (open) {
                pthread_mutex_unlock(&a->mx);
                dev_close(a, &d);
                pthread_mutex_lock(&a->mx);
            }
            open = 0;
            open_failed = 0;
            retry_at.tv_sec = 0;
            retry_at.tv_nsec = 0;
            printf("audio %s: io-media did not play - falling back to %s\n", a->name, spec);
            if (parse_spec(a, spec)) {
                printf("audio %s: bad fallback '%s'\n", a->name, spec);
                a->type = OUT_NONE;
            }
            iom = a->type == OUT_IOM;
            target = (size_t)a->rate * IOM_TARGET_MS / 1000;
            hyst = (size_t)a->rate * IOM_HYST_MS / 1000;
            a->qn = a->qr = a->qw = 0;
            a->conv_rate = 0;
            if (cb) {
                pthread_mutex_unlock(&a->mx);
                cb(a->fo_user, spec);
                pthread_mutex_lock(&a->mx);
            }
            continue;
        }
        if (iom && open && d.iom_bytes + (unsigned long long)a->rate * a->ch / 2 >= 44ull + iom_data_bytes()) {
            /* the WAV's data ends in 0.25 s: the player would stop there */
            printf("audio %s: stream full after %.1f h - a new io-media graph\n", a->name,
                   (double)d.iom_bytes / ((double)a->rate * a->ch * 2 * 3600));
            pthread_mutex_unlock(&a->mx);
            dev_close(a, &d);
            pthread_mutex_lock(&a->mx);
            open = 0;
            continue;
        }
        if (iom && !a->fallback[0] && open && (d.setup < 0 || (d.iom_stalled && pcmfs_read_pos(d.pf) < 64 * 1024))) {
            /* io-media never took our audio and there is no other output: a
             * new graph in 2 s (meanwhile the queue is dropped) */
            if (a->iom_retries++ < 3 || a->iom_retries % 30 == 0)
                printf("audio %s: io-media did not play - a new graph in 2 s (%lu)\n", a->name, a->iom_retries);
            en = a->enabled; /* read under a->mx */
            pthread_mutex_unlock(&a->mx);
            dev_close(a, &d);
            if (++a->iom_fail_run == 2 && en) {
                /* run 22: after the car's MEDIA source (the iPhone over
                 * Bluetooth) its a2dp_player kept the music mixer although
                 * the car had given the music channel to CarPlay (enabled):
                 * every graph logged, the car's BT player stopped (only) */
                char seen[600];
                int n;
                iom_list_graphs(seen, sizeof(seen));
                printf("audio %s: io-media graphs now: %s\n", a->name, seen);
                n = iom_stop_graphs("a2dp_player");
                if (n > 0)
                    printf("audio %s: the car's Bluetooth player held the music mixer - stopped %d graph(s)\n", a->name, n);
            }
            pthread_mutex_lock(&a->mx);
            open = 0;
            clock_gettime(CLOCK_MONOTONIC, &retry_at);
            retry_at.tv_sec += 2;
            continue;
        }
        if (a->enabled && !open) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            if (now.tv_sec < retry_at.tv_sec ||
                (now.tv_sec == retry_at.tv_sec && now.tv_nsec < retry_at.tv_nsec)) {
                /* a failed open is retried after 2 s, not at every write (run 10:
                 * 700 KB of mkfifo errors); queued audio is dropped meanwhile */
                a->dropped += a->qn;
                a->qn = a->qr = a->qw = 0;
                timed_wait(a, 200);
                continue;
            }
            pthread_mutex_unlock(&a->mx);
            open = dev_open(a, &d) == 0;
            pthread_mutex_lock(&a->mx);
            started = 0;
            level = 0;
            if (!open) {
                clock_gettime(CLOCK_MONOTONIC, &retry_at);
                retry_at.tv_sec += 2;
                open_failed = iom;
                continue;
            }
        }
        if (!a->enabled && open) {
            pthread_mutex_unlock(&a->mx);
            dev_close(a, &d);
            pthread_mutex_lock(&a->mx);
            open = 0;
            iom_report(a);
        }
        if (!a->enabled) {
            /* running is checked under the lock right before waiting: the
             * stop may have come while the lock was released above (dev_close,
             * the failover callback) - a missed wakeup hung carplayd's exit */
            if (a->running)
                pthread_cond_wait(&a->cv, &a->mx);
            continue;
        }
        if (iom && !started) {
            /* until IOM_TARGET_MS are queued, io-media gets silence (keeps it
             * fed; nothing is skipped or delayed later) */
            if (a->qn >= target) {
                started = 1;
                settle = 0;
                level = (double)a->qn;
            } else if (d.setup == 1) {
                memset(chunk, 0, sizeof(chunk));
                pthread_mutex_unlock(&a->mx);
                dev_write(a, &d, chunk, a->rate / 50); /* 20 ms */
                pthread_mutex_lock(&a->mx);
                continue;
            } else {
                timed_wait(a, 20);
                continue;
            }
        }
        if (!a->qn) {
            if (!iom) {
                if (a->running)
                    pthread_cond_wait(&a->cv, &a->mx);
                continue;
            }
            timed_wait(a, IOM_GAP_MS);
            if (!a->qn && a->enabled) {
                started = 0; /* a real gap: fill it, prebuffer again */
                a->gaps++;
            }
            continue;
        }
        if (iom) {
            level += ((double)a->qn - level) * (double)CHUNK_FRAMES / (IOM_LEVEL_S * (double)a->rate);
            if (settle < (size_t)IOM_SETTLE_S * a->rate) {
                settle += CHUNK_FRAMES;
                ref = level;
                since_fix = 0;
            } else if (since_fix >= IOM_FIX_EVERY) {
                since_fix = 0;
                if (level > ref + (double)hyst && a->qn > 1) { /* phone faster than the car */
                    a->qr = (a->qr + 1) % a->qcap;
                    a->qn--;
                    a->fix_drop++;
                } else if (level < ref - (double)hyst) { /* phone slower */
                    dup = 1;
                    a->fix_dup++;
                }
            }
        }
        n = a->qn < CHUNK_FRAMES ? a->qn : CHUNK_FRAMES;
        {
            size_t first = a->qcap - a->qr < n ? a->qcap - a->qr : n;
            memcpy(chunk, a->q + a->qr * a->ch, first * a->ch * 2);
            if (n > first)
                memcpy(chunk + first * a->ch, a->q, (n - first) * a->ch * 2);
            a->qr = (a->qr + n) % a->qcap;
            a->qn -= n;
        }
        if (dup) { /* repeat the last frame */
            memcpy(chunk + n * a->ch, chunk + (n - 1) * a->ch, a->ch * 2);
            n++;
        }
        since_fix += n;
        pthread_mutex_unlock(&a->mx);
        dev_write(a, &d, chunk, n);
        pthread_mutex_lock(&a->mx);
        a->written += n;
    }
    pthread_mutex_unlock(&a->mx);
    if (open) {
        dev_close(a, &d);
        iom_report(a);
    }
    return NULL;
}

audio_out *audio_out_create(const char *name, const char *spec)
{
    audio_out *a = calloc(1, sizeof(*a));
    if (!a)
        return NULL;
    snprintf(a->name, sizeof(a->name), "%s", name);
    {
        char prim[300], *bar;
        snprintf(prim, sizeof(prim), "%s", spec ? spec : "none");
        bar = strchr(prim, '|');
        if (bar) {
            *bar = 0;
            snprintf(a->fallback, sizeof(a->fallback), "%s", bar + 1);
        }
        if (parse_spec(a, prim)) {
            printf("audio %s: bad output spec '%s'\n", name, spec);
            free(a);
            return NULL;
        }
    }
    if (a->fallback[0]) {
        /* a bad fallback is an error now, not when it is needed; on the heap:
         * audio_out holds the 140 KB converter (make stack-check) */
        audio_out *probe = calloc(1, sizeof(*probe));
        int bad = !probe || parse_spec(probe, a->fallback);
        free(probe);
        if (bad) {
            printf("audio %s: bad fallback spec in '%s'\n", name, spec);
            free(a);
            return NULL;
        }
    }
    a->prio = g_thread_prio;
    a->qcap = QUEUE_FRAMES;
    a->q = malloc(a->qcap * 2 * 2); /* room for stereo: a fallback may change the channels */
    a->tmpcap = 8192;
    a->tmp = malloc(a->tmpcap * 2 * 2);
    pthread_mutex_init(&a->mx, NULL);
    pthread_cond_init(&a->cv, NULL);
    a->running = 1;
    {
        pthread_attr_t at;
        int rc;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, STACK_BYTES);
        rc = !a->q || !a->tmp || pthread_create(&a->th, &at, run, a);
        pthread_attr_destroy(&at);
        if (rc) {
            free(a->q);
            free(a->tmp);
            free(a);
            return NULL;
        }
    }
    return a;
}

void audio_out_on_failover(audio_out *a, void (*cb)(void *user, const char *spec), void *user)
{
    if (!a)
        return;
    pthread_mutex_lock(&a->mx);
    a->on_failover = cb;
    a->fo_user = user;
    pthread_mutex_unlock(&a->mx);
}

void audio_out_write(audio_out *a, const int16_t *pcm, size_t frames, unsigned rate, unsigned ch)
{
    size_t n, i, need;
    if (!a || a->type == OUT_NONE)
        return;
    pthread_mutex_lock(&a->mx);
    if (!a->enabled) {
        a->dropped += frames;
        pthread_mutex_unlock(&a->mx);
        return;
    }
    if (rate != a->conv_rate || ch != a->conv_ch) {
        pcm_conv_init(&a->conv, rate, ch, a->rate, a->ch);
        a->conv_rate = rate;
        a->conv_ch = ch;
    }
    need = pcm_conv_max_out(&a->conv, frames);
    if (need > a->tmpcap) {
        int16_t *t = realloc(a->tmp, need * 2 * 2);
        if (!t) {
            a->dropped += frames;
            pthread_mutex_unlock(&a->mx);
            return;
        }
        a->tmp = t;
        a->tmpcap = need;
    }
    n = pcm_conv_run(&a->conv, pcm, frames, a->tmp, a->tmpcap);
    for (i = 0; i < n; i++) {
        if (a->qn == a->qcap) { /* full: drop the oldest */
            a->qr = (a->qr + 1) % a->qcap;
            a->qn--;
            a->dropped++;
        }
        memcpy(a->q + a->qw * a->ch, a->tmp + i * a->ch, a->ch * 2);
        a->qw = (a->qw + 1) % a->qcap;
        a->qn++;
    }
    pthread_cond_signal(&a->cv);
    pthread_mutex_unlock(&a->mx);
}

void audio_out_enable(audio_out *a, int on)
{
    if (!a)
        return;
    pthread_mutex_lock(&a->mx);
    a->enabled = on;
    if (!on) {
        a->qn = a->qr = a->qw = 0;
        a->conv_rate = 0; /* restart the converter cleanly */
    }
    pthread_cond_signal(&a->cv);
    pthread_mutex_unlock(&a->mx);
}

void audio_out_stats(audio_out *a, unsigned long *w, unsigned long *d, unsigned long *u)
{
    pthread_mutex_lock(&a->mx);
    *w = a->written;
    *d = a->dropped;
    *u = a->underruns;
    pthread_mutex_unlock(&a->mx);
}

void audio_out_destroy(audio_out *a)
{
    if (!a)
        return;
    pthread_mutex_lock(&a->mx);
    a->running = 0;
    a->enabled = 0;
    pthread_cond_signal(&a->cv);
    pthread_mutex_unlock(&a->mx);
    pthread_join(a->th, NULL);
    free(a->q);
    free(a->tmp);
    free(a);
}
