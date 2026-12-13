/*
 * audio_out.h - one CarPlay audio stream to one output, with its own thread
 * and queue so the USB reader never blocks on audio. Input: S16 PCM in the
 * dongle's format (any rate, 1-2 channels); converted (src/pcm_conv.c) to
 * the output format. Outputs:
 *   pcm:CARD:DEV[:RATE:CH]   QNX io-audio playback device (libasound)
 *   pcm:pref[:RATE:CH]       io-audio preferred device
 *   nv:DEV[:RATE:CH]         NVIDIA nvaudio device of the MIB (libnvaudio.so,
 *                            loaded at run time): ANN1, ANN2, MPL1. Run 7:
 *                            the MIB has no io-audio devices; ANN1 carries
 *                            label 117 (nav), ANN2 label 112 (voice control)
 *   iom:INPUT[:RATE:CH]      our io-media graph into mixer:INPUT (MIX_MP1_O = the
 *                            car's stereo music path); "iom:...|nv:ANN2" falls
 *                            back to ANN2 if io-media takes no audio
 *   wav:PATH[:RATE:CH]       WAV file (PC tests)
 *   none                     dropped
 */
#ifndef AUDIO_OUT_H
#define AUDIO_OUT_H

#include <stddef.h>
#include <stdint.h>

typedef struct audio_out audio_out;

audio_out *audio_out_create(const char *name, const char *spec);
/* PCM in the dongle's format; copies into the queue (drops when full). */
void audio_out_write(audio_out *a, const int16_t *pcm, size_t frames, unsigned rate, unsigned ch);
/* on: open the device and play; off: stop, close the device, drop queued audio. */
void audio_out_enable(audio_out *a, int on);
void audio_out_stats(audio_out *a, unsigned long *written, unsigned long *dropped, unsigned long *underruns);
/* "iom:...|FALLBACK": if io-media never takes our audio, the stream switches
 * to FALLBACK for good and cb(user, FALLBACK) is called (audio thread) */
void audio_out_on_failover(audio_out *a, void (*cb)(void *user, const char *spec), void *user);
void audio_out_destroy(audio_out *a);
/* priority for the output threads created from now on (0 = inherit). They
 * use little CPU but must never be late (run 12: carplayd at 13 starved the
 * HMI; the video now runs at 10, audio above it) */
void audio_out_thread_priority(int prio);
/* the calling thread's priority (QNX; elsewhere a no-op); 0 = ok */
int set_thread_priority(int prio);

#endif
