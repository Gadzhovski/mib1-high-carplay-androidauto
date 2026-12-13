/*
 * cpcapture - host (Kali) capture tool for the CPC200-CCPA dongle.
 *
 * Live:   cpcapture [-o dir] [-W 800] [-H 480] [-f 30] [-t secs] [-k ms] [-y both|carplay|android]
 *         Finds 1314:1520/1521, runs cp_session, records everything.
 * Replay: cpcapture -r raw.bin [-o dir]
 *         Feeds a recorded IN stream through cp_session (no dongle needed).
 *
 * Mic:    -m voice.wav (16 kHz mono, 16 bit) is sent as the car microphone
 *         while the dongle runs Siri or a call (SIRI_START / PHONECALL_START /
 *         StartRecordMic until their end), in 20 ms packets in real time,
 *         decode type from INPUT_CONFIG - what carplayd sends from the car
 *         mic. -S secs presses the Siri button that long after the phone
 *         connected (SiriButtonDown, 200 ms, SiriButtonUp): Siri hears the
 *         WAV and its answer lands in audio_5_1.pcm (16 kHz voice).
 * Script: -a "SECS:ACTION,..." after the phone connected, each logged in
 *         messages.log as "-> script": tap:X:Y (800x480 pixels: down,
 *         100 ms, up), drag:X1:Y1:X2:Y2 (500 ms), night, day, next, prev,
 *         home, playpause, knobl, knobr, knobenter, siri, cmd:N.
 *
 * Output (in -o dir, default ./capture):
 *   raw_in.bin    every byte received on bulk IN (replayable)
 *   video.h264    concatenated Annex-B video (play: ffplay video.h264)
 *   video.csv     per-frame: t_ms, pts, w, h, encoder_state, bytes, NAL types
 *   audio_D_T.pcm S16LE per decode_type D / audio_type T (rate/channels in log)
 *   messages.log  every message, decoded
 */
#define _POSIX_C_SOURCE 200809L

#include "cp_proto.h"
#include "cp_session.h"

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <libusb.h>

#define VID 0x1314
#define RX_CHUNK (64 * 1024)
#define MAX_AUDIO_FILES 16

typedef struct {
    const int16_t *pcm; /* -m: the "car mic" */
    size_t frames, pos;
    int on, reasons;    /* 1 Siri, 2 call, 4 StartRecordMic */
    uint32_t dt, t0;
    unsigned long sent, packets;
} mic_state;

typedef struct {
    FILE *log, *video, *vcsv, *raw;
    mic_state mic;
    struct { uint32_t d, t; FILE *f; } audio[MAX_AUDIO_FILES];
    int naudio;
    const char *dir;
    uint32_t t0;
    unsigned long video_bytes;
    int plugged;
} capture;

static volatile sig_atomic_t g_stop;
static capture g_cap;

static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static void sleep_ms(unsigned ms)
{
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
}

static FILE *open_out(const char *dir, const char *name)
{
    char path[1024];
    FILE *f;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "cannot open %s: %s\n", path, strerror(errno));
        exit(1);
    }
    return f;
}

static void logmsg(const char *fmt, ...)
{
    capture *c = &g_cap;
    va_list ap;

    fprintf(c->log, "%8lu ", (unsigned long)(now_ms() - c->t0));
    va_start(ap, fmt);
    vfprintf(c->log, fmt, ap);
    va_end(ap);
    fputc('\n', c->log);
}

/* "7,8,5" style list of NAL unit types in an Annex-B buffer */
static void nal_types(const uint8_t *p, size_t n, char *out, size_t cap)
{
    size_t i, used = 0;

    out[0] = '\0';
    for (i = 0; i + 3 < n; i++) {
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
            int t = p[i + 3] & 0x1f;
            int w = snprintf(out + used, cap - used, used ? ",%d" : "%d", t);
            if (w < 0 || (size_t)w >= cap - used)
                break;
            used += (size_t)w;
            i += 3;
        }
    }
}

static void cb_video(void *u, const cp_video *v)
{
    capture *c = (capture *)u;
    char nals[128];

    nal_types(v->data, v->data_len, nals, sizeof(nals));
    fwrite(v->data, 1, v->data_len, c->video);
    c->video_bytes += v->data_len;
    fprintf(c->vcsv, "%lu,%lu,%lu,%lu,%lu,%lu,%s\n", (unsigned long)(now_ms() - c->t0),
            (unsigned long)v->pts_ms, (unsigned long)v->width, (unsigned long)v->height,
            (unsigned long)v->encoder_state, (unsigned long)v->data_len, nals);
}

static FILE *audio_file(capture *c, uint32_t d, uint32_t t)
{
    char name[64];
    int i;

    for (i = 0; i < c->naudio; i++)
        if (c->audio[i].d == d && c->audio[i].t == t)
            return c->audio[i].f;
    if (c->naudio == MAX_AUDIO_FILES)
        return NULL;
    snprintf(name, sizeof(name), "audio_%lu_%lu.pcm", (unsigned long)d, (unsigned long)t);
    c->audio[c->naudio].d = d;
    c->audio[c->naudio].t = t;
    c->audio[c->naudio].f = open_out(c->dir, name);
    return c->audio[c->naudio++].f;
}

static void mic_reason(capture *c, int bit, int on)
{
    int was = c->mic.reasons != 0;
    if (on)
        c->mic.reasons |= bit;
    else
        c->mic.reasons &= ~bit;
    if (!c->mic.pcm || was == (c->mic.reasons != 0))
        return;
    c->mic.on = c->mic.reasons != 0;
    c->mic.t0 = now_ms();
    c->mic.sent = 0;
    fprintf(stderr, "mic %s\n", c->mic.on ? "on: sending the voice file" : "off");
    logmsg("   mic %s (decode type %lu)", c->mic.on ? "on" : "off", (unsigned long)c->mic.dt);
}

static void cb_audio(void *u, const cp_audio *a)
{
    capture *c = (capture *)u;
    cp_audio_fmt fmt;
    FILE *f;

    if (a->kind == CP_AUDIO_KIND_COMMAND) {
        fprintf(c->log, "%8lu   audio cmd %d (decode %lu, stream %lu)\n",
                (unsigned long)(now_ms() - c->t0), a->command,
                (unsigned long)a->decode_type, (unsigned long)a->audio_type);
        switch (a->command) {
        case CP_AUDIO_INPUT_CONFIG: c->mic.dt = a->decode_type; break;
        case CP_AUDIO_SIRI_START: mic_reason(c, 1, 1); break;
        case CP_AUDIO_SIRI_STOP: mic_reason(c, 1, 0); break;
        case CP_AUDIO_CALL_START: mic_reason(c, 2, 1); break;
        case CP_AUDIO_CALL_STOP: mic_reason(c, 2, 0); break;
        default: break;
        }
        return;
    }
    if (a->kind != CP_AUDIO_KIND_PCM)
        return;
    f = audio_file(c, a->decode_type, a->audio_type);
    if (f && a->pcm_bytes) {
        if (ftell(f) == 0 && cp_audio_format(a->decode_type, &fmt) == CP_OK)
            fprintf(c->log, "%8lu   new audio stream decode=%lu stream=%lu: %u Hz x%u\n",
                    (unsigned long)(now_ms() - c->t0), (unsigned long)a->decode_type,
                    (unsigned long)a->audio_type, fmt.rate, fmt.channels);
        fwrite(a->pcm, 1, a->pcm_bytes, f);
    }
}

static void cb_plugged(void *u, uint32_t t)
{
    capture *c = (capture *)u;
    c->plugged = 1;
    logmsg("   PLUGGED phone type %lu", (unsigned long)t);
    fprintf(stderr, "phone connected (type %lu%s)\n", (unsigned long)t,
            t == CP_PHONE_CARPLAY ? " = CarPlay" : t == CP_PHONE_ANDROID_AUTO ? " = Android Auto" : "");
}

static void cb_unplugged(void *u)
{
    ((capture *)u)->plugged = 0;
    logmsg("   UNPLUGGED");
    fprintf(stderr, "phone disconnected\n");
}

static void cb_command(void *u, uint32_t cmd)
{
    logmsg("   command %lu", (unsigned long)cmd);
    if (cmd == CP_CMD_START_RECORD_MIC || cmd == CP_CMD_STOP_RECORD_MIC)
        mic_reason((capture *)u, 4, cmd == CP_CMD_START_RECORD_MIC);
}

/* the voice file's 20 ms packets that are due by now (real time) */
static void mic_pump(capture *c, cp_session *s)
{
    mic_state *m = &c->mic;
    unsigned long due;
    if (!m->on || !m->pcm)
        return;
    due = (unsigned long)(now_ms() - m->t0) / 20 + 1;
    while (m->sent < due) {
        int16_t pkt[320];
        size_t i;
        for (i = 0; i < 320; i++) /* the file once, then silence */
            pkt[i] = m->pos < m->frames ? m->pcm[m->pos++] : 0;
        if (cp_session_send_mic(s, m->dt ? m->dt : 5, (const uint8_t *)pkt, sizeof(pkt)) == CP_OK)
            m->packets++;
        m->sent++;
    }
}

/* -m: a 16 kHz mono 16-bit WAV */
static int16_t *load_voice(const char *path, size_t *frames)
{
    unsigned char h[44];
    long size;
    int16_t *p;
    FILE *f = fopen(path, "rb");
    if (!f || fread(h, 1, 44, f) != 44 || memcmp(h, "RIFF", 4) || memcmp(h + 36, "data", 4) ||
        (h[22] | h[23] << 8) != 1 || (h[24] | h[25] << 8 | h[26] << 16 | h[27] << 24) != 16000 ||
        (h[34] | h[35] << 8) != 16) {
        fprintf(stderr, "%s: need a plain 16 kHz mono 16-bit WAV\n", path);
        if (f)
            fclose(f);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f) - 44;
    fseek(f, 44, SEEK_SET);
    p = malloc((size_t)size + 2);
    *frames = p ? fread(p, 2, (size_t)size / 2, f) : 0;
    fclose(f);
    fprintf(stderr, "voice file: %.1f s\n", (double)*frames / 16000.0);
    return p;
}
static void cb_phase(void *u, uint32_t ph) { (void)u; logmsg("   phase %lu", (unsigned long)ph); }

static void cb_text(void *u, uint32_t type, const char *s)
{
    capture *c = (capture *)u;
    fprintf(c->log, "%8lu   %s: %s\n", (unsigned long)(now_ms() - c->t0), cp_msg_name(type), s);
    if (type == CP_MSG_SW_VERSION)
        fprintf(stderr, "dongle firmware: %s\n", s);
}

static void cb_raw(void *u, const cp_hdr *h, const uint8_t *p)
{
    capture *c = (capture *)u;
    (void)p;
    if (h->type != CP_MSG_VIDEO && h->type != CP_MSG_AUDIO)
        fprintf(c->log, "%8lu <- %s (0x%02lx) len %lu\n", (unsigned long)(now_ms() - c->t0),
                cp_msg_name(h->type), (unsigned long)h->type, (unsigned long)h->length);
}

static void cb_error(void *u, int st) { (void)u; logmsg("   framing error %d (resync)", st); }

static void open_capture(capture *c, const char *dir)
{
    memset(c, 0, sizeof(*c));
    c->dir = dir;
    mkdir(dir, 0755);
    c->log = open_out(dir, "messages.log");
    c->video = open_out(dir, "video.h264");
    c->vcsv = open_out(dir, "video.csv");
    fprintf(c->vcsv, "t_ms,pts_ms,width,height,encoder_state,bytes,nal_types\n");
    c->t0 = now_ms();
}

static void close_capture(capture *c, const cp_session *s)
{
    int i;

    fprintf(stderr, "frames %lu (video %lu, audio %lu), resyncs %lu, write errors %lu, video %lu bytes\n",
            s->stats.frames, s->stats.video_frames, s->stats.audio_frames, s->stats.resyncs,
            s->stats.write_errors, c->video_bytes);
    for (i = 0; i < c->naudio; i++)
        fclose(c->audio[i].f);
    if (c->raw)
        fclose(c->raw);
    fclose(c->vcsv);
    fclose(c->video);
    fclose(c->log);
}

static void init_callbacks(cp_callbacks *cb, capture *c)
{
    memset(cb, 0, sizeof(*cb));
    cb->user = c;
    cb->on_video = cb_video;
    cb->on_audio = cb_audio;
    cb->on_plugged = cb_plugged;
    cb->on_unplugged = cb_unplugged;
    cb->on_command = cb_command;
    cb->on_phase = cb_phase;
    cb->on_text = cb_text;
    cb->on_raw = cb_raw;
    cb->on_error = cb_error;
}

/* ---- replay ---- */

static int null_write(void *ctx, const uint8_t *b, size_t n) { (void)ctx; (void)b; (void)n; return 0; }

static int replay(const char *file, const char *dir)
{
    static uint8_t buf[RX_CHUNK];
    cp_session s;
    cp_callbacks cb;
    size_t n;
    FILE *f = fopen(file, "rb");

    if (!f) {
        fprintf(stderr, "cannot open %s\n", file);
        return 1;
    }
    open_capture(&g_cap, dir);
    init_callbacks(&cb, &g_cap);
    cp_session_init(&s, null_write, NULL, &cb);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        cp_session_feed(&s, buf, n);
    fclose(f);
    close_capture(&g_cap, &s);
    cp_session_free(&s);
    return 0;
}

/* ---- live USB ---- */

typedef struct {
    libusb_device_handle *h;
    unsigned char ep_out;
} usb_ctx;

static int usb_write(void *ctx, const uint8_t *b, size_t n)
{
    usb_ctx *u = (usb_ctx *)ctx;
    int done = 0;
    int rc = libusb_bulk_transfer(u->h, u->ep_out, (unsigned char *)b, (int)n, &done, 1000);

    if (rc != 0 || (size_t)done != n) {
        fprintf(stderr, "bulk OUT failed: %s (%d/%lu)\n", libusb_error_name(rc), done, (unsigned long)n);
        return -1;
    }
    return 0;
}

static libusb_device_handle *open_dongle(libusb_context *ctx)
{
    static const uint16_t pids[] = { 0x1520, 0x1521 };
    libusb_device_handle *h = NULL;
    size_t i;

    for (i = 0; i < sizeof(pids) / sizeof(pids[0]) && !h; i++)
        h = libusb_open_device_with_vid_pid(ctx, VID, pids[i]);
    return h;
}

/* Find the vendor-specific (0xFF) interface and its bulk endpoints. */
static int find_vendor_iface(libusb_device_handle *h, int *iface, unsigned char *in, unsigned char *out)
{
    struct libusb_config_descriptor *cfg;
    int i, a, e, found = 0;

    if (libusb_get_active_config_descriptor(libusb_get_device(h), &cfg) != 0)
        return 0;
    for (i = 0; i < cfg->bNumInterfaces && !found; i++) {
        for (a = 0; a < cfg->interface[i].num_altsetting && !found; a++) {
            const struct libusb_interface_descriptor *d = &cfg->interface[i].altsetting[a];
            unsigned char ein = 0, eout = 0;
            fprintf(stderr, "  interface %d alt %d class 0x%02x, %d endpoints\n",
                    d->bInterfaceNumber, d->bAlternateSetting, d->bInterfaceClass, d->bNumEndpoints);
            if (d->bInterfaceClass != 0xFF)
                continue;
            for (e = 0; e < d->bNumEndpoints; e++) {
                const struct libusb_endpoint_descriptor *ep = &d->endpoint[e];
                if ((ep->bmAttributes & 3) != LIBUSB_TRANSFER_TYPE_BULK)
                    continue;
                if (ep->bEndpointAddress & LIBUSB_ENDPOINT_IN)
                    ein = ep->bEndpointAddress;
                else
                    eout = ep->bEndpointAddress;
            }
            if (ein && eout) {
                *iface = d->bInterfaceNumber;
                *in = ein;
                *out = eout;
                found = 1;
            }
        }
    }
    libusb_free_config_descriptor(cfg);
    return found;
}

static int g_no_reset; /* -n: use the dongle as it is (VMware may not give a reset dongle back to the VM) */

/* -a script: actions at seconds after the phone connected */
#define MAX_ACT 32
static struct act {
    unsigned at_ms;
    char what[48];
} g_act[MAX_ACT];
static int g_nact, g_next_act;
static const cp_config *g_cfg;

static void parse_script(char *arg)
{
    char *tok = strtok(arg, ",");
    while (tok && g_nact < MAX_ACT) {
        char *c = strchr(tok, ':');
        if (c) {
            *c = 0;
            g_act[g_nact].at_ms = (unsigned)(atof(tok) * 1000);
            snprintf(g_act[g_nact].what, sizeof(g_act[0].what), "%s", c + 1);
            g_nact++;
        }
        tok = strtok(NULL, ",");
    }
}

static uint32_t tx(int px) { return cp_touch_scale(px, (int)g_cfg->width); }
static uint32_t ty(int py) { return cp_touch_scale(py, (int)g_cfg->height); }

/* one action; a tap or drag pauses reading for at most 0.6 s (the dongle buffers) */
static void run_act(cp_session *s, const char *w)
{
    static const struct { const char *name; uint32_t cmd; } cmds[] = {
        {"night", CP_CMD_NIGHT_ON}, {"day", CP_CMD_NIGHT_OFF}, {"next", CP_CMD_NEXT}, {"prev", CP_CMD_PREV},
        {"home", CP_CMD_HOME}, {"playpause", CP_CMD_PLAY_PAUSE}, {"knobl", CP_CMD_KNOB_LEFT},
        {"knobr", CP_CMD_KNOB_RIGHT},
    };
    char line[96];
    int x, y, x2, y2, k;
    unsigned n;
    snprintf(line, sizeof(line), "   -> script %s", w);
    logmsg("%s", line);
    fprintf(stderr, "script: %s\n", w);
    if (sscanf(w, "tap:%d:%d", &x, &y) == 2) {
        cp_session_send_touch(s, CP_TOUCH_DOWN, tx(x), ty(y));
        sleep_ms(100);
        cp_session_send_touch(s, CP_TOUCH_UP, tx(x), ty(y));
    } else if (sscanf(w, "drag:%d:%d:%d:%d", &x, &y, &x2, &y2) == 4) {
        cp_session_send_touch(s, CP_TOUCH_DOWN, tx(x), ty(y));
        for (k = 1; k <= 10; k++) { /* 50 ms steps, like the HMI's ~42 ms */
            sleep_ms(50);
            cp_session_send_touch(s, CP_TOUCH_MOVE, tx(x + (x2 - x) * k / 10), ty(y + (y2 - y) * k / 10));
        }
        cp_session_send_touch(s, CP_TOUCH_UP, tx(x2), ty(y2));
    } else if (!strcmp(w, "knobenter")) { /* press and release, as node-CarPlay's selectDown/selectUp */
        cp_session_send_command(s, CP_CMD_BTN_ENTER);
        sleep_ms(100);
        cp_session_send_command(s, CP_CMD_BTN_RELEASE);
    } else if (!strcmp(w, "siri")) {
        cp_session_send_command(s, CP_CMD_SIRI_DOWN);
        sleep_ms(200);
        cp_session_send_command(s, CP_CMD_SIRI_UP);
    } else if (sscanf(w, "cmd:%u", &n) == 1) {
        cp_session_send_command(s, n);
    } else {
        for (k = 0; k < (int)(sizeof(cmds) / sizeof(cmds[0])); k++)
            if (!strcmp(w, cmds[k].name)) {
                cp_session_send_command(s, cmds[k].cmd);
                return;
            }
        fprintf(stderr, "script: unknown action '%s'\n", w);
    }
}

static int live(const char *dir, const cp_config *cfg, unsigned secs, unsigned key_ms, const char *voice,
                unsigned siri_s)
{
    uint32_t plugged_at = 0;
    int siri_state = 0; /* 0 waiting, 1 button down sent, 2 done */
    size_t vframes = 0;
    int16_t *vpcm = voice ? load_voice(voice, &vframes) : NULL;
    static uint8_t buf[RX_CHUNK];
    libusb_context *ctx = NULL;
    libusb_device_handle *h;
    usb_ctx u;
    cp_session s;
    cp_callbacks cb;
    int iface = -1, rc, n, tries;
    unsigned char ep_in = 0;
    uint32_t start, last_key;

    if (libusb_init(&ctx) != 0) {
        fprintf(stderr, "libusb_init failed\n");
        return 1;
    }
    h = open_dongle(ctx);
    if (!h) {
        fprintf(stderr, "dongle 1314:1520/1521 not found (lsusb? udev permissions?)\n");
        libusb_exit(ctx);
        return 1;
    }
    if (!g_no_reset) {
        /* Reset first like node-CarPlay. The device disappears for 1-3 s and
         * comes back as a new device: wait before looking again, or the old
         * handle is found while it is still going away (writes time out). */
        fprintf(stderr, "resetting dongle (it reconnects in a few seconds)...\n");
        libusb_reset_device(h);
        libusb_close(h);
        h = NULL;
        sleep_ms(3000);
        for (tries = 0; tries < 30 && !h && !g_stop; tries++) {
            h = open_dongle(ctx);
            if (!h)
                sleep_ms(500);
        }
        if (!h) {
            fprintf(stderr, "dongle did not come back after reset (VMware: VM > Removable Devices > connect it, "
                            "then run with -n)\n");
            libusb_exit(ctx);
            return 1;
        }
    }
    if (!find_vendor_iface(h, &iface, &ep_in, &u.ep_out)) {
        fprintf(stderr, "no vendor bulk interface found\n");
        goto out;
    }
    fprintf(stderr, "using interface %d, IN 0x%02x OUT 0x%02x\n", iface, ep_in, u.ep_out);
    libusb_set_auto_detach_kernel_driver(h, 1);
    rc = libusb_claim_interface(h, iface);
    if (rc != 0) {
        fprintf(stderr, "claim failed: %s\n", libusb_error_name(rc));
        goto out;
    }
    u.h = h;

    if (voice && !vpcm)
        goto out;
    open_capture(&g_cap, dir);
    g_cap.mic.pcm = vpcm;
    g_cap.mic.frames = vframes;
    g_cap.raw = open_out(dir, "raw_in.bin");
    init_callbacks(&cb, &g_cap);
    cp_session_init(&s, usb_write, &u, &cb);
    start = last_key = now_ms();
    cp_session_start(&s, cfg, start);
    fprintf(stderr, "session started - connect the iPhone (Ctrl-C to stop)\n");

    while (!g_stop && (secs == 0 || now_ms() - start < secs * 1000u)) {
        n = 0;
        rc = libusb_bulk_transfer(h, ep_in, buf, sizeof(buf), &n, 100);
        if (n > 0) {
            fwrite(buf, 1, (size_t)n, g_cap.raw);
            cp_session_feed(&s, buf, (size_t)n);
        }
        if (rc != 0 && rc != LIBUSB_ERROR_TIMEOUT) {
            fprintf(stderr, "bulk IN failed: %s\n", libusb_error_name(rc));
            break;
        }
        cp_session_tick(&s, now_ms());
        mic_pump(&g_cap, &s);
        if (siri_s && g_cap.plugged) {
            if (!plugged_at)
                plugged_at = now_ms();
            if (siri_state == 0 && now_ms() - plugged_at >= siri_s * 1000u) {
                fprintf(stderr, "pressing the Siri button\n");
                logmsg("   -> SiriButtonDown");
                cp_session_send_command(&s, CP_CMD_SIRI_DOWN);
                siri_state = 1;
                plugged_at = now_ms();
            } else if (siri_state == 1 && now_ms() - plugged_at >= 200) {
                logmsg("   -> SiriButtonUp");
                cp_session_send_command(&s, CP_CMD_SIRI_UP);
                siri_state = 2;
            }
        }
        if (g_next_act < g_nact && g_cap.plugged) {
            static uint32_t script_t0;
            if (!script_t0)
                script_t0 = now_ms();
            while (g_next_act < g_nact && now_ms() - script_t0 >= g_act[g_next_act].at_ms)
                run_act(&s, g_act[g_next_act++].what);
        }
        if (key_ms && g_cap.plugged && now_ms() - last_key >= key_ms) {
            cp_session_request_keyframe(&s);
            last_key = now_ms();
        }
    }

    if (vpcm)
        fprintf(stderr, "mic: %lu packets of 20 ms sent\n", g_cap.mic.packets);
    close_capture(&g_cap, &s);
    cp_session_free(&s);
    libusb_release_interface(h, iface);
out:
    free(vpcm);
    libusb_close(h);
    libusb_exit(ctx);
    return 0;
}

static void usage(void)
{
    fprintf(stderr,
            "usage: cpcapture [-o dir] [-W width] [-H height] [-f fps] [-t secs] [-k keyframe_ms]\n"
            "                 [-m voice16k.wav] [-S siri_after_secs] [-n (no USB reset)]\n"
            "                 [-a \"secs:tap:X:Y,secs:night,...\" (script after the phone connected)]\n"
            "       cpcapture -r raw_in.bin [-o dir]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    const char *dir = "capture", *replay_file = NULL, *voice = NULL;
    unsigned secs = 0, key_ms = 0, siri_s = 0;
    cp_config cfg;
    int opt;

    cp_config_defaults(&cfg);
    cfg.sync_time_s = (uint32_t)time(NULL);
    while ((opt = getopt(argc, argv, "o:W:H:f:t:k:r:m:S:na:y:h")) != -1) {
        switch (opt) {
        case 'o': dir = optarg; break;
        case 'W': cfg.width = (uint32_t)atoi(optarg); break;
        case 'H': cfg.height = (uint32_t)atoi(optarg); break;
        case 'f': cfg.fps = (uint32_t)atoi(optarg); break;
        case 't': secs = (unsigned)atoi(optarg); break;
        case 'k': key_ms = (unsigned)atoi(optarg); break;
        case 'r': replay_file = optarg; break;
        case 'm': voice = optarg; break;
        case 'S': siri_s = (unsigned)atoi(optarg); break;
        case 'n': g_no_reset = 1; break;
        case 'y': /* which phones the dongle accepts: both, carplay, android */
            if (cp_config_phones(&cfg, optarg) != CP_OK) {
                fprintf(stderr, "-y: both, carplay or android\n");
                return 2;
            }
            break;
        case 'a': parse_script(optarg); break;
        default: usage();
        }
    }
    g_cfg = &cfg;
    signal(SIGINT, on_sigint);
    return replay_file ? replay(replay_file, dir) : live(dir, &cfg, secs, key_ms, voice, siri_s);
}
