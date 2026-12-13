#include "cp_session.h"

#include <stdlib.h>
#include <string.h>

#define TX_SCRATCH 512

void cp_config_defaults(cp_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->width = 800;
    cfg->height = 480;
    cfg->fps = 30;
    cfg->dpi = 160;
    cfg->format = 5;
    cfg->packet_max = 49152;
    cfg->box_version = 2;
    cfg->phone_mode = 2;
    cfg->android_mode = 1;
    cfg->media_delay_ms = 300;
    cfg->wifi_5g = 1;
    /* the CCPA has no microphone of its own: the host sends the car's mic
     * (AutoKit and Carlink send UseCarMic + UseBoxTransAudio) */
    cfg->mic_cmd = CP_CMD_USE_CAR_MIC;
    strcpy(cfg->box_name, "MIB");
}

int cp_config_phones(cp_config *cfg, const char *which)
{
    if (!cfg || !which)
        return CP_ERR_ARG;
    if (!strcmp(which, "both")) {
        cfg->phone_mode = 2;
        cfg->android_mode = 1;
    } else if (!strcmp(which, "carplay")) {
        cfg->phone_mode = 2;
        cfg->android_mode = 0;
    } else if (!strcmp(which, "android")) {
        cfg->phone_mode = 0;
        cfg->android_mode = 1;
    } else {
        return CP_ERR_ARG;
    }
    return CP_OK;
}

int cp_session_init(cp_session *s, cp_write_fn write, void *write_ctx,
                    const cp_callbacks *cb)
{
    if (!s || !write)
        return CP_ERR_ARG;
    memset(s, 0, sizeof(*s));
    s->write = write;
    s->write_ctx = write_ctx;
    if (cb)
        s->cb = *cb;
    s->rx_cap = 64 * 1024;
    s->rx = (uint8_t *)malloc(s->rx_cap);
    return s->rx ? CP_OK : CP_ERR_ARG;
}

void cp_session_free(cp_session *s)
{
    if (!s)
        return;
    free(s->rx);
    s->rx = NULL;
    s->rx_cap = 0;
}

static int send_buf(cp_session *s, const uint8_t *buf, size_t len)
{
    if (len == 0)
        return CP_ERR_ARG;
    if (s->write(s->write_ctx, buf, len) != 0) {
        s->stats.write_errors++;
        return CP_ERR_SHORT;
    }
    return CP_OK;
}

static int send_heartbeat(cp_session *s, uint32_t now_ms)
{
    uint8_t buf[CP_HDR_LEN];

    s->last_heartbeat_ms = now_ms;
    return send_buf(s, buf, cp_build_simple(buf, sizeof(buf), CP_MSG_HEARTBEAT));
}

int cp_session_send_command(cp_session *s, uint32_t cmd)
{
    uint8_t buf[CP_HDR_LEN + 4];

    return send_buf(s, buf, cp_build_command(buf, sizeof(buf), cmd));
}

int cp_session_send_touch(cp_session *s, uint32_t action, uint32_t x, uint32_t y)
{
    uint8_t buf[CP_HDR_LEN + 16];

    return send_buf(s, buf, cp_build_touch(buf, sizeof(buf), action, x, y));
}

int cp_session_request_keyframe(cp_session *s)
{
    return cp_session_send_command(s, CP_CMD_REQUEST_KEYFRAME);
}

int cp_session_send_mic(cp_session *s, uint32_t decode_type, const uint8_t *pcm, size_t bytes)
{
    uint8_t buf[CP_HDR_LEN + CP_AUDIO_HDR_LEN + CP_MIC_MAX_BYTES];

    if (bytes > CP_MIC_MAX_BYTES)
        return CP_ERR_ARG;
    return send_buf(s, buf, cp_build_mic(buf, sizeof(buf), decode_type, pcm, bytes));
}

static int send_open(cp_session *s)
{
    uint8_t buf[TX_SCRATCH];
    cp_open_params op;
    const cp_config *cfg = &s->cfg;

    op.width = cfg->width;
    op.height = cfg->height;
    op.fps = cfg->fps;
    op.format = cfg->format;
    op.packet_max = cfg->packet_max;
    op.box_version = cfg->box_version;
    op.phone_mode = cfg->phone_mode;
    return send_buf(s, buf, cp_build_open(buf, sizeof(buf), &op));
}

/* everything after Open (AutoKit's sendConfig order: modes, names, mic,
 * WiFi band, audio over USB, BoxSettings) */
static int send_setup(cp_session *s)
{
    uint8_t buf[TX_SCRATCH];
    const cp_config *cfg = &s->cfg;
    int rc = CP_OK;

    rc |= send_buf(s, buf, cp_build_send_u32(buf, sizeof(buf), "/tmp/night_mode",
                                             cfg->night_mode ? 1u : 0u));
    rc |= send_buf(s, buf, cp_build_send_u32(buf, sizeof(buf), "/tmp/hand_drive_mode",
                                             cfg->right_hand_drive ? 1u : 0u));
    /* 0 = the dongle's default (slow) charging GPIO; only matters for a phone
     * cabled to the dongle. AutoKit's default; node-CarPlay sends 1 */
    rc |= send_buf(s, buf, cp_build_send_u32(buf, sizeof(buf), "/tmp/charge_mode", 0u));
    rc |= send_buf(s, buf, cp_build_send_string(buf, sizeof(buf), "/etc/box_name",
                                                cfg->box_name));
    rc |= send_buf(s, buf, cp_build_box_settings(buf, sizeof(buf), cfg->media_delay_ms,
                                                 cfg->sync_time_s, cfg->width, cfg->height,
                                                 cfg->android_mode));
    /* the Android side once more after Open (as node-CarPlay sends it) */
    rc |= send_buf(s, buf, cp_build_send_u32(buf, sizeof(buf), "/etc/android_work_mode",
                                             cfg->android_mode));
    rc |= cp_session_send_command(s, CP_CMD_WIFI_ENABLE);
    rc |= cp_session_send_command(s, cfg->wifi_5g ? CP_CMD_WIFI_5G : CP_CMD_WIFI_24G);
    rc |= cp_session_send_command(s, cfg->mic_cmd);
    /* UseBoxTransAudio: BtAudio=0, audio to us over USB. Kept by the dongle across
     * power cycles; 1 (cmd 22, or set in its web page) sends media to Bluetooth */
    rc |= cp_session_send_command(s, CP_CMD_AUDIO_TRANSFER_OFF);
    return rc;
}

static int send_init(cp_session *s, uint32_t now_ms);

int cp_session_start(cp_session *s, const cp_config *cfg, uint32_t now_ms)
{
    if (!s || !cfg)
        return CP_ERR_ARG;
    s->cfg = *cfg;

    /* The heartbeat timer starts before the init messages, but the first one
     * goes out one interval later, not at t=0 (CCPA heartbeat_analysis.md;
     * node-CarPlay does the same). */
    s->last_heartbeat_ms = now_ms;
    s->now_ms = now_ms;
    s->phone = 0;
    s->restart_pending = s->rescan_pending = 0;
    return send_init(s, now_ms);
}

/* the init sequence: at the start, and again after the phone went */
static int send_init(cp_session *s, uint32_t now_ms)
{
    uint8_t buf[TX_SCRATCH];
    const cp_config *cfg = &s->cfg;
    int rc = CP_OK;

    rc |= send_buf(s, buf, cp_build_send_u32(buf, sizeof(buf), "/tmp/screen_dpi", cfg->dpi));
    /* which phones: the Android side reads /etc/android_work_mode while it
     * handles Open (CCPA docs, ProceessCmdOpen: 1 = Android Auto, 0 = idle;
     * it resets to 0 when a phone disconnects), the iPhone side takes Open's
     * phoneMode (2 = CarPlay, 0 = idle) */
    rc |= send_buf(s, buf, cp_build_send_u32(buf, sizeof(buf), "/etc/android_work_mode",
                                             cfg->android_mode));
    rc |= send_open(s);
    rc |= send_setup(s);

    s->started = 1;
    s->opened = 0;
    s->open_retries = 0;
    s->open_retry_at_ms = now_ms + CP_OPEN_RETRY_MS;
    s->wifi_connect_pending = 1;
    s->wifi_connect_at_ms = now_ms + CP_WIFI_CONNECT_DELAY;
    return rc == CP_OK ? CP_OK : CP_ERR_SHORT;
}

void cp_session_stop(cp_session *s)
{
    s->started = 0;
    s->wifi_connect_pending = 0;
    s->rx_have = 0;
    s->hdr_valid = 0;
}

static void note(cp_session *s, const char *t)
{
    if (s->cb.on_note)
        s->cb.on_note(s->cb.user, t);
}

void cp_session_tick(cp_session *s, uint32_t now_ms)
{
    if (!s->started)
        return;
    s->now_ms = now_ms;
    if (s->restart_pending && (int32_t)(now_ms - s->restart_at_ms) >= 0) {
        s->restart_pending = 0;
        s->rescan_pending = 0;
        s->restarts++;
        note(s, "the phone went: the dongle set up again (Open, settings, scan) so it can come back");
        send_init(s, now_ms);
    }
    if (s->rescan_pending && (int32_t)(now_ms - s->rescan_at_ms) >= 0) {
        s->rescan_pending = 0;
        if (!s->phone) {
            s->rescans++;
            note(s, "no phone found: the dongle scans again");
            cp_session_send_command(s, CP_CMD_WIFI_CONNECT);
        }
    }
    /* unsigned subtraction handles clock wrap-around */
    if (s->wifi_connect_pending && (int32_t)(now_ms - s->wifi_connect_at_ms) >= 0) {
        s->wifi_connect_pending = 0;
        cp_session_send_command(s, CP_CMD_WIFI_CONNECT);
    }
    if (!s->opened && s->open_retries < CP_OPEN_RETRIES &&
        (int32_t)(now_ms - s->open_retry_at_ms) >= 0) {
        s->open_retries++;
        s->open_retry_at_ms = now_ms + CP_OPEN_RETRY_MS;
        send_open(s);
    }
    if (now_ms - s->last_heartbeat_ms >= CP_HEARTBEAT_MS)
        send_heartbeat(s, now_ms);
}

static void emit_text(cp_session *s, uint32_t type, const uint8_t *p, size_t len)
{
    char tmp[512];
    size_t n = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;

    if (!s->cb.on_text)
        return;
    memcpy(tmp, p, n);
    tmp[n] = '\0';
    s->cb.on_text(s->cb.user, type, tmp);
}

static void dispatch(cp_session *s, const cp_hdr *h, const uint8_t *p)
{
    void *u = s->cb.user;
    uint32_t v;

    s->stats.frames++;
    if (s->cb.on_raw)
        s->cb.on_raw(u, h, p);

    switch (h->type) {
    case CP_MSG_VIDEO: {
        cp_video vid;
        s->stats.video_frames++;
        if (s->cb.on_video && cp_parse_video(p, h->length, &vid) == CP_OK)
            s->cb.on_video(u, &vid);
        break;
    }
    case CP_MSG_AUDIO: {
        cp_audio aud;
        s->stats.audio_frames++;
        if (s->cb.on_audio && cp_parse_audio(p, h->length, &aud) == CP_OK)
            s->cb.on_audio(u, &aud);
        break;
    }
    case CP_MSG_PLUGGED:
        s->phone = 1;
        s->restart_pending = s->rescan_pending = 0;
        if (s->cb.on_plugged && cp_parse_u32(p, h->length, &v) == CP_OK)
            s->cb.on_plugged(u, v);
        break;
    case CP_MSG_UNPLUGGED:
        s->phone = 0;
        if (s->started && !s->restart_pending) {
            s->restart_pending = 1;
            s->restart_at_ms = s->now_ms + CP_RESTART_MS;
        }
        if (s->cb.on_unplugged)
            s->cb.on_unplugged(u);
        break;
    case CP_MSG_COMMAND:
        if (cp_parse_u32(p, h->length, &v) == CP_OK) {
            if (v == CP_CMD_DEVICE_NOT_FOUND && !s->phone && s->started && !s->restart_pending) {
                s->rescan_pending = 1;
                s->rescan_at_ms = s->now_ms + CP_RESCAN_MS;
            }
            if (s->cb.on_command)
                s->cb.on_command(u, v);
        }
        break;
    case CP_MSG_OPEN: /* the dongle's answer to our Open */
        if (!s->opened) {
            s->opened = 1;
            if (s->open_retries)
                send_setup(s); /* it was not ready for the first setup */
        }
        break;
    case CP_MSG_PHASE:
        if (s->cb.on_phase && cp_parse_u32(p, h->length, &v) == CP_OK)
            s->cb.on_phase(u, v);
        break;
    case CP_MSG_SW_VERSION:
    case CP_MSG_BOX_SETTINGS:
    case CP_MSG_BT_ADDRESS:
    case CP_MSG_BT_PIN:
    case CP_MSG_BT_NAME:
    case CP_MSG_WIFI_NAME:
    case CP_MSG_BT_PAIRED_LIST:
        emit_text(s, h->type, p, h->length);
        break;
    default:
        break;
    }
}

static int ensure_rx(cp_session *s, size_t need)
{
    uint8_t *n;
    size_t cap;

    if (need <= s->rx_cap)
        return 1;
    cap = s->rx_cap;
    while (cap < need)
        cap *= 2;
    n = (uint8_t *)realloc(s->rx, cap);
    if (!n)
        return 0;
    s->rx = n;
    s->rx_cap = cap;
    return 1;
}

void cp_session_feed(cp_session *s, const uint8_t *data, size_t len)
{
    while (len > 0) {
        size_t want = s->hdr_valid ? CP_HDR_LEN + s->hdr.length : CP_HDR_LEN;
        size_t n = want - s->rx_have;

        if (n > len)
            n = len;
        memcpy(s->rx + s->rx_have, data, n);
        s->rx_have += n;
        data += n;
        len -= n;
        if (s->rx_have < want)
            break;

        if (!s->hdr_valid) {
            int rc = cp_hdr_parse(s->rx, &s->hdr);
            if (rc != CP_OK) {
                /* Lost sync: drop one byte and look for the next magic. */
                s->stats.resyncs++;
                if (s->cb.on_error)
                    s->cb.on_error(s->cb.user, rc);
                memmove(s->rx, s->rx + 1, CP_HDR_LEN - 1);
                s->rx_have = CP_HDR_LEN - 1;
                continue;
            }
            if (!ensure_rx(s, CP_HDR_LEN + s->hdr.length)) {
                if (s->cb.on_error)
                    s->cb.on_error(s->cb.user, CP_ERR_LENGTH);
                s->rx_have = 0;
                continue;
            }
            s->hdr_valid = 1;
            if (s->hdr.length > 0)
                continue;
        }

        dispatch(s, &s->hdr, s->rx + CP_HDR_LEN);
        s->rx_have = 0;
        s->hdr_valid = 0;
    }
}
