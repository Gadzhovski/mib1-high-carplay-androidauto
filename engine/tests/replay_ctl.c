/*
 * replay_ctl - a real dongle session (cpcapture's raw_in.bin) through
 * cp_session and the controller (carplay_ctl) in the car's mode, with the
 * real timing: the clock is the music itself (48 kHz stereo frames received
 * on audio_type 1; during a call or Siri without music, their voice), so the controller's timers (navigation warm-up, restart
 * guard, media fade-out) see what they would see in the car. The HMI answers
 * every audio request at once (AM_REQ -> AM_START, AM_FADE -> AM_FADEDIN).
 * Prints every channel request/release with its time and, per stream, the
 * frames played. Fails (exit 1) if a label is not released as often as it
 * was requested, or if any 48 kHz main-channel audio (music) was dropped.
 *
 *   replay_ctl raw_in.bin
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "carplay_ctl.h"
#include "cp_session.h"

static cpc g_c;
static double g_now_ms;          /* the music clock */
static char g_q[16][64];         /* the HMI's answers, given after each message */
static int g_nq;
static unsigned long g_played[CPC_STREAMS], g_volume_msgs, g_music_in;
static int g_req[256], g_rel[256];

static void o_hook(void *u, const char *line)
{
    int label;
    (void)u;
    printf("%8.2f s  -> %s\n", g_now_ms / 1000.0, line);
    if (sscanf(line, "AM_REL %d", &label) == 1 && label >= 0 && label < 256)
        g_rel[label]++;
    if (sscanf(line, "AM_REQ %d", &label) == 1 && label >= 0 && label < 256)
        g_req[label]++;
    if (sscanf(line, "AM_REQ %d", &label) == 1 && g_nq < 16)
        snprintf(g_q[g_nq++], sizeof(g_q[0]), "EV AM_START %d 1\n", label);
    else if (sscanf(line, "AM_FADE %d", &label) == 1 && g_nq < 16)
        snprintf(g_q[g_nq++], sizeof(g_q[0]), "EV AM_FADEDIN %d 1\n", label);
}

static void o_pcm(void *u, int s, const int16_t *pcm, size_t frames, const cp_audio_fmt *f)
{
    (void)u;
    (void)pcm;
    (void)f;
    g_played[s] += frames;
}

static void o_cmd(void *u, uint32_t cmd) { (void)u; (void)cmd; }
static void o_touch(void *u, uint32_t a, uint32_t x, uint32_t y) { (void)u; (void)a; (void)x; (void)y; }
static void o_show(void *u, int on) { (void)u; (void)on; }
static void o_state(void *u, int s, int on) { (void)u; (void)s; (void)on; }
static void o_log(void *u, const char *l)
{
    (void)u;
    if (strstr(l, "audio") || strstr(l, "phone"))
        printf("%8.2f s  ctl: %s\n", g_now_ms / 1000.0, l);
}
static void o_screen(void *u, int ctx) { (void)u; cpc_context(&g_c, ctx); }
static void o_mic(void *u, int on, unsigned rate, uint32_t dt) { (void)u; (void)on; (void)rate; (void)dt; }

static void answers(void)
{
    while (g_nq) {
        char q[16][64];
        int i, n = g_nq;
        memcpy(q, g_q, sizeof(q));
        g_nq = 0;
        for (i = 0; i < n; i++)
            cpc_hook_bytes(&g_c, q[i], strlen(q[i]));
    }
}

static void cb_audio(void *u, const cp_audio *a)
{
    static int music_since_voice;
    cp_audio_fmt f;
    (void)u;
    if (a->kind == CP_AUDIO_KIND_PCM && a->audio_type == 1 && a->decode_type == 4 &&
        cp_audio_format(a->decode_type, &f) == CP_OK) {
        g_now_ms += (double)a->pcm_bytes / 4.0 / 48.0;
        g_music_in += a->pcm_bytes / 4;
        music_since_voice = 1;
    } else if (a->kind == CP_AUDIO_KIND_PCM && a->audio_type == 1 && cp_audio_format(a->decode_type, &f) == CP_OK &&
               f.channels == 1 && f.rate <= 16000) {
        /* a call or Siri without music: their voice is the clock */
        if (!music_since_voice)
            g_now_ms += (double)a->pcm_bytes / 2.0 / (f.rate / 1000.0);
        music_since_voice = 0;
    }
    if (a->kind == CP_AUDIO_KIND_VOLUME)
        g_volume_msgs++;
    cpc_tick(&g_c, (uint32_t)g_now_ms);
    cpc_audio(&g_c, a);
    answers();
}

static void cb_video(void *u, const cp_video *v) { (void)u; cpc_video(&g_c, v); }
static void cb_plugged(void *u, uint32_t t) { (void)u; cpc_phone(&g_c, 1, t); answers(); }
static void cb_unplugged(void *u) { (void)u; cpc_phone(&g_c, 0, 0); answers(); }

static int no_write(void *ctx, const uint8_t *b, size_t n) { (void)ctx; (void)b; (void)n; return 0; }

int main(int argc, char **argv)
{
    static const char *names[CPC_STREAMS] = {"media", "nav", "call", "siri", "alert"};
    cpc_out out = {NULL, o_hook, o_touch, o_cmd, o_show, o_pcm, o_state, o_log, o_screen, o_mic};
    cp_session s;
    cp_callbacks cb;
    FILE *f;
    static uint8_t buf[65536];
    size_t n;
    int i;

    if (argc != 2 || !(f = fopen(argv[1], "rb"))) {
        fprintf(stderr, "usage: replay_ctl raw_in.bin\n");
        return 2;
    }
    cpc_init(&g_c, &out, 800, 480, CPC_AUDIO_DIRECT);
    cpc_set_screen(&g_c, CPC_SCREEN_OWN, 250);
    cpc_hook_up(&g_c, 1);
    cpc_hook_bytes(&g_c, "EV DM_ACTIVE_CONTEXT 0 0 0\n", 27);
    memset(&cb, 0, sizeof(cb));
    cb.on_audio = cb_audio;
    cb.on_video = cb_video;
    cb.on_plugged = cb_plugged;
    cb.on_unplugged = cb_unplugged;
    cp_session_init(&s, no_write, NULL, &cb);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        cp_session_feed(&s, buf, n);
    fclose(f);
    cpc_tick(&g_c, (uint32_t)g_now_ms + 5000);
    cpc_phone(&g_c, 0, 0); /* the recording ends: the phone goes, as when carplayd stops */
    answers();
    printf("music clock %.1f s, %lu volume messages\n", g_now_ms / 1000.0, g_volume_msgs);
    for (i = 0; i < CPC_STREAMS; i++)
        printf("REPLAY %-6s played %lu frames\n", names[i], g_played[i]);
    printf("REPLAY dropped %lu frames in all\n", g_c.pcm_dropped);
    cp_session_free(&s);
    {
        int fails = 0;
        unsigned long lost = g_music_in - g_played[CPC_MEDIA] - g_played[CPC_ALERT];
        for (i = 0; i < 256; i++)
            if (g_req[i] != g_rel[i]) {
                printf("FAIL label %d requested %d times, released %d times\n", i, g_req[i], g_rel[i]);
                fails++;
            }
        if (lost) {
            printf("FAIL %lu frames of 48 kHz main-channel audio (music) not played\n", lost);
            fails++;
        }
        printf("replay_ctl: %d failure(s)\n", fails);
        return fails ? 1 : 0;
    }
}
