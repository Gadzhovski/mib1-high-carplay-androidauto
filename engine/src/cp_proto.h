/*
 * cp_proto.h - Carlinkit CPC200 ("Autobox"/CCPA) USB protocol: framing,
 * message builders and payload parsers. No I/O, no allocation.
 *
 * Must stay plain C99 so it builds with both modern GCC (Kali, tests) and
 * the QNX 6.5.0 SP1 toolchain (GCC 4.4) for the MIB1 High MMX.
 *
 * References:
 *   lvalen91/CPC200-CCPA_resources documentation/02_Protocol_Reference
 *   rhysmorgan134/node-CarPlay src/modules/messages
 */
#ifndef CP_PROTO_H
#define CP_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define CP_MAGIC          0x55AA55AAu
#define CP_MAGIC_CRYPT    0x55BB55BBu /* only after CP_MSG_ENABLE_CRYPT, which we never send */
#define CP_HDR_LEN        16u
#define CP_MAX_PAYLOAD    (1024u * 1024u)
#define CP_VIDEO_HDR_LEN  20u
#define CP_AUDIO_HDR_LEN  12u
#define CP_TOUCH_MAX      10000u      /* touch coordinates are normalised to 0..10000 */
#define CP_BOX_NAME_MAX   16u

/* Header "type" field */
enum cp_msg_type {
    CP_MSG_OPEN             = 0x01,
    CP_MSG_PLUGGED          = 0x02,
    CP_MSG_PHASE            = 0x03,
    CP_MSG_UNPLUGGED        = 0x04,
    CP_MSG_TOUCH            = 0x05,
    CP_MSG_VIDEO            = 0x06,
    CP_MSG_AUDIO            = 0x07,
    CP_MSG_COMMAND          = 0x08,
    CP_MSG_LOGO_TYPE        = 0x09,
    CP_MSG_BT_ADDRESS       = 0x0A,
    CP_MSG_BT_PIN           = 0x0C,
    CP_MSG_BT_NAME          = 0x0D,
    CP_MSG_WIFI_NAME        = 0x0E,
    CP_MSG_DISCONNECT_PHONE = 0x0F,
    CP_MSG_BT_PAIRED_LIST   = 0x12,
    CP_MSG_MANUFACTURER     = 0x14,
    CP_MSG_CLOSE_DONGLE     = 0x15,
    CP_MSG_MULTI_TOUCH      = 0x17,
    CP_MSG_BOX_SETTINGS     = 0x19,
    CP_MSG_MEDIA_DATA       = 0x2A,
    CP_MSG_NAVI_VIDEO       = 0x2C,
    CP_MSG_SEND_FILE        = 0x99,
    CP_MSG_HEARTBEAT        = 0xAA,
    CP_MSG_SW_VERSION       = 0xCC,
    CP_MSG_ENABLE_CRYPT     = 0xF0
};

/*
 * Command (CP_MSG_COMMAND) values. Names follow the CCPA docs; where
 * node-CarPlay disagrees the node name is noted, since node's values are
 * the ones proven on real dongles for the init sequence.
 */
enum cp_cmd {
    CP_CMD_START_RECORD_MIC   = 1,
    CP_CMD_STOP_RECORD_MIC    = 2,
    CP_CMD_REQUEST_HOST_UI    = 3,    /* phone: "back to car" pressed */
    CP_CMD_SIRI_DOWN          = 5,
    CP_CMD_SIRI_UP            = 6,
    CP_CMD_USE_CAR_MIC        = 7,
    CP_CMD_USE_BOX_MIC        = 8,
    CP_CMD_REQUEST_KEYFRAME   = 12,   /* node: "frame" */
    CP_CMD_HIDE               = 14,
    CP_CMD_USE_BOX_I2S_MIC    = 15,   /* node: "boxMic" */
    CP_CMD_NIGHT_ON           = 16,
    CP_CMD_NIGHT_OFF          = 17,
    CP_CMD_AUDIO_TRANSFER_ON  = 22,   /* docs: UseBluetoothAudio */
    CP_CMD_AUDIO_TRANSFER_OFF = 23,   /* audio comes over USB (default) */
    CP_CMD_WIFI_24G           = 24,
    CP_CMD_WIFI_5G            = 25,
    CP_CMD_REFRESH_FRAME      = 26,
    CP_CMD_STANDBY_START      = 28,
    CP_CMD_STANDBY_STOP       = 29,
    CP_CMD_BTN_LEFT           = 100,
    CP_CMD_BTN_RIGHT          = 101,
    CP_CMD_BTN_UP             = 102,
    CP_CMD_BTN_DOWN           = 103,
    CP_CMD_BTN_ENTER          = 104,  /* node: "selectDown" */
    CP_CMD_BTN_RELEASE        = 105,  /* node: "selectUp" */
    CP_CMD_BTN_BACK           = 106,
    CP_CMD_KNOB_LEFT          = 111,
    CP_CMD_KNOB_RIGHT         = 112,
    CP_CMD_KNOB_UP            = 113,  /* node: "up" */
    CP_CMD_KNOB_DOWN          = 114,  /* node: "down" */
    CP_CMD_HOME               = 200,
    CP_CMD_PLAY               = 201,
    CP_CMD_PAUSE              = 202,
    CP_CMD_PLAY_PAUSE         = 203,
    CP_CMD_NEXT               = 204,
    CP_CMD_PREV               = 205,
    CP_CMD_PHONE_ANSWER       = 300,
    CP_CMD_PHONE_HANGUP       = 301,
    CP_CMD_VIDEO_FOCUS_REQ    = 500,  /* dongle -> host */
    CP_CMD_VIDEO_FOCUS_REL    = 501,  /* dongle -> host */
    CP_CMD_WIFI_ENABLE        = 1000,
    CP_CMD_AUTOCONNECT_ENABLE = 1001,
    CP_CMD_WIFI_CONNECT       = 1002,
    CP_CMD_BT_CONNECTED       = 1007,
    CP_CMD_BT_DISCONNECTED    = 1008,
    CP_CMD_WIFI_CONNECTED     = 1009,
    CP_CMD_WIFI_DISCONNECTED  = 1010, /* status only, not a session end */
    CP_CMD_WIFI_PAIR          = 1012
};

enum cp_touch_action {
    CP_TOUCH_DOWN = 14,
    CP_TOUCH_MOVE = 15,
    CP_TOUCH_UP   = 16
};

/* AudioData command byte (payload of exactly 13 bytes) */
enum cp_audio_cmd {
    CP_AUDIO_OUTPUT_START  = 1,
    CP_AUDIO_OUTPUT_STOP   = 2,
    CP_AUDIO_INPUT_CONFIG  = 3,
    CP_AUDIO_CALL_START    = 4,
    CP_AUDIO_CALL_STOP     = 5,
    CP_AUDIO_NAVI_START    = 6,
    CP_AUDIO_NAVI_STOP     = 7,
    CP_AUDIO_SIRI_START    = 8,
    CP_AUDIO_SIRI_STOP     = 9,
    CP_AUDIO_MEDIA_START   = 10,
    CP_AUDIO_MEDIA_STOP    = 11,
    CP_AUDIO_ALERT_START   = 12,
    CP_AUDIO_ALERT_STOP    = 13,
    /* capture-verified (CCPA docs audio_protocol.md, 2026-04): */
    CP_AUDIO_INCOMING_CALL = 14, /* ringing; the ringtone follows as ALERT_START */
    CP_AUDIO_TBT_START     = 15, /* turn-by-turn pre-announcement, precedes NAVI_START */
    CP_AUDIO_NAVI_COMPLETE = 16  /* nav sequence over; notification sounds end with this, no NAVI_STOP */
};

enum cp_phone_type {
    CP_PHONE_CARPLAY      = 3,
    CP_PHONE_ANDROID_AUTO = 5
};

enum cp_status {
    CP_OK          = 0,
    CP_ERR_SHORT   = -1, /* not enough bytes / buffer too small */
    CP_ERR_MAGIC   = -2,
    CP_ERR_CHECK   = -3, /* type check word mismatch */
    CP_ERR_LENGTH  = -4, /* length > CP_MAX_PAYLOAD */
    CP_ERR_CRYPT   = -5, /* encrypted frame: we never enable crypto */
    CP_ERR_ARG     = -6
};

typedef struct {
    uint32_t type;
    uint32_t length; /* payload bytes following the header */
} cp_hdr;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t format;      /* 5 = honours keyframe requests (needed for HW decoders) */
    uint32_t packet_max;  /* 49152 */
    uint32_t box_version; /* 2 */
    uint32_t phone_mode;  /* 2 = CarPlay, 0 = the iPhone side off */
} cp_open_params;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t encoder_state; /* do not use to pick a codec - parse the SPS */
    uint32_t pts_ms;
    uint32_t flags;
    const uint8_t *data;    /* Annex-B H.264, points into the payload */
    size_t data_len;
} cp_video;

enum cp_audio_kind {
    CP_AUDIO_KIND_PCM,
    CP_AUDIO_KIND_COMMAND,
    CP_AUDIO_KIND_VOLUME
};

typedef struct {
    uint32_t decode_type;   /* see cp_audio_format() */
    float volume;
    uint32_t audio_type;    /* stream id: media/navi/call... */
    enum cp_audio_kind kind;
    int command;            /* CP_AUDIO_KIND_COMMAND: enum cp_audio_cmd */
    float volume_duration;  /* CP_AUDIO_KIND_VOLUME */
    /* CP_AUDIO_KIND_PCM: S16LE samples. Byte pointer on purpose - the
     * payload may be unaligned, and ARM faults on unaligned int16 loads. */
    const uint8_t *pcm;
    size_t pcm_bytes;
} cp_audio;

typedef struct {
    unsigned rate;
    unsigned channels;
} cp_audio_fmt;

/* Little-endian field access */
uint32_t cp_get_u32(const uint8_t *p);
void cp_put_u32(uint8_t *p, uint32_t v);

/* Header */
void cp_hdr_write(uint8_t *out, uint32_t type, uint32_t length);
int cp_hdr_parse(const uint8_t *in, cp_hdr *out);

/*
 * Builders. Each writes a complete message (header + payload) to buf and
 * returns its total length, or 0 if cap is too small / arguments invalid.
 */
size_t cp_build_simple(uint8_t *buf, size_t cap, uint32_t type);
size_t cp_build_command(uint8_t *buf, size_t cap, uint32_t cmd);
size_t cp_build_open(uint8_t *buf, size_t cap, const cp_open_params *p);
size_t cp_build_send_file(uint8_t *buf, size_t cap, const char *path,
                          const uint8_t *content, size_t content_len);
size_t cp_build_send_u32(uint8_t *buf, size_t cap, const char *path, uint32_t v);
size_t cp_build_send_string(uint8_t *buf, size_t cap, const char *path, const char *s);
size_t cp_build_box_settings(uint8_t *buf, size_t cap, uint32_t media_delay_ms,
                             uint32_t sync_time_s, uint32_t width, uint32_t height,
                             uint32_t android_mode);
size_t cp_build_touch(uint8_t *buf, size_t cap, uint32_t action, uint32_t x, uint32_t y);
/* microphone PCM to the dongle: AudioData with decode_type from the dongle's
 * INPUT_CONFIG (5 = 16 kHz mono for CarPlay), volume 0.0, audio_type 3 */
#define CP_AUDIO_TYPE_MIC 3
size_t cp_build_mic(uint8_t *buf, size_t cap, uint32_t decode_type, const uint8_t *pcm, size_t bytes);

/* Parsers. payload/len is the message body after the 16-byte header. */
int cp_parse_u32(const uint8_t *payload, size_t len, uint32_t *out);
int cp_parse_video(const uint8_t *payload, size_t len, cp_video *out);
int cp_parse_audio(const uint8_t *payload, size_t len, cp_audio *out);
int cp_audio_format(uint32_t decode_type, cp_audio_fmt *out);

/* Scale a screen coordinate to the 0..CP_TOUCH_MAX range. */
uint32_t cp_touch_scale(int pos, int extent);

const char *cp_msg_name(uint32_t type);

#endif /* CP_PROTO_H */
