/* Host unit tests for cp_proto / cp_session. Build: make test */
#include "cp_proto.h"
#include "cp_session.h"
#include "cltext.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { failures++; fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static const uint8_t HEARTBEAT[16] = {
    0xaa, 0x55, 0xaa, 0x55, 0x00, 0x00, 0x00, 0x00,
    0xaa, 0x00, 0x00, 0x00, 0x55, 0xff, 0xff, 0xff
};

static void test_header(void)
{
    uint8_t b[64];
    cp_hdr h;

    CHECK(cp_build_simple(b, sizeof(b), CP_MSG_HEARTBEAT) == 16);
    CHECK(memcmp(b, HEARTBEAT, 16) == 0);
    CHECK(cp_hdr_parse(b, &h) == CP_OK && h.type == CP_MSG_HEARTBEAT && h.length == 0);

    b[12] ^= 1;
    CHECK(cp_hdr_parse(b, &h) == CP_ERR_CHECK);
    b[12] ^= 1;
    b[0] = 0;
    CHECK(cp_hdr_parse(b, &h) == CP_ERR_MAGIC);
    cp_put_u32(b, CP_MAGIC_CRYPT);
    CHECK(cp_hdr_parse(b, &h) == CP_ERR_CRYPT);
    cp_hdr_write(b, CP_MSG_VIDEO, CP_MAX_PAYLOAD + 1);
    CHECK(cp_hdr_parse(b, &h) == CP_ERR_LENGTH);

    CHECK(cp_build_simple(b, 15, CP_MSG_HEARTBEAT) == 0);
}

static void test_command(void)
{
    static const uint8_t expect[20] = {
        0xaa, 0x55, 0xaa, 0x55, 0x04, 0, 0, 0, 0x08, 0, 0, 0, 0xf7, 0xff, 0xff, 0xff,
        0x0c, 0, 0, 0
    };
    uint8_t b[32];

    CHECK(cp_build_command(b, sizeof(b), CP_CMD_REQUEST_KEYFRAME) == 20);
    CHECK(memcmp(b, expect, 20) == 0);
    CHECK(cp_build_command(b, 19, 1) == 0);
}

static void test_open(void)
{
    uint8_t b[64];
    cp_open_params o = { 800, 480, 30, 5, 49152, 2, 2 };

    CHECK(cp_build_open(b, sizeof(b), &o) == 16 + 28);
    CHECK(cp_get_u32(b + 4) == 28);
    CHECK(cp_get_u32(b + 16) == 800);
    CHECK(cp_get_u32(b + 20) == 480);
    CHECK(cp_get_u32(b + 24) == 30);
    CHECK(cp_get_u32(b + 28) == 5);
    CHECK(cp_get_u32(b + 32) == 49152);
    CHECK(cp_get_u32(b + 36) == 2);
    CHECK(cp_get_u32(b + 40) == 2);
}

static void test_send_file(void)
{
    uint8_t b[128];
    size_t n = cp_build_send_u32(b, sizeof(b), "/tmp/screen_dpi", 160);
    const char *name = "/tmp/screen_dpi";
    size_t nl = strlen(name) + 1;

    CHECK(n == 16 + 4 + nl + 4 + 4);
    CHECK(cp_get_u32(b + 8) == CP_MSG_SEND_FILE);
    CHECK(cp_get_u32(b + 16) == nl);
    CHECK(memcmp(b + 20, name, nl) == 0);
    CHECK(cp_get_u32(b + 20 + nl) == 4);
    CHECK(cp_get_u32(b + 24 + nl) == 160);

    CHECK(cp_build_send_string(b, sizeof(b), "/etc/box_name", "MIB") > 0);
    CHECK(cp_build_send_string(b, sizeof(b), "/etc/box_name", "0123456789abcdefX") == 0);
}

static void test_box_settings(void)
{
    uint8_t b[256];
    size_t n = cp_build_box_settings(b, sizeof(b), 300, 1700000000u, 800, 480, 1);
    const char *expect = "{\"mediaDelay\":300,\"syncTime\":1700000000,"
                         "\"androidAutoSizeW\":800,\"androidAutoSizeH\":480,"
                         "\"mediaSound\":1,\"mediaVol\":1.0,\"navVol\":1.0,\"callVol\":1.0,\"DayNightMode\":0,"
                         "\"DashboardInfo\":5,\"androidWorkMode\":1}";

    CHECK(n == 16 + strlen(expect));
    CHECK(memcmp(b + 16, expect, strlen(expect)) == 0);
    n = cp_build_box_settings(b, sizeof(b), 300, 1700000000u, 800, 480, 0);
    CHECK(n > 16 && strstr((const char *)b + 16, "\"androidWorkMode\":0}") != NULL);
}

static void test_mic(void)
{
    uint8_t b[16 + 12 + 640], pcm[640];
    cp_hdr h;
    cp_audio a;
    size_t i, n;

    for (i = 0; i < sizeof(pcm); i++)
        pcm[i] = (uint8_t)(i * 7);
    n = cp_build_mic(b, sizeof(b), 5, pcm, sizeof(pcm)); /* 20 ms at 16 kHz */
    CHECK(n == sizeof(b));
    CHECK(cp_hdr_parse(b, &h) == CP_OK && h.type == CP_MSG_AUDIO && h.length == 12 + 640);
    CHECK(cp_parse_audio(b + 16, h.length, &a) == CP_OK);
    CHECK(a.decode_type == 5 && a.volume == 0.0f && a.audio_type == 3 && a.kind == CP_AUDIO_KIND_PCM);
    CHECK(a.pcm_bytes == 640 && memcmp(a.pcm, pcm, 640) == 0);
    CHECK(cp_build_mic(b, sizeof(b) - 1, 5, pcm, sizeof(pcm)) == 0);
    CHECK(cp_build_mic(b, sizeof(b), 5, pcm, 639) == 0); /* odd: not S16 */
}

static void test_touch(void)
{
    uint8_t b[64];

    CHECK(cp_build_touch(b, sizeof(b), CP_TOUCH_DOWN, 5000, 20000) == 32);
    CHECK(cp_get_u32(b + 16) == CP_TOUCH_DOWN);
    CHECK(cp_get_u32(b + 20) == 5000);
    CHECK(cp_get_u32(b + 24) == CP_TOUCH_MAX); /* clamped */
    CHECK(cp_get_u32(b + 28) == 0);
    CHECK(cp_build_touch(b, sizeof(b), 99, 0, 0) == 0);

    CHECK(cp_touch_scale(0, 800) == 0);
    CHECK(cp_touch_scale(799, 800) == CP_TOUCH_MAX);
    CHECK(cp_touch_scale(-5, 800) == 0);
    CHECK(cp_touch_scale(400, 801) == 5000);
}

static void test_audio_parse(void)
{
    uint8_t p[12 + 8];
    cp_audio a;
    cp_audio_fmt f;
    union { float f; uint32_t u; } vol;

    vol.f = 0.5f;
    cp_put_u32(p, 4);
    cp_put_u32(p + 4, vol.u);
    cp_put_u32(p + 8, 1);

    p[12] = CP_AUDIO_NAVI_START;
    CHECK(cp_parse_audio(p, 13, &a) == CP_OK);
    CHECK(a.kind == CP_AUDIO_KIND_COMMAND && a.command == CP_AUDIO_NAVI_START);
    CHECK(a.decode_type == 4 && a.volume == 0.5f && a.audio_type == 1);

    CHECK(cp_parse_audio(p, 16, &a) == CP_OK && a.kind == CP_AUDIO_KIND_VOLUME);

    CHECK(cp_parse_audio(p, 20, &a) == CP_OK);
    CHECK(a.kind == CP_AUDIO_KIND_PCM && a.pcm == p + 12 && a.pcm_bytes == 8);

    CHECK(cp_parse_audio(p, 11, &a) == CP_ERR_SHORT);
    CHECK(cp_audio_format(4, &f) == CP_OK && f.rate == 48000 && f.channels == 2);
    CHECK(cp_audio_format(5, &f) == CP_OK && f.rate == 16000 && f.channels == 1);
    CHECK(cp_audio_format(0, &f) == CP_ERR_ARG);
    CHECK(cp_audio_format(8, &f) == CP_ERR_ARG);
}

/* ---- session tests ---- */

typedef struct {
    uint8_t buf[8192];
    size_t len;
    uint32_t types[64];
    int ntypes;
} sink;

static int sink_write(void *ctx, const uint8_t *b, size_t n)
{
    sink *k = (sink *)ctx;
    cp_hdr h;

    if (k->len + n > sizeof(k->buf))
        return -1;
    memcpy(k->buf + k->len, b, n);
    k->len += n;
    if (n >= CP_HDR_LEN && cp_hdr_parse(b, &h) == CP_OK && k->ntypes < 64)
        k->types[k->ntypes++] = h.type == CP_MSG_COMMAND ? 0x10000u | cp_get_u32(b + 16) : h.type;
    return 0;
}

typedef struct {
    int video, audio, plugged, unplugged, command, phase, text, errors;
    uint32_t last_phone, last_cmd, video_w;
    size_t video_bytes;
    uint8_t video_first;
    char text_buf[64];
} rec;

static void r_video(void *u, const cp_video *v)
{
    rec *r = (rec *)u;
    r->video++;
    r->video_w = v->width;
    r->video_bytes = v->data_len;
    r->video_first = v->data_len ? v->data[0] : 0xff;
}
static void r_audio(void *u, const cp_audio *a) { (void)a; ((rec *)u)->audio++; }
static void r_plugged(void *u, uint32_t t) { ((rec *)u)->plugged++; ((rec *)u)->last_phone = t; }
static void r_unplugged(void *u) { ((rec *)u)->unplugged++; }
static void r_command(void *u, uint32_t c) { ((rec *)u)->command++; ((rec *)u)->last_cmd = c; }
static void r_phase(void *u, uint32_t p) { (void)p; ((rec *)u)->phase++; }
static void r_text(void *u, uint32_t t, const char *s)
{
    rec *r = (rec *)u;
    (void)t;
    r->text++;
    strncpy(r->text_buf, s, sizeof(r->text_buf) - 1);
}
static void r_error(void *u, int st) { (void)st; ((rec *)u)->errors++; }

static size_t put_msg(uint8_t *out, uint32_t type, const uint8_t *payload, size_t len)
{
    cp_hdr_write(out, type, (uint32_t)len);
    if (len)
        memcpy(out + CP_HDR_LEN, payload, len);
    return CP_HDR_LEN + len;
}

static void test_session_start_and_tick(void)
{
    sink k;
    cp_session s;
    cp_config cfg;
    static const uint32_t expect[] = {
        CP_MSG_SEND_FILE, CP_MSG_SEND_FILE, CP_MSG_OPEN, CP_MSG_SEND_FILE, CP_MSG_SEND_FILE,
        CP_MSG_SEND_FILE, CP_MSG_SEND_FILE, CP_MSG_BOX_SETTINGS, CP_MSG_SEND_FILE,
        0x10000u | CP_CMD_WIFI_ENABLE, 0x10000u | CP_CMD_WIFI_5G,
        0x10000u | CP_CMD_USE_CAR_MIC, 0x10000u | CP_CMD_AUDIO_TRANSFER_OFF
    };
    int i, n = (int)(sizeof(expect) / sizeof(expect[0]));

    memset(&k, 0, sizeof(k));
    cp_config_defaults(&cfg);
    CHECK(cp_session_init(&s, sink_write, &k, NULL) == CP_OK);
    CHECK(cp_session_start(&s, &cfg, 1000) == CP_OK);
    CHECK(k.ntypes == n);
    for (i = 0; i < n && i < k.ntypes; i++)
        CHECK(k.types[i] == expect[i]);
    {   /* the dongle answers Open: no retries */
        uint8_t m[CP_HDR_LEN + 28] = {0};
        cp_session_feed(&s, m, put_msg(m, CP_MSG_OPEN, m + CP_HDR_LEN, 28));
        CHECK(s.opened == 1);
    }

    cp_session_tick(&s, 1500);
    CHECK(k.ntypes == n);                       /* nothing due yet */
    cp_session_tick(&s, 2000);
    CHECK(k.ntypes == n + 1 && k.types[n] == (0x10000u | CP_CMD_WIFI_CONNECT));
    cp_session_tick(&s, 2999);
    CHECK(k.ntypes == n + 1);
    cp_session_tick(&s, 3000);
    CHECK(k.ntypes == n + 2 && k.types[n + 1] == CP_MSG_HEARTBEAT);

    /* clock wrap-around */
    s.last_heartbeat_ms = 0xFFFFFF00u;
    cp_session_tick(&s, 0x00000700u);
    CHECK(k.types[k.ntypes - 1] == CP_MSG_HEARTBEAT);

    cp_session_free(&s);
}

static int has_text(const uint8_t *p, size_t n, const char *t)
{
    size_t i, m = strlen(t);
    for (i = 0; i + m <= n; i++)
        if (!memcmp(p + i, t, m))
            return 1;
    return 0;
}

/* which phones the dongle accepts: /etc/android_work_mode before Open (the
 * Android side reads it while handling Open) and after it, Open's phoneMode
 * (the iPhone side), BoxSettings' androidWorkMode */
static void test_session_phones(void)
{
    static const struct { const char *w; uint32_t phone, android; } t[] = {
        {"both", 2, 1}, {"carplay", 2, 0}, {"android", 0, 1}};
    int i;
    cp_config cfg;

    cp_config_defaults(&cfg);
    CHECK(cfg.phone_mode == 2 && cfg.android_mode == 1);       /* default: both */
    CHECK(cp_config_phones(&cfg, "iphone") == CP_ERR_ARG);
    CHECK(cfg.phone_mode == 2 && cfg.android_mode == 1);       /* unchanged */
    for (i = 0; i < 3; i++) {
        sink k;
        cp_session s;
        size_t off = 0;
        int awm = 0, opens = 0, box = 0, order_ok = 1;
        memset(&k, 0, sizeof(k));
        cp_config_defaults(&cfg);
        CHECK(cp_config_phones(&cfg, t[i].w) == CP_OK);
        CHECK(cp_session_init(&s, sink_write, &k, NULL) == CP_OK);
        CHECK(cp_session_start(&s, &cfg, 0) == CP_OK);
        while (off + CP_HDR_LEN <= k.len) {
            cp_hdr h;
            const uint8_t *pl = k.buf + off + CP_HDR_LEN;
            CHECK(cp_hdr_parse(k.buf + off, &h) == CP_OK);
            if (h.type == CP_MSG_SEND_FILE && !strcmp((const char *)pl + 4, "/etc/android_work_mode")) {
                uint32_t nl = cp_get_u32(pl);
                CHECK(cp_get_u32(pl + 4 + nl) == 4 && cp_get_u32(pl + 8 + nl) == t[i].android);
                if (!awm && opens)
                    order_ok = 0;                               /* the first one before Open */
                awm++;
            } else if (h.type == CP_MSG_OPEN) {
                CHECK(cp_get_u32(pl + 24) == t[i].phone);
                opens++;
            } else if (h.type == CP_MSG_BOX_SETTINGS) {
                char want[32];
                snprintf(want, sizeof(want), "\"androidWorkMode\":%u}", (unsigned)t[i].android);
                CHECK(has_text(pl, h.length, want));
                box++;
            }
            off += CP_HDR_LEN + h.length;
        }
        CHECK(awm == 2 && opens == 1 && box == 1 && order_ok);
        cp_session_free(&s);
    }
}

static void test_session_open_retry(void)
{
    sink k;
    cp_session s;
    cp_config cfg;
    uint8_t m[CP_HDR_LEN + 28];
    int n0, i, opens = 0;

    memset(&k, 0, sizeof(k));
    memset(m, 0, sizeof(m));
    cp_config_defaults(&cfg);
    CHECK(cp_session_init(&s, sink_write, &k, NULL) == CP_OK);
    CHECK(cp_session_start(&s, &cfg, 0) == CP_OK);
    n0 = k.ntypes;
    cp_session_tick(&s, 999);
    CHECK(k.ntypes == n0);                       /* no retry before 1 s */
    cp_session_tick(&s, 1000);                   /* retry 1 (and WiFi connect) */
    cp_session_tick(&s, 2000);                   /* retry 2 (+ heartbeat) */
    for (i = n0; i < k.ntypes; i++)
        opens += k.types[i] == CP_MSG_OPEN;
    CHECK(opens == 2);
    /* late answer: the whole setup once more, then no more Opens */
    n0 = k.ntypes;
    cp_session_feed(&s, m, put_msg(m, CP_MSG_OPEN, m + CP_HDR_LEN, 28));
    CHECK(k.ntypes > n0 && k.types[k.ntypes - 1] == (0x10000u | CP_CMD_AUDIO_TRANSFER_OFF));
    CHECK(k.types[n0] == CP_MSG_SEND_FILE);      /* night_mode first, no second Open */
    n0 = k.ntypes;
    cp_session_feed(&s, m, put_msg(m, CP_MSG_OPEN, m + CP_HDR_LEN, 28));
    CHECK(k.ntypes == n0);                       /* a second answer changes nothing */
    for (i = 3; i < 20; i++)
        cp_session_tick(&s, (uint32_t)i * 1000u);
    for (i = n0, opens = 0; i < k.ntypes; i++)
        opens += k.types[i] == CP_MSG_OPEN;
    CHECK(opens == 0);
    cp_session_free(&s);

    /* never answered: at most CP_OPEN_RETRIES retries */
    memset(&k, 0, sizeof(k));
    CHECK(cp_session_init(&s, sink_write, &k, NULL) == CP_OK);
    CHECK(cp_session_start(&s, &cfg, 0) == CP_OK);
    for (i = 1; i < 30; i++) {
        cp_session_tick(&s, (uint32_t)i * 1000u);
        k.len = 0;                               /* keep the byte buffer from filling */
    }
    for (i = 0, opens = 0; i < k.ntypes; i++)
        opens += k.types[i] == CP_MSG_OPEN;
    CHECK(opens >= 1 + (int)CP_OPEN_RETRIES - 2 && s.open_retries == CP_OPEN_RETRIES);
    cp_session_free(&s);
}

/* drives 14/42/59: the phone gone -> the whole init again after 2 s (it never came
 * back before); not found (1005) -> the scan (1002) again every 15 s, no phone only */
static int count_type(const sink *k, int from, uint32_t t)
{
    int i, n = 0;
    for (i = from; i < k->ntypes; i++)
        n += k->types[i] == t;
    return n;
}

static void test_session_reconnect(void)
{
    sink k;
    cp_session s;
    cp_config cfg;
    uint8_t m[CP_HDR_LEN + 28];
    uint8_t pl[4];
    int n0, i;

    memset(&k, 0, sizeof(k));
    memset(m, 0, sizeof(m));
    cp_config_defaults(&cfg);
    CHECK(cp_session_init(&s, sink_write, &k, NULL) == CP_OK);
    CHECK(cp_session_start(&s, &cfg, 0) == CP_OK);
    cp_session_feed(&s, m, put_msg(m, CP_MSG_OPEN, m + CP_HDR_LEN, 28));
    cp_session_tick(&s, 1000);                       /* the first scan */
    cp_put_u32(pl, 3);
    cp_session_feed(&s, m, put_msg(m, CP_MSG_PLUGGED, pl, 4));
    CHECK(s.phone == 1);
    for (i = 2; i < 100; i++) {                      /* streaming: nothing extra */
        cp_session_tick(&s, (uint32_t)i * 1000u);
        k.len = 0;
    }
    n0 = k.ntypes = 0;
    cp_session_tick(&s, 100000);
    cp_session_feed(&s, m, put_msg(m, CP_MSG_UNPLUGGED, NULL, 0));   /* out of range */
    CHECK(s.phone == 0 && s.restart_pending);
    cp_session_tick(&s, 101000);
    CHECK(count_type(&k, n0, CP_MSG_OPEN) == 0);     /* not at once */
    cp_session_tick(&s, 102000);
    CHECK(count_type(&k, n0, CP_MSG_OPEN) == 1 && count_type(&k, n0, CP_MSG_BOX_SETTINGS) == 1 && s.restarts == 1);
    cp_session_tick(&s, 103000);
    CHECK(count_type(&k, n0, 0x10000u | CP_CMD_WIFI_CONNECT) == 1);   /* and the scan */
    /* the phone comes back: nothing more */
    k.len = 0; n0 = k.ntypes = 0;
    cp_session_feed(&s, m, put_msg(m, CP_MSG_OPEN, m + CP_HDR_LEN, 28));
    cp_session_feed(&s, m, put_msg(m, CP_MSG_PLUGGED, pl, 4));
    for (i = 104; i < 140; i++)
        cp_session_tick(&s, (uint32_t)i * 1000u);
    CHECK(count_type(&k, n0, CP_MSG_OPEN) == 0 && count_type(&k, n0, 0x10000u | CP_CMD_WIFI_CONNECT) == 0);

    /* not found: scan again every 15 s while there is no phone */
    k.len = 0; n0 = k.ntypes = 0;
    cp_session_feed(&s, m, put_msg(m, CP_MSG_UNPLUGGED, NULL, 0));
    cp_session_tick(&s, 142000);                     /* set up again */
    cp_session_tick(&s, 143000);
    cp_put_u32(pl, CP_CMD_DEVICE_NOT_FOUND);
    cp_session_feed(&s, m, put_msg(m, CP_MSG_COMMAND, pl, 4));
    n0 = k.ntypes;
    cp_session_tick(&s, 157000);
    CHECK(count_type(&k, n0, 0x10000u | CP_CMD_WIFI_CONNECT) == 0);
    cp_session_tick(&s, 158000);
    CHECK(count_type(&k, n0, 0x10000u | CP_CMD_WIFI_CONNECT) == 1 && s.rescans == 1);
    cp_session_feed(&s, m, put_msg(m, CP_MSG_COMMAND, pl, 4));   /* still not found */
    cp_put_u32(pl, 3);
    cp_session_feed(&s, m, put_msg(m, CP_MSG_PLUGGED, pl, 4));   /* ... then found */
    n0 = k.ntypes;
    for (i = 159; i < 200; i++)
        cp_session_tick(&s, (uint32_t)i * 1000u);
    CHECK(count_type(&k, n0, 0x10000u | CP_CMD_WIFI_CONNECT) == 0 && s.restarts == 2);
    cp_session_free(&s);
}

static unsigned rng_state = 12345;
static unsigned rnd(unsigned max)
{
    rng_state = rng_state * 1103515245u + 12345u;
    return (rng_state >> 16) % max;
}

static void test_reassembly(void)
{
    static uint8_t stream[600000];
    static uint8_t big[300000];
    uint8_t p[64];
    size_t len = 0, off, i;
    cp_session s;
    cp_callbacks cb;
    sink k;
    rec r;
    int round;

    /* video frame: 20-byte header + Annex-B data */
    memset(big, 0, sizeof(big));
    cp_put_u32(big, 800);
    cp_put_u32(big + 4, 480);
    big[20] = 0x00; big[21] = 0x00; big[22] = 0x00; big[23] = 0x01; big[24] = 0x67;
    for (i = 25; i < sizeof(big); i++)
        big[i] = (uint8_t)(i * 7);

    len += put_msg(stream + len, CP_MSG_VIDEO, big, sizeof(big));
    stream[len++] = 0x13;                         /* garbage byte */
    stream[len++] = 0xaa;                         /* partial magic */
    cp_put_u32(p, CP_PHONE_CARPLAY);
    cp_put_u32(p + 4, 1);
    len += put_msg(stream + len, CP_MSG_PLUGGED, p, 8);
    memset(p, 0, 13);
    p[12] = CP_AUDIO_MEDIA_START;
    len += put_msg(stream + len, CP_MSG_AUDIO, p, 13);
    cp_put_u32(p, CP_CMD_VIDEO_FOCUS_REQ);
    len += put_msg(stream + len, CP_MSG_COMMAND, p, 4);
    len += put_msg(stream + len, CP_MSG_SW_VERSION, (const uint8_t *)"2025.10.15.1127", 15);
    len += put_msg(stream + len, CP_MSG_UNPLUGGED, NULL, 0);
    len += put_msg(stream + len, CP_MSG_VIDEO, big, 1000);

    for (round = 0; round < 50; round++) {
        memset(&cb, 0, sizeof(cb));
        memset(&r, 0, sizeof(r));
        cb.user = &r;
        cb.on_video = r_video;
        cb.on_audio = r_audio;
        cb.on_plugged = r_plugged;
        cb.on_unplugged = r_unplugged;
        cb.on_command = r_command;
        cb.on_phase = r_phase;
        cb.on_text = r_text;
        cb.on_error = r_error;
        CHECK(cp_session_init(&s, sink_write, &k, &cb) == CP_OK);

        off = 0;
        while (off < len) {
            size_t n = round == 0 ? len : 1 + rnd(round < 10 ? 7 : 70000);
            if (n > len - off)
                n = len - off;
            cp_session_feed(&s, stream + off, n);
            off += n;
        }

        CHECK(r.video == 2);
        CHECK(r.video_w == 800);
        CHECK(r.video_bytes == 1000 - 20);
        CHECK(r.video_first == 0x00);
        CHECK(r.plugged == 1 && r.last_phone == CP_PHONE_CARPLAY);
        CHECK(r.audio == 1);
        CHECK(r.command == 1 && r.last_cmd == CP_CMD_VIDEO_FOCUS_REQ);
        CHECK(r.text == 1 && strcmp(r.text_buf, "2025.10.15.1127") == 0);
        CHECK(r.unplugged == 1);
        CHECK(r.errors == 2 && s.stats.resyncs == 2);
        CHECK(s.rx_have == 0 && s.hdr_valid == 0);
        cp_session_free(&s);
    }
}

/* run 23: the phone's JSON (dongle MediaData) and Latin text for the cluster */
static void test_cltext(void)
{
    char o[128];
    long v = 0;
    const char *gm = "{\"NaviRoadName\":\"\xd0\xb1\xd1\x83\xd0\xbb. \xe2\x80\x9e\xd0\x90\xd0\xbb\xd0\xb5\xd0\xba"
                     "\xd1\x81\xd0\xb0\xd0\xbd\xd0\xb4\xd1\x8a\xd1\x80 \xd0\x9c\xd0\xb0\xd0\xbb\xd0\xb8\xd0\xbd\xd0\xbe\xd0\xb2"
                     "\xe2\x80\x9c\",\"NaviOrderType\":6,\"NaviManeuverType\":1}";
    CHECK(cl_json_str(gm, "NaviRoadName", o, sizeof(o)) && strlen(o) > 20);
    {
        char l[128];
        cl_latin(o, l, sizeof(l));
        CHECK(!strcmp(l, "bul. \"Aleksandar Malinov\"")); /* Google Maps, Sofia (laptop 2026-11-04) */
    }
    CHECK(cl_json_int(gm, "NaviManeuverType", &v) && v == 1);
    CHECK(cl_json_int(gm, "NaviOrderType", &v) && v == 6);
    CHECK(!cl_json_int(gm, "NaviTurnAngle", &v));
    CHECK(!cl_json_str(gm, "NaviOrderType", o, sizeof(o))); /* a number, not a string */
    /* a key inside a value is not a key; escapes */
    CHECK(cl_json_str("{\"a\":\"\\\"MediaSongName\\\":\",\"MediaSongName\":\"x\\\"y\\u0161\"}", "MediaSongName", o, sizeof(o)) &&
          !strcmp(o, "x\"y\xc5\xa1"));
    cl_latin(o, o, sizeof(o));
    CHECK(!strcmp(o, "x\"ys"));
    /* Bulgarian / Russian letters, accents, quotes, dashes; controls -> space; cut to the buffer */
    cl_latin("\xd0\xa9\xd1\x8a\xd1\x80\xd1\x86\xd0\xb8 \xd0\xae\xd0\xb3 \xd1\x8b\xd1\x91 Caf\xc3\xa9 Gro\xc3\x9f \xe2\x80\x93 a\tb", o, sizeof(o));
    CHECK(!strcmp(o, "Shtartsi Yug yyo Cafe Gross - a b"));
    CHECK(cl_latin("\xd0\xa9\xd0\xa9\xd0\xa9", o, 5) == 4 && !strcmp(o, "ShtS"));
    CHECK(cl_latin("\xf0\x9f\x8e\xb5 Song", o, sizeof(o)) == 5 && !strcmp(o, " Song")); /* emoji dropped */
    /* a truncated JSON (the dongle cuts nothing, but never read past the end) */
    CHECK(cl_json_str("{\"MediaSongName\":\"abc", "MediaSongName", o, sizeof(o)) && !strcmp(o, "abc"));
    CHECK(!cl_json_str("{\"MediaSongName\"", "MediaSongName", o, sizeof(o)));

    /* the song as Spotify sent it in run 23 (car, 2026-11-04) */
    {
        cl_song sg;
        memset(&sg, 0, sizeof(sg));
        CHECK(!cl_song_update(&sg, "{\"MediaSongName\":\"\",\"MediaAlbumName\":\"\",\"MediaArtistName\":\"\",\"MediaSongDuration\":0}"));
        CHECK(cl_song_update(&sg, "{\"MediaSongName\":\"home\",\"MediaAlbumName\":\"home\",\"MediaArtistName\":\"STOSLIV\",\"MediaSongDuration\":126160}"));
        CHECK(!strcmp(sg.title, "home") && !strcmp(sg.artist, "STOSLIV") && !strcmp(sg.album, "home"));
        CHECK(!cl_song_update(&sg, "{\"MediaSongDuration\":195191}"));
        CHECK(cl_song_update(&sg, "{\"MediaLyrics\":\"la di die (feat. Jaden Hossler)\",\"MediaArtistName\":\"Nessa Barrett, jxdn\"}"));
        CHECK(!strcmp(sg.title, "la di die (feat. Jaden Hossler)") && !strcmp(sg.artist, "Nessa Barrett, jxdn") && !sg.album[0]);
        CHECK(!cl_song_update(&sg, "{\"MediaLyrics\":\"Tears of Gold \xe2\x80\xa2 Faouzia\",\"MediaArtistName\":\"Listening on iPhone\"}"));
        CHECK(!strcmp(sg.artist, "Nessa Barrett, jxdn"));
        CHECK(cl_song_update(&sg, "{\"MediaSongName\":\"Tears of Gold\",\"MediaAlbumName\":\"Tears of Gold\",\"MediaArtistName\":\"Faouzia\",\"MediaSongDuration\":176118}"));
        CHECK(!cl_song_update(&sg, "{\"MediaSongPlayTime\":934}"));
        CHECK(cl_song_update(&sg, "{\"MediaLyrics\":\"MIDDLE OF THE NIGHT\",\"MediaArtistName\":\"Elley Duh\xc3\xa9\"}"));
        CHECK(!strcmp(sg.title, "MIDDLE OF THE NIGHT") && !strcmp(sg.artist, "Elley Duhe") && !sg.album[0]);
        CHECK(cl_song_update(&sg, "{\"MediaSongName\":\"a|b\"}") && !strcmp(sg.title, "a/b"));
    }

    /* the calls as the phone sent them in drive 12 (car, 2026-11-10) */
    {
        cl_call c;
        memset(&c, 0, sizeof(c));
        CHECK(!cl_call_update(&c, "{\"CallStatus\":0}") && cl_call_state(&c, 0) == 0);
        CHECK(cl_call_update(&c, "{\"CallStatus\":1,\"CallDirection\":2,\"CallID\":\"1660CE5B-67E4-4905-BB1E-B60642B67052\","
                                 "\"CallName\":\"Robin\xe2\x9d\xa4\xef\xb8\x8f\",\"CallNumber\":\"+155501001234\"}"));
        CHECK(!strcmp(c.name, "Robin") && !strcmp(c.number, "+155501001234") && c.direction == 2);
        CHECK(cl_call_state(&c, 0) == 1 && cl_call_state(&c, 1) == 2); /* ringing, then active once heard */
        CHECK(cl_call_update(&c, "{\"CallStatus\":0,\"CallDirection\":2,\"CallName\":\"Robin\xe2\x9d\xa4\xef\xb8\x8f\",\"CallNumber\":\"+155501001234\"}"));
        CHECK(c.status == 0 && !c.name[0] && !c.number[0] && cl_call_state(&c, 1) == 0);
        CHECK(cl_call_update(&c, "{\"CallStatus\":2,\"CallDirection\":1,\"CallName\":\"Robin\xe2\x9d\xa4\xef\xb8\x8f\",\"CallNumber\":\"+155 50 100-1234\"}"));
        CHECK(!strcmp(c.number, "+155501001234") && cl_call_state(&c, 0) == 3); /* dialing */
        CHECK(cl_call_update(&c, "{\"CallStatus\":3}") && cl_call_state(&c, 0) == 3);
        CHECK(cl_call_update(&c, "{\"CallStatus\":4}") && cl_call_state(&c, 0) == 2); /* active */
        CHECK(!cl_call_update(&c, "{\"CallStatus\":4}"));
        CHECK(cl_call_update(&c, "{\"CallStatus\":1,\"CallName\":\"\xd0\xa1\xd0\xb0\xd1\x88\xd0\xb0|x\"}") && !strcmp(c.name, "Sasha/x"));
    }
}

int main(void)
{
    test_header();
    test_command();
    test_open();
    test_send_file();
    test_box_settings();
    test_mic();
    test_touch();
    test_audio_parse();
    test_session_start_and_tick();
    test_session_open_retry();
    test_session_reconnect();
    test_session_phones();
    test_reassembly();
    test_cltext();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
