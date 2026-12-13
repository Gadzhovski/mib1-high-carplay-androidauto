#include "cp_proto.h"

#include <stdio.h>
#include <string.h>

uint32_t cp_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void cp_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static float get_f32(const uint8_t *p)
{
    union { uint32_t u; float f; } c;
    c.u = cp_get_u32(p);
    return c.f;
}

void cp_hdr_write(uint8_t *out, uint32_t type, uint32_t length)
{
    cp_put_u32(out, CP_MAGIC);
    cp_put_u32(out + 4, length);
    cp_put_u32(out + 8, type);
    cp_put_u32(out + 12, ~type);
}

int cp_hdr_parse(const uint8_t *in, cp_hdr *out)
{
    uint32_t magic = cp_get_u32(in);
    uint32_t length = cp_get_u32(in + 4);
    uint32_t type = cp_get_u32(in + 8);

    if (magic == CP_MAGIC_CRYPT)
        return CP_ERR_CRYPT;
    if (magic != CP_MAGIC)
        return CP_ERR_MAGIC;
    if (cp_get_u32(in + 12) != (uint32_t)~type)
        return CP_ERR_CHECK;
    if (length > CP_MAX_PAYLOAD)
        return CP_ERR_LENGTH;
    out->type = type;
    out->length = length;
    return CP_OK;
}

/* Reserve header + payload in buf; returns payload pointer or NULL. */
static uint8_t *begin(uint8_t *buf, size_t cap, uint32_t type, size_t payload_len)
{
    if (!buf || payload_len > CP_MAX_PAYLOAD || cap < CP_HDR_LEN + payload_len)
        return NULL;
    cp_hdr_write(buf, type, (uint32_t)payload_len);
    return buf + CP_HDR_LEN;
}

size_t cp_build_simple(uint8_t *buf, size_t cap, uint32_t type)
{
    return begin(buf, cap, type, 0) ? CP_HDR_LEN : 0;
}

size_t cp_build_command(uint8_t *buf, size_t cap, uint32_t cmd)
{
    uint8_t *p = begin(buf, cap, CP_MSG_COMMAND, 4);

    if (!p)
        return 0;
    cp_put_u32(p, cmd);
    return CP_HDR_LEN + 4;
}

size_t cp_build_open(uint8_t *buf, size_t cap, const cp_open_params *o)
{
    uint8_t *p;

    if (!o)
        return 0;
    p = begin(buf, cap, CP_MSG_OPEN, 28);
    if (!p)
        return 0;
    cp_put_u32(p, o->width);
    cp_put_u32(p + 4, o->height);
    cp_put_u32(p + 8, o->fps);
    cp_put_u32(p + 12, o->format);
    cp_put_u32(p + 16, o->packet_max);
    cp_put_u32(p + 20, o->box_version);
    cp_put_u32(p + 24, o->phone_mode);
    return CP_HDR_LEN + 28;
}

/* Payload: u32 name_len (incl. NUL), name\0, u32 content_len, content */
size_t cp_build_send_file(uint8_t *buf, size_t cap, const char *path,
                          const uint8_t *content, size_t content_len)
{
    size_t name_len, total;
    uint8_t *p;

    if (!path || (!content && content_len))
        return 0;
    name_len = strlen(path) + 1;
    total = 4 + name_len + 4 + content_len;
    p = begin(buf, cap, CP_MSG_SEND_FILE, total);
    if (!p)
        return 0;
    cp_put_u32(p, (uint32_t)name_len);
    memcpy(p + 4, path, name_len);
    cp_put_u32(p + 4 + name_len, (uint32_t)content_len);
    if (content_len)
        memcpy(p + 8 + name_len, content, content_len);
    return CP_HDR_LEN + total;
}

size_t cp_build_send_u32(uint8_t *buf, size_t cap, const char *path, uint32_t v)
{
    uint8_t tmp[4];

    cp_put_u32(tmp, v);
    return cp_build_send_file(buf, cap, path, tmp, sizeof(tmp));
}

size_t cp_build_send_string(uint8_t *buf, size_t cap, const char *path, const char *s)
{
    size_t n;

    if (!s)
        return 0;
    n = strlen(s);
    if (n > CP_BOX_NAME_MAX) /* the dongle only accepts short strings */
        return 0;
    return cp_build_send_file(buf, cap, path, (const uint8_t *)s, n);
}

size_t cp_build_box_settings(uint8_t *buf, size_t cap, uint32_t media_delay_ms,
                             uint32_t sync_time_s, uint32_t width, uint32_t height,
                             uint32_t android_mode)
{
    char json[384];
    int n;
    uint8_t *p;

    /* node-CarPlay's keys ("syncTime" is in seconds despite the name), plus:
     * "mediaSound":1 = media at 48 kHz (the dongle keeps MediaQuality across
     * power cycles; 0 = 44.1 kHz, which we would have to convert), and the
     * head unit volumes at 1.0 as the CCPA host guide sends them, and
     * "DayNightMode":0 = night/day follows our commands 16/17 (the dongle's
     * default 2 forces night and ignores them - laptop test 2026-11-03; kept
     * in its config like MediaQuality), and "DashboardInfo":5 = the phone's
     * now-playing (bit 0) and route guidance (bit 2, MediaData subtype 200
     * NaviJSON) for the car's instrument cluster (CCPA docs, configuration.md;
     * call state comes anyway), and "androidWorkMode" = the Android side
     * (1 = Android Auto, 0 = off; the dongle also writes it to
     * /etc/android_work_mode). */
    n = snprintf(json, sizeof(json),
                 "{\"mediaDelay\":%lu,\"syncTime\":%lu,"
                 "\"androidAutoSizeW\":%lu,\"androidAutoSizeH\":%lu,"
                 "\"mediaSound\":1,\"mediaVol\":1.0,\"navVol\":1.0,\"callVol\":1.0,\"DayNightMode\":0,"
                 "\"DashboardInfo\":5,\"androidWorkMode\":%lu}",
                 (unsigned long)media_delay_ms, (unsigned long)sync_time_s,
                 (unsigned long)width, (unsigned long)height, (unsigned long)android_mode);
    if (n < 0 || (size_t)n >= sizeof(json))
        return 0;
    p = begin(buf, cap, CP_MSG_BOX_SETTINGS, (size_t)n);
    if (!p)
        return 0;
    memcpy(p, json, (size_t)n);
    return CP_HDR_LEN + (size_t)n;
}

size_t cp_build_mic(uint8_t *buf, size_t cap, uint32_t decode_type, const uint8_t *pcm, size_t bytes)
{
    uint8_t *p;

    if (!pcm || !bytes || (bytes & 1))
        return 0;
    p = begin(buf, cap, CP_MSG_AUDIO, CP_AUDIO_HDR_LEN + bytes);
    if (!p)
        return 0;
    cp_put_u32(p, decode_type);
    cp_put_u32(p + 4, 0); /* volume 0.0f */
    cp_put_u32(p + 8, CP_AUDIO_TYPE_MIC);
    memcpy(p + CP_AUDIO_HDR_LEN, pcm, bytes);
    return CP_HDR_LEN + CP_AUDIO_HDR_LEN + bytes;
}

size_t cp_build_touch(uint8_t *buf, size_t cap, uint32_t action, uint32_t x, uint32_t y)
{
    uint8_t *p;

    if (action != CP_TOUCH_DOWN && action != CP_TOUCH_MOVE && action != CP_TOUCH_UP)
        return 0;
    p = begin(buf, cap, CP_MSG_TOUCH, 16);
    if (!p)
        return 0;
    cp_put_u32(p, action);
    cp_put_u32(p + 4, x > CP_TOUCH_MAX ? CP_TOUCH_MAX : x);
    cp_put_u32(p + 8, y > CP_TOUCH_MAX ? CP_TOUCH_MAX : y);
    cp_put_u32(p + 12, 0); /* flags */
    return CP_HDR_LEN + 16;
}

int cp_parse_u32(const uint8_t *payload, size_t len, uint32_t *out)
{
    if (!payload || len < 4)
        return CP_ERR_SHORT;
    *out = cp_get_u32(payload);
    return CP_OK;
}

int cp_parse_video(const uint8_t *payload, size_t len, cp_video *out)
{
    if (!payload || len < CP_VIDEO_HDR_LEN)
        return CP_ERR_SHORT;
    out->width = cp_get_u32(payload);
    out->height = cp_get_u32(payload + 4);
    out->encoder_state = cp_get_u32(payload + 8);
    out->pts_ms = cp_get_u32(payload + 12);
    out->flags = cp_get_u32(payload + 16);
    out->data = payload + CP_VIDEO_HDR_LEN;
    out->data_len = len - CP_VIDEO_HDR_LEN;
    return CP_OK;
}

int cp_parse_audio(const uint8_t *payload, size_t len, cp_audio *out)
{
    size_t extra;

    if (!payload || len < CP_AUDIO_HDR_LEN)
        return CP_ERR_SHORT;
    memset(out, 0, sizeof(*out));
    out->decode_type = cp_get_u32(payload);
    out->volume = get_f32(payload + 4);
    out->audio_type = cp_get_u32(payload + 8);
    extra = len - CP_AUDIO_HDR_LEN;
    if (extra == 1) {
        out->kind = CP_AUDIO_KIND_COMMAND;
        out->command = (int)(int8_t)payload[CP_AUDIO_HDR_LEN];
    } else if (extra == 4) {
        out->kind = CP_AUDIO_KIND_VOLUME;
        out->volume_duration = get_f32(payload + CP_AUDIO_HDR_LEN);
    } else {
        out->kind = CP_AUDIO_KIND_PCM;
        out->pcm = payload + CP_AUDIO_HDR_LEN;
        out->pcm_bytes = extra & ~(size_t)1;
    }
    return CP_OK;
}

int cp_audio_format(uint32_t decode_type, cp_audio_fmt *out)
{
    static const cp_audio_fmt table[] = {
        { 0, 0 },
        { 44100, 2 }, /* 1 */
        { 44100, 2 }, /* 2 */
        { 8000, 1 },  /* 3: call (narrowband) */
        { 48000, 2 }, /* 4 */
        { 16000, 1 }, /* 5: call / Siri */
        { 24000, 1 }, /* 6 */
        { 16000, 2 }  /* 7 */
    };

    if (decode_type == 0 || decode_type >= sizeof(table) / sizeof(table[0]))
        return CP_ERR_ARG;
    *out = table[decode_type];
    return CP_OK;
}

uint32_t cp_touch_scale(int pos, int extent)
{
    if (extent <= 1 || pos <= 0)
        return 0;
    if (pos >= extent - 1)
        return CP_TOUCH_MAX;
    return (uint32_t)(((uint64_t)pos * CP_TOUCH_MAX) / (uint64_t)(extent - 1));
}

const char *cp_msg_name(uint32_t type)
{
    switch (type) {
    case CP_MSG_OPEN:             return "Open";
    case CP_MSG_PLUGGED:          return "Plugged";
    case CP_MSG_PHASE:            return "Phase";
    case CP_MSG_UNPLUGGED:        return "Unplugged";
    case CP_MSG_TOUCH:            return "Touch";
    case CP_MSG_VIDEO:            return "Video";
    case CP_MSG_AUDIO:            return "Audio";
    case CP_MSG_COMMAND:          return "Command";
    case CP_MSG_LOGO_TYPE:        return "LogoType";
    case CP_MSG_BT_ADDRESS:       return "BtAddress";
    case CP_MSG_BT_PIN:           return "BtPin";
    case CP_MSG_BT_NAME:          return "BtName";
    case CP_MSG_WIFI_NAME:        return "WifiName";
    case CP_MSG_DISCONNECT_PHONE: return "DisconnectPhone";
    case CP_MSG_BT_PAIRED_LIST:   return "BtPairedList";
    case CP_MSG_MANUFACTURER:     return "Manufacturer";
    case CP_MSG_CLOSE_DONGLE:     return "CloseDongle";
    case CP_MSG_MULTI_TOUCH:      return "MultiTouch";
    case CP_MSG_BOX_SETTINGS:     return "BoxSettings";
    case CP_MSG_MEDIA_DATA:       return "MediaData";
    case CP_MSG_NAVI_VIDEO:       return "NaviVideo";
    case CP_MSG_SEND_FILE:        return "SendFile";
    case CP_MSG_HEARTBEAT:        return "HeartBeat";
    case CP_MSG_SW_VERSION:       return "SoftwareVersion";
    case CP_MSG_ENABLE_CRYPT:     return "EnableCrypt";
    default:                      return "Unknown";
    }
}
