/*
 * pcm_conv.h - S16 PCM rate/channel conversion for CarPlay audio on the MIB:
 * the dongle sends 44.1/48 kHz stereo (media), 16/8 kHz mono (calls, Siri),
 * 24 kHz mono (navigation); the MIB's nvaudio devices run at 48 kHz.
 *
 * Music quality: a polyphase windowed-sinc resampler (64 taps, Kaiser window
 * beta 8.6, passband to 0.94 x the lower Nyquist rate - flat within 0.1 dB to
 * 19 kHz for 44.1 -> 48 kHz - ~85 dB image/alias rejection). CarPlay's rates
 * are exact fractions of 48 kHz (44.1 kHz: 147/160), so the filter phases are
 * precomputed exactly and stepped in integers, and the filter runs in fixed
 * point (Q22 coefficients, 64-bit sums: fast on the Tegra 2, which has no
 * NEON); other rates interpolate float coefficients between 256 phases.
 * Rounded once to 16 bit; measured SNR ~89 dB from 100 Hz to 19 kHz, the limit of 16-bit
 * audio. Equal rates are passed through bit-exact (no filter at all). State is kept across calls, so chunk boundaries are seamless
 * (the output does not depend on how the input is split). Plain C99, no
 * allocation; ~150 KB per converter (coefficient tables).
 */
#ifndef PCM_CONV_H
#define PCM_CONV_H

#include <stddef.h>
#include <stdint.h>

#define PCM_CONV_TAPS_MAX 64 /* also the music filter length */
#define PCM_CONV_PHASES 256
#define PCM_CONV_SLICE 1024  /* input frames per integer work pass */

typedef struct {
    unsigned in_rate, in_ch, out_rate, out_ch;
    int bypass;                 /* equal rates: copy (channel mapping only) */
    unsigned taps;              /* filter length in input frames (even) */
    double step;                /* input frames per output frame */
    double pos;                 /* next output time, input frames relative to the next call's first frame */
    /* exact path for rational rates with <= PCM_CONV_PHASES phases (44.1->48 kHz:
     * 160 phases, 16->48: 3): output time = ipos + phase / nphase, no
     * coefficient interpolation */
    unsigned nphase, inc;       /* 0 = interpolated path; phase step per output frame */
    long ipos;
    unsigned phase;
    unsigned shift;             /* fixed point: Q22 coefficients (+1 when stereo is mixed to mono) */
    int32_t qtable[PCM_CONV_PHASES][PCM_CONV_TAPS_MAX];
    int32_t work[PCM_CONV_TAPS_MAX + PCM_CONV_SLICE][2]; /* history + one slice, output channel layout */
    float hist[PCM_CONV_TAPS_MAX][2]; /* last `taps` input frames (output channel layout) */
    float table[PCM_CONV_PHASES + 1][PCM_CONV_TAPS_MAX];
} pcm_conv;

int pcm_conv_init(pcm_conv *c, unsigned in_rate, unsigned in_ch, unsigned out_rate, unsigned out_ch);

/* Worst-case output frames for in_frames input frames. */
size_t pcm_conv_max_out(const pcm_conv *c, size_t in_frames);

/* Converts in_frames interleaved input frames; returns output frames written
 * (never more than out_cap frames: output beyond that is dropped). */
size_t pcm_conv_run(pcm_conv *c, const int16_t *in, size_t in_frames, int16_t *out, size_t out_cap);

#endif
