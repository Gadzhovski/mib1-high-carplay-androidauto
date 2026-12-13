/*
 * mic_in.h - the car's microphone for CarPlay calls and Siri, in its own
 * thread: one channel of a capture source, converted (src/pcm_conv.c) to the
 * rate the dongle asked for (INPUT_CONFIG: 16 kHz, or 8 kHz) and delivered in
 * 20 ms mono packets. The dongle does the echo cancelling and noise
 * suppression (WebRTC), so nothing else is done here. Sources:
 *   nv:DEV[:CH]      NVIDIA nvaudio capture device of the MIB, channel CH
 *                    (run 7: SSE_REC, 48 kHz, 6 channels, the mic on ch 0,
 *                    audible only while RCC label 113 is held)
 *   wav:PATH[:CH]    16-bit WAV file, looped in real time (PC tests)
 *   none
 */
#ifndef MIC_IN_H
#define MIC_IN_H

#include <stddef.h>
#include <stdint.h>

typedef struct mic_in mic_in;

/* pcm: frames mono samples at rate (rate / 50 per call); called from the
 * mic thread */
typedef void (*mic_in_cb)(void *user, const int16_t *pcm, size_t frames, unsigned rate);

/* gain_db: fixed gain before conversion, clipped (0 = as captured) */
mic_in *mic_in_create(const char *spec, double gain_db, mic_in_cb cb, void *user);
/* start or switch to rate, stop: never block (safe with the caller's locks held) */
void mic_in_start(mic_in *m, unsigned rate);
void mic_in_stop(mic_in *m);
void mic_in_destroy(mic_in *m);
/* priority of the mic thread created from now on (0 = inherit) */
void mic_in_thread_priority(int prio);

#endif
