/*
 * carplay_ctl.h - the CarPlay controller on the MIB, without any I/O:
 * joins the dongle session (cp_session callbacks), the HMI hook (mibcp
 * bridge lines: touch, keys, display contexts, audio arbitration) and the
 * outputs (decoder/display, audio sinks, dongle commands).
 *
 * Two screen modes:
 *  CPC_SCREEN_ML   the HMI's MirrorLink app shows our window (VISIBLE/TOUCH
 *                  events from the hook's DSIMirrorLink provider)
 *  CPC_SCREEN_OWN  we switch the display to our own context (run 7: works,
 *                  the HMI behind ignores touch); touch from the hook's
 *                  KeyPanel spy (KP_GESTURE), visibility from DM_ACTIVE_CONTEXT,
 *                  any key beside the screen goes back to the car screen,
 *                  holding > on the steering wheel always shows CarPlay,
 *                  holding < goes to the car's screen.
 * Everything it does goes through cpc_out callbacks, so it is
 * tested on the PC (tests/test_ctl.c). Not thread-safe: the caller
 * serialises all cpc_* calls (one mutex in carplayd).
 */
#ifndef CARPLAY_CTL_H
#define CARPLAY_CTL_H

#include <stddef.h>
#include <stdint.h>

#include "cp_proto.h"

enum cpc_stream { CPC_MEDIA, CPC_NAV, CPC_CALL, CPC_SIRI, CPC_ALERT, CPC_STREAMS };

/* How audio channels are obtained (selected after the car test of the routes):
 *  CPC_AUDIO_ML     ask the HMI's MirrorLink app (AUDIOREQ type 1/0), play when
 *                   it answers AUDIBLE type 1 (labels 240-244 on the RCC)
 *  CPC_AUDIO_DIRECT request RCC audio labels ourselves (AM_REQ/AM_FADE/AM_REL),
 *                   play once the connection started (AM_START) */
enum cpc_audio_mode { CPC_AUDIO_ML, CPC_AUDIO_DIRECT };

enum cpc_screen_mode { CPC_SCREEN_ML, CPC_SCREEN_OWN };

/* KeyPanel (org.dsi.ifc.keypanel.Constants of the unit's HMI): keyboards
 * KBD_FCC 1 = keys beside the screen, KBD_MFW 4 = steering wheel, 13 = front
 * touchscreen; key states KST_RELEASED 0, PRESSED 1, DOUBLEPRESSED 2,
 * LONGPRESSED 3 (and 4, 5 while held longer) */
#define CPC_KEY_SRC_PANEL 1
#define CPC_KEY_SRC_WHEEL 4
#define CPC_KEY_KNOB 16          /* KEY_DDS: the knob, not a key */
#define CPC_KNOB_MAX_STEPS 8     /* one encoder event moves CarPlay's focus at most this far */
#define CPC_KST_LONG 3
#define CPC_KEY_RIGHT 36         /* steering wheel > (right of OK): held = CarPlay, always */
#define CPC_KEY_LEFT 37          /* steering wheel <: held = the car's screen */
#define CPC_KEY_NEXT 46          /* steering wheel >>| and |<< (run 9, Golf 7) */
#define CPC_KEY_PREV 47
#define CPC_KEY_VOICE 50         /* KEY_MFW_PTT_ON (HMI constants): held = Siri */
#define CPC_KEY_PHONE 53         /* KEY_MFW_HOOK: answer / hang up a CarPlay call */
#define CPC_KEY_MEDIA 1          /* MEDIA beside the screen (panel) */

typedef struct {
    void *user;
    /* one line to the hook bridge (no newline) */
    void (*hook_send)(void *user, const char *line);
    void (*dongle_touch)(void *user, uint32_t action, uint32_t x, uint32_t y);
    void (*dongle_command)(void *user, uint32_t cmd);
    /* show/hide our video window (HMI app view visible or not) */
    void (*video_show)(void *user, int on);
    /* PCM for an audible stream, as received (fmt from cp_audio_format) */
    void (*audio_pcm)(void *user, int stream, const int16_t *pcm, size_t frames, const cp_audio_fmt *fmt);
    /* stream may play (1) or must stop and drop its buffers (0) */
    void (*audio_state)(void *user, int stream, int on);
    void (*log)(void *user, const char *line);
    /* CPC_SCREEN_OWN: switch the display to this context; report the result
     * with cpc_context() (or cpc_context_failed()) */
    void (*screen)(void *user, int context);
    /* car microphone to the dongle: start (rate/decode_type for its packets)
     * or stop. Must not block: called with the caller's lock held */
    void (*mic)(void *user, int on, unsigned rate, uint32_t decode_type);
} cpc_out;

/* why the microphone runs (bits of cpc.mic_reason) */
#define CPC_MIC_SIRI 1
#define CPC_MIC_CALL 2
#define CPC_MIC_DONGLE 4 /* StartRecordMic command */

typedef struct {
    cpc_out out;
    int audio_mode;
    int labels[CPC_STREAMS];     /* RCC labels for CPC_AUDIO_DIRECT */
    int screen_w, screen_h;      /* coordinate space of HMI touch events */
    int vp_x, vp_y, vp_w, vp_h;  /* usable viewport the HMI reported */

    int hook_up;
    int phone;                   /* CarPlay phone connected (dongle PLUGGED) */
    int connected;               /* HMI connected the "device" (MirrorLink) */
    int visible;                 /* HMI shows the app view */
    int wait_idr;                /* drop video until the next IDR frame */
    int touch_down;

    int active[CPC_STREAMS];     /* dongle says the stream runs */
    int audible[CPC_STREAMS];    /* we may play it */
    int requested[CPC_STREAMS];  /* audio channel asked for */
    int stopped[CPC_STREAMS];    /* explicitly stopped at stop_t: trailing PCM must not restart it */
    uint32_t stop_t[CPC_STREAMS], nav_t;
    int first_idr;               /* no IDR fed yet since the phone connected */
    int idr_refresh;             /* ask for one more keyframe at idr_t (first IDR can be a boot screen) */
    uint32_t idr_t;
    uint32_t idr_period_ms;      /* CarPlay shown: a fresh keyframe this often (0 off) - heals stale areas */
    uint32_t idr_next;
    unsigned long idr_periodic;  /* how many were asked for */

    /* CPC_SCREEN_OWN */
    int screen_mode;
    int own_ctx;                 /* our display context (e.g. 250) */
    int active_ctx;              /* -1 = unknown */
    int return_ctx;              /* the HMI's context to go back to */
    int pending_ctx;             /* switch asked for, not confirmed yet (-1) */
    int leaving;                 /* a car key: the HMI switches away itself, until leave_t */
    int ringing;                 /* incoming CarPlay call (INCOMING_CALL until answered/ended) */
    int siri_held;               /* voice key held: SiriButtonDown sent */
    int keys_owned;              /* ride mode keys.takeover: the hook holds voice/PHONE/MEDIA back from the
                                  * car while the phone is connected (KEYS 1/0); they are CarPlay's */
    int call_return;             /* phone key in a call: come back once the HMI's phone screen opened */
    uint32_t call_return_t;
    uint32_t leave_t;
    int auto_show;               /* show CarPlay when the phone connects */
    uint32_t phone_type;         /* the connected phone: CP_PHONE_CARPLAY / CP_PHONE_ANDROID_AUTO */
    unsigned phones_allowed;     /* CPC_PHONES_*: the launcher's Phones setting (carplayd -y) */
    int phone_ignored;           /* a phone of a type not allowed is connected: ignored */
    /* faster start: carplayd runs before the HMI's hook answers; the first
     * screen switch waits until the hook is up + hook_settle_ms (the HMI's own
     * start-up switches are over) */
    int show_pending;            /* the phone came before that: shown when it is over */
    uint32_t hook_up_t;          /* when the hook connected (0 = never) */
    unsigned hook_settle_ms;     /* carplayd -e (0 = at once, as before) */
    /* the phone's music as a car source: the car took it (AM_STOP: another
     * source) -> the phone is paused; the car interrupted it (AM_PAUSE: e.g. a
     * traffic announcement) -> paused, label kept, PLAY when it comes back */
    uint32_t media_lost_t;       /* when the phone is paused (0 = nothing due) */
    int media_lost_pause;        /* the loss was an AM_PAUSE (temporary) */
    int car_hold;                /* paused by us for an interruption: PLAY when the label returns */
    int car_took;                /* paused by us because the car switched source */
    /* the rear-view camera (HMI context 3 = HMI + displayable 17, S1054
     * declareDisplayContexts; ride 1: twice while stopped): CarPlay never
     * comes over it, and comes back after it if it was on screen before */
    int camera_on;               /* the HMI shows its camera context */
    int after_camera;            /* CarPlay again once the camera has closed */
    uint32_t after_camera_t;     /* ... at this time (the HMI's switch settled) */
    unsigned camera_events;      /* how often the camera opened (tests, logs) */

    /* microphone (Siri, calls): the dongle does echo cancelling (WebRTC) */
    int mic_label;               /* RCC label for the car mic (113; run 7: SSE_REC ch 0) */
    /* run 22: the car's own voice control (it reacts to the same voice key)
     * took 112/113 and stopped them after ~2.5 s while Siri still used them:
     * a label stopped by the car while a stream still needs it is asked for
     * again (at most CPC_REREQ_MAX times per label until it is released) */
    struct { int label, count; uint32_t due; } rereq[4];
    int mic_reason, mic_on;
    uint32_t mic_dt;             /* decode_type from INPUT_CONFIG (5 = 16 kHz mono) */
    unsigned mic_rate;
    int show_key_src, show_key_code, hold_ms; /* hold this key (code -1 = any) to toggle */
    int leave_ms;                /* car key: time the HMI gets to switch away before we do */
    int night;                   /* the car's display night design (hook VS_NIGHT), -1 = unknown */
    int media_tail;              /* MEDIA_STOP came: the phone's fade-out still plays */
    int nav_tail;                /* NAVI_STOP/COMPLETE came: what is queued still plays */
    uint32_t nav_tail_t;
    uint32_t media_tail_t, media_pcm_t;
    int key_down, key_src, key_code, key_fired;
    int knob_down;               /* right knob pressed in CarPlay: 105 at its release */
    uint32_t key_t, now;
    int last_x, last_y;

    char rx[1024];
    size_t rxn;
    unsigned long video_in, video_fed, touches, pcm_frames, pcm_dropped, keys, knob_steps, knob_events;
    /* run 21 (Siri silent): what the phone sent, per format and stream:
     * frames in, played, dropped (stream not audible / nav noise) */
    struct cpc_fmt_acc {
        uint32_t decode_type, audio_type;
        int stream;
        unsigned long in, played, not_audible, nav_noise;
    } acc[12];
    int nacc;
} cpc;

void cpc_init(cpc *c, const cpc_out *out, int screen_w, int screen_h, int audio_mode);

/* CPC_SCREEN_OWN (call after cpc_init): own_ctx is our display context */
void cpc_set_screen(cpc *c, int mode, int own_ctx);
/* show (1) or leave (0) the CarPlay screen */
void cpc_show(cpc *c, int on);
/* the display's active context (hook DM_ACTIVE_CONTEXT or a confirmed switch) */
/* the stream moves to another RCC label (its output changed, e.g. music
 * falling back from io-media to ANN2/112): released and asked for again */
void cpc_set_label(cpc *c, int stream, int label);
/* voice/PHONE/MEDIA are CarPlay's while the phone is connected (the hook's
 * Keys filter, keys.takeover=1): KEYS 1 to the hook at connect, 0 when gone */
void cpc_set_keys_owned(cpc *c, int on);
/* drives 30-59: parts of the picture stayed from an earlier screen until it
 * changed; the decoder reported nothing. A keyframe every ms while CarPlay is
 * shown repairs any such area (Carlink: every 30 s, 2 s used before). Not for
 * Android Auto (a keyframe request resets its screen). 0 = off. */
void cpc_set_idr_period(cpc *c, uint32_t ms);
void cpc_context(cpc *c, int ctx);
void cpc_context_failed(cpc *c, int ctx);
/* call every ~100 ms: key hold detection */
void cpc_tick(cpc *c, uint32_t now_ms);

/* hook bridge */
void cpc_hook_up(cpc *c, int up);
void cpc_hook_bytes(cpc *c, const char *data, size_t len);

/* dongle session events */
void cpc_phone(cpc *c, int plugged, uint32_t phone_type);
/* which phone types are used (the dongle is told too; a phone of another type
 * that connects anyway is ignored: no screen, keys or cluster) */
#define CPC_PHONES_CARPLAY 1u
#define CPC_PHONES_ANDROID 2u
#define CPC_PHONES_BOTH    3u
void cpc_set_phones(cpc *c, unsigned allowed);
/* "CarPlay", "Android Auto" or "phone" */
const char *cpc_phone_name(uint32_t phone_type);
/* returns 1 if this access unit should be fed to the decoder */
int cpc_video(cpc *c, const cp_video *v);
void cpc_audio(cpc *c, const cp_audio *a);
void cpc_command(cpc *c, uint32_t cmd);

/* MirrorLink audio connection type for a stream (Constants.AUDIOCONNECTION_*) */
int cpc_ml_type(int stream);
const char *cpc_stream_name(int stream);
/* one line per format the phone sent (frames in/played/dropped), for the log */
void cpc_audio_report(cpc *c, void (*line)(void *u, const char *text), void *u);

/* 1 if the Annex-B access unit contains an IDR slice (NAL type 5) */
int cpc_has_idr(const uint8_t *d, size_t n);

#endif
