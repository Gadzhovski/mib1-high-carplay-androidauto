/*
 * iom.h - minimal client for the MIB's io-media (io-media-nvidia), the engine
 * that owns the stereo music output MPL1 through its "mixer" graph. We run our
 * own "trackplayer" graph next to the HMI's: its output is a mixer input
 * (mixer:MIX_MP1_O = the car's music path, as in /etc/db/mme_data.sql), its
 * input a never-ending WAV fed through a FIFO. The car's media engine (MME)
 * and the HMI's media app are not involved.
 *
 * Reconstructed from mme-generic (MIB High 2013, symbols iom_*): a graph is a
 * file created under /dev/io-media/graphs/<type>/<name>; everything else is
 * devctl on that file descriptor; close() destroys it.
 *
 * On the PC (no __QNX__) these functions are a stand-in that copies the input
 * to $IOM_MOCK_OUT and logs the calls to $IOM_MOCK_LOG (tests/iom_test.py).
 */
#ifndef IOM_H
#define IOM_H

#include <stddef.h>
#include <stdint.h>

#define IOM_OUT_AUDIO 1 /* attach_output type, 2 = video */

/* new graph of TYPE ("trackplayer") named NAME; fd or -1 (errno) */
int iom_graph_create(const char *type, const char *name);
/* output device, e.g. "mixer:MIX_MP1_O"; output id (>= 0) or -1 */
int iom_attach_output(int g, const char *device, int type);
int iom_detach_output(int g, int id);
/* input URL (a path: the extension picks the parser, e.g. .wav); seq counts
 * the inputs of this graph from 1 (as the MME does) */
int iom_attach_input(int g, const char *url, uint64_t seq);
int iom_detach_input(int g);
int iom_play(int g);
int iom_stop(int g);
void iom_graph_destroy(int g);
/* graphs of TYPE whose names start with PREFIX, except KEEP: stopped and
 * removed (left by one of our programs that was killed while io-media hung:
 * run 15, mixer:MIX_MP1_O stayed taken); how many were found */
int iom_remove_stale(const char *type, const char *prefix, const char *keep);
/* every graph that exists, "type/name ..." (diagnostics) */
void iom_list_graphs(char *out, size_t cap);
/* run 22: the car's Bluetooth player (a2dp_player) kept the music mixer after
 * the car gave the music channel to CarPlay: STOP (only) every graph of this
 * type; returns how many */
int iom_stop_graphs(const char *type);

#endif
