/* pcm_conv.c - see pcm_conv.h */
#include "pcm_conv.h"

#include <math.h>
#include <string.h>

#define KAISER_BETA 8.6
#define PASSBAND 0.94 /* of the lower of the two Nyquist frequencies */
#define TAPS 64       /* upsampling (44.1 -> 48 kHz music): flat to ~19 kHz, images < -85 dB */

static double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0, k;
    for (k = 1; k < 50; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
        if (term < 1e-12 * sum)
            break;
    }
    return sum;
}

static unsigned gcd(unsigned a, unsigned b)
{
    while (b) {
        unsigned t = a % b;
        a = b;
        b = t;
    }
    return a;
}

int pcm_conv_init(pcm_conv *c, unsigned in_rate, unsigned in_ch, unsigned out_rate, unsigned out_ch)
{
    unsigned p, k, g, rows;
    double fc, half;
    if (!in_rate || !out_rate || in_ch < 1 || in_ch > 2 || out_ch < 1 || out_ch > 2)
        return -1;
    c->in_rate = in_rate;
    c->in_ch = in_ch;
    c->out_rate = out_rate;
    c->out_ch = out_ch;
    c->bypass = in_rate == out_rate;
    c->step = (double)in_rate / out_rate;
    c->pos = 0;
    c->ipos = 0;
    c->phase = 0;
    memset(c->hist, 0, sizeof(c->hist));
    if (c->bypass)
        return 0;
    g = gcd(in_rate, out_rate);
    c->nphase = out_rate / g <= PCM_CONV_PHASES ? out_rate / g : 0; /* exact phases */
    c->inc = c->nphase ? in_rate / g : 0;
    rows = c->nphase ? c->nphase : PCM_CONV_PHASES + 1;
    /* cut-off in cycles per input frame; downsampling needs a longer kernel for
     * the same transition band (in input frames) */
    fc = 0.5 * PASSBAND * (out_rate < in_rate ? (double)out_rate / in_rate : 1.0);
    c->taps = TAPS;
    if (out_rate < in_rate) { /* rare here (mic 48 -> 16 kHz): capped kernel */
        unsigned t = (unsigned)ceil((double)TAPS * in_rate / out_rate);
        c->taps = t + (t & 1) > PCM_CONV_TAPS_MAX ? PCM_CONV_TAPS_MAX : t + (t & 1);
    }
    half = c->taps / 2.0;
    /* table[p][k]: weight of input frame k (of the taps around the output time)
     * for an output at fraction p/PHASES past frame taps/2-1 */
    for (p = 0; p < rows; p++) {
        double sum = 0;
        for (k = 0; k < c->taps; k++) {
            double frac = (double)p / (c->nphase ? c->nphase : PCM_CONV_PHASES);
            double t = frac + (half - 1) - k; /* output time - input time */
            double x = 2 * fc * t, w, h;
            h = fabs(x) < 1e-12 ? 2 * fc : sin(M_PI * x) / (M_PI * t);
            w = fabs(t) >= half ? 0.0 : bessel_i0(KAISER_BETA * sqrt(1 - (t / half) * (t / half))) / bessel_i0(KAISER_BETA);
            c->table[p][k] = (float)(h * w);
            sum += h * w;
        }
        for (k = 0; k < c->taps; k++) /* unity gain at every phase: no ripple from the phase grid */
            c->table[p][k] = (float)(c->table[p][k] / sum);
    }
    if (c->nphase) { /* fixed point; each phase sums exactly to 1.0 (Q22) */
        c->shift = 22 + (c->in_ch == 2 && c->out_ch == 1); /* mono mix: L + R, halved by the shift */
        for (p = 0; p < c->nphase; p++) {
            long sum = 0, best = 0;
            for (k = 0; k < c->taps; k++) {
                c->qtable[p][k] = (int32_t)lrint(c->table[p][k] * (double)(1 << 22));
                sum += c->qtable[p][k];
                if (c->qtable[p][k] > c->qtable[p][best])
                    best = (long)k;
            }
            c->qtable[p][best] += (int32_t)((1L << 22) - sum);
        }
        memset(c->work, 0, sizeof(c->work));
    }
    return 0;
}

size_t pcm_conv_max_out(const pcm_conv *c, size_t in_frames)
{
    return (size_t)ceil((double)in_frames / c->step) + 2;
}

/* one input frame in the output channel layout */
static void frame(const pcm_conv *c, const int16_t *in, size_t i, float *f)
{
    if (c->in_ch == 2 && c->out_ch == 1) {
        f[0] = 0.5f * ((float)in[2 * i] + (float)in[2 * i + 1]);
    } else if (c->in_ch == 1 && c->out_ch == 2) {
        f[0] = f[1] = in[i];
    } else if (c->in_ch == 2) {
        f[0] = in[2 * i];
        f[1] = in[2 * i + 1];
    } else {
        f[0] = in[i];
    }
}

static int16_t clamp16(float v)
{
    long r = lrintf(v);
    return (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
}

static size_t run_bypass(pcm_conv *c, const int16_t *in, size_t in_frames, int16_t *out, size_t out_cap)
{
    size_t i, k, n = in_frames < out_cap ? in_frames : out_cap;
    float f[2];
    if (c->in_ch == c->out_ch) {
        memcpy(out, in, n * c->in_ch * sizeof(int16_t)); /* bit-exact */
        return n;
    }
    for (i = 0; i < n; i++) {
        frame(c, in, i, f);
        for (k = 0; k < c->out_ch; k++)
            out[i * c->out_ch + k] = clamp16(f[k]);
    }
    return n;
}

/* input frame m relative to this call: m < 0 from the history */
static void get(const pcm_conv *c, const int16_t *in, long m, float *f)
{
    if (m >= 0) {
        frame(c, in, (size_t)m, f);
    } else {
        f[0] = c->hist[c->taps + m][0];
        f[1] = c->hist[c->taps + m][1];
    }
}

static void keep_history(pcm_conv *c, const int16_t *in, size_t in_frames)
{
    float tmp[PCM_CONV_TAPS_MAX][2];
    long t = (long)c->taps, m;
    for (m = 0; m < t; m++)
        get(c, in, (long)in_frames - t + m, tmp[m]);
    memcpy(c->hist, tmp, sizeof(tmp));
}

/* rational rates: precomputed phases, integer time, fixed-point filter.
 * work[0..taps) = the last taps input frames, work[taps..) = this slice. */
static size_t run_exact_slice(pcm_conv *c, const int16_t *in, size_t len, int16_t *out, size_t out_cap)
{
    size_t n = 0, i;
    long half = (long)c->taps / 2, t = (long)c->taps, m;
    int32_t (*w)[2] = c->work;
    int64_t round = (int64_t)1 << (c->shift - 1);
    for (i = 0; i < len; i++) { /* map once per input frame */
        if (c->in_ch == 2 && c->out_ch == 1) {
            w[t + (long)i][0] = (int32_t)in[2 * i] + in[2 * i + 1];
        } else if (c->in_ch == 1) {
            w[t + (long)i][0] = w[t + (long)i][1] = in[i];
        } else {
            w[t + (long)i][0] = in[2 * i];
            w[t + (long)i][1] = in[2 * i + 1];
        }
    }
    while (c->ipos + half <= (long)len - 1) {
        const int32_t *h = c->qtable[c->phase];
        const int32_t (*x)[2] = (const int32_t (*)[2])&w[t + c->ipos - half + 1];
        int64_t a0 = round, a1 = round;
        if (c->out_ch == 2) {
            for (m = 0; m < t; m++) {
                a0 += (int64_t)h[m] * x[m][0];
                a1 += (int64_t)h[m] * x[m][1];
            }
        } else {
            for (m = 0; m < t; m++)
                a0 += (int64_t)h[m] * x[m][0];
        }
        if (n < out_cap) {
            int64_t v0 = a0 >> c->shift, v1 = a1 >> c->shift;
            out[n * c->out_ch] = (int16_t)(v0 > 32767 ? 32767 : v0 < -32768 ? -32768 : v0);
            if (c->out_ch == 2)
                out[n * 2 + 1] = (int16_t)(v1 > 32767 ? 32767 : v1 < -32768 ? -32768 : v1);
            n++;
        }
        c->phase += c->inc;
        while (c->phase >= c->nphase) {
            c->phase -= c->nphase;
            c->ipos++;
        }
    }
    memmove(w, w + len, (size_t)t * sizeof(w[0])); /* history for the next slice */
    c->ipos -= (long)len;
    return n;
}

static size_t run_exact(pcm_conv *c, const int16_t *in, size_t in_frames, int16_t *out, size_t out_cap)
{
    size_t n = 0;
    while (in_frames) {
        size_t len = in_frames < PCM_CONV_SLICE ? in_frames : PCM_CONV_SLICE;
        n += run_exact_slice(c, in, len, out + n * c->out_ch, out_cap > n ? out_cap - n : 0);
        in += len * c->in_ch;
        in_frames -= len;
    }
    return n;
}

size_t pcm_conv_run(pcm_conv *c, const int16_t *in, size_t in_frames, int16_t *out, size_t out_cap)
{
    size_t n = 0, k;
    long half = (long)c->taps / 2;
    float x[PCM_CONV_TAPS_MAX][2];
    if (c->bypass)
        return run_bypass(c, in, in_frames, out, out_cap);
    if (!in_frames)
        return 0;
    if (c->nphase)
        return run_exact(c, in, in_frames, out, out_cap);
    for (;;) {
        double fl = floor(c->pos), pp;
        long i = (long)fl, first = i - half + 1, m;
        unsigned p0;
        float w, acc[2] = {0, 0};
        if (i + half > (long)in_frames - 1)
            break; /* needs input of the next call */
        pp = (c->pos - fl) * PCM_CONV_PHASES;
        p0 = (unsigned)pp;
        if (p0 >= PCM_CONV_PHASES)
            p0 = PCM_CONV_PHASES - 1;
        w = (float)(pp - p0);
        for (m = 0; m < (long)c->taps; m++) {
            float h = c->table[p0][m] + w * (c->table[p0 + 1][m] - c->table[p0][m]);
            get(c, in, first + m, x[m]);
            acc[0] += h * x[m][0];
            acc[1] += h * x[m][1];
        }
        if (n < out_cap) {
            for (k = 0; k < c->out_ch; k++)
                out[n * c->out_ch + k] = clamp16(acc[k]);
            n++;
        }
        c->pos += c->step;
    }
    keep_history(c, in, in_frames); /* the last `taps` input frames for the next call */
    c->pos -= (double)in_frames;
    return n;
}
