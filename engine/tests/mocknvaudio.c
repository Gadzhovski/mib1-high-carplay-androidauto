/*
 * mocknvaudio.c - stand-in for the MIB's libnvaudio.so (PC tests of
 * target/audio_out.c "nv:" outputs). Same calls as /armle/sbin/nvaudio_play:
 * open(&h, "ANN1"), info(h, &info) (info[0] = 512 frames per fragment),
 * create_metadata (MPL1), write(h, buf, bytes, &meta, 15) of exactly one
 * fragment, close(h). Writes are checked like the real path would need them
 * (whole fragments, metadata on MPL1), appended to $MOCKNV_DIR/<DEV>.raw and
 * paced at 48 kHz; a summary line per device goes to $MOCKNV_DIR/<DEV>.log.
 * SSE_REC is the capture device (run 7: 48 kHz, 6 channels, the car mic on
 * channel 0): reads of one fragment get a 1 kHz tone at -20 dBFS on channel 0,
 * silence elsewhere, paced at 48 kHz.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FRAG 512

typedef struct {
    char dev[16];
    FILE *raw;
    unsigned ch;
    int meta;
    unsigned long writes, bytes, bad;
    unsigned long reads, phase;
} mock_h;

static const char *dir(void)
{
    const char *d = getenv("MOCKNV_DIR");
    return d ? d : "/tmp";
}

int nvaudio_pcm_open(void **h, const char *dev)
{
    mock_h *m;
    char path[512];
    if (strcmp(dev, "ANN1") && strcmp(dev, "ANN2") && strcmp(dev, "MPL1") && strcmp(dev, "SSE_REC"))
        return -1; /* MPL2: "Unsupported path!" in nvaudio_play */
    m = calloc(1, sizeof(*m));
    if (!m)
        return -1;
    snprintf(m->dev, sizeof(m->dev), "%s", dev);
    snprintf(path, sizeof(path), "%s/%s.raw", dir(), dev);
    m->raw = fopen(path, "ab");
    *h = m;
    return 0;
}

int nvaudio_pcm_info(void *h, void *info)
{
    unsigned *i = (unsigned *)info;
    i[0] = FRAG; /* num samples */
    i[1] = strcmp(((mock_h *)h)->dev, "SSE_REC") ? 1 : 6; /* channels */
    i[2] = 2;    /* sample size */
    i[3] = 3;    /* fragments */
    i[4] = 48000;
    return 0;
}

int nvaudio_create_metadata(void *h, void *fmt, void *meta)
{
    mock_h *m = (mock_h *)h;
    unsigned char *f = (unsigned char *)fmt;
    unsigned rate;
    memcpy(&rate, f + 8, 4);
    if (strcmp(m->dev, "MPL1") || (f[1] != 0x20 && f[1] != 0xC0) || f[4] != 16 || rate != 48000)
        return -2;
    m->ch = f[1] == 0x20 ? 1 : 2;
    m->meta = 1;
    memset(meta, 0xA5, 8);
    return 0;
}

int nvaudio_pcm_write(void *h, const void *buf, int bytes, void *meta, int arg)
{
    mock_h *m = (mock_h *)h;
    struct timespec ts = { 0, (long)((long long)FRAG * 1000000000LL / 48000) };
    unsigned ch = m->ch ? m->ch : 1;
    if (bytes != (int)(FRAG * 2 * ch) || !meta || arg != 15 || (!strcmp(m->dev, "MPL1") && !m->meta)) {
        m->bad++;
        return -3;
    }
    if (m->raw)
        fwrite(buf, 1, (size_t)bytes, m->raw);
    m->writes++;
    m->bytes += (unsigned long)bytes;
    nanosleep(&ts, NULL); /* the device plays in real time */
    return 0;
}

int nvaudio_pcm_read(void *h, void *buf, int bytes, int arg)
{
    mock_h *m = (mock_h *)h;
    struct timespec ts = { 0, (long)((long long)FRAG * 1000000000LL / 48000) };
    short *p = (short *)buf;
    int i;
    if (strcmp(m->dev, "SSE_REC") || bytes != FRAG * 6 * 2 || arg != 15) {
        m->bad++;
        return -3;
    }
    memset(buf, 0, (size_t)bytes);
    for (i = 0; i < FRAG; i++, m->phase++)
        p[i * 6] = (short)(3277 * sin(2 * 3.14159265358979 * 1000 * (double)m->phase / 48000));
    m->reads++;
    m->bytes += (unsigned long)bytes;
    nanosleep(&ts, NULL); /* the device records in real time */
    return 0;
}

int nvaudio_pcm_close(void *h)
{
    mock_h *m = (mock_h *)h;
    char path[512];
    FILE *f;
    snprintf(path, sizeof(path), "%s/%s.log", dir(), m->dev);
    f = fopen(path, "a");
    if (f) {
        fprintf(f, "close %s writes %lu reads %lu bytes %lu bad %lu\n", m->dev, m->writes, m->reads, m->bytes, m->bad);
        fclose(f);
    }
    if (m->raw)
        fclose(m->raw);
    free(m);
    return 0;
}
