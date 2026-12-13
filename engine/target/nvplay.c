/*
 * nvplay - play a 16-bit PCM WAV through target/audio_out.c, i.e. exactly the
 * code carplayd uses for CarPlay audio (queue, rate/channel conversion,
 * nvaudio fragments). On the car it is compared with NVIDIA's nvaudio_play.
 *
 *   nvplay -o nv:ANN1 -f beeps_9.wav [-n 10]   (or -o iom:MIX_MP1_O, wav:out.wav ...)
 *
 * -b measures the resampler instead: 10 s of 44.1 kHz stereo music converted
 * to 48 kHz stereo as fast as possible; prints the CPU share it would need.
 * -n N plays the file N times, closing and opening the device in between like
 * carplayd does for every navigation prompt (run 8 crashed in its third one).
 * Exit 0 when every frame reached the device.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "audio_out.h"
#include "pcm_conv.h"

/* 10 s of 44.1 kHz stereo -> 48 kHz stereo, CPU time */
static int bench(void)
{
    static pcm_conv pc;
    static int16_t in[44100 * 2], out[48100 * 2];
    double t0, cpu;
    size_t i, n = 0;
    int s;
    for (i = 0; i < 44100; i++)
        in[2 * i] = in[2 * i + 1] = (int16_t)(12000 * ((i * 7919) % 2000 < 1000 ? 1 : -1)) / (1 + (int)(i % 7));
    pcm_conv_init(&pc, 44100, 2, 48000, 2);
    t0 = (double)clock() / CLOCKS_PER_SEC;
    for (s = 0; s < 10; s++)
        for (i = 0; i < 44100; i += 1024) {
            size_t c = 44100 - i < 1024 ? 44100 - i : 1024;
            n += pcm_conv_run(&pc, in + 2 * i, c, out, 48100);
        }
    cpu = (double)clock() / CLOCKS_PER_SEC - t0;
    printf("RESULT resampler: 10 s of 44.1 kHz stereo -> %lu frames at 48 kHz in %.3f s CPU = %.1f%% of one core\n",
           (unsigned long)n, cpu, cpu * 10);
    return 0;
}

static unsigned le(const unsigned char *p, int n)
{
    unsigned v = 0;
    while (n--)
        v = (v << 8) | p[n];
    return v;
}

int main(int argc, char **argv)
{
    const char *spec = NULL, *file = NULL;
    unsigned char *d;
    long size;
    size_t pos = 12, frames = 0, done = 0;
    unsigned rate = 0, ch = 0, bits = 0;
    const int16_t *pcm = NULL;
    audio_out *a;
    unsigned long w = 0, dr = 0, un = 0;
    FILE *f;
    int opt, i, rep, reps = 1;
    unsigned long total = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "o:f:n:b")) != -1) {
        if (opt == 'b')
            return bench();
        if (opt == 'o')
            spec = optarg;
        else if (opt == 'f')
            file = optarg;
        else if (opt == 'n')
            reps = atoi(optarg) > 0 ? atoi(optarg) : 1;
        else
            return 2;
    }
    if (!spec || !file) {
        printf("usage: nvplay -o spec -f file.wav   (spec: see target/audio_out.h)\n");
        return 2;
    }
    f = fopen(file, "rb");
    if (!f || fseek(f, 0, SEEK_END) || (size = ftell(f)) < 44 || fseek(f, 0, SEEK_SET)) {
        printf("RESULT FAIL cannot read %s\n", file);
        return 1;
    }
    d = malloc((size_t)size);
    if (!d || fread(d, 1, (size_t)size, f) != (size_t)size) {
        printf("RESULT FAIL cannot read %s\n", file);
        return 1;
    }
    fclose(f);
    while (pos + 8 <= (size_t)size) { /* RIFF chunks */
        unsigned len = le(d + pos + 4, 4);
        if (!memcmp(d + pos, "fmt ", 4) && len >= 16) {
            ch = le(d + pos + 10, 2);
            rate = le(d + pos + 12, 4);
            bits = le(d + pos + 22, 2);
        } else if (!memcmp(d + pos, "data", 4)) {
            pcm = (const int16_t *)(d + pos + 8);
            frames = (len < (size_t)size - pos - 8 ? len : (size_t)size - pos - 8) / (2 * (ch ? ch : 1));
            break;
        }
        pos += 8 + len + (len & 1);
    }
    if (!pcm || bits != 16 || (ch != 1 && ch != 2) || !rate) {
        printf("RESULT FAIL %s: need 16-bit mono/stereo PCM (%u ch, %u bit)\n", file, ch, bits);
        return 1;
    }
    if (getenv("MIBCP_TEST_CHROOT")) { /* QEMU tests: a root like "on -f mmx" gives on the car */
        if (chroot(getenv("MIBCP_TEST_CHROOT")) != 0)
            printf("nvplay: chroot %s failed\n", getenv("MIBCP_TEST_CHROOT"));
        else
            printf("nvplay: running below the root %s\n", getenv("MIBCP_TEST_CHROOT"));
    }
    printf("nvplay: %s, %u Hz %u ch, %lu frames -> %s\n", file, rate, ch, (unsigned long)frames, spec);
    a = audio_out_create("nvplay", spec);
    if (!a) {
        printf("RESULT FAIL bad spec %s\n", spec);
        return 1;
    }
    for (rep = 0; rep < reps; rep++) {
        unsigned long w0;
        audio_out_stats(a, &w0, &dr, &un);
        audio_out_enable(a, 1); /* opens the device */
        /* feed in real time by the clock, 0.3 s ahead (run 9: 100 ms every 90 ms
         * was 11 % too fast and overflowed the 2 s queue: 20864 frames dropped) */
        {
            struct timespec t0;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (done = 0; done < frames;) {
                size_t n = frames - done < rate / 20 ? frames - done : rate / 20;
                struct timespec now;
                double ahead;
                audio_out_write(a, pcm + done * ch, n, rate, ch);
                done += n;
                clock_gettime(CLOCK_MONOTONIC, &now);
                ahead = (double)done / rate - 0.3 - ((double)(now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) / 1e9);
                if (ahead > 0) {
                    struct timespec ts = { (time_t)ahead, (long)((ahead - (double)(time_t)ahead) * 1e9) };
                    nanosleep(&ts, NULL);
                }
            }
        }
        for (i = 0; i < 100; i++) {
            struct timespec ts = { 0, 100 * 1000000L };
            audio_out_stats(a, &w, &dr, &un);
            if ((unsigned long long)(w - w0) + dr + 64 >= (unsigned long long)frames * 48000 / rate) /* 64-bit: ARM long is 32 */
                break;
            nanosleep(&ts, NULL);
        }
        audio_out_enable(a, 0); /* closes the device: the last fragment is padded and written */
        audio_out_stats(a, &w, &dr, &un);
        if (reps > 1)
            printf("nvplay: pass %d of %d done, %lu frames\n", rep + 1, reps, w - w0);
        total += w - w0;
        for (i = 0; i < 10 && reps > 1; i++) { /* the thread closes the device; 0.5 s gap like a prompt */
            struct timespec ts = { 0, 50 * 1000000L };
            nanosleep(&ts, NULL);
        }
    }
    audio_out_stats(a, &w, &dr, &un);
    audio_out_destroy(a);
    printf("RESULT nvplay: %lu frames written, %lu dropped, %lu underruns\n", total, dr, un);
    free(d);
    return dr == 0 && total > 0 ? 0 : 1;
}
