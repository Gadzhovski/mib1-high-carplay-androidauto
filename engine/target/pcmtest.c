/*
 * pcmtest - QNX io-audio (libasound) probe and WAV player for the MIB MMX.
 *
 *   pcmtest -l                         list cards/devices and their playback/capture formats
 *   pcmtest -c card -d dev -f a.wav    play a 16-bit PCM WAV on that playback device
 *   pcmtest -p -f a.wav                same on the preferred device
 *
 * If io-audio devices exist (/dev/snd/pcmC*D*p) CarPlay audio can use the
 * standard QNX audio API instead of the NVIDIA tools (nvaudio_play).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/asoundlib.h>

static void list(void)
{
    int cards[16], over = 0, n = snd_cards_list(cards, 16, &over), i, dev;
    printf("cards: %d\n", n);
    for (i = 0; i < n && i < 16; i++) {
        char name[128] = "";
        snd_card_get_longname(cards[i], name, sizeof(name));
        printf("card %d: %s\n", cards[i], name);
        for (dev = 0; dev < 8; dev++) {
            int mode;
            for (mode = 0; mode < 2; mode++) {
                snd_pcm_t *h;
                snd_pcm_channel_info_t ci;
                int ch = mode ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK;
                int rc = snd_pcm_open(&h, cards[i], dev, (mode ? SND_PCM_OPEN_CAPTURE : SND_PCM_OPEN_PLAYBACK) |
                                                             SND_PCM_OPEN_NONBLOCK);
                if (rc < 0) {
                    if (rc != -ENOENT && rc != -ENODEV && rc != -ENXIO)
                        printf("  dev %d %s: open failed: %s\n", dev, mode ? "capture" : "playback", snd_strerror(rc));
                    continue;
                }
                memset(&ci, 0, sizeof(ci));
                ci.channel = ch;
                if (snd_pcm_plugin_info(h, &ci) == 0)
                    printf("  dev %d %s: rates %d-%d Hz (mask 0x%x), voices %d-%d, formats 0x%x, frag %d-%d\n", dev,
                           mode ? "capture" : "playback", ci.min_rate, ci.max_rate, ci.rates, ci.min_voices,
                           ci.max_voices, ci.formats, ci.min_fragment_size, ci.max_fragment_size);
                else
                    printf("  dev %d %s: open ok, no info\n", dev, mode ? "capture" : "playback");
                snd_pcm_close(h);
            }
        }
    }
}

/* Minimal WAV reader: PCM 16-bit; returns data offset or -1. */
static long wav_header(int fd, int *rate, int *chans)
{
    unsigned char h[12], ck[8];
    long pos = 12;
    if (read(fd, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
        return -1;
    for (;;) {
        unsigned len;
        if (read(fd, ck, 8) != 8)
            return -1;
        len = ck[4] | ck[5] << 8 | ck[6] << 16 | (unsigned)ck[7] << 24;
        pos += 8;
        if (!memcmp(ck, "fmt ", 4)) {
            unsigned char f[16];
            if (len < 16 || read(fd, f, 16) != 16)
                return -1;
            *chans = f[2] | f[3] << 8;
            *rate = f[4] | f[5] << 8 | f[6] << 16 | f[7] << 24;
            if ((f[14] | f[15] << 8) != 16)
                return -1;
            lseek(fd, (off_t)(len - 16), SEEK_CUR);
        } else if (!memcmp(ck, "data", 4)) {
            return pos;
        } else {
            lseek(fd, (off_t)len, SEEK_CUR);
        }
        pos += len;
    }
}

static int play(int preferred, int card, int dev, const char *file)
{
    snd_pcm_t *h;
    snd_pcm_channel_info_t ci;
    snd_pcm_channel_params_t pp;
    snd_pcm_channel_setup_t setup;
    int rate = 0, chans = 0, rc, fd = open(file, O_RDONLY);
    char buf[4096];
    ssize_t n;
    long total = 0;

    if (fd < 0 || wav_header(fd, &rate, &chans) < 0) {
        printf("RESULT %s: not a 16-bit PCM WAV\n", file);
        return 1;
    }
    rc = preferred ? snd_pcm_open_preferred(&h, &card, &dev, SND_PCM_OPEN_PLAYBACK)
                   : snd_pcm_open(&h, card, dev, SND_PCM_OPEN_PLAYBACK);
    if (rc < 0) {
        printf("RESULT open card %d dev %d failed: %s\n", card, dev, snd_strerror(rc));
        return 1;
    }
    snd_pcm_plugin_set_disable(h, PLUGIN_DISABLE_MMAP);
    memset(&ci, 0, sizeof(ci));
    ci.channel = SND_PCM_CHANNEL_PLAYBACK;
    snd_pcm_plugin_info(h, &ci);
    memset(&pp, 0, sizeof(pp));
    pp.mode = SND_PCM_MODE_BLOCK;
    pp.channel = SND_PCM_CHANNEL_PLAYBACK;
    pp.start_mode = SND_PCM_START_FULL;
    pp.stop_mode = SND_PCM_STOP_STOP;
    pp.buf.block.frag_size = ci.max_fragment_size > 4096 ? 4096 : ci.max_fragment_size;
    pp.buf.block.frags_max = -1;
    pp.buf.block.frags_min = 1;
    pp.format.interleave = 1;
    pp.format.rate = rate;
    pp.format.voices = chans;
    pp.format.format = SND_PCM_SFMT_S16_LE;
    if ((rc = snd_pcm_plugin_params(h, &pp)) < 0) {
        printf("RESULT params %d Hz %d ch failed: %s\n", rate, chans, snd_strerror(rc));
        snd_pcm_close(h);
        return 1;
    }
    snd_pcm_plugin_prepare(h, SND_PCM_CHANNEL_PLAYBACK);
    memset(&setup, 0, sizeof(setup));
    setup.channel = SND_PCM_CHANNEL_PLAYBACK;
    snd_pcm_plugin_setup(h, &setup);
    printf("playing %s on card %d dev %d: %d Hz %d ch, frag %d\n", file, card, dev, rate, chans,
           setup.buf.block.frag_size);
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        int w = snd_pcm_plugin_write(h, buf, (int)n);
        if (w < n) {
            snd_pcm_channel_status_t st;
            memset(&st, 0, sizeof(st));
            st.channel = SND_PCM_CHANNEL_PLAYBACK;
            snd_pcm_plugin_status(h, &st);
            if (st.status == SND_PCM_STATUS_READY || st.status == SND_PCM_STATUS_UNDERRUN)
                snd_pcm_plugin_prepare(h, SND_PCM_CHANNEL_PLAYBACK);
            if (w > 0)
                total += w;
            continue;
        }
        total += w;
    }
    snd_pcm_plugin_flush(h, SND_PCM_CHANNEL_PLAYBACK);
    snd_pcm_close(h);
    close(fd);
    printf("RESULT played %ld bytes on card %d dev %d\n", total, card, dev);
    return 0;
}

int main(int argc, char **argv)
{
    int opt, card = 0, dev = 0, preferred = 0, do_list = 0;
    const char *file = NULL;
    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "lpc:d:f:")) != -1) {
        switch (opt) {
        case 'l': do_list = 1; break;
        case 'p': preferred = 1; break;
        case 'c': card = atoi(optarg); break;
        case 'd': dev = atoi(optarg); break;
        case 'f': file = optarg; break;
        default:
            printf("usage: pcmtest -l | [-p | -c card -d dev] -f file.wav\n");
            return 2;
        }
    }
    if (do_list)
        list();
    if (file)
        return play(preferred, card, dev, file);
    return 0;
}
