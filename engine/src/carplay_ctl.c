/* carplay_ctl.c - see carplay_ctl.h */
#include "carplay_ctl.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* MirrorLink audio connection types (org.dsi.ifc.mirrorlink.Constants) */
enum { ML_ENT = 0, ML_PHONE = 1, ML_NAV = 2, ML_ANN = 3, ML_VOICE = 4 };

static const char *const stream_names[CPC_STREAMS] = {"media", "nav", "call", "siri", "alert"};

#define CPC_IDR_REFRESH_MS 2500   /* second keyframe after the first one of a session */
#define CPC_NAV_WARMUP_MS 250     /* near-silent noise at the start of a nav prompt is dropped */
#define CPC_REREQ_MS 300          /* a label the car stopped while still needed: asked again after this */
#define CPC_REREQ_MAX 5
#define CPC_RESTART_GUARD_MS 3000 /* PCM this soon after a stop does not restart the stream */
#define CPC_CTX_CAMERA 3          /* the HMI's rear-view camera context (HMI + displayable 17) */
#define CPC_AFTER_CAMERA_MS 500   /* camera closed: CarPlay again once the HMI's switch has settled */
#define CPC_MEDIA_STOP_PAUSE_MS 1500  /* the car switched source (AM_STOP): pause the phone after */
#define CPC_MEDIA_HOLD_PAUSE_MS 5000  /* the car interrupted the music (AM_PAUSE): pause after */
#define CPC_LEAVE_WAIT_MS 3000    /* car key: time the HMI gets to switch away before we do (c->leave_ms) */
/* pause: MEDIA_STOP comes first, then ~1.5 s of the phone's fade-out, then
 * OUTPUT_STOP (laptop test 2026-11-03); the channel stays until then, until
 * no music for CPC_TAIL_GAP_MS, or CPC_TAIL_MAX_MS at most */
#define CPC_TAIL_GAP_MS 1000 /* WiFi can pause the stream for a few hundred ms */
#define CPC_TAIL_MAX_MS 3000
/* navigation: the last speech arrives ~0.1 s before NAVI_STOP (laptop test
 * 2026-11-03) and switching the output off empties its queue: the channel
 * stays this long after NAVI_STOP/COMPLETE (only silence follows) */
#define CPC_NAV_TAIL_MS 500

/* RCC labels for CPC_AUDIO_DIRECT (org.dsi.ifc.audio.Constants CL_*). Run 7:
 * 117 (nav voice) is audible on nvaudio ANN1, 112 (voice control) on ANN2;
 * 104 on ANN1 and 20 on MPL1 were not (still being tested) */
static const int default_labels[CPC_STREAMS] = {
    20,  /* CL_ENT_AMP_MEDIA_MFP */
    117, /* CL_ANN_AMP_TTS_NAV */
    112, /* calls like Siri until CL_ANN_AMP_HFP_VOICE (104) is proven */
    112, /* CL_ANN_AMP_TTS_SDS */
    117, /* alerts like navigation */
};

const char *cpc_stream_name(int s)
{
    return s >= 0 && s < CPC_STREAMS ? stream_names[s] : "?";
}

int cpc_ml_type(int s)
{
    switch (s) {
    case CPC_MEDIA: return ML_ENT;
    case CPC_NAV: return ML_NAV;
    case CPC_CALL: return ML_PHONE;
    case CPC_SIRI: return ML_VOICE;
    default: return ML_ANN;
    }
}

static void logf_(cpc *c, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    if (!c->out.log)
        return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    c->out.log(c->out.user, buf);
}

static void hook(cpc *c, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    logf_(c, "-> hook %s", buf);
    if (c->hook_up && c->out.hook_send)
        c->out.hook_send(c->out.user, buf);
}

void cpc_init(cpc *c, const cpc_out *out, int screen_w, int screen_h, int audio_mode)
{
    memset(c, 0, sizeof(*c));
    c->out = *out;
    c->screen_w = screen_w;
    c->screen_h = screen_h;
    c->vp_w = screen_w;
    c->vp_h = screen_h;
    c->audio_mode = audio_mode;
    memcpy(c->labels, default_labels, sizeof(c->labels));
    c->wait_idr = 1;
    c->screen_mode = CPC_SCREEN_ML;
    c->active_ctx = c->pending_ctx = -1;
    c->phones_allowed = CPC_PHONES_BOTH;
    c->night = -1;
    c->leave_ms = CPC_LEAVE_WAIT_MS;
    c->mic_label = 113;
    c->mic_dt = 5; /* CarPlay: always 16 kHz mono (CCPA docs) until INPUT_CONFIG says otherwise */
    c->mic_rate = 16000;
}

/* ---- microphone ---------------------------------------------------------------- */

static void rereq_forget(cpc *c, int label);

static void mic_update(cpc *c, int restart)
{
    int want = c->phone && c->mic_reason != 0;
    if (want == c->mic_on && !(want && restart))
        return;
    if (want != c->mic_on) {
        logf_(c, "mic %s (%u Hz)", want ? "on" : "off", c->mic_rate);
        if (c->audio_mode == CPC_AUDIO_DIRECT)
            hook(c, want ? "AM_REQ %d" : "AM_REL %d", c->mic_label);
        if (!want)
            rereq_forget(c, c->mic_label);
    } else {
        logf_(c, "mic restarted at %u Hz", c->mic_rate);
    }
    c->mic_on = want;
    if (c->out.mic)
        c->out.mic(c->out.user, want, c->mic_rate, c->mic_dt);
}

static void set_mic_reason(cpc *c, int bit, int on)
{
    if (on)
        c->mic_reason |= bit;
    else
        c->mic_reason &= ~bit;
    mic_update(c, 0);
}

void cpc_set_screen(cpc *c, int mode, int own_ctx)
{
    c->screen_mode = mode;
    c->own_ctx = own_ctx;
    c->return_ctx = 0; /* the HMI's main context at boot (run 5-7) until the hook reports one */
    c->auto_show = 1;
    c->show_key_src = CPC_KEY_SRC_WHEEL;
    c->show_key_code = -1;
    c->hold_ms = 2000;
    c->leave_ms = CPC_LEAVE_WAIT_MS;
}

/* ---- visibility / video ------------------------------------------------ */

static void set_visible(cpc *c, int on)
{
    if (on == c->visible)
        return;
    c->visible = on;
    logf_(c, "video %s", on ? "visible" : "hidden");
    if (c->out.video_show)
        c->out.video_show(c->out.user, on);
    if (on) {
        /* decoder starts clean: wait for an IDR and ask the phone for one */
        c->wait_idr = 1;
        if (c->phone && c->out.dongle_command)
            c->out.dongle_command(c->out.user, CP_CMD_REQUEST_KEYFRAME);
    } else if (c->touch_down) {
        c->touch_down = 0; /* never leave the phone with a finger down */
        if (c->out.dongle_touch)
            c->out.dongle_touch(c->out.user, CP_TOUCH_UP, 0, 0);
    }
}

/* ---- own screen: display contexts ------------------------------------------ */

/* never ask for the context that is already active or already asked for:
 * switching to the active context crashed servicemgrmibhigh in run 4 */
static void switch_to(cpc *c, int ctx)
{
    if (ctx == c->own_ctx && c->camera_on) { /* never over the rear camera: after it */
        if (!c->after_camera)
            logf_(c, "rear camera on: CarPlay comes after it");
        c->after_camera = 1;
        c->after_camera_t = 0;
        return;
    }
    if (ctx < 0 || ctx == c->pending_ctx || (c->pending_ctx < 0 && ctx == c->active_ctx))
        return;
    c->pending_ctx = ctx;
    logf_(c, "screen -> context %d", ctx);
    if (c->out.screen)
        c->out.screen(c->out.user, ctx);
}

void cpc_show(cpc *c, int on)
{
    if (c->screen_mode != CPC_SCREEN_OWN)
        return;
    c->leaving = 0;
    switch_to(c, on ? c->own_ctx : c->return_ctx);
}

void cpc_context(cpc *c, int ctx)
{
    int prev = c->active_ctx;
    if (ctx < 0)
        return;
    c->active_ctx = ctx;
    if (ctx == c->pending_ctx)
        c->pending_ctx = -1;
    if (ctx != c->own_ctx)
        c->leaving = 0;
    if (c->screen_mode == CPC_SCREEN_OWN && ctx == CPC_CTX_CAMERA) {
        if (!c->camera_on) {
            c->camera_on = 1;
            c->camera_events++;
            /* CarPlay was on screen (or on its way): it comes back afterwards */
            c->after_camera = c->after_camera || prev == c->own_ctx || c->pending_ctx == c->own_ctx;
            c->after_camera_t = 0;
            logf_(c, "rear camera on: CarPlay steps aside%s", c->after_camera ? " (back after it)" : "");
        }
        c->call_return = 0; /* never switch over the camera */
        set_visible(c, 0);
        return;              /* return_ctx stays the HMI's screen from before */
    }
    if (c->screen_mode == CPC_SCREEN_OWN && ctx == c->own_ctx && c->camera_on) {
        /* our switch landed after the camera opened: the camera again at once */
        logf_(c, "CarPlay came over the rear camera: camera back");
        c->after_camera = 1;
        c->after_camera_t = 0;
        switch_to(c, CPC_CTX_CAMERA);
        return;
    }
    if (c->camera_on) { /* the HMI closed the camera itself */
        c->camera_on = 0;
        if (c->after_camera && ctx == 0 && c->phone) { /* its normal screen: CarPlay as before */
            c->after_camera_t = c->now + CPC_AFTER_CAMERA_MS;
            if (!c->after_camera_t)
                c->after_camera_t = 1;
        } else {
            if (c->after_camera)
                logf_(c, "rear camera closed to context %d: CarPlay stays away", ctx);
            c->after_camera = 0;
        }
    }
    if (ctx != c->own_ctx && c->call_return && c->screen_mode == CPC_SCREEN_OWN) {
        /* the HMI opened its phone screen for the call we answered: back to
         * CarPlay (the HMI has switched already - no concurrent switch) */
        c->call_return = 0; /* return_ctx stays the screen from before the call */
        logf_(c, "call answered: back to CarPlay");
        switch_to(c, c->own_ctx);
        return;
    }
    if (ctx != c->own_ctx && ctx != CPC_CTX_CAMERA)
        c->return_ctx = ctx; /* whatever the HMI shows is where we go back to */
    if (c->screen_mode == CPC_SCREEN_OWN)
        set_visible(c, ctx == c->own_ctx);
}

void cpc_context_failed(cpc *c, int ctx)
{
    logf_(c, "screen switch to context %d failed", ctx);
    if (ctx == c->pending_ctx)
        c->pending_ctx = -1;
}

int cpc_has_idr(const uint8_t *d, size_t n)
{
    size_t i;
    for (i = 0; i + 3 < n; i++) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1 && (d[i + 3] & 0x1F) == 5)
            return 1;
    }
    return 0;
}

int cpc_video(cpc *c, const cp_video *v)
{
    c->video_in++;
    if (!c->visible || !v->data_len)
        return 0;
    if (c->wait_idr) {
        if (!cpc_has_idr(v->data, v->data_len))
            return 0;
        c->wait_idr = 0;
        if (!c->video_fed)
            logf_(c, "IDR received, feeding the decoder"); /* later ones: queue-drops in carplayd stats */
        if (c->first_idr) {
            /* the first IDR of a session may be the phone's low-quality boot
             * screen, which the P-frames then build on: one fresh keyframe
             * 2.5 s later (Carlink does the same) */
            c->first_idr = 0;
            c->idr_refresh = 1;
            c->idr_t = c->now + CPC_IDR_REFRESH_MS;
        }
    }
    c->video_fed++;
    return 1;
}

/* ---- touch --------------------------------------------------------------- */

static void touch(cpc *c, int x, int y, int pressure)
{
    uint32_t sx, sy, action;
    if (!c->visible || !c->phone || !c->out.dongle_touch)
        return;
    sx = cp_touch_scale(x - c->vp_x, c->vp_w);
    sy = cp_touch_scale(y - c->vp_y, c->vp_h);
    if (pressure > 0) {
        action = c->touch_down ? CP_TOUCH_MOVE : CP_TOUCH_DOWN;
        c->touch_down = 1;
    } else {
        if (!c->touch_down)
            return;
        action = CP_TOUCH_UP;
        c->touch_down = 0;
    }
    c->touches++;
    c->out.dongle_touch(c->out.user, action, sx, sy);
}

/* KeyPanel gesture (own screen), GESTURE_* of the HMI's keypanel Constants:
 * 4 PRESS = finger at x,y, 5 DRAG / 6 FLICK = moving, 1 TAP / 2 DOUBLETAP /
 * 3 RELEASE = finger lifted; 8/9 (second finger) and 11 (zoom) are ignored */
static void gesture(cpc *c, int phase, int x, int y)
{
    switch (phase) {
    case 4:
        if (c->touch_down)
            touch(c, c->last_x, c->last_y, 0); /* a missed release: finish the old touch */
        touch(c, x, y, 1);
        break;
    case 5:
    case 6:
        touch(c, x, y, 1);
        break;
    case 1:
    case 2:
    case 3:
        touch(c, x, y, 0);
        break;
    default:
        return;
    }
    c->last_x = x;
    c->last_y = y;
}

/* what holding a steering-wheel key does: > always shows CarPlay (owner:
 * after MENU it must always come back - a toggle could hide it when our idea
 * of the screen lagged behind), < goes to the car's screen, the rest keep
 * their own job. A configured show key (show_key_code) toggles. */
enum { HOLD_NONE, HOLD_SHOW, HOLD_HIDE, HOLD_TOGGLE };

static int hold_action(const cpc *c, int src, int code)
{
    if (src != c->show_key_src)
        return HOLD_NONE;
    if (c->show_key_code >= 0)
        return code == c->show_key_code ? HOLD_TOGGLE : HOLD_NONE;
    return code == CPC_KEY_RIGHT ? HOLD_SHOW : code == CPC_KEY_LEFT ? HOLD_HIDE : HOLD_NONE;
}

/* "KEYS <owned> <context> <phone>" to the hook (own screen): owned = the
 * listed keys are CarPlay's (-k 1, with a phone); context = our display
 * context; phone = a phone is there - while our context is shown the HMI's
 * hidden screen then gets no touch, right knob or RADIO (drives 20/21/25:
 * language, AM). An older hook reads only the first word. */
static void send_keys(cpc *c)
{
    if (!c->hook_up || c->screen_mode != CPC_SCREEN_OWN)
        return;
    hook(c, "KEYS %d %d %d", c->keys_owned && c->phone, c->own_ctx, c->phone ? 1 : 0);
}

static int showing(cpc *c)
{
    if (c->leaving)
        return 0;
    return c->pending_ctx >= 0 ? c->pending_ctx == c->own_ctx : c->visible;
}

static void dongle_cmd(cpc *c, uint32_t cmd)
{
    if (c->out.dongle_command)
        c->out.dongle_command(c->out.user, cmd);
}

/* CarPlay on screen, whatever we thought was shown (hold >, the MENU tile) */
static void bring_up(cpc *c, const char *why)
{
    if (c->visible && c->active_ctx == c->own_ctx && c->pending_ctx < 0) {
        if (c->leaving) { /* MENU was just pressed: we stay, no switch at all */
            c->leaving = 0;
            logf_(c, "%s: CarPlay stays", why);
        } else {
            logf_(c, "%s: CarPlay is on screen - fresh picture", why);
            dongle_cmd(c, CP_CMD_REQUEST_KEYFRAME);
        }
        return;
    }
    logf_(c, "%s: CarPlay on", why);
    c->leaving = 0;
    if (c->pending_ctx < 0 && c->active_ctx == c->own_ctx) {
        /* the display says ours but we are not shown: switch again anyway */
        c->pending_ctx = c->own_ctx;
        logf_(c, "screen -> context %d (again)", c->own_ctx);
        if (c->out.screen)
            c->out.screen(c->out.user, c->own_ctx);
        return;
    }
    /* also while another switch is pending (a stuck one): ours wins */
    if (c->pending_ctx == c->own_ctx)
        c->pending_ctx = -1;
    cpc_show(c, 1);
}

static void held(cpc *c, int code)
{
    int act = hold_action(c, c->key_src, code);
    c->key_fired = 1;
    if (act == HOLD_TOGGLE)
        act = showing(c) ? HOLD_HIDE : HOLD_SHOW;
    if (act == HOLD_SHOW) {
        char why[24];
        snprintf(why, sizeof(why), "key %d held", code);
        bring_up(c, why);
    } else if (act == HOLD_HIDE) {
        logf_(c, "key %d held: the car's screen", code);
        cpc_show(c, 0);
    }
}

/* the right knob (KEY_DDS) turned while CarPlay is shown: CarPlay's focus
 * moves (laptop test: 111/112 move it). delta > 0 = clockwise = on */
static void knob_turn(cpc *c, int delta)
{
    int n = delta < 0 ? -delta : delta;
    if (!c->phone || c->screen_mode != CPC_SCREEN_OWN || !showing(c))
        return;
    if (n > CPC_KNOB_MAX_STEPS)
        n = CPC_KNOB_MAX_STEPS;
    c->knob_steps += (unsigned long)n;
    if (++c->knob_events <= 20 || c->knob_events % 50 == 0)
        logf_(c, "knob: %d step(s) %s -> dongle %d (event %lu, %lu steps so far)", n, delta > 0 ? "clockwise" : "back",
              delta > 0 ? CP_CMD_KNOB_RIGHT : CP_CMD_KNOB_LEFT, c->knob_events, c->knob_steps);
    while (n-- > 0)
        dongle_cmd(c, delta > 0 ? CP_CMD_KNOB_RIGHT : CP_CMD_KNOB_LEFT);
}

static void key(cpc *c, int src, int code, int state)
{
    /* the right knob pressed while CarPlay is shown: select (104 then 105,
     * laptop test: 104 alone does nothing) */
    if (src == CPC_KEY_SRC_PANEL && code == CPC_KEY_KNOB && c->phone && c->screen_mode == CPC_SCREEN_OWN) {
        if (state == 1 && showing(c) && !c->knob_down) {
            c->knob_down = 1;
            logf_(c, "knob pressed: select (dongle %d, then %d)", CP_CMD_BTN_ENTER, CP_CMD_BTN_RELEASE);
            dongle_cmd(c, CP_CMD_BTN_ENTER);
        } else if (state == 0 && c->knob_down) {
            c->knob_down = 0;
            dongle_cmd(c, CP_CMD_BTN_RELEASE);
        }
    }
    /* ride mode, keys owned (the car does not see these keys): voice = Siri
     * at once (no car voice control to share it with), PHONE without a call
     * and MEDIA = the CarPlay screen */
    if (c->keys_owned && c->phone && c->screen_mode == CPC_SCREEN_OWN) {
        if (src == CPC_KEY_SRC_WHEEL && code == CPC_KEY_VOICE) {
            if (state == 1 && !c->siri_held) {
                logf_(c, "voice key: Siri (the car's voice control is not started)");
                c->siri_held = 1;
                dongle_cmd(c, CP_CMD_SIRI_DOWN);
            } else if (state == 0 && c->siri_held) {
                c->siri_held = 0;
                dongle_cmd(c, CP_CMD_SIRI_UP);
            }
            return;
        }
        if (src == CPC_KEY_SRC_WHEEL && code == CPC_KEY_PHONE && state == 1 && !c->ringing && !c->active[CPC_CALL]) {
            logf_(c, "phone key: CarPlay (no call; the car's phone is not started)");
            cpc_show(c, 1);
            return;
        }
        if (src == CPC_KEY_SRC_PANEL && code == CPC_KEY_MEDIA) {
            if (state == 1) {
                logf_(c, "MEDIA key: CarPlay (the car keeps its source)");
                cpc_show(c, 1);
            }
            return;
        }
    }
    /* phone key: answer a ringing CarPlay call, hang up a running one. The
     * HMI also opens its own phone screen: CarPlay comes back afterwards */
    if (src == CPC_KEY_SRC_WHEEL && code == CPC_KEY_PHONE && state == 1 && c->phone &&
        (c->ringing || c->active[CPC_CALL])) {
        logf_(c, "phone key: %s the call", c->ringing ? "answer" : "hang up");
        dongle_cmd(c, c->ringing ? CP_CMD_PHONE_ANSWER : CP_CMD_PHONE_HANGUP);
        if (c->ringing && c->screen_mode == CPC_SCREEN_OWN && showing(c)) {
            c->call_return = 1;
            c->call_return_t = c->now + CPC_LEAVE_WAIT_MS;
        }
        c->ringing = 0;
        return;
    }
    /* voice key held (the car's long press): Siri, as long as it is held; a
     * short press stays the car's own voice control */
    if (src == CPC_KEY_SRC_WHEEL && code == CPC_KEY_VOICE && c->phone) {
        if (state == CPC_KST_LONG && !c->siri_held) {
            logf_(c, "voice key held: Siri");
            c->siri_held = 1;
            dongle_cmd(c, CP_CMD_SIRI_DOWN);
        } else if (state == 0 && c->siri_held) {
            c->siri_held = 0;
            dongle_cmd(c, CP_CMD_SIRI_UP);
        }
        return;
    }
    if (src == CPC_KEY_SRC_WHEEL && state == 1 && c->phone && (code == CPC_KEY_NEXT || code == CPC_KEY_PREV)) {
        /* the phone's tracks only while its music is the car's source (playing,
         * interrupted by the car) or its screen is shown; else the car's source */
        if (c->active[CPC_MEDIA] || c->car_hold || c->visible) {
            logf_(c, "key %d: %s track", code, code == CPC_KEY_NEXT ? "next" : "previous");
            if (c->out.dongle_command)
                c->out.dongle_command(c->out.user, code == CPC_KEY_NEXT ? CP_CMD_NEXT : CP_CMD_PREV);
        } else {
            logf_(c, "key %d: the car's own source plays - not for the phone", code);
        }
    }
    if (c->screen_mode != CPC_SCREEN_OWN)
        return;
    if (state == 0) { /* released */
        if (c->key_down && src == c->key_src && code == c->key_code)
            c->key_down = 0;
        return;
    }
    if (state == CPC_KST_LONG) { /* the car's own long press: at once */
        if (c->key_down && src == c->key_src && code == c->key_code && !c->key_fired && c->phone &&
            hold_action(c, src, code) != HOLD_NONE)
            held(c, code);
        return;
    }
    if (state != 1 && state != 2)
        return; /* 4, 5: still held; 6-8: not keys */
    c->keys++;
    c->key_down = 1;
    c->key_src = src;
    c->key_code = code;
    c->key_t = c->now;
    c->key_fired = 0;
    if (showing(c) && src == CPC_KEY_SRC_PANEL && code != CPC_KEY_KNOB) {
        /* The HMI handles the key itself (MENU opens the menu) and switches the
         * display. Run 9: our own DMRCClient -sc at the same moment blocked
         * that switch until it was killed, and the second time the screen
         * stayed black. So wait for its DM_ACTIVE_CONTEXT; switch only if
         * none comes. */
        logf_(c, "car key %d: the car screen takes over", code);
        c->leaving = 1;
        c->leave_t = c->now + (uint32_t)c->leave_ms;
    }
}

static void stream_state(cpc *c, int s, int on);

static void end_media_tail(cpc *c)
{
    c->media_tail = 0;
    stream_state(c, CPC_MEDIA, 0);
}

/* the label is still needed by an active Siri/call stream or the mic (not
 * media/nav: the car taking those is the person's choice, e.g. MEDIA key) */
static int label_needed(const cpc *c, int label)
{
    int s;
    for (s = 0; s < CPC_STREAMS; s++)
        if ((s == CPC_SIRI || s == CPC_CALL) && c->labels[s] == label && c->requested[s] && c->active[s])
            return 1;
    return c->mic_on && c->mic_label == label;
}

static void rereq_forget(cpc *c, int label)
{
    int i;
    for (i = 0; i < 4; i++)
        if (c->rereq[i].label == label)
            c->rereq[i].label = 0;
}

static void rereq_schedule(cpc *c, int label)
{
    int i, free_i = -1;
    for (i = 0; i < 4; i++) {
        if (c->rereq[i].label == label) {
            if (c->rereq[i].due == 0)
                c->rereq[i].due = c->now + CPC_REREQ_MS;
            return;
        }
        if (!c->rereq[i].label && free_i < 0)
            free_i = i;
    }
    if (free_i >= 0) {
        c->rereq[free_i].label = label;
        c->rereq[free_i].count = 0;
        c->rereq[free_i].due = c->now + CPC_REREQ_MS;
    }
}

static void rereq_tick(cpc *c)
{
    int i;
    for (i = 0; i < 4; i++) {
        int label = c->rereq[i].label;
        if (!label || !c->rereq[i].due || (int32_t)(c->now - c->rereq[i].due) < 0)
            continue;
        c->rereq[i].due = 0;
        if (!label_needed(c, label) || c->audio_mode != CPC_AUDIO_DIRECT)
            continue;
        if (c->rereq[i].count >= CPC_REREQ_MAX) {
            if (c->rereq[i].count++ == CPC_REREQ_MAX)
                logf_(c, "label %d: stopped by the car %d times - not asked again", label, CPC_REREQ_MAX);
            continue;
        }
        c->rereq[i].count++;
        logf_(c, "label %d stopped by the car while still in use - asked again (%d)", label, c->rereq[i].count);
        hook(c, "AM_REQ %d", label);
    }
}

void cpc_tick(cpc *c, uint32_t now_ms)
{
    c->now = now_ms;
    rereq_tick(c);
    if (c->show_pending && c->hook_up && c->phone && (uint32_t)(now_ms - c->hook_up_t) >= c->hook_settle_ms) {
        c->show_pending = 0;
        logf_(c, "the HMI is up: %s on", cpc_phone_name(c->phone_type));
        cpc_show(c, 1);
    }
    if (c->media_lost_t && (int32_t)(now_ms - c->media_lost_t) >= 0) {
        c->media_lost_t = 0;
        if (c->phone && c->requested[CPC_MEDIA] && c->active[CPC_MEDIA] && !c->audible[CPC_MEDIA]) {
            if (c->media_lost_pause) {
                c->car_hold = 1;
                logf_(c, "the car interrupted the phone's music: phone paused, it plays again afterwards");
            } else {
                c->car_took = 1;
                logf_(c, "the car switched to its own source: phone paused");
            }
            dongle_cmd(c, CP_CMD_PAUSE);
        }
    }
    if (c->after_camera && c->after_camera_t && (int32_t)(now_ms - c->after_camera_t) >= 0) {
        c->after_camera = 0;
        c->after_camera_t = 0;
        if (!c->camera_on && c->phone && c->active_ctx == 0 && c->pending_ctx < 0) {
            logf_(c, "rear camera closed: back to CarPlay");
            switch_to(c, c->own_ctx);
        }
    }
    if (c->media_tail && ((uint32_t)(now_ms - c->media_pcm_t) >= CPC_TAIL_GAP_MS ||
                          (uint32_t)(now_ms - c->media_tail_t) >= CPC_TAIL_MAX_MS))
        end_media_tail(c);
    if (c->nav_tail && (uint32_t)(now_ms - c->nav_tail_t) >= CPC_NAV_TAIL_MS) {
        c->nav_tail = 0;
        stream_state(c, CPC_NAV, 0);
    }
    if (c->call_return && (int32_t)(now_ms - c->call_return_t) >= 0)
        c->call_return = 0; /* the HMI did not switch for the phone key */
    if (c->leaving && (int32_t)(now_ms - c->leave_t) >= 0) {
        logf_(c, "the HMI did not switch: back to context %d", c->return_ctx);
        cpc_show(c, 0);
    }
    if (c->idr_period_ms && c->phone && c->visible && c->phone_type != CP_PHONE_ANDROID_AUTO && c->video_fed) {
        if (!c->idr_next)
            c->idr_next = now_ms + c->idr_period_ms;
        else if ((int32_t)(now_ms - c->idr_next) >= 0) {
            c->idr_next = now_ms + c->idr_period_ms;
            c->idr_periodic++;
            dongle_cmd(c, CP_CMD_REQUEST_KEYFRAME);
        }
    } else {
        c->idr_next = 0; /* counted again from the next showing */
    }
    if (c->idr_refresh && (int32_t)(now_ms - c->idr_t) >= 0) {
        c->idr_refresh = 0;
        if (c->phone && c->visible && c->out.dongle_command)
            c->out.dongle_command(c->out.user, CP_CMD_REQUEST_KEYFRAME);
    }
    if (c->screen_mode != CPC_SCREEN_OWN || !c->key_down || c->key_fired || !c->phone)
        return;
    if (hold_action(c, c->key_src, c->key_code) == HOLD_NONE)
        return;
    if ((uint32_t)(now_ms - c->key_t) >= (uint32_t)c->hold_ms) /* keys without a long-press state */
        held(c, c->key_code);
}

/* ---- audio ----------------------------------------------------------------- */

static void set_audible(cpc *c, int s, int on)
{
    if (c->audible[s] == on)
        return;
    c->audible[s] = on;
    logf_(c, "audio %s %s", stream_names[s], on ? "audible" : "off");
    if (c->out.audio_state)
        c->out.audio_state(c->out.user, s, on);
}

static void request_channel(cpc *c, int s, int on)
{
    int i;
    if (c->requested[s] == on)
        return;
    c->requested[s] = on;
    if (c->audio_mode == CPC_AUDIO_ML) {
        /* several streams can share one MirrorLink type (alert/nav) */
        int t = cpc_ml_type(s), other = 0;
        for (i = 0; i < CPC_STREAMS; i++)
            if (i != s && c->requested[i] && cpc_ml_type(i) == t)
                other = 1;
        if (!other)
            hook(c, "AUDIOREQ %d %d", t, on);
        else if (on && c->audible[s] == 0) {
            for (i = 0; i < CPC_STREAMS; i++)
                if (i != s && c->audible[i] && cpc_ml_type(i) == t)
                    set_audible(c, s, 1);
        }
    } else {
        /* streams share labels (call + Siri on 112, nav + alert on 117):
         * request once, release with the last one - a call placed by Siri
         * starts ~130 ms before SIRI_STOP */
        int other = 0;
        for (i = 0; i < CPC_STREAMS; i++)
            if (i != s && c->requested[i] && c->labels[i] == c->labels[s])
                other = 1;
        if (!other) {
            hook(c, on ? "AM_REQ %d" : "AM_REL %d", c->labels[s]);
            if (!on)
                rereq_forget(c, c->labels[s]);
        } else if (on && c->audible[s] == 0) {
            for (i = 0; i < CPC_STREAMS; i++)
                if (i != s && c->audible[i] && c->labels[i] == c->labels[s])
                    set_audible(c, s, 1);
        }
    }
    if (!on)
        set_audible(c, s, 0);
}

void cpc_set_label(cpc *c, int s, int label)
{
    int req;
    if (s < 0 || s >= CPC_STREAMS || c->labels[s] == label)
        return;
    req = c->requested[s];
    if (req)
        request_channel(c, s, 0);
    logf_(c, "audio %s: label %d -> %d", stream_names[s], c->labels[s], label);
    c->labels[s] = label;
    if (req)
        request_channel(c, s, 1);
}

static void stream_state(cpc *c, int s, int on)
{
    if (on && s == CPC_NAV)
        c->nav_t = c->now;
    if (s == CPC_MEDIA && on) { /* the phone plays (again): our pause is over */
        c->car_took = 0;
        c->media_lost_t = 0;
    }
    c->stopped[s] = !on;
    c->stop_t[s] = c->now;
    c->active[s] = on;
    if (s == CPC_MEDIA && !on && c->car_hold)
        return; /* paused by us for an interruption: the label stays ours until it comes back */
    if (c->phone)
        request_channel(c, s, on);
}

static const char *audio_cmd_name(int cmd)
{
    static const char *n[] = { "?", "OUTPUT_START", "OUTPUT_STOP", "INPUT_CONFIG", "CALL_START", "CALL_STOP",
                               "NAVI_START", "NAVI_STOP", "SIRI_START", "SIRI_STOP", "MEDIA_START", "MEDIA_STOP",
                               "ALERT_START", "ALERT_STOP", "INCOMING_CALL", "TBT_START", "NAVI_COMPLETE" };
    return cmd > 0 && cmd < (int)(sizeof(n) / sizeof(n[0])) ? n[cmd] : "?";
}

static struct cpc_fmt_acc *acc_for(cpc *c, uint32_t dt, uint32_t at, int s)
{
    int i;
    for (i = 0; i < c->nacc; i++)
        if (c->acc[i].decode_type == dt && c->acc[i].audio_type == at && c->acc[i].stream == s)
            return &c->acc[i];
    if (c->nacc >= (int)(sizeof(c->acc) / sizeof(c->acc[0])))
        return NULL;
    c->acc[c->nacc].decode_type = dt;
    c->acc[c->nacc].audio_type = at;
    c->acc[c->nacc].stream = s;
    return &c->acc[c->nacc++];
}

void cpc_audio_report(cpc *c, void (*line)(void *u, const char *text), void *u)
{
    int i;
    for (i = 0; i < c->nacc; i++) {
        const struct cpc_fmt_acc *a = &c->acc[i];
        cp_audio_fmt f;
        char t[200];
        int ok = cp_audio_format(a->decode_type, &f) == CP_OK;
        snprintf(t, sizeof(t), "audio in: %s, decode type %lu (%u Hz %u ch), audio type %lu: %lu frames, played %lu, "
                 "dropped %lu (not audible) + %lu (nav noise)", stream_names[a->stream], (unsigned long)a->decode_type,
                 ok ? f.rate : 0, ok ? f.channels : 0, (unsigned long)a->audio_type, a->in, a->played, a->not_audible,
                 a->nav_noise);
        line(u, t);
    }
}

/* sample 8 points of an S16LE buffer: all within [lo, hi] */
static int all_near(const uint8_t *p, size_t bytes, int lo, int hi)
{
    size_t i, n = bytes / 2;
    for (i = 0; i < 8; i++) {
        size_t k = n * i / 8;
        int v = (int16_t)(p[2 * k] | (p[2 * k + 1] << 8));
        if (v < lo || v > hi)
            return 0;
    }
    return n >= 8;
}

void cpc_audio(cpc *c, const cp_audio *a)
{
    int s;
    if (a->kind == CP_AUDIO_KIND_COMMAND) {
        /* run 21: every command named in the log (Siri: what the phone did) */
        logf_(c, "audio command %s (%d, audio type %lu, decode type %lu)", audio_cmd_name(a->command), a->command,
              (unsigned long)a->audio_type, (unsigned long)a->decode_type);
        /* stops can come twice (PHONECALL_STOP 2-3x after a call): idempotent */
        switch (a->command) {
        case CP_AUDIO_MEDIA_START:
            c->media_tail = 0;
            stream_state(c, CPC_MEDIA, 1);
            break;
        case CP_AUDIO_MEDIA_STOP:
            if (c->active[CPC_MEDIA] && c->audible[CPC_MEDIA]) { /* let the fade-out play */
                if (!c->media_tail) {
                    c->media_tail = 1;
                    c->media_tail_t = c->media_pcm_t = c->now;
                }
            } else {
                stream_state(c, CPC_MEDIA, 0);
            }
            break;
        case CP_AUDIO_OUTPUT_STOP: { /* the end of the fade-out (not of a voice stream) */
            cp_audio_fmt f;
            int voice = cp_audio_format(a->decode_type, &f) == CP_OK && f.channels == 1 && f.rate <= 16000;
            if (c->media_tail && !voice)
                end_media_tail(c);
            break;
        }
        case CP_AUDIO_TBT_START:
        case CP_AUDIO_NAVI_START:
            c->nav_tail = 0;
            if (!c->active[CPC_NAV])
                stream_state(c, CPC_NAV, 1);
            break;
        case CP_AUDIO_NAVI_STOP: /* ~2 s of silence follow before NAVI_COMPLETE: release soon */
        case CP_AUDIO_NAVI_COMPLETE: /* notification sounds end with this alone */
            if (c->active[CPC_NAV] && c->audible[CPC_NAV]) {
                if (!c->nav_tail) {
                    c->nav_tail = 1;
                    c->nav_tail_t = c->now;
                }
            } else if (c->active[CPC_NAV]) {
                stream_state(c, CPC_NAV, 0);
            }
            break;
        case CP_AUDIO_INCOMING_CALL: c->ringing = 1; break;
        case CP_AUDIO_CALL_START:
            c->ringing = 0;
            stream_state(c, CPC_CALL, 1);
            set_mic_reason(c, CPC_MIC_CALL, 1);
            break;
        case CP_AUDIO_CALL_STOP:
            c->ringing = 0;
            stream_state(c, CPC_CALL, 0);
            set_mic_reason(c, CPC_MIC_CALL, 0);
            break;
        case CP_AUDIO_SIRI_START: stream_state(c, CPC_SIRI, 1); set_mic_reason(c, CPC_MIC_SIRI, 1); break;
        case CP_AUDIO_SIRI_STOP: stream_state(c, CPC_SIRI, 0); set_mic_reason(c, CPC_MIC_SIRI, 0); break;
        case CP_AUDIO_INPUT_CONFIG: { /* the mic format the dongle wants: 16 kHz (5) or 8 kHz (3) */
            cp_audio_fmt f;
            if (cp_audio_format(a->decode_type, &f) == CP_OK && f.channels == 1 &&
                (f.rate == 8000 || f.rate == 16000)) {
                int changed = f.rate != c->mic_rate;
                c->mic_dt = a->decode_type;
                c->mic_rate = f.rate;
                logf_(c, "mic format: %u Hz (decode type %lu)", f.rate, (unsigned long)a->decode_type);
                if (changed)
                    mic_update(c, 1);
            } else {
                logf_(c, "mic format: decode type %lu not usable", (unsigned long)a->decode_type);
            }
            break;
        }
        case CP_AUDIO_ALERT_START: stream_state(c, CPC_ALERT, 1); break;
        case CP_AUDIO_ALERT_STOP: stream_state(c, CPC_ALERT, 0); break;
        default: break;
        }
        return;
    }
    if (a->kind != CP_AUDIO_KIND_PCM || !a->pcm_bytes)
        return;
    {
        cp_audio_fmt fmt;
        size_t frames;
        int voice;
        struct cpc_fmt_acc *acc;
        if (cp_audio_format(a->decode_type, &fmt) != CP_OK || !fmt.channels)
            return;
        frames = a->pcm_bytes / (2u * fmt.channels);
        /* audio_type 2 = navigation and notification sounds; 1 = everything
         * else. Routed by command state AND format (as Carlink): call/Siri
         * audio is 8/16 kHz mono, so music still arriving after SIRI_START
         * stays media; the ringtone (48 kHz) plays during ALERT_START */
        voice = fmt.channels == 1 && fmt.rate <= 16000;
        if (a->audio_type == 2)
            s = CPC_NAV;
        else if (c->active[CPC_CALL] && voice)
            s = CPC_CALL;
        else if (c->active[CPC_SIRI] && voice)
            s = CPC_SIRI;
        else if (c->active[CPC_ALERT])
            s = CPC_ALERT;
        else
            s = CPC_MEDIA;
        acc = acc_for(c, a->decode_type, a->audio_type, s);
        if (acc)
            acc->in += frames;
        if (s == CPC_NAV) {
            /* end marker (all 0xFFFF) and the warm-up noise in the first
             * ~250 ms of a prompt: distortion if played */
            if (all_near(a->pcm, a->pcm_bytes, -1, -1) ||
                (c->active[CPC_NAV] && (uint32_t)(c->now - c->nav_t) < CPC_NAV_WARMUP_MS &&
                 all_near(a->pcm, a->pcm_bytes, -258, 2))) {
                c->pcm_dropped += frames;
                if (acc)
                    acc->nav_noise += frames;
                return;
            }
        }
        /* PCM without a start command: treat as started, but not the tail
         * of a stream that was just stopped */
        if (!c->active[s] && c->phone &&
            !(c->stopped[s] && (uint32_t)(c->now - c->stop_t[s]) < CPC_RESTART_GUARD_MS))
            stream_state(c, s, 1);
        if (!c->audible[s]) {
            c->pcm_dropped += frames;
            if (acc)
                acc->not_audible += frames;
            return;
        }
        if (acc)
            acc->played += frames;
        if (s == CPC_MEDIA)
            c->media_pcm_t = c->now;
        c->pcm_frames += frames;
        if (c->out.audio_pcm)
            c->out.audio_pcm(c->out.user, s, (const int16_t *)a->pcm, frames, &fmt);
    }
}

/* ---- phone / dongle commands ------------------------------------------- */

/* CarPlay's dark look follows the car's display design (lights on) */
static void send_night(cpc *c)
{
    if (c->phone && c->night >= 0 && c->out.dongle_command)
        c->out.dongle_command(c->out.user, c->night ? CP_CMD_NIGHT_ON : CP_CMD_NIGHT_OFF);
}

const char *cpc_phone_name(uint32_t phone_type)
{
    switch (phone_type) {
    case CP_PHONE_CARPLAY: return "CarPlay";
    case CP_PHONE_ANDROID_AUTO: return "Android Auto";
    default: return "phone";
    }
}

void cpc_set_phones(cpc *c, unsigned allowed)
{
    c->phones_allowed = allowed & CPC_PHONES_BOTH ? allowed & CPC_PHONES_BOTH : CPC_PHONES_BOTH;
}

static int phone_allowed(const cpc *c, uint32_t phone_type)
{
    if (phone_type == CP_PHONE_CARPLAY)
        return (c->phones_allowed & CPC_PHONES_CARPLAY) != 0;
    if (phone_type == CP_PHONE_ANDROID_AUTO)
        return (c->phones_allowed & CPC_PHONES_ANDROID) != 0;
    return 0; /* HiCar, mirroring ...: never ours */
}

void cpc_phone(cpc *c, int plugged, uint32_t phone_type)
{
    int s;
    if (plugged && !c->phone && !phone_allowed(c, phone_type)) {
        if (!c->phone_ignored)
            logf_(c, "phone connected: %s (type %lu) - not allowed by the Phones setting, ignored",
                  cpc_phone_name(phone_type), (unsigned long)phone_type);
        c->phone_ignored = 1;
        return;
    }
    if (!plugged && c->phone_ignored) {
        c->phone_ignored = 0;
        logf_(c, "the ignored phone is gone");
        return;
    }
    if (plugged == c->phone)
        return;
    c->phone = plugged;
    if (plugged)
        c->phone_type = phone_type;
    logf_(c, "phone %s: %s (type %lu)", plugged ? "connected" : "gone", cpc_phone_name(c->phone_type),
          (unsigned long)c->phone_type);
    c->first_idr = plugged;
    c->idr_refresh = 0;
    c->media_tail = 0;
    c->nav_tail = 0;
    for (s = 0; s < CPC_STREAMS; s++)
        c->stopped[s] = 0;
    send_keys(c); /* the keys are CarPlay's only while the phone is there */
    if (!plugged) {
        c->siri_held = 0;
        c->show_pending = 0;
        c->car_hold = c->car_took = 0;
        c->media_lost_t = 0;
    }
    if (plugged) {
        send_night(c);
        if (c->screen_mode == CPC_SCREEN_OWN) {
            if (c->auto_show) {
                if (c->hook_up && (uint32_t)(c->now - c->hook_up_t) >= c->hook_settle_ms) {
                    cpc_show(c, 1);
                } else {
                    c->show_pending = 1; /* faster start: the HMI is still coming up */
                    logf_(c, "%s connected before the HMI is up: shown when it is", cpc_phone_name(c->phone_type));
                }
            }
        } else {
            hook(c, c->phone_type == CP_PHONE_ANDROID_AUTO ? "DEVICE Android phone (Android Auto)" : "DEVICE iPhone (CarPlay)");
        }
    } else {
        for (s = 0; s < CPC_STREAMS; s++) {
            c->active[s] = 0;
            request_channel(c, s, 0);
        }
        c->mic_reason = 0;
        mic_update(c, 0);
        if (c->screen_mode == CPC_SCREEN_OWN) {
            /* back to the car only if we are (going) on screen - never a switch
             * while the HMI is still starting (faster start) */
            if (c->active_ctx == c->own_ctx || c->pending_ctx == c->own_ctx)
                cpc_show(c, 0);
        } else {
            set_visible(c, 0);
            hook(c, "NODEVICE");
        }
    }
}

void cpc_command(cpc *c, uint32_t cmd)
{
    switch (cmd) {
    case CP_CMD_START_RECORD_MIC:
        set_mic_reason(c, CPC_MIC_DONGLE, 1);
        break;
    case CP_CMD_STOP_RECORD_MIC:
        set_mic_reason(c, CPC_MIC_DONGLE, 0);
        break;
    case CP_CMD_REQUEST_HOST_UI:
        /* phone: "back to car" (the car logo in CarPlay) */
        logf_(c, "phone asks for the car's own screen");
        if (c->screen_mode == CPC_SCREEN_OWN)
            cpc_show(c, 0);
        else
            hook(c, "HOSTUI");
        break;
    default:
        logf_(c, "dongle command %lu", (unsigned long)cmd);
        break;
    }
}

/* ---- hook bridge ----------------------------------------------------------- */

void cpc_set_idr_period(cpc *c, uint32_t ms)
{
    c->idr_period_ms = ms;
    c->idr_next = 0;
}

void cpc_set_keys_owned(cpc *c, int on)
{
    c->keys_owned = on;
    if (c->phone)
        send_keys(c);
}

void cpc_hook_up(cpc *c, int up)
{
    int s;
    c->hook_up = up;
    logf_(c, "hook bridge %s", up ? "connected" : "lost");
    if (up) {
        c->hook_up_t = c->now ? c->now : 1;
        if (c->phone)
            send_keys(c); /* the hook gave them back when we were gone */
        if (c->phone && c->screen_mode == CPC_SCREEN_ML)
            hook(c, c->phone_type == CP_PHONE_ANDROID_AUTO ? "DEVICE Android phone (Android Auto)" : "DEVICE iPhone (CarPlay)");
        int want[CPC_STREAMS];
        for (s = 0; s < CPC_STREAMS; s++) { /* ask again after a reconnect; clear all
                                             * first, streams can share a channel */
            want[s] = c->requested[s];
            c->requested[s] = 0;
        }
        for (s = 0; s < CPC_STREAMS; s++)
            if (want[s])
                request_channel(c, s, 1);
        if (c->mic_on && c->audio_mode == CPC_AUDIO_DIRECT)
            hook(c, "AM_REQ %d", c->mic_label);
    } else {
        if (c->screen_mode == CPC_SCREEN_ML)
            set_visible(c, 0); /* own screen: the display stays ours, only touch/keys pause */
        for (s = 0; s < CPC_STREAMS; s++)
            set_audible(c, s, 0);
    }
}

static int words(char *line, char **w, int max)
{
    int n = 0;
    char *p = strtok(line, " \t");
    while (p && n < max) {
        w[n++] = p;
        p = strtok(NULL, " \t");
    }
    return n;
}

static void hook_line(cpc *c, char *line)
{
    char *w[12];
    int n, s;
    if (strncmp(line, "EV ", 3) != 0)
        return; /* HELLO / OK / ERR replies */
    n = words(line + 3, w, 12);
    if (n < 1)
        return;
    if (!strcmp(w[0], "KP_GESTURE") && n >= 5) {
        if (c->screen_mode == CPC_SCREEN_OWN)
            gesture(c, atoi(w[2]), atoi(w[3]), atoi(w[4]));
    } else if (!strcmp(w[0], "KP_KEY") && n >= 4) {
        key(c, atoi(w[1]), atoi(w[2]), atoi(w[3]));
    } else if (!strcmp(w[0], "KP_ENCODER") && n >= 4) {
        if (atoi(w[1]) == CPC_KEY_SRC_PANEL && atoi(w[2]) == CPC_KEY_KNOB)
            knob_turn(c, atoi(w[3]));
    } else if (!strcmp(w[0], "ML_TILE")) { /* the MENU's MirrorLink tile (hook Tile.java) */
        if (c->screen_mode == CPC_SCREEN_OWN && c->phone)
            bring_up(c, "MENU tile");
        else {
            /* drive 59: the phone back in range, the tile pressed 3 times - nothing.
             * Now the tile also asks the dongle to look for the phone at once */
            logf_(c, "MENU tile: no phone yet - the dongle looks for it now");
            dongle_cmd(c, CP_CMD_WIFI_CONNECT);
        }
    } else if (!strcmp(w[0], "DM_ACTIVE_CONTEXT") && n >= 2) {
        cpc_context(c, atoi(w[1]));
    } else if (!strcmp(w[0], "VS_NIGHT") && n >= 2) {
        int night = atoi(w[1]) != 0;
        if (night != c->night) {
            c->night = night;
            logf_(c, "car display: %s design", night ? "night" : "day");
            send_night(c);
        }
    } else if (!strcmp(w[0], "TOUCH") && n >= 5 && c->screen_mode == CPC_SCREEN_ML) {
        touch(c, atoi(w[1]), atoi(w[2]), atoi(w[4]));
    } else if (!strcmp(w[0], "VISIBLE") && n >= 2 && c->screen_mode == CPC_SCREEN_ML) {
        set_visible(c, atoi(w[1]) != 0);
    } else if (!strcmp(w[0], "VIEWPORT") && n >= 5) {
        int x = atoi(w[1]), y = atoi(w[2]), vw = atoi(w[3]), vh = atoi(w[4]);
        if (vw > 0 && vh > 0) {
            c->vp_x = x;
            c->vp_y = y;
            c->vp_w = vw;
            c->vp_h = vh;
            logf_(c, "viewport %d,%d %dx%d", x, y, vw, vh);
        }
    } else if (!strcmp(w[0], "CONNECT")) {
        c->connected = 1;
    } else if (!strcmp(w[0], "DISCONNECT")) {
        c->connected = 0;
        set_visible(c, 0);
    } else if (!strcmp(w[0], "AUDIBLE") && n >= 3 && c->audio_mode == CPC_AUDIO_ML) {
        int t = atoi(w[1]), on = atoi(w[2]) != 0;
        for (s = 0; s < CPC_STREAMS; s++)
            if (cpc_ml_type(s) == t && (c->requested[s] || !on))
                set_audible(c, s, on);
    } else if ((!strcmp(w[0], "AM_START") || !strcmp(w[0], "AM_FADEDIN")) && n >= 2 &&
               c->audio_mode == CPC_AUDIO_DIRECT) {
        int label = atoi(w[1]), faded = 0;
        for (s = 0; s < CPC_STREAMS; s++) {
            if (c->labels[s] != label || !c->requested[s])
                continue;
            if (!strcmp(w[0], "AM_START") && !faded++)
                hook(c, "AM_FADE %d", label);
            set_audible(c, s, 1);
        }
        if (label == c->labels[CPC_MEDIA] && c->requested[CPC_MEDIA]) {
            c->media_lost_t = 0; /* back before we paused: nothing to do */
            if (c->car_hold) {
                c->car_hold = 0;
                logf_(c, "the car gave the music back: phone plays again");
                dongle_cmd(c, CP_CMD_PLAY);
            }
        }
    } else if ((!strcmp(w[0], "AM_STOP") || !strcmp(w[0], "AM_ERROR")) && n >= 2 &&
               c->audio_mode == CPC_AUDIO_DIRECT) {
        int label = atoi(w[1]);
        for (s = 0; s < CPC_STREAMS; s++)
            if (c->labels[s] == label)
                set_audible(c, s, 0);
        if (label_needed(c, label))
            rereq_schedule(c, label);
        if (label == c->labels[CPC_MEDIA] && c->requested[CPC_MEDIA]) {
            if (c->car_hold) { /* interrupted, and now the car chose another source */
                c->car_hold = 0;
                c->car_took = 1;
                if (!c->active[CPC_MEDIA])
                    request_channel(c, CPC_MEDIA, 0);
            } else if (c->active[CPC_MEDIA]) {
                c->media_lost_pause = 0;
                c->media_lost_t = c->now + CPC_MEDIA_STOP_PAUSE_MS;
                if (!c->media_lost_t)
                    c->media_lost_t = 1;
            }
        }
    } else if (!strcmp(w[0], "AM_PAUSE") && n >= 2 && c->audio_mode == CPC_AUDIO_DIRECT) {
        int label = atoi(w[1]);
        if (label == c->labels[CPC_MEDIA] && c->requested[CPC_MEDIA] && c->active[CPC_MEDIA] && !c->media_lost_t) {
            set_audible(c, CPC_MEDIA, 0);
            c->media_lost_pause = 1;
            c->media_lost_t = c->now + CPC_MEDIA_HOLD_PAUSE_MS;
            if (!c->media_lost_t)
                c->media_lost_t = 1;
        }
    }
}

void cpc_hook_bytes(cpc *c, const char *data, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++) {
        char ch = data[i];
        if (ch == '\r')
            continue;
        if (ch != '\n') {
            if (c->rxn < sizeof(c->rx) - 1)
                c->rx[c->rxn++] = ch;
            continue;
        }
        c->rx[c->rxn] = 0;
        hook_line(c, c->rx);
        c->rxn = 0;
    }
}
