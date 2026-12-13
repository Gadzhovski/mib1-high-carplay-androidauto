/*
 * test_ctl.c - PC tests for src/carplay_ctl.c (CarPlay controller) and
 * src/pcm_conv.c (audio rate/channel conversion).
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "carplay_ctl.h"
#include "pcm_conv.h"

static int fails, checks;
#define CHECK(c, what) do { checks++; if (!(c)) { fails++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* recorded outputs */
static char hook_lines[64][128];
static int nhook;
static uint32_t touch_a[32], touch_x[32], touch_y[32];
static int ntouch;
static uint32_t cmds[16];
static int ncmd;
static int shown = -1;
static int audible_state[CPC_STREAMS];
static size_t pcm_frames[CPC_STREAMS];

static void o_hook(void *u, const char *l) { (void)u; if (nhook < 64) snprintf(hook_lines[nhook++], 128, "%s", l); }
static void o_touch(void *u, uint32_t a, uint32_t x, uint32_t y)
{
    (void)u;
    if (ntouch < 32) { touch_a[ntouch] = a; touch_x[ntouch] = x; touch_y[ntouch] = y; ntouch++; }
}
static void o_cmd(void *u, uint32_t c) { (void)u; if (ncmd < 16) cmds[ncmd++] = c; }
static void o_show(void *u, int on) { (void)u; shown = on; }
static void o_pcm(void *u, int s, const int16_t *p, size_t n, const cp_audio_fmt *f) { (void)u; (void)p; (void)f; pcm_frames[s] += n; }
static void o_state(void *u, int s, int on) { (void)u; audible_state[s] = on; }
static void o_log(void *u, const char *l) { (void)u; (void)l; }
static int screens[16], nscreen;
static void o_screen(void *u, int ctx) { (void)u; if (nscreen < 16) screens[nscreen++] = ctx; }
static int mic_on, mic_calls;
static unsigned mic_rate;
static uint32_t mic_dt;
static void o_mic(void *u, int on, unsigned rate, uint32_t dt) { (void)u; mic_on = on; mic_rate = rate; mic_dt = dt; mic_calls++; }

static int hook_has(const char *l)
{
    int i;
    for (i = 0; i < nhook; i++)
        if (!strcmp(hook_lines[i], l))
            return 1;
    return 0;
}

static int hook_count(const char *l)
{
    int i, n = 0;
    for (i = 0; i < nhook; i++)
        n += !strcmp(hook_lines[i], l);
    return n;
}

/* audible test signal (silence is filtered at the start of nav prompts) */
static void fill(int16_t *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++)
        p[i] = (int16_t)(i % 64 < 32 ? 3000 : -3000);
}

static void reset_out(void)
{
    nhook = ntouch = ncmd = nscreen = 0;
    shown = -1;
    memset(audible_state, 0, sizeof(audible_state));
    memset(pcm_frames, 0, sizeof(pcm_frames));
}

static void ev(cpc *c, const char *line)
{
    char buf[256];
    snprintf(buf, sizeof(buf), "EV %s\n", line);
    cpc_hook_bytes(c, buf, strlen(buf));
}

static cp_audio acmd(int cmd)
{
    cp_audio a;
    memset(&a, 0, sizeof(a));
    a.kind = CP_AUDIO_KIND_COMMAND;
    a.command = cmd;
    return a;
}

static cp_audio apcm(uint32_t decode, uint32_t type, const int16_t *pcm, size_t bytes)
{
    cp_audio a;
    memset(&a, 0, sizeof(a));
    a.kind = CP_AUDIO_KIND_PCM;
    a.decode_type = decode;
    a.audio_type = type;
    a.pcm = (const uint8_t *)pcm;
    a.pcm_bytes = bytes;
    return a;
}

static void test_ctl_ml(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, NULL, o_mic};
    static const uint8_t idr[] = {0, 0, 0, 1, 0x67, 0x64, 0, 0, 0, 1, 0x65, 0x88};
    static const uint8_t pfr[] = {0, 0, 0, 1, 0x41, 0x9a};
    int16_t pcm[4096];
    cp_video v;
    cp_audio a;

    fill(pcm, 4096);
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_ML);
    cpc_hook_bytes(&c, "HELLO mibcp 1\n", 14);
    cpc_hook_up(&c, 1);
    CHECK(nhook == 0, "no hook traffic before a phone");

    /* phone appears: the HMI gets a device */
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    CHECK(hook_has("DEVICE iPhone (CarPlay)"), "DEVICE sent");

    /* video before the app view is visible: dropped */
    memset(&v, 0, sizeof(v));
    v.data = idr; v.data_len = sizeof(idr);
    CHECK(cpc_video(&c, &v) == 0, "video dropped while hidden");

    ev(&c, "CONNECT");
    ev(&c, "VIEWPORT 0 0 800 480");
    ev(&c, "VISIBLE 1");
    CHECK(shown == 1, "window shown on VISIBLE 1");
    CHECK(ncmd == 1 && cmds[0] == CP_CMD_REQUEST_KEYFRAME, "keyframe requested when visible");
    v.data = pfr; v.data_len = sizeof(pfr);
    CHECK(cpc_video(&c, &v) == 0, "P frame before IDR dropped");
    v.data = idr; v.data_len = sizeof(idr);
    CHECK(cpc_video(&c, &v) == 1, "IDR fed");
    v.data = pfr; v.data_len = sizeof(pfr);
    CHECK(cpc_video(&c, &v) == 1, "P frame after IDR fed");

    /* touch: press, move, release scaled to 0..10000 */
    ev(&c, "TOUCH 0 0 0 255");
    ev(&c, "TOUCH 400 240 0 255");
    ev(&c, "TOUCH 799 479 0 0");
    CHECK(ntouch == 3, "three touch messages");
    CHECK(touch_a[0] == CP_TOUCH_DOWN && touch_x[0] == 0 && touch_y[0] == 0, "down at 0,0");
    CHECK(touch_a[1] == CP_TOUCH_MOVE && touch_x[1] == 5006 && touch_y[1] == 5010, "move at centre");
    CHECK(touch_a[2] == CP_TOUCH_UP && touch_x[2] == 10000 && touch_y[2] == 10000, "up at corner");
    ev(&c, "TOUCH 10 10 0 0");
    CHECK(ntouch == 3, "release without press ignored");

    /* viewport offset (HMI status bar above the video) */
    ev(&c, "VIEWPORT 0 40 800 440");
    ev(&c, "TOUCH 0 40 0 255");
    CHECK(touch_y[3] == 0, "touch y relative to viewport");
    ev(&c, "TOUCH 0 40 0 0");

    /* media audio: start -> AUDIOREQ 0 1, PCM dropped until AUDIBLE */
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    CHECK(hook_has("AUDIOREQ 0 1"), "media start asks the HMI for ENT audio");
    a = apcm(1, 1, pcm, 4096);
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_MEDIA] == 0 && c.pcm_dropped == 1024, "PCM dropped before AUDIBLE");
    ev(&c, "AUDIBLE 0 1");
    CHECK(audible_state[CPC_MEDIA] == 1, "media audible");
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_MEDIA] == 1024, "PCM passed when audible (44.1k stereo frames)");

    /* navigation prompt on the second channel */
    a = acmd(CP_AUDIO_NAVI_START);
    cpc_audio(&c, &a);
    CHECK(hook_has("AUDIOREQ 2 1"), "nav start asks for NAV audio");
    ev(&c, "AUDIBLE 2 1");
    a = apcm(6, 2, pcm, 2000);
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_NAV] == 1000, "nav PCM (24k mono) routed to nav");
    a = acmd(CP_AUDIO_NAVI_STOP);
    cpc_audio(&c, &a);
    CHECK(!hook_has("AUDIOREQ 2 0") && audible_state[CPC_NAV] == 1, "nav stop: kept 0.5 s for what is queued");
    cpc_tick(&c, c.now + 500);
    CHECK(hook_has("AUDIOREQ 2 0") && audible_state[CPC_NAV] == 0, "nav stop releases after 0.5 s");

    /* call: main channel PCM goes to the call stream */
    a = acmd(CP_AUDIO_CALL_START);
    cpc_audio(&c, &a);
    CHECK(hook_has("AUDIOREQ 1 1"), "call asks for PHONE audio");
    ev(&c, "AUDIBLE 1 1");
    a = apcm(5, 1, pcm, 640);
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_CALL] == 320, "call PCM to the call stream");

    /* HMI leaves the app view: hidden, finger released */
    ev(&c, "TOUCH 100 100 0 255");
    ev(&c, "VISIBLE 0");
    CHECK(shown == 0, "hidden on VISIBLE 0");
    CHECK(touch_a[ntouch - 1] == CP_TOUCH_UP, "pending touch released when hidden");
    v.data = idr; v.data_len = sizeof(idr);
    CHECK(cpc_video(&c, &v) == 0, "video dropped after hide");

    /* hook restarts: device and audio requests are sent again */
    nhook = 0;
    cpc_hook_up(&c, 0);
    cpc_hook_up(&c, 1);
    CHECK(hook_has("DEVICE iPhone (CarPlay)") && hook_has("AUDIOREQ 0 1") && hook_has("AUDIOREQ 1 1"),
          "state re-sent after hook reconnect");

    /* phone gone: everything released */
    cpc_phone(&c, 0, 0);
    CHECK(hook_has("NODEVICE") && hook_has("AUDIOREQ 0 0") && hook_has("AUDIOREQ 1 0"), "NODEVICE + releases");
    CHECK(audible_state[CPC_MEDIA] == 0 && audible_state[CPC_CALL] == 0, "nothing audible without phone");
}

static void test_ctl_direct(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, NULL, o_mic};
    int16_t pcm[512];
    cp_audio a;

    fill(pcm, 512);
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_hook_up(&c, 1);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    a = acmd(CP_AUDIO_NAVI_START);
    cpc_audio(&c, &a);
    CHECK(hook_has("AM_REQ 117"), "direct: nav requests label 117");
    ev(&c, "AM_START 117 1");
    CHECK(hook_has("AM_FADE 117") && audible_state[CPC_NAV] == 1, "direct: fade + audible on AM_START");
    a = apcm(6, 2, pcm, 1000);
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_NAV] == 500, "direct: nav PCM passed");
    ev(&c, "AM_ERROR 117 2 0");
    CHECK(audible_state[CPC_NAV] == 0, "direct: AM_ERROR stops the stream");
    a = acmd(CP_AUDIO_NAVI_STOP);
    cpc_audio(&c, &a);
    CHECK(hook_has("AM_REL 117"), "direct: release on stop");
    /* split line delivery */
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    cpc_hook_bytes(&c, "EV AM_ST", 8);
    cpc_hook_bytes(&c, "ART 20 1\nEV AM_FADEDIN 20 1\n", 28);
    CHECK(audible_state[CPC_MEDIA] == 1, "direct: line split across reads");
}

/* Goertzel power of freq in a mono buffer */

/* least-squares fit of a sine at freq (with DC) to channel ch of x after skip
 * frames; returns the SNR in dB (signal vs everything else: noise, distortion,
 * images) and the amplitude */
/* least-squares fit of sin, cos and DC at freq to channel ch of x after skip
 * frames; returns the SNR in dB (signal vs everything else: noise, distortion,
 * images) and the amplitude */
static double snr_db(const int16_t *x, size_t n, unsigned nch, unsigned ch, double freq, double rate, size_t skip,
                     double *amp)
{
    double M[3][4] = {{0}}, sol[3], res = 0, N = 0;
    size_t i;
    int r, k, j;
    for (i = skip; i < n; i++) {
        double t = 2 * M_PI * freq * i / rate, v[3] = {sin(t), cos(t), 1}, y = x[i * nch + ch];
        for (r = 0; r < 3; r++) {
            for (k = 0; k < 3; k++)
                M[r][k] += v[r] * v[k];
            M[r][3] += v[r] * y;
        }
        N++;
    }
    for (r = 0; r < 3; r++) /* Gauss-Jordan on the 3x3 normal equations */
        for (j = 0; j < 3; j++)
            if (j != r) {
                double q = M[j][r] / M[r][r];
                for (k = 0; k < 4; k++)
                    M[j][k] -= q * M[r][k];
            }
    for (r = 0; r < 3; r++)
        sol[r] = M[r][3] / M[r][r];
    for (i = skip; i < n; i++) {
        double t = 2 * M_PI * freq * i / rate, e = x[i * nch + ch] - sol[0] * sin(t) - sol[1] * cos(t) - sol[2];
        res += e * e;
    }
    *amp = sqrt(sol[0] * sol[0] + sol[1] * sol[1]);
    return 10 * log10((*amp * *amp / 2) / (res / N + 1e-12));
}

static void sine(int16_t *x, size_t n, unsigned nch, double freq, double rate, double amp)
{
    size_t i, k;
    for (i = 0; i < n; i++)
        for (k = 0; k < nch; k++)
            x[i * nch + k] = (int16_t)lrint(amp * sin(2 * M_PI * freq * i / rate));
}

static void test_pcm(void)
{
    static int16_t in[44100 * 2], out[2 * 48100], out2[2 * 48100];
    static pcm_conv pc;
    size_t i, n, n2, chunk;
    double amp, snr;
    const double freqs[] = {100, 1000, 10000, 15000, 18000, 19000};
    char what[128];

    /* music: 44.1 kHz stereo -> 48 kHz stereo; quality per frequency */
    for (i = 0; i < sizeof(freqs) / sizeof(freqs[0]); i++) {
        sine(in, 44100, 2, freqs[i], 44100, 16000);
        pcm_conv_init(&pc, 44100, 2, 48000, 2);
        n = pcm_conv_run(&pc, in, 44100, out, 48100);
        snr = snr_db(out, n, 2, 1, freqs[i], 48000, 200, &amp);
        snprintf(what, sizeof(what), "44.1k->48k %5.0f Hz: level %+.3f dB, SNR %.1f dB", freqs[i], 20 * log10(amp / 16000), snr);
        printf("pcm %s\n", what);
        CHECK(fabs(20 * log10(amp / 16000)) < 0.1, what);           /* flat passband */
        CHECK(snr > 85, what);                                      /* images/noise at the 16-bit limit */
    }
    CHECK(n >= 47950 && n <= 48010, "1 s in -> ~48000 frames out (lookahead 32 frames)");

    /* a rate that is not a small fraction of 48 kHz (22.05 kHz: 320 phases) uses
     * the interpolated coefficient path */
    sine(in, 22050, 2, 1000, 22050, 16000);
    pcm_conv_init(&pc, 22050, 2, 48000, 2);
    CHECK(pc.nphase == 0, "22.05k: interpolated path");
    n = pcm_conv_run(&pc, in, 22050, out, 48100);
    snr = snr_db(out, n, 2, 0, 1000, 48000, 200, &amp);
    snprintf(what, sizeof(what), "22.05k->48k 1000 Hz (interpolated phases): level %+.3f dB, SNR %.1f dB", 20 * log10(amp / 16000), snr);
    printf("pcm %s\n", what);
    CHECK(fabs(20 * log10(amp / 16000)) < 0.1 && snr > 80, what);
    pcm_conv_init(&pc, 44100, 2, 48000, 2);
    CHECK(pc.nphase == 160 && pc.inc == 147, "44.1k: exact path, 160 phases, step 147");

    /* the output does not depend on how the input is split */
    sine(in, 44100, 2, 3000, 44100, 12000);
    pcm_conv_init(&pc, 44100, 2, 48000, 2);
    n = pcm_conv_run(&pc, in, 44100, out, 48100);
    pcm_conv_init(&pc, 44100, 2, 48000, 2);
    for (i = 0, n2 = 0; i < 44100; i += chunk) {
        chunk = 44100 - i < 997 ? 44100 - i : (i % 3 ? 997 : 13);
        n2 += pcm_conv_run(&pc, in + 2 * i, chunk, out2 + 2 * n2, 48100 - n2);
    }
    CHECK(n == n2 && !memcmp(out, out2, n * 4), "chunked input gives bit-identical output");

    /* 48 kHz in, 48 kHz out: untouched */
    sine(in, 4800, 2, 1000, 48000, 20000);
    pcm_conv_init(&pc, 48000, 2, 48000, 2);
    n = pcm_conv_run(&pc, in, 4800, out, 48100);
    CHECK(n == 4800 && !memcmp(in, out, 4800 * 4), "48k -> 48k stereo bit-exact");

    /* calls/Siri: 16 kHz mono -> 48 kHz mono (nvaudio ANN) and stereo */
    sine(in, 16000, 1, 1000, 16000, 10000);
    pcm_conv_init(&pc, 16000, 1, 48000, 2);
    n = pcm_conv_run(&pc, in, 16000, out, 48100);
    snr = snr_db(out, n, 2, 0, 1000, 48000, 100, &amp);
    CHECK(n >= 47900 && n <= 48010 && snr > 85, "16k mono -> 48k stereo: 3x frames, clean");
    CHECK(out[2 * 500] == out[2 * 500 + 1], "mono duplicated to both channels");

    /* stereo -> mono (ANN fallback) keeps the level of equal channels */
    sine(in, 44100, 2, 1000, 44100, 16000);
    pcm_conv_init(&pc, 44100, 2, 48000, 1);
    n = pcm_conv_run(&pc, in, 44100, out, 48100);
    snr = snr_db(out, n, 1, 0, 1000, 48000, 100, &amp);
    CHECK(fabs(20 * log10(amp / 16000)) < 0.1 && snr > 85, "44.1k stereo -> 48k mono");

    /* full-scale input: no wrap-around */
    sine(in, 44100, 2, 1000, 44100, 32767);
    pcm_conv_init(&pc, 44100, 2, 48000, 2);
    n = pcm_conv_run(&pc, in, 44100, out, 48100);
    for (i = 1, chunk = 0; i < n; i++)
        if (abs(out[2 * i] - out[2 * (i - 1)]) > 6000)
            chunk++;
    CHECK(chunk == 0, "full-scale sine: clipped, never wrapped");

    /* output buffer too small: no overrun, next call continues */
    {
        static int16_t m[1000], o[100];
        pcm_conv_init(&pc, 48000, 1, 48000, 1);
        CHECK(pcm_conv_run(&pc, m, 1000, o, 100) == 100, "capped at out_cap");
        CHECK(pcm_conv_run(&pc, m, 10, o, 100) == 10, "continues after a capped call");
        pcm_conv_init(&pc, 16000, 1, 48000, 1);
        CHECK(pcm_conv_run(&pc, m, 1000, o, 100) == 100, "resampling: capped at out_cap");
        CHECK(pcm_conv_run(&pc, m, 100, o, 100) > 250 / 3, "resampling continues after a capped call");
    }
}

/* own screen (run 7): our display context, touch from KP_GESTURE, keys */
static void test_ctl_own(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    int i;

    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    ev(&c, "DM_ACTIVE_CONTEXT 0 0 0");
    CHECK(c.active_ctx == 0 && !c.visible, "own: HMI context 0 active, not visible");

    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    CHECK(nscreen == 1 && screens[0] == 250, "own: phone connected -> switch to our context 250");
    CHECK(!hook_has("DEVICE iPhone (CarPlay)"), "own: no MirrorLink device announced");
    cpc_show(&c, 1);
    CHECK(nscreen == 1, "own: no second request while the switch is pending");
    ev(&c, "KP_GESTURE 13 4 400 240 0 0 0 1");
    CHECK(ntouch == 0, "own: no touch before the switch is confirmed");
    cpc_context(&c, 250);
    CHECK(c.visible && shown == 1, "own: confirmed -> visible");
    CHECK(ncmd == 1 && cmds[0] == CP_CMD_REQUEST_KEYFRAME, "own: keyframe requested when shown");

    /* touch: 4 = finger at, 5/6 = drag, 3 = drag done, 1 = tap done */
    ev(&c, "KP_GESTURE 13 4 400 240 0 0 0 1");
    ev(&c, "KP_GESTURE 13 5 410 250 255 12 0 1");
    ev(&c, "KP_GESTURE 13 6 420 260 0 0 0 1");
    ev(&c, "KP_GESTURE 13 3 420 260 0 0 0 1");
    ev(&c, "KP_GESTURE 13 4 100 100 0 0 0 1");
    ev(&c, "KP_GESTURE 13 1 100 100 1 0 0 1");
    CHECK(ntouch == 6, "own: 6 touch messages");
    CHECK(touch_a[0] == CP_TOUCH_DOWN && touch_x[0] == cp_touch_scale(400, 800) && touch_y[0] == cp_touch_scale(240, 480),
          "own: down at 400,240 scaled to 0..10000");
    CHECK(touch_a[1] == CP_TOUCH_MOVE && touch_a[2] == CP_TOUCH_MOVE, "own: drag -> move");
    CHECK(touch_a[3] == CP_TOUCH_UP && touch_x[3] == cp_touch_scale(420, 800), "own: drag done -> up at 420");
    CHECK(touch_a[4] == CP_TOUCH_DOWN && touch_a[5] == CP_TOUCH_UP && touch_x[5] == cp_touch_scale(100, 800), "own: tap -> down + up");
    ev(&c, "KP_GESTURE 13 4 300 300 0 0 0 1");
    ev(&c, "KP_GESTURE 13 4 310 300 0 0 0 1");
    CHECK(ntouch == 9 && touch_a[7] == CP_TOUCH_UP && touch_a[8] == CP_TOUCH_DOWN, "own: missed release is completed");
    ev(&c, "KP_GESTURE 13 3 310 300 0 0 0 1");

    /* keys */
    ev(&c, "KP_KEY 1 16 1 1");
    ev(&c, "KP_KEY 1 16 0 1");
    CHECK(nscreen == 1, "own: volume knob does not leave CarPlay");
    ev(&c, "KP_KEY 4 42 1 1");
    ev(&c, "KP_KEY 4 42 0 1");
    CHECK(nscreen == 1, "own: short steering-wheel press does nothing");
    ev(&c, "KP_KEY 1 78 1 1");
    CHECK(nscreen == 1 && c.leaving, "own: key beside the screen -> the HMI switches, not us (run 9)");
    ev(&c, "KP_KEY 1 78 0 1");
    ev(&c, "DM_ACTIVE_CONTEXT 0 0 0");
    CHECK(nscreen == 1 && !c.leaving, "own: HMI switched to 0 -> nothing more to do");
    CHECK(!c.visible && shown == 0, "own: hidden once context 0 is active");
    CHECK(touch_a[ntouch - 1] == CP_TOUCH_UP, "own: no finger left down");
    i = ntouch;
    ev(&c, "KP_GESTURE 13 4 400 240 0 0 0 1");
    CHECK(ntouch == i, "own: no touch while hidden");

    /* hold > 2 s: CarPlay - always; hold < : the car's screen; others nothing */
    cpc_tick(&c, 10000);
    ev(&c, "KP_KEY 4 36 1 1");
    cpc_tick(&c, 11000);
    CHECK(nscreen == 1, "own: > held 1 s - nothing yet");
    cpc_tick(&c, 12100);
    CHECK(nscreen == 2 && screens[1] == 250, "own: > held 2 s -> CarPlay on");
    cpc_tick(&c, 15000);
    CHECK(nscreen == 2, "own: fires once per hold");
    ev(&c, "KP_KEY 4 36 0 1");
    cpc_context(&c, 250);
    cpc_tick(&c, 20000);
    ev(&c, "KP_KEY 4 36 1 1");
    cpc_tick(&c, 22500);
    CHECK(nscreen == 2 && ncmd > 0 && cmds[ncmd - 1] == CP_CMD_REQUEST_KEYFRAME,
          "own: > held while CarPlay shows -> stays (fresh picture), never hidden");
    ev(&c, "KP_KEY 4 36 0 1");
    cpc_tick(&c, 23000);
    ev(&c, "KP_KEY 4 40 1 1"); /* OK held: its own job */
    cpc_tick(&c, 25500);
    ev(&c, "KP_KEY 4 40 0 1");
    CHECK(nscreen == 2, "own: OK held -> nothing (only > and < switch)");
    ev(&c, "KP_KEY 4 37 1 1");
    cpc_tick(&c, 28000);
    ev(&c, "KP_KEY 4 37 0 1");
    CHECK(nscreen == 3 && screens[2] == 0, "own: < held -> the car's screen");

    /* the car's own long-press states (1 -> 3 -> 4 -> 5 -> 0): state 3 toggles at
     * once, 4/5 are no new presses (run-8 code would have restarted the timer) */
    cpc_context(&c, 0);
    i = nscreen;
    cpc_tick(&c, 30000);
    ev(&c, "KP_KEY 4 36 1 1");
    cpc_tick(&c, 30300);
    ev(&c, "KP_KEY 4 36 3 1");
    CHECK(nscreen == i + 1 && screens[i] == 250, "own: car long press (state 3) -> CarPlay at once");
    ev(&c, "KP_KEY 4 36 4 1");
    ev(&c, "KP_KEY 4 36 5 1");
    cpc_tick(&c, 33000);
    CHECK(nscreen == i + 1, "own: states 4/5 and the timer do not toggle again");
    ev(&c, "KP_KEY 4 36 0 1");
    cpc_context(&c, 250);
    /* volume/phone/voice keep their own job, even when held */
    cpc_tick(&c, 40000);
    ev(&c, "KP_KEY 4 42 1 1");
    ev(&c, "KP_KEY 4 42 3 1");
    cpc_tick(&c, 43000);
    ev(&c, "KP_KEY 4 42 0 1");
    ev(&c, "KP_KEY 4 53 1 1");
    ev(&c, "KP_KEY 4 53 3 1");
    ev(&c, "KP_KEY 4 53 0 1");
    CHECK(nscreen == i + 1 && c.visible, "own: holding volume or phone does not leave CarPlay");
    /* run 9 key codes: >>| and |<< are next/previous track, also when held */
    {
        int before = ncmd = 0;
        ev(&c, "KP_KEY 4 46 1 1");
        ev(&c, "KP_KEY 4 46 0 1");
        ev(&c, "KP_KEY 4 47 1 1");
        cpc_tick(&c, 44000);
        ev(&c, "KP_KEY 4 47 3 1");
        cpc_tick(&c, 47000);
        ev(&c, "KP_KEY 4 47 0 1");
        CHECK(ncmd == before + 2 && cmds[before] == CP_CMD_NEXT && cmds[before + 1] == CP_CMD_PREV,
              "own: >>| -> next track, |<< -> previous track");
        CHECK(nscreen == i + 1 && c.visible, "own: holding |<< does not leave CarPlay");
    }
    /* double tap and flick */
    i = ntouch;
    ev(&c, "KP_GESTURE 13 4 200 200 0 0 0 1");
    ev(&c, "KP_GESTURE 13 6 260 200 0 0 0 1");
    ev(&c, "KP_GESTURE 13 3 260 200 0 0 0 1");
    ev(&c, "KP_GESTURE 13 4 300 300 0 0 0 1");
    ev(&c, "KP_GESTURE 13 2 300 300 0 0 0 1");
    ev(&c, "KP_GESTURE 13 8 500 300 0 0 0 1");
    CHECK(ntouch == i + 5 && touch_a[i + 1] == CP_TOUCH_MOVE && touch_a[i + 4] == CP_TOUCH_UP,
          "own: flick = move, double tap = up, second finger ignored");
    ev(&c, "KP_KEY 1 78 1 1");
    cpc_context(&c, 0);
    ev(&c, "KP_KEY 1 78 0 1");

    /* failed switch: no stuck pending state, next request goes out */
    cpc_context(&c, 250);
    cpc_show(&c, 0);
    i = nscreen;
    cpc_context_failed(&c, 0);
    CHECK(c.pending_ctx == -1, "own: failed switch clears pending");
    cpc_show(&c, 0);
    CHECK(nscreen == i + 1 && screens[i] == 0, "own: retried after a failure");
    cpc_context(&c, 0);
    cpc_show(&c, 0);
    CHECK(nscreen == i + 1, "own: never asks for the context that is active");

    /* the HMI takes the screen itself (rear camera, call): we go back there */
    cpc_show(&c, 1);
    cpc_context(&c, 250);
    ev(&c, "DM_ACTIVE_CONTEXT 7 0 0");
    CHECK(!c.visible && c.return_ctx == 7, "own: HMI switched to 7 -> hidden, 7 remembered");
    cpc_show(&c, 1);
    cpc_context(&c, 250);
    i = nscreen;
    cpc_tick(&c, 50000);
    ev(&c, "KP_KEY 1 3 1 1");
    ev(&c, "KP_KEY 1 3 0 1");
    cpc_tick(&c, 52000);
    CHECK(nscreen == i, "own: car key - the HMI gets 3 s to switch");
    cpc_tick(&c, 53100);
    CHECK(nscreen == i + 1 && screens[i] == 7, "own: no switch by the HMI -> we go back to its last context (7)");
    cpc_tick(&c, 60000);
    CHECK(nscreen == i + 1, "own: the fallback fires once");
    cpc_context(&c, 7);

    /* run 9: MENU, hold > (CarPlay again), MENU again, keys pressed while
     * waiting: every key beside the screen is the HMI's, a hold brings
     * CarPlay back at once, nothing is switched twice */
    cpc_show(&c, 1);
    cpc_context(&c, 250);
    i = nscreen;
    cpc_tick(&c, 70000);
    ev(&c, "KP_KEY 1 78 1 1");
    ev(&c, "KP_KEY 1 78 0 1");
    ev(&c, "KP_KEY 4 36 1 1");
    ev(&c, "KP_KEY 4 36 3 1");
    CHECK(!c.leaving && nscreen == i, "own: hold > while the HMI was to switch -> CarPlay stays");
    ev(&c, "KP_KEY 4 36 0 1");
    cpc_tick(&c, 75000);
    CHECK(nscreen == i && c.visible, "own: ... and no late fallback switch");
    ev(&c, "KP_KEY 1 78 1 1");
    ev(&c, "KP_KEY 1 78 0 1");
    ev(&c, "KP_KEY 1 78 1 1");
    ev(&c, "KP_KEY 1 78 0 1");
    ev(&c, "DM_ACTIVE_CONTEXT 0 0 0");
    CHECK(nscreen == i && !c.visible && c.return_ctx == 0, "own: MENU twice -> the HMI's switch, hidden");
    cpc_tick(&c, 80000);
    ev(&c, "KP_KEY 4 36 1 1");
    ev(&c, "KP_KEY 4 36 3 1");
    ev(&c, "KP_KEY 4 36 0 1");
    CHECK(nscreen == i + 1 && screens[i] == 250, "own: hold > -> CarPlay again");
    cpc_context(&c, 250);

    /* hook lost: the display stays ours */
    cpc_show(&c, 1);
    cpc_context(&c, 250);
    cpc_hook_up(&c, 0);
    CHECK(c.visible, "own: hook loss does not hide the screen");
    cpc_hook_up(&c, 1);

    /* audio: direct labels; calls use 112 (proven audible) */
    {
        cp_audio a = acmd(CP_AUDIO_NAVI_START);
        cpc_audio(&c, &a);
        CHECK(hook_has("AM_REQ 117"), "own: navigation -> AM_REQ 117");
        a = acmd(CP_AUDIO_CALL_START);
        cpc_audio(&c, &a);
        CHECK(hook_has("AM_REQ 112"), "own: call -> AM_REQ 112");
    }

    /* phone gone: back to the car screen */
    i = nscreen;
    cpc_phone(&c, 0, 0);
    CHECK(nscreen == i + 1 && screens[i] == 0, "own: phone gone -> back to the car screen (0)");
    CHECK(!hook_has("NODEVICE"), "own: no MirrorLink NODEVICE");
}

/* sequences from the CCPA docs' USB captures (audio_protocol.md, 2026-04) */
static void test_ctl_sequences(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, NULL, o_mic};
    static const uint8_t idr[] = {0, 0, 0, 1, 0x67, 0x64, 0, 0, 0, 1, 0x65, 0x88};
    static int16_t loud[5760], quiet[5760], marker[5760];
    cp_video v;
    cp_audio a;
    size_t before;

    fill(loud, 5760);
    memset(quiet, 0, sizeof(quiet));
    memset(marker, 0xFF, sizeof(marker));
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_tick(&c, 1000);
    cpc_hook_up(&c, 1);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);

    /* nav prompt: TBT_START + NAVI_START request 117 once; warm-up noise and
     * the 0xFFFF end marker are dropped; NAVI_STOP releases at once and the ~2 s
     * of silence before NAVI_COMPLETE does not claim the channel again */
    a = acmd(CP_AUDIO_TBT_START);
    cpc_audio(&c, &a);
    a = acmd(CP_AUDIO_NAVI_START);
    cpc_audio(&c, &a);
    CHECK(hook_count("AM_REQ 117") == 1, "seq: TBT + NAVI_START request 117 once");
    ev(&c, "AM_START 117 1");
    a = apcm(4, 2, quiet, sizeof(quiet));
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_NAV] == 0, "seq: warm-up silence dropped");
    a = apcm(4, 2, loud, sizeof(loud));
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_NAV] == 2880, "seq: prompt played (48k stereo, 60 ms)");
    cpc_tick(&c, 1400);
    a = apcm(4, 2, quiet, sizeof(quiet));
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_NAV] == 5760, "seq: silence inside a prompt kept after the warm-up");
    a = apcm(4, 2, marker, sizeof(marker));
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_NAV] == 5760, "seq: end marker dropped");
    a = acmd(CP_AUDIO_NAVI_STOP);
    cpc_audio(&c, &a);
    a = apcm(4, 2, quiet, sizeof(quiet));
    cpc_audio(&c, &a);
    CHECK(hook_count("AM_REL 117") == 0 && pcm_frames[CPC_NAV] == 8640,
          "seq: NAVI_STOP keeps 117 for 0.5 s, what follows still plays");
    cpc_tick(&c, 1900);
    CHECK(hook_count("AM_REL 117") == 1 && audible_state[CPC_NAV] == 0, "seq: 117 released 0.5 s after NAVI_STOP");
    a = apcm(4, 2, quiet, sizeof(quiet));
    cpc_audio(&c, &a);
    a = acmd(CP_AUDIO_NAVI_COMPLETE);
    cpc_audio(&c, &a);
    CHECK(hook_count("AM_REQ 117") == 1 && hook_count("AM_REL 117") == 1, "seq: trailing silence + COMPLETE: no new request");

    /* notification sound: NAVI_START ... NAVI_COMPLETE, no NAVI_STOP */
    cpc_tick(&c, 6000);
    a = acmd(CP_AUDIO_NAVI_START);
    cpc_audio(&c, &a);
    CHECK(hook_count("AM_REQ 117") == 2, "seq: notification requests 117");
    a = acmd(CP_AUDIO_NAVI_COMPLETE);
    cpc_audio(&c, &a);
    CHECK(hook_count("AM_REL 117") == 2 && c.active[CPC_NAV] == 0, "seq: NAVI_COMPLETE alone releases");

    /* Siri: music still arriving after SIRI_START stays media (format), 16k mono is Siri */
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    ev(&c, "AM_START 20 1");
    a = acmd(CP_AUDIO_SIRI_START);
    cpc_audio(&c, &a);
    ev(&c, "AM_START 112 1");
    before = pcm_frames[CPC_MEDIA];
    a = apcm(4, 1, loud, sizeof(loud));
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_MEDIA] == before + 2880 && pcm_frames[CPC_SIRI] == 0, "seq: 48k PCM during SIRI_START is media");
    a = apcm(5, 1, loud, 960);
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_SIRI] == 480, "seq: 16k mono during Siri is Siri");
    a = acmd(CP_AUDIO_MEDIA_STOP);
    cpc_audio(&c, &a);
    a = apcm(4, 1, loud, sizeof(loud));
    cpc_audio(&c, &a);
    CHECK(c.active[CPC_MEDIA] == 1 && pcm_frames[CPC_MEDIA] == before + 5760, "seq: the fade-out after MEDIA_STOP plays");
    cpc_tick(&c, 7100); /* 1 s without music: released */
    a = apcm(4, 1, loud, sizeof(loud));
    cpc_audio(&c, &a);
    CHECK(c.active[CPC_MEDIA] == 0 && hook_count("AM_REQ 20") == 1, "seq: media tail after the release does not restart it");

    /* call placed by Siri: PHONECALL_START before SIRI_STOP; they share 112 */
    a = acmd(CP_AUDIO_CALL_START);
    cpc_audio(&c, &a);
    CHECK(hook_count("AM_REQ 112") == 1 && audible_state[CPC_CALL] == 1, "seq: call joins Siri's 112, audible at once");
    a = acmd(CP_AUDIO_SIRI_STOP);
    cpc_audio(&c, &a);
    CHECK(hook_count("AM_REL 112") == 0 && audible_state[CPC_CALL] == 1, "seq: SIRI_STOP keeps the call's 112");
    a = apcm(5, 1, loud, 960);
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_CALL] == 480, "seq: call audio after SIRI_STOP");
    a = acmd(CP_AUDIO_CALL_STOP);
    cpc_audio(&c, &a);
    cpc_audio(&c, &a); /* PHONECALL_STOP comes 2-3 times */
    CHECK(hook_count("AM_REL 112") == 1, "seq: duplicate PHONECALL_STOP releases once");

    /* ringtone: 48k on the main channel during ALERT_START is the alert */
    a = acmd(CP_AUDIO_INCOMING_CALL);
    cpc_audio(&c, &a);
    a = acmd(CP_AUDIO_ALERT_START);
    cpc_audio(&c, &a);
    ev(&c, "AM_START 117 1");
    a = apcm(4, 1, loud, sizeof(loud));
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_ALERT] == 2880, "seq: ringtone to the alert stream");
    a = acmd(CP_AUDIO_ALERT_STOP);
    cpc_audio(&c, &a);

    /* media PCM without a start command, long after the stop: started */
    cpc_tick(&c, 20000);
    a = apcm(4, 1, loud, sizeof(loud));
    cpc_audio(&c, &a);
    CHECK(c.active[CPC_MEDIA] == 1 && hook_count("AM_REQ 20") == 2, "seq: media PCM later starts media again");

    /* hook reconnect with two streams on one label: asked again once */
    a = acmd(CP_AUDIO_NAVI_START);
    cpc_audio(&c, &a);
    a = acmd(CP_AUDIO_ALERT_START);
    cpc_audio(&c, &a);
    nhook = 0;
    cpc_hook_up(&c, 0);
    cpc_hook_up(&c, 1);
    CHECK(hook_count("AM_REQ 117") == 1 && hook_count("AM_REQ 20") == 1, "seq: reconnect re-requests shared label once");
    ev(&c, "AM_START 117 1");
    CHECK(hook_count("AM_FADE 117") == 1 && audible_state[CPC_NAV] && audible_state[CPC_ALERT],
          "seq: one AM_FADE, both streams audible");

    /* video: one extra keyframe 2.5 s after the session's first IDR */
    c.visible = 1;
    c.wait_idr = 1;
    ncmd = 0;
    memset(&v, 0, sizeof(v));
    v.data = idr; v.data_len = sizeof(idr);
    CHECK(cpc_video(&c, &v) == 1, "seq: IDR fed");
    cpc_tick(&c, 22400);
    CHECK(ncmd == 0, "seq: no keyframe request before 2.5 s");
    cpc_tick(&c, 22500);
    CHECK(ncmd == 1 && cmds[0] == CP_CMD_REQUEST_KEYFRAME, "seq: keyframe refresh at 2.5 s");
    c.wait_idr = 1;
    cpc_video(&c, &v);
    cpc_tick(&c, 30000);
    CHECK(ncmd == 1, "seq: only once per session");
}

/* steering wheel phone and voice keys (KEY_MFW_HOOK 53, PTT_ON 50) */
static void test_ctl_call_keys(void)
{
    int i_screen;
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    cp_audio a;

    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    cpc_tick(&c, 1000);
    ev(&c, "DM_ACTIVE_CONTEXT 0 0 0");
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_context(&c, 250);
    ncmd = 0;
    ev(&c, "KP_KEY 4 53 1 1");
    ev(&c, "KP_KEY 4 53 0 1");
    CHECK(ncmd == 0, "keys: phone key without a call does nothing");
    a = acmd(CP_AUDIO_INCOMING_CALL);
    cpc_audio(&c, &a);
    i_screen = nscreen;
    ev(&c, "KP_KEY 4 53 1 1");
    ev(&c, "KP_KEY 4 53 0 1");
    CHECK(ncmd == 1 && cmds[0] == CP_CMD_PHONE_ANSWER, "keys: phone key while ringing -> answer");
    ev(&c, "DM_ACTIVE_CONTEXT 7 0 0"); /* the HMI opened its phone screen */
    CHECK(nscreen == i_screen + 1 && screens[i_screen] == 250 && c.return_ctx == 0,
          "keys: the HMI's phone screen -> straight back to CarPlay, return context kept");
    cpc_context(&c, 250);
    a = acmd(CP_AUDIO_CALL_START);
    cpc_audio(&c, &a);
    ev(&c, "KP_KEY 4 53 1 1");
    CHECK(ncmd == 2 && cmds[1] == CP_CMD_PHONE_HANGUP, "keys: phone key in a call -> hang up");
    ev(&c, "KP_KEY 4 53 0 1");
    a = acmd(CP_AUDIO_CALL_STOP);
    cpc_audio(&c, &a);
    /* voice key: held = Siri down, release = up; short press: the car's own */
    ncmd = 0;
    ev(&c, "KP_KEY 4 50 1 1");
    ev(&c, "KP_KEY 4 50 0 1");
    CHECK(ncmd == 0, "keys: short voice press stays the car's voice control");
    ev(&c, "KP_KEY 4 50 1 1");
    ev(&c, "KP_KEY 4 50 3 1");
    ev(&c, "KP_KEY 4 50 4 1");
    ev(&c, "KP_KEY 4 50 0 1");
    CHECK(ncmd == 2 && cmds[0] == CP_CMD_SIRI_DOWN && cmds[1] == CP_CMD_SIRI_UP, "keys: voice held -> Siri down, up");

    /* music falls back from io-media (20) to ANN2 (112) while playing */
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    reset_out();
    cpc_set_label(&c, CPC_MEDIA, 112);
    CHECK(hook_has("AM_REL 20") && hook_has("AM_REQ 112") && c.labels[CPC_MEDIA] == 112,
          "label move: media 20 released, 112 asked for");
    ev(&c, "AM_START 112 1");
    CHECK(audible_state[CPC_MEDIA], "label move: audible again once 112 starts");
    cpc_tick(&c, 9000);
    CHECK(c.visible, "keys: voice and phone keys never hide CarPlay");
}

/* microphone: on for Siri, calls and StartRecordMic, in the dongle's format,
 * with the car's mic channel (label 113) held meanwhile */
static void test_ctl_mic(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, NULL, o_mic};
    cp_audio a;

    reset_out();
    mic_on = mic_calls = 0;
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_hook_up(&c, 1);
    a = acmd(CP_AUDIO_SIRI_START);
    cpc_audio(&c, &a);
    CHECK(!mic_on && mic_calls == 0, "mic: nothing without a phone");
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    a = acmd(CP_AUDIO_INPUT_CONFIG);
    a.decode_type = 5;
    cpc_audio(&c, &a);
    a = acmd(CP_AUDIO_SIRI_START);
    cpc_audio(&c, &a);
    CHECK(mic_on && mic_rate == 16000 && mic_dt == 5, "mic: Siri -> 16 kHz, decode type 5");
    CHECK(hook_has("AM_REQ 113"), "mic: car mic channel 113 requested");
    a = acmd(CP_AUDIO_SIRI_STOP);
    cpc_audio(&c, &a);
    CHECK(!mic_on && hook_has("AM_REL 113"), "mic: Siri over -> off, 113 released");

    /* a call placed by Siri: CALL_START comes before SIRI_STOP */
    reset_out();
    a = acmd(CP_AUDIO_SIRI_START);
    cpc_audio(&c, &a);
    a = acmd(CP_AUDIO_CALL_START);
    cpc_audio(&c, &a);
    a = acmd(CP_AUDIO_SIRI_STOP);
    cpc_audio(&c, &a);
    CHECK(mic_on && hook_count("AM_REQ 113") == 1 && !hook_has("AM_REL 113"),
          "mic: Siri -> call keeps the mic, 113 asked once");
    /* 8 kHz on request (Android Auto calls), mic restarted */
    mic_calls = 0;
    a = acmd(CP_AUDIO_INPUT_CONFIG);
    a.decode_type = 3;
    cpc_audio(&c, &a);
    CHECK(mic_on && mic_rate == 8000 && mic_dt == 3 && mic_calls == 1, "mic: INPUT_CONFIG 8 kHz -> restarted");
    a = acmd(CP_AUDIO_INPUT_CONFIG);
    a.decode_type = 4; /* 48 kHz stereo: not a mic format */
    cpc_audio(&c, &a);
    CHECK(mic_rate == 8000 && mic_calls == 1, "mic: unusable INPUT_CONFIG ignored");
    a = acmd(CP_AUDIO_CALL_STOP);
    cpc_audio(&c, &a);
    cpc_audio(&c, &a); /* PHONECALL_STOP repeats */
    CHECK(!mic_on && hook_count("AM_REL 113") == 1, "mic: call over -> off once");

    /* StartRecordMic / StopRecordMic commands from the dongle */
    cpc_command(&c, CP_CMD_START_RECORD_MIC);
    CHECK(mic_on, "mic: StartRecordMic -> on");
    cpc_command(&c, CP_CMD_STOP_RECORD_MIC);
    CHECK(!mic_on, "mic: StopRecordMic -> off");

    /* hook reconnect while recording: 113 asked again; phone gone: off */
    a = acmd(CP_AUDIO_CALL_START);
    cpc_audio(&c, &a);
    reset_out();
    cpc_hook_up(&c, 0);
    cpc_hook_up(&c, 1);
    CHECK(hook_has("AM_REQ 113"), "mic: 113 asked again after a hook reconnect");
    cpc_phone(&c, 0, 0);
    CHECK(!mic_on && hook_has("AM_REL 113"), "mic: phone gone -> off, 113 released");
}

/* run 22: the voice key also starts the car's own voice control, which takes
 * 112/113 and stops both ~2.5 s later while Siri still talks: both asked
 * again, Siri's voice audible again. Media taken by the car (MEDIA key) is
 * NOT taken back. */
static void test_ctl_siri_car_voice(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, NULL, o_mic};
    cp_audio a;
    int16_t v[320];
    uint32_t t = 1000;
    int i;

    fill(v, 320);
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_hook_up(&c, 1);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_tick(&c, t);
    a = acmd(CP_AUDIO_SIRI_START);
    cpc_audio(&c, &a);
    ev(&c, "AM_FADEDIN 112 1"); /* the car's voice control already had 112 */
    CHECK(audible_state[CPC_SIRI], "siri/car voice: Siri audible on the shared 112");
    reset_out();
    audible_state[CPC_SIRI] = 1;
    ev(&c, "AM_STOP 113 1");
    ev(&c, "AM_STOP 112 1"); /* the car's voice control gives up */
    CHECK(!audible_state[CPC_SIRI] && !hook_has("AM_REQ 112"), "siri/car voice: stopped -> not audible, not asked at once");
    for (i = 0; i < 5; i++)
        cpc_tick(&c, t += 100);
    CHECK(hook_count("AM_REQ 112") == 1 && hook_count("AM_REQ 113") == 1, "siri/car voice: 112 and 113 asked again after 300 ms");
    ev(&c, "AM_START 112 1");
    CHECK(hook_has("AM_FADE 112") && audible_state[CPC_SIRI], "siri/car voice: granted again -> faded in, audible");
    a = apcm(5, 1, v, sizeof(v));
    cpc_audio(&c, &a);
    CHECK(pcm_frames[CPC_SIRI] == 320, "siri/car voice: Siri's answer played");
    /* the car keeps stopping it: asked at most 5 times */
    for (i = 0; i < 8; i++) {
        ev(&c, "AM_STOP 112 1");
        cpc_tick(&c, t += 400);
    }
    CHECK(hook_count("AM_REQ 112") == 5, "siri/car voice: asked again at most 5 times");
    a = acmd(CP_AUDIO_SIRI_STOP);
    cpc_audio(&c, &a);
    reset_out();
    ev(&c, "AM_STOP 112 1");
    cpc_tick(&c, t += 1000);
    CHECK(!hook_has("AM_REQ 112") && !hook_has("AM_REQ 113"), "siri/car voice: after SIRI_STOP nothing asked again");

    /* music: the car's MEDIA key takes label 20 -> CarPlay does not take it back */
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    ev(&c, "AM_START 20 1");
    reset_out();
    ev(&c, "AM_STOP 20 1");
    cpc_tick(&c, t += 1000);
    CHECK(!hook_has("AM_REQ 20"), "siri/car voice: media stopped by the car stays stopped (MEDIA key)");
}

/* ride mode, keys.takeover: KEYS 1/0 to the hook with the phone; voice
 * press = Siri at once, PHONE without a call / MEDIA = the CarPlay screen */
static void test_ctl_keys_owned(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    cpc_set_keys_owned(&c, 1);
    CHECK(!hook_has("KEYS 1 250 1"), "keys owned: nothing to the hook without a phone");
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    CHECK(hook_has("KEYS 1 250 1"), "keys owned: phone connected -> KEYS 1 (own context 250, phone)");
    cpc_context(&c, 250); /* CarPlay shown (the HMI confirms), then the car's screen */
    cpc_context(&c, 0);
    nscreen = 0;
    ncmd = 0;
    ev(&c, "KP_KEY 4 50 1 1");
    CHECK(ncmd == 1 && cmds[0] == CP_CMD_SIRI_DOWN, "keys owned: voice press -> Siri at once");
    ev(&c, "KP_KEY 4 50 0 1");
    CHECK(ncmd == 2 && cmds[1] == CP_CMD_SIRI_UP, "keys owned: voice release -> button up");
    ev(&c, "KP_KEY 1 1 1 1");
    CHECK(nscreen >= 1 && screens[nscreen - 1] == 250, "keys owned: MEDIA -> the CarPlay screen");
    ev(&c, "KP_KEY 1 1 0 1");
    cpc_context(&c, 250);
    cpc_context(&c, 0);
    nscreen = 0;
    ev(&c, "KP_KEY 4 53 1 1");
    CHECK(nscreen >= 1 && screens[nscreen - 1] == 250, "keys owned: PHONE without a call -> the CarPlay screen");
    ev(&c, "KP_KEY 4 53 0 1");
    reset_out();
    cpc_phone(&c, 0, 0);
    CHECK(hook_has("KEYS 0 250 0"), "keys owned: phone gone -> KEYS 0");
    /* not owned: the old behaviour (held voice = Siri) */
    reset_out();
    cpc_set_keys_owned(&c, 0);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    ncmd = 0;
    ev(&c, "KP_KEY 4 50 1 1");
    CHECK(ncmd == 0 && !hook_has("KEYS 1 250 1"), "keys not owned: a voice press stays the car's");
    CHECK(hook_has("KEYS 0 250 1"), "keys not owned: the hook still hears of the phone (hidden screen protected)");
}

/* the car's day/night design -> CarPlay night mode (dongle commands 16/17);
 * a shorter MENU wait */
static void test_ctl_night(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    ev(&c, "VS_NIGHT 1 1");
    CHECK(c.night == 1 && ncmd == 0, "night: known before the phone, nothing sent yet");
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    CHECK(ncmd >= 1 && cmds[0] == CP_CMD_NIGHT_ON, "night: phone connects -> NIGHT_ON first");
    ncmd = 0;
    ev(&c, "VS_NIGHT 1 1");
    CHECK(ncmd == 0, "night: same state again -> nothing sent");
    ev(&c, "VS_NIGHT 0 1");
    CHECK(ncmd == 1 && cmds[0] == CP_CMD_NIGHT_OFF && c.night == 0, "night: lights off -> NIGHT_OFF");
    cpc_phone(&c, 0, 0);
    ncmd = 0;
    ev(&c, "VS_NIGHT 1 1");
    CHECK(ncmd == 0, "night: no phone -> nothing sent");

    /* MENU wait from c.leave_ms (carplayd -w) */
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    c.leave_ms = 1000;
    cpc_hook_up(&c, 1);
    ev(&c, "DM_ACTIVE_CONTEXT 0 0 0");
    cpc_tick(&c, 1000);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_context(&c, 250);
    nscreen = 0;
    ev(&c, "KP_KEY 1 78 1 0");
    ev(&c, "KP_KEY 1 78 0 0");
    cpc_tick(&c, 1900);
    CHECK(nscreen == 0, "MENU wait 1 s: no switch after 0.9 s");
    cpc_tick(&c, 2100);
    CHECK(nscreen == 1 && screens[0] == 0, "MENU wait 1 s: back to the car screen after 1 s");
}

/* pause: the phone's fade-out after MEDIA_STOP plays to its end (laptop
 * test 2026-11-03: MEDIA_STOP, 1.5 s of music, OUTPUT_STOP) */
static void test_ctl_media_tail(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    static int16_t music[480 * 2];
    cp_audio a;
    unsigned long before;
    int i;
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    cpc_tick(&c, 1000);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    ev(&c, "AM_START 20 1");
    a = apcm(4, 1, music, sizeof(music));
    cpc_audio(&c, &a);
    CHECK(c.audible[CPC_MEDIA] && c.pcm_frames == 480, "tail: music plays");
    reset_out();
    a = acmd(CP_AUDIO_MEDIA_STOP);
    cpc_audio(&c, &a);
    CHECK(!hook_has("AM_REL 20") && c.audible[CPC_MEDIA], "tail: MEDIA_STOP keeps the channel for the fade-out");
    before = c.pcm_frames;
    for (i = 1; i <= 15; i++) { /* 1.5 s of fade-out, every 100 ms */
        cpc_tick(&c, 1000 + 100 * (uint32_t)i);
        a = apcm(4, 1, music, sizeof(music));
        cpc_audio(&c, &a);
    }
    CHECK(c.pcm_frames == before + 15 * 480 && c.pcm_dropped == 0, "tail: the 1.5 s fade-out is played, nothing dropped");
    a = acmd(CP_AUDIO_OUTPUT_STOP);
    a.decode_type = 4;
    cpc_audio(&c, &a);
    CHECK(hook_has("AM_REL 20") && !c.audible[CPC_MEDIA], "tail: OUTPUT_STOP ends it, music channel released");

    /* no OUTPUT_STOP: released 1 s after the last music */
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    ev(&c, "AM_START 20 1");
    reset_out();
    a = acmd(CP_AUDIO_MEDIA_STOP);
    cpc_audio(&c, &a);
    cpc_tick(&c, 3400);
    CHECK(!hook_has("AM_REL 20"), "tail: still open 0.9 s after the last music (WiFi pauses)");
    cpc_tick(&c, 3600);
    CHECK(hook_has("AM_REL 20"), "tail: released 1 s after the last music");

    /* play again during the fade-out: the channel just stays */
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    ev(&c, "AM_START 20 1");
    a = acmd(CP_AUDIO_MEDIA_STOP);
    cpc_audio(&c, &a);
    reset_out();
    a = acmd(CP_AUDIO_MEDIA_START);
    cpc_audio(&c, &a);
    cpc_tick(&c, 5000);
    CHECK(!hook_has("AM_REL 20") && c.audible[CPC_MEDIA] && !c.media_tail, "tail: MEDIA_START during the fade-out keeps playing");
}

/* owner: holding > after MENU must ALWAYS bring CarPlay back - whatever state
 * the screen switching is in; it never hides CarPlay */
static void test_ctl_hold_always(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    uint32_t t = 1000;
    int round, i;
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    c.leave_ms = 1000;
    cpc_hook_up(&c, 1);
    ev(&c, "DM_ACTIVE_CONTEXT 0 0 0");
    cpc_tick(&c, t);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_context(&c, 250);
#define HOLD_RIGHT()                                                                                                \
    do {                                                                                                         \
        ev(&c, "KP_KEY 4 36 1 1");                                                                               \
        t += 2100;                                                                                               \
        cpc_tick(&c, t);                                                                                         \
        ev(&c, "KP_KEY 4 36 0 1");                                                                               \
    } while (0)

    /* 5 rounds: MENU, the fallback switches to the car (1 s), hold > */
    for (round = 0; round < 5; round++) {
        ev(&c, "KP_KEY 1 78 1 1");
        ev(&c, "KP_KEY 1 78 0 1");
        t += 1100;
        cpc_tick(&c, t);
        cpc_context(&c, 0);
        nscreen = 0;
        HOLD_RIGHT();
        CHECK(nscreen == 1 && screens[0] == 250, "hold>: after MENU -> CarPlay (each of 5 rounds)");
        cpc_context(&c, 250);
    }
    /* the HMI went somewhere else itself (its own menu, context 7) */
    ev(&c, "DM_ACTIVE_CONTEXT 7 0 0");
    nscreen = 0;
    HOLD_RIGHT();
    CHECK(nscreen == 1 && screens[0] == 250, "hold>: from the HMI's context 7 -> CarPlay");
    cpc_context(&c, 250);
    /* a switch to the car still pending (not confirmed): ours wins */
    cpc_show(&c, 0);
    nscreen = 0;
    HOLD_RIGHT();
    CHECK(nscreen == 1 && screens[0] == 250 && c.pending_ctx == 250, "hold>: while a switch to the car is pending -> CarPlay");
    cpc_context(&c, 250);
    /* the display says ours but our picture is not up (a failed window): switched again */
    c.visible = 0;
    nscreen = 0;
    HOLD_RIGHT();
    CHECK(nscreen == 1 && screens[0] == 250, "hold>: display ours but not shown -> switched again");
    cpc_context(&c, 250);
    /* the car's own long-press state (3) instead of the 2 s timer */
    ev(&c, "DM_ACTIVE_CONTEXT 0 0 0");
    nscreen = 0;
    ev(&c, "KP_KEY 4 36 1 1");
    ev(&c, "KP_KEY 4 36 3 1");
    ev(&c, "KP_KEY 4 36 0 1");
    CHECK(nscreen == 1 && screens[0] == 250, "hold>: the car's long press (state 3) -> CarPlay");
    cpc_context(&c, 250);
    /* never hides it: 3 holds while CarPlay shows */
    for (i = 0; i < 3; i++)
        HOLD_RIGHT();
    CHECK(c.visible && c.active_ctx == 250 && c.pending_ctx < 0, "hold>: held 3x while shown -> CarPlay stays");
#undef HOLD_RIGHT
}

/* drives 30-59: stale areas -> a fresh keyframe every period while CarPlay is
 * shown and fed; none while hidden, none for Android Auto */
static void test_ctl_idr_period(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    static const uint8_t idr[] = {0, 0, 0, 1, 0x65, 0x88};
    cp_video v;
    int i, n;
    memset(&v, 0, sizeof(v));
    v.data = idr;
    v.data_len = sizeof(idr);
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    cpc_set_idr_period(&c, 10000);
    cpc_tick(&c, 1000);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_show(&c, 1);
    cpc_context(&c, 250);
    CHECK(cpc_video(&c, &v) == 1, "idr period: picture fed");
    ncmd = 0;
    for (i = 0; i <= 300; i++)                         /* 30 s */
        cpc_tick(&c, 2000 + (uint32_t)i * 100);
    for (i = 0, n = 0; i < ncmd; i++)
        n += cmds[i] == CP_CMD_REQUEST_KEYFRAME;
    CHECK(c.idr_periodic >= 2 && c.idr_periodic <= 3 && n >= (int)c.idr_periodic,
          "idr period: a keyframe about every 10 s while shown (+ the start-up refresh)");
    cpc_show(&c, 0);
    cpc_context(&c, 0);
    ncmd = 0;
    for (i = 0; i <= 300; i++)
        cpc_tick(&c, 33000 + (uint32_t)i * 100);
    for (i = 0, n = 0; i < ncmd; i++)
        n += cmds[i] == CP_CMD_REQUEST_KEYFRAME;
    CHECK(n == 0, "idr period: none while the car's screen is shown");
    cpc_phone(&c, 0, 0);
    cpc_phone(&c, 1, CP_PHONE_ANDROID_AUTO);
    cpc_show(&c, 1);
    cpc_context(&c, 250);
    cpc_video(&c, &v);
    ncmd = 0;
    for (i = 0; i <= 300; i++)
        cpc_tick(&c, 64000 + (uint32_t)i * 100);
    for (i = 0, n = 0; i < ncmd; i++)
        n += cmds[i] == CP_CMD_REQUEST_KEYFRAME;
    CHECK(n <= 1, "idr period: none for Android Auto (at most the start-up refresh)");
}

/* the MENU's MirrorLink tile (hook ML_TILE) and the right knob (KEY_DDS 16) */
static void test_ctl_tile_knob(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    int i, n111, n112;
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    ev(&c, "DM_ACTIVE_CONTEXT 0 0 0");
    cpc_tick(&c, 1000);
    /* no phone yet: no switch, but the dongle looks for the phone (drive 59) */
    nscreen = 0;
    ncmd = 0;
    ev(&c, "ML_TILE 1");
    CHECK(nscreen == 0, "tile: no phone -> no switch");
    CHECK(ncmd == 1 && cmds[0] == CP_CMD_WIFI_CONNECT, "tile: no phone -> the dongle scans for it (1002)");
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_context(&c, 250);
    /* the car's screen (MENU), then the tile */
    cpc_show(&c, 0);
    cpc_context(&c, 0);
    nscreen = 0;
    ev(&c, "ML_TILE 2");
    CHECK(nscreen == 1 && screens[0] == 250, "tile: from the car's menu -> CarPlay");
    cpc_context(&c, 250);
    /* pressed again while shown: stays, fresh picture */
    nscreen = 0;
    ncmd = 0;
    ev(&c, "ML_TILE 3");
    CHECK(nscreen == 0 && ncmd == 1 && cmds[0] == CP_CMD_REQUEST_KEYFRAME && c.visible, "tile: while shown -> stays");
    /* knob: turns move CarPlay's focus, press = 104 then 105 */
    ncmd = 0;
    ev(&c, "KP_ENCODER 1 16 1 1");
    ev(&c, "KP_ENCODER 1 16 -1 1");
    ev(&c, "KP_ENCODER 1 16 2 1");
    for (i = 0, n111 = 0, n112 = 0; i < ncmd; i++) {
        n111 += cmds[i] == CP_CMD_KNOB_LEFT;
        n112 += cmds[i] == CP_CMD_KNOB_RIGHT;
    }
    CHECK(ncmd == 4 && n111 == 1 && n112 == 3, "knob: +1, -1, +2 -> right, left, right x2");
    ncmd = 0;
    ev(&c, "KP_ENCODER 1 17 1 1"); /* the volume knob: the car's */
    CHECK(ncmd == 0, "knob: the volume knob is not sent to CarPlay");
    ev(&c, "KP_ENCODER 1 16 50 1");
    CHECK(ncmd == CPC_KNOB_MAX_STEPS, "knob: a huge step count is capped");
    ncmd = 0;
    nscreen = 0;
    ev(&c, "KP_KEY 1 16 1 1");
    ev(&c, "KP_KEY 1 16 0 1");
    CHECK(ncmd == 2 && cmds[0] == CP_CMD_BTN_ENTER && cmds[1] == CP_CMD_BTN_RELEASE, "knob press: 104 then 105");
    CHECK(nscreen == 0 && c.visible && !c.leaving, "knob press: CarPlay stays on screen");
    /* the car's screen: the knob is the car's again */
    cpc_show(&c, 0);
    cpc_context(&c, 0);
    ncmd = 0;
    ev(&c, "KP_ENCODER 1 16 1 1");
    ev(&c, "KP_KEY 1 16 1 1");
    ev(&c, "KP_KEY 1 16 0 1");
    CHECK(ncmd == 0, "knob: nothing to CarPlay while the car's screen shows");
}

/* the rear-view camera (HMI context 3): CarPlay never comes over it, the
 * camera wins a race with our own switch, CarPlay comes back after it only if
 * it was on screen and the HMI went back to its normal screen */
static void test_ctl_camera(void)
{
    cpc c;
    int i, over = 0;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    cpc_set_keys_owned(&c, 1);
    cpc_tick(&c, 1000);
    cpc_context(&c, 0);
    /* 1. reversing out of the parking space when the phone connects */
    cpc_context(&c, 3);
    nscreen = 0;
    cpc_phone(&c, 1, CP_PHONE_CARPLAY); /* auto show */
    ev(&c, "KP_KEY 1 1 1 1");           /* MEDIA */
    ev(&c, "KP_KEY 1 1 0 1");
    ev(&c, "KP_KEY 4 53 1 1");          /* PHONE */
    ev(&c, "KP_KEY 4 53 0 1");
    ev(&c, "ML_TILE");
    for (i = 0; i < 40; i++)
        cpc_tick(&c, 1000 + (uint32_t)i * 100);
    for (i = 0; i < nscreen; i++)
        over |= screens[i] == 250;
    CHECK(!over && !c.visible, "camera: phone connect, MEDIA, PHONE, tile -> no switch over the camera");
    cpc_context(&c, 0); /* camera closed */
    cpc_tick(&c, 5100);
    CHECK(nscreen == 0, "camera: CarPlay waits until the HMI's switch settled");
    cpc_tick(&c, 5600);
    CHECK(nscreen == 1 && screens[0] == 250, "camera: asked for while it was on -> CarPlay after it");
    cpc_context(&c, 250);
    CHECK(c.visible, "camera: CarPlay visible again");
    /* 2. CarPlay on screen, reverse gear: aside, then back */
    nscreen = 0;
    cpc_context(&c, 3);
    CHECK(!c.visible && nscreen == 0, "camera: CarPlay hidden, no switch of ours");
    cpc_context(&c, 0);
    cpc_tick(&c, 6200);
    CHECK(nscreen == 1 && screens[0] == 250, "camera: CarPlay was on screen -> back after the camera");
    cpc_context(&c, 250);
    /* 3. our switch lands after the camera opened: the camera again at once */
    cpc_context(&c, 0);
    nscreen = 0;
    ev(&c, "KP_KEY 1 1 1 1");           /* MEDIA: switch to 250 pending */
    ev(&c, "KP_KEY 1 1 0 1");
    CHECK(nscreen == 1 && screens[0] == 250, "camera: MEDIA asks for CarPlay");
    cpc_context(&c, 3);                 /* reverse gear before ours landed */
    cpc_context(&c, 250);               /* ours landed over the camera */
    CHECK(nscreen == 2 && screens[1] == 3 && !c.visible, "camera: our late switch -> the camera back at once");
    cpc_context(&c, 3);
    cpc_context(&c, 0);
    cpc_tick(&c, 7000);
    CHECK(nscreen == 3 && screens[2] == 250, "camera: after it CarPlay as asked");
    cpc_context(&c, 250);
    /* 4. the camera closed into another screen (the person chose it): CarPlay stays away */
    nscreen = 0;
    cpc_context(&c, 3);
    cpc_context(&c, 1);                 /* the car's navigation map */
    cpc_tick(&c, 8000);
    CHECK(nscreen == 0, "camera: closed to the car's map -> CarPlay stays away");
    /* 5. CarPlay not on screen when reversing: it does not come afterwards */
    cpc_context(&c, 0);
    cpc_context(&c, 3);
    cpc_context(&c, 0);
    cpc_tick(&c, 9000);
    CHECK(nscreen == 0, "camera: CarPlay was not on screen -> not shown afterwards");
    /* 6. leaving CarPlay never goes "back" to the camera */
    CHECK(c.return_ctx == 0, "camera: the screen to go back to is never the camera");
    /* 7. answered call (PHONE) then reverse: no call_return switch over the camera */
    cpc_context(&c, 250);
    nscreen = 0;
    { cp_audio a = acmd(CP_AUDIO_INCOMING_CALL); cpc_audio(&c, &a); }
    ev(&c, "KP_KEY 4 53 1 1");
    ev(&c, "KP_KEY 4 53 0 1");
    cpc_context(&c, 3);
    over = 0;
    for (i = 0; i < nscreen; i++)
        over |= screens[i] == 250;
    CHECK(!over, "camera: answered call + reverse -> no CarPlay over the camera");
    CHECK(c.camera_events == 6, "camera: every opening counted");
}

/* the Phones setting: Android Auto works like CarPlay (screen, keys, names);
 * a phone of a type not allowed is ignored completely */
static void test_ctl_phones(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    CHECK(!strcmp(cpc_phone_name(CP_PHONE_CARPLAY), "CarPlay") && !strcmp(cpc_phone_name(CP_PHONE_ANDROID_AUTO), "Android Auto"),
          "phones: names");
    /* both (default): an Android Auto phone gets the screen and the keys */
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    cpc_set_keys_owned(&c, 1);
    cpc_tick(&c, 1000);
    cpc_context(&c, 0);
    nscreen = 0;
    cpc_phone(&c, 1, CP_PHONE_ANDROID_AUTO);
    CHECK(c.phone && c.phone_type == CP_PHONE_ANDROID_AUTO, "phones both: Android Auto connects");
    CHECK(nscreen == 1 && screens[0] == 250 && hook_has("KEYS 1 250 1"), "phones both: Android Auto shown, keys taken");
    cpc_phone(&c, 0, 0);
    CHECK(!c.phone && hook_has("KEYS 0 250 0"), "phones both: Android Auto gone -> keys back");
    /* CarPlay only: an Android phone is ignored - no screen, no keys */
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    cpc_set_keys_owned(&c, 1);
    cpc_set_phones(&c, CPC_PHONES_CARPLAY);
    cpc_context(&c, 0);
    nscreen = 0;
    cpc_phone(&c, 1, CP_PHONE_ANDROID_AUTO);
    CHECK(!c.phone && c.phone_ignored && nscreen == 0 && !hook_has("KEYS 1 250 1"), "phones carplay: Android Auto ignored");
    cpc_phone(&c, 0, 0);
    CHECK(!c.phone_ignored && !hook_has("KEYS 0 250 0"), "phones carplay: the ignored phone gone - nothing to undo");
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    CHECK(c.phone && c.phone_type == CP_PHONE_CARPLAY && nscreen == 1, "phones carplay: CarPlay works");
    cpc_phone(&c, 0, 0);
    /* Android Auto only: an iPhone is ignored */
    cpc_set_phones(&c, CPC_PHONES_ANDROID);
    nscreen = 0;
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    CHECK(!c.phone && c.phone_ignored && nscreen == 0, "phones android: CarPlay ignored");
    cpc_phone(&c, 0, 0);
    cpc_phone(&c, 1, CP_PHONE_ANDROID_AUTO);
    CHECK(c.phone && c.phone_type == CP_PHONE_ANDROID_AUTO, "phones android: Android Auto works");
    cpc_phone(&c, 0, 0);
    /* other link types of the dongle (HiCar, mirroring) are never shown */
    cpc_set_phones(&c, CPC_PHONES_BOTH);
    cpc_phone(&c, 1, 7);
    CHECK(!c.phone && c.phone_ignored, "phones: other link types ignored");
    cpc_phone(&c, 0, 0);
    /* a bad mask falls back to both */
    cpc_set_phones(&c, 0);
    CHECK(c.phones_allowed == CPC_PHONES_BOTH, "phones: no valid choice -> both");
}

static int cmd_count(uint32_t c)
{
    int i, n = 0;
    for (i = 0; i < ncmd; i++)
        n += cmds[i] == c;
    return n;
}

/* faster start: the phone may connect before the HMI's hook answers; the
 * first screen switch waits for the hook + the settle time */
static void test_ctl_early_start(void)
{
    cpc c;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    c.hook_settle_ms = 5000;
    cpc_tick(&c, 1000);
    nscreen = 0;
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);              /* the HMI is still starting */
    CHECK(nscreen == 0 && c.show_pending, "early: phone before the hook -> not shown yet");
    cpc_tick(&c, 3000);
    cpc_hook_up(&c, 1);                              /* the hook answers at 3 s */
    cpc_tick(&c, 7900);
    CHECK(nscreen == 0, "early: hook up, the HMI's start-up switches not over yet (5 s)");
    cpc_tick(&c, 8000);
    CHECK(nscreen == 1 && screens[0] == 250 && !c.show_pending, "early: shown 5 s after the hook answered");
    cpc_context(&c, 250);
    /* the phone after the settle time: at once, as before */
    cpc_phone(&c, 0, 0);
    cpc_context(&c, 0);
    nscreen = 0;
    cpc_tick(&c, 20000);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    CHECK(nscreen == 1 && screens[0] == 250, "early: later connections shown at once");
    /* gone before the HMI was up: nothing shown later */
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    c.hook_settle_ms = 5000;
    cpc_tick(&c, 1000);
    nscreen = 0;
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_phone(&c, 0, 0);
    cpc_hook_up(&c, 1);
    cpc_tick(&c, 9000);
    CHECK(nscreen == 0 && !c.show_pending, "early: phone gone before the HMI was up -> nothing shown");
    /* reversing when the phone connects: never over the camera */
    cpc_context(&c, 3);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_tick(&c, 20000);
    CHECK(nscreen == 0, "early: camera on when it is due -> waits for the camera");
    cpc_context(&c, 0);
    cpc_tick(&c, 20600);
    CHECK(nscreen == 1 && screens[0] == 250, "early: after the camera");
    /* start on the car's screen (-j 0): never shown by itself */
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    c.auto_show = 0;
    cpc_hook_up(&c, 1);
    cpc_tick(&c, 30000);
    nscreen = 0;
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_tick(&c, 40000);
    CHECK(nscreen == 0 && !c.show_pending, "start on the car's screen: the phone connects, not shown");
}

/* the phone's music as a car source: radio -> paused; a traffic announcement
 * -> paused and played again; track keys only for the phone's music */
static void test_ctl_native_music(void)
{
    cpc c;
    cp_audio a;
    cpc_out o = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    reset_out();
    cpc_init(&c, &o, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&c, 1);
    cpc_tick(&c, 1000);
    cpc_phone(&c, 1, CP_PHONE_CARPLAY);
    cpc_context(&c, 250);
    a = acmd(CP_AUDIO_MEDIA_START); cpc_audio(&c, &a);
    ev(&c, "AM_START 20");
    CHECK(c.requested[CPC_MEDIA] && c.audible[CPC_MEDIA], "music: the phone's music plays");
    /* 1. the person picks the radio: the car stops our label */
    ncmd = 0;
    ev(&c, "AM_STOP 20 1");
    cpc_tick(&c, 2400);
    CHECK(cmd_count(CP_CMD_PAUSE) == 0, "music: radio -> not paused at once (1.5 s)");
    cpc_tick(&c, 2600);
    CHECK(cmd_count(CP_CMD_PAUSE) == 1 && c.car_took && !c.car_hold, "music: radio -> the phone paused");
    a = acmd(CP_AUDIO_MEDIA_STOP); cpc_audio(&c, &a);
    CHECK(!c.requested[CPC_MEDIA] && hook_has("AM_REL 20"), "music: radio -> our label given up as before");
    cpc_tick(&c, 10000);
    CHECK(cmd_count(CP_CMD_PLAY) == 0, "music: radio -> never played again by itself");
    /* track keys now go to the car's source (CarPlay not shown) */
    cpc_context(&c, 0);
    ncmd = 0;
    ev(&c, "KP_KEY 4 46 1 1");
    CHECK(cmd_count(CP_CMD_NEXT) == 0, "track keys: the car's source plays, CarPlay hidden -> not for the phone");
    /* the person plays again in CarPlay */
    a = acmd(CP_AUDIO_MEDIA_START); cpc_audio(&c, &a);
    ev(&c, "AM_START 20");
    CHECK(!c.car_took && c.audible[CPC_MEDIA], "music: played again from the phone -> ours again");
    ncmd = 0;
    ev(&c, "KP_KEY 4 46 1 1");
    CHECK(cmd_count(CP_CMD_NEXT) == 1, "track keys: the phone's music plays -> next track to the phone");
    /* 2. an interruption (traffic announcement): AM_PAUSE, back after 20 s */
    ncmd = 0;
    reset_out();
    cpc_tick(&c, 11000);
    ev(&c, "AM_PAUSE 20 1");
    CHECK(!c.audible[CPC_MEDIA], "music: interrupted -> not audible");
    cpc_tick(&c, 15900);
    CHECK(cmd_count(CP_CMD_PAUSE) == 0, "music: a short interruption (< 5 s) -> the phone not paused");
    cpc_tick(&c, 16100);
    CHECK(cmd_count(CP_CMD_PAUSE) == 1 && c.car_hold, "music: a long interruption -> the phone paused");
    a = acmd(CP_AUDIO_MEDIA_STOP); cpc_audio(&c, &a);
    cpc_tick(&c, 20000);    /* (the fade-out tail ends) */
    a = acmd(CP_AUDIO_OUTPUT_STOP); cpc_audio(&c, &a);
    CHECK(c.requested[CPC_MEDIA] && !hook_has("AM_REL 20"), "music: interrupted -> our label kept for its return");
    ncmd = 0;
    ev(&c, "KP_KEY 4 47 1 1");
    CHECK(cmd_count(CP_CMD_PREV) == 1, "track keys: during the interruption -> still the phone's");
    ev(&c, "AM_FADEDIN 20");
    CHECK(cmd_count(CP_CMD_PLAY) == 1 && !c.car_hold && c.audible[CPC_MEDIA], "music: the car gives it back -> the phone plays again");
    a = acmd(CP_AUDIO_MEDIA_START); cpc_audio(&c, &a);
    /* 3. a short interruption: back before 5 s -> nothing sent */
    ncmd = 0;
    cpc_tick(&c, 30000);
    ev(&c, "AM_PAUSE 20 1");
    cpc_tick(&c, 32000);
    ev(&c, "AM_START 20");
    cpc_tick(&c, 40000);
    CHECK(ncmd == 0 || (cmd_count(CP_CMD_PAUSE) == 0 && cmd_count(CP_CMD_PLAY) == 0),
          "music: back within 5 s -> the phone neither paused nor played");
    /* 4. interrupted, then the car chooses another source: label released */
    reset_out();
    cpc_tick(&c, 41000);
    ev(&c, "AM_PAUSE 20 1");
    cpc_tick(&c, 47000);
    a = acmd(CP_AUDIO_MEDIA_STOP); cpc_audio(&c, &a);
    cpc_tick(&c, 50000);
    a = acmd(CP_AUDIO_OUTPUT_STOP); cpc_audio(&c, &a);
    ev(&c, "AM_STOP 20 1");
    CHECK(!c.car_hold && c.car_took && hook_has("AM_REL 20"), "music: interrupted, then another source -> label released");
    /* 5. Siri: the car pauses our music for the voice, the phone stops it itself */
    cpc_tick(&c, 60000);
    a = acmd(CP_AUDIO_MEDIA_START); cpc_audio(&c, &a);
    ev(&c, "AM_START 20");
    ncmd = 0;
    ev(&c, "AM_PAUSE 20 1");
    a = acmd(CP_AUDIO_MEDIA_STOP); cpc_audio(&c, &a);
    a = acmd(CP_AUDIO_OUTPUT_STOP); cpc_audio(&c, &a);
    cpc_tick(&c, 70000);
    CHECK(cmd_count(CP_CMD_PAUSE) == 0, "music: Siri (the phone stopped the music itself) -> nothing sent");
}

int main(void)
{
    test_ctl_idr_period();
    test_ctl_ml();
    test_ctl_direct();
    test_ctl_sequences();
    test_ctl_own();
    test_ctl_mic();
    test_ctl_call_keys();
    test_ctl_night();
    test_ctl_media_tail();
    test_ctl_hold_always();
    test_ctl_tile_knob();
    test_ctl_camera();
    test_ctl_phones();
    test_ctl_early_start();
    test_ctl_native_music();
    test_ctl_siri_car_voice();
    test_ctl_keys_owned();
    test_pcm();
    printf("test_ctl: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
