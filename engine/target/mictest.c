/*
 * mictest - the car microphone through target/mic_in.c, i.e. exactly what
 * carplayd sends to the dongle during a CarPlay call or Siri, written to a
 * WAV file instead. With -p/-f a "caller" plays at the same time (a call:
 * the other side on the speakers, the driver speaks), so the recording also
 * shows how much of the caller comes back through the mic (the dongle's echo
 * canceller removes that).
 *
 *   mictest -i nv:SSE_REC:0 [-r 16000] [-g dB] [-t secs] -o out.wav [-p nv:ANN2 -f caller.wav]
 *
 * Prints the level of every second; exit 0 when the mic delivered audio.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "audio_out.h"
#include "mic_in.h"

static FILE *out;
static unsigned long frames, sec_frames;
static double sec_sum;
static int sec_peak, sec_no;
static double all_sum;
static int all_peak;

static void put_le(unsigned char *p, unsigned v, int n)
{
    int i;
    for (i = 0; i < n; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}

static void header(unsigned rate)
{
    unsigned char h[44];
    unsigned bytes = (unsigned)(frames * 2);
    memcpy(h, "RIFF", 4);
    put_le(h + 4, 36 + bytes, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le(h + 16, 16, 4);
    put_le(h + 20, 1, 2);
    put_le(h + 22, 1, 2);
    put_le(h + 24, rate, 4);
    put_le(h + 28, rate * 2, 4);
    put_le(h + 32, 2, 2);
    put_le(h + 34, 16, 2);
    memcpy(h + 36, "data", 4);
    put_le(h + 40, bytes, 4);
    fseek(out, 0, SEEK_SET);
    fwrite(h, 1, 44, out);
    fseek(out, 0, SEEK_END);
}

static double dbfs(double sum, unsigned long n)
{
    return n ? 10 * log10(sum / n / (32768.0 * 32768.0) + 1e-12) : -120.0;
}

static void on_pcm(void *u, const int16_t *pcm, size_t n, unsigned rate)
{
    size_t i;
    (void)u;
    fwrite(pcm, 2, n, out);
    for (i = 0; i < n; i++) {
        int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
        sec_sum += (double)pcm[i] * pcm[i];
        all_sum += (double)pcm[i] * pcm[i];
        if (v > sec_peak)
            sec_peak = v;
        if (v > all_peak)
            all_peak = v;
    }
    frames += n;
    sec_frames += n;
    if (sec_frames >= rate) {
        printf("second %2d: %6.1f dBFS rms, peak %5d\n", ++sec_no, dbfs(sec_sum, sec_frames), sec_peak);
        sec_sum = 0;
        sec_frames = 0;
        sec_peak = 0;
    }
}

/* the caller's voice: a 16-bit WAV, played in real time (as nvplay does) */
static int caller(audio_out *a, const char *file, double secs)
{
    unsigned char *d;
    long size;
    size_t pos = 12, n = 0, done = 0, step;
    unsigned rate = 0, ch = 0;
    const int16_t *pcm = NULL;
    struct timespec t0;
    FILE *f = fopen(file, "rb");
    if (!f || fseek(f, 0, SEEK_END) || (size = ftell(f)) < 44 || fseek(f, 0, SEEK_SET))
        return -1;
    d = malloc((size_t)size);
    if (!d || fread(d, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        free(d);
        return -1;
    }
    fclose(f);
    while (pos + 8 <= (size_t)size) {
        unsigned len = d[pos + 4] | d[pos + 5] << 8 | d[pos + 6] << 16 | (unsigned)d[pos + 7] << 24;
        if (!memcmp(d + pos, "fmt ", 4) && len >= 16) {
            ch = d[pos + 10] | d[pos + 11] << 8;
            rate = d[pos + 12] | d[pos + 13] << 8 | d[pos + 14] << 16 | (unsigned)d[pos + 15] << 24;
        } else if (!memcmp(d + pos, "data", 4)) {
            pcm = (const int16_t *)(d + pos + 8);
            n = (len < (size_t)size - pos - 8 ? len : (size_t)size - pos - 8) / (2 * (ch ? ch : 1));
            break;
        }
        pos += 8 + len + (len & 1);
    }
    if (!pcm || !rate || (ch != 1 && ch != 2)) {
        free(d);
        return -1;
    }
    step = rate / 20;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    while ((double)done / rate < secs) {
        size_t off = done % n, k = n - off < step ? n - off : step;
        struct timespec now;
        double ahead;
        audio_out_write(a, pcm + off * ch, k, rate, ch);
        done += k;
        clock_gettime(CLOCK_MONOTONIC, &now);
        ahead = (double)done / rate - 0.3 - ((double)(now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) / 1e9);
        if (ahead > 0) {
            struct timespec ts = { (time_t)ahead, (long)((ahead - (double)(time_t)ahead) * 1e9) };
            nanosleep(&ts, NULL);
        }
    }
    free(d);
    return 0;
}

int main(int argc, char **argv)
{
    const char *in = NULL, *path = NULL, *play = NULL, *file = NULL;
    unsigned rate = 16000;
    double secs = 10, gain = 0;
    mic_in *m;
    audio_out *a = NULL;
    int opt;

    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "i:r:g:t:o:p:f:")) != -1) {
        switch (opt) {
        case 'i': in = optarg; break;
        case 'r': rate = (unsigned)atoi(optarg); break;
        case 'g': gain = atof(optarg); break;
        case 't': secs = atof(optarg); break;
        case 'o': path = optarg; break;
        case 'p': play = optarg; break;
        case 'f': file = optarg; break;
        default: return 2;
        }
    }
    if (!in || !path || (rate != 8000 && rate != 16000) || secs <= 0 || (play && !file)) {
        printf("usage: mictest -i nv:SSE_REC:0 [-r 16000|8000] [-g dB] [-t secs] -o out.wav [-p spec -f caller.wav]\n");
        return 2;
    }
    out = fopen(path, "wb+");
    if (!out) {
        printf("RESULT FAIL cannot write %s\n", path);
        return 1;
    }
    header(rate);
    m = mic_in_create(in, gain, on_pcm, NULL);
    if (!m) {
        printf("RESULT FAIL bad mic source %s\n", in);
        return 1;
    }
    if (play) {
        a = audio_out_create("caller", play);
        if (!a) {
            printf("RESULT FAIL bad output %s\n", play);
            return 1;
        }
        audio_out_enable(a, 1);
    }
    printf("mictest: %s -> %u Hz mono, %.0f s%s%s\n", in, rate, secs, play ? ", caller on " : "", play ? play : "");
    mic_in_start(m, rate);
    if (a) {
        if (caller(a, file, secs) != 0)
            printf("mictest: cannot play %s\n", file);
    } else {
        struct timespec ts = { (time_t)secs, (long)((secs - (double)(time_t)secs) * 1e9) };
        nanosleep(&ts, NULL);
    }
    if (a) {
        struct timespec ts = { 0, 400 * 1000000L }; /* the caller's queue drains */
        nanosleep(&ts, NULL);
    }
    mic_in_stop(m);
    mic_in_destroy(m); /* joins: no callback after this */
    if (a) {
        audio_out_enable(a, 0);
        audio_out_destroy(a);
    }
    header(rate);
    fclose(out);
    printf("RESULT mictest: %lu frames (%.1f s) at %u Hz, %.1f dBFS rms, peak %d\n", frames, (double)frames / rate,
           rate, dbfs(all_sum, frames), all_peak);
    return frames > 0 ? 0 : 1;
}
