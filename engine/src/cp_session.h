/*
 * cp_session.h - CPC200 session: message reassembly, init sequence,
 * heartbeat and typed dispatch. Transport-agnostic: the caller supplies a
 * write function and feeds received bytes in any chunk size.
 *
 * Not thread-safe. On the target, call feed/tick/send_* from one thread
 * (or serialise them with a mutex).
 */
#ifndef CP_SESSION_H
#define CP_SESSION_H

#include "cp_proto.h"

#define CP_HEARTBEAT_MS        2000u
#define CP_WIFI_CONNECT_DELAY  1000u
#define CP_OPEN_RETRY_MS       1000u
#define CP_OPEN_RETRIES        10u
/* Drives 14, 42, 59 (2026-11/12): after the phone went (out of range) or was
 * not found at the start, the dongle never connected it again by itself - in
 * 29 drives with a "phone gone" CarPlay never came back. Like Carlink /
 * AutoKit: the phone gone (Unplugged) -> the whole init sequence again after
 * CP_RESTART_MS (Open, setup, StartAutoConnect 1002); not found (1005) -> the
 * scan (1002) again every CP_RESCAN_MS while no phone is there. */
#define CP_RESTART_MS          2000u
#define CP_RESCAN_MS           15000u
#define CP_CMD_DEVICE_NOT_FOUND 1005u

/* Returns 0 when all len bytes were written. */
typedef int (*cp_write_fn)(void *ctx, const uint8_t *buf, size_t len);

typedef struct {
    void *user;
    void (*on_video)(void *user, const cp_video *v);
    void (*on_audio)(void *user, const cp_audio *a);
    void (*on_plugged)(void *user, uint32_t phone_type);
    void (*on_unplugged)(void *user);
    void (*on_command)(void *user, uint32_t cmd);
    void (*on_phase)(void *user, uint32_t phase);
    /* SoftwareVersion, BoxSettings JSON, BT/WiFi names...: NUL-terminated copy */
    void (*on_text)(void *user, uint32_t type, const char *text);
    /* Every complete frame, before typed dispatch (logging/capture). */
    void (*on_raw)(void *user, const cp_hdr *h, const uint8_t *payload);
    /* Framing problem; the stream is resynchronised automatically. */
    void (*on_error)(void *user, int status);
    /* what the session did by itself (reconnect, rescan), for the log */
    void (*on_note)(void *user, const char *text);
} cp_callbacks;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t dpi;
    uint32_t format;
    uint32_t packet_max;
    uint32_t box_version;
    uint32_t phone_mode;    /* Open: the iPhone side - 2 = CarPlay, 0 = off */
    uint32_t android_mode;  /* /etc/android_work_mode + BoxSettings: 1 = Android Auto, 0 = off */
    uint32_t media_delay_ms;
    uint32_t sync_time_s;   /* wall clock (time(NULL)); BoxSettings.syncTime */
    int night_mode;
    int right_hand_drive;
    int wifi_5g;
    uint32_t mic_cmd;       /* which mic the dongle uses */
    char box_name[CP_BOX_NAME_MAX + 1];
} cp_config;

typedef struct {
    unsigned long frames;
    unsigned long video_frames;
    unsigned long audio_frames;
    unsigned long resyncs;
    unsigned long write_errors;
} cp_stats;

typedef struct {
    cp_write_fn write;
    void *write_ctx;
    cp_callbacks cb;

    int started;
    uint32_t last_heartbeat_ms;
    int wifi_connect_pending;
    uint32_t wifi_connect_at_ms;
    /* the dongle answers Open with its own Open; until then Open is sent
     * again every second (as AutoKit does), and an answer that only came
     * after a retry gets the whole setup again (the dongle was not ready) */
    cp_config cfg;
    int opened;
    unsigned open_retries;
    uint32_t open_retry_at_ms;

    /* reconnect: a phone is there (Plugged .. Unplugged), the init again after
     * Unplugged, the scan again after DeviceNotFound */
    int phone;
    uint32_t now_ms;            /* the latest tick's clock */
    int restart_pending;
    uint32_t restart_at_ms;
    unsigned restarts;
    int rescan_pending;
    uint32_t rescan_at_ms;
    unsigned rescans;

    /* reassembly */
    uint8_t *rx;
    size_t rx_cap;
    size_t rx_have;
    int hdr_valid;
    cp_hdr hdr;

    cp_stats stats;
} cp_session;

/* MIB1 High defaults: 800x480, LHD, car mic, keyframe-on-request format. */
void cp_config_defaults(cp_config *cfg);
/* which phones the dongle accepts: "both" (default), "carplay" or "android";
 * sets phone_mode/android_mode. CP_OK, or CP_ERR_ARG for another word. */
int cp_config_phones(cp_config *cfg, const char *which);

int cp_session_init(cp_session *s, cp_write_fn write, void *write_ctx,
                    const cp_callbacks *cb);
void cp_session_free(cp_session *s);

/* Sends a heartbeat and the init sequence. now_ms: any monotonic clock. */
int cp_session_start(cp_session *s, const cp_config *cfg, uint32_t now_ms);
void cp_session_stop(cp_session *s);

/* Call regularly (e.g. every 100-500 ms): heartbeat + delayed commands. */
void cp_session_tick(cp_session *s, uint32_t now_ms);

/* Bytes received from the bulk IN endpoint, any chunking. */
void cp_session_feed(cp_session *s, const uint8_t *data, size_t len);

int cp_session_send_command(cp_session *s, uint32_t cmd);
int cp_session_send_touch(cp_session *s, uint32_t action, uint32_t x, uint32_t y);
int cp_session_request_keyframe(cp_session *s);
/* microphone PCM (S16LE mono, bytes even, <= CP_MIC_MAX_BYTES) */
#define CP_MIC_MAX_BYTES 4096
int cp_session_send_mic(cp_session *s, uint32_t decode_type, const uint8_t *pcm, size_t bytes);

#endif /* CP_SESSION_H */
