/*
 * cltext - text for the car's instrument cluster (run 23).
 *
 * The phone's now-playing and route data come as JSON (dongle MediaData);
 * the cluster draws Latin text only, so Cyrillic (Bulgarian, Russian,
 * Ukrainian) is transliterated (Bulgarian official system: щ -> sht,
 * ъ -> a) and accented Latin letters lose their accents. The result is plain
 * printable ASCII.
 */
#ifndef CLTEXT_H
#define CLTEXT_H

#include <stddef.h>

/* the value of string key "key" in a flat JSON object (escapes decoded, UTF-8);
 * 1 = found (out may be ""), 0 = not there */
int cl_json_str(const char *json, const char *key, char *out, size_t cap);
/* the value of number key "key"; 1 = found */
int cl_json_int(const char *json, const char *key, long *out);

/* UTF-8 -> printable ASCII for the cluster (see above); other characters
 * are dropped, control characters become spaces; returns the length */
size_t cl_latin(const char *utf8, char *out, size_t cap);

/* the song for the cluster, kept from the phone's now-playing messages
 * (MediaData subtype 1, partial JSON objects). Run 23, Spotify: a new track
 * often comes without MediaSongName - its title is in "MediaLyrics" next to
 * the new "MediaArtistName" (album unknown then); a passing
 * "MediaArtistName":"Listening on iPhone" is not an artist. Latin text, no '|'. */
typedef struct {
    char title[100], artist[100], album[100];
} cl_song;
/* 1 if title/artist/album changed */
int cl_song_update(cl_song *s, const char *json);

/* the call for the cluster's phone page (MediaData subtype 100: CallStatus,
 * CallName, CallNumber, CallDirection; drive 12 2026-11-10: incoming 1 -> 0,
 * outgoing 2 -> 3 -> 4 -> 0). status 0 = no call. Latin name, no '|'. */
typedef struct {
    long status, direction;
    char name[100], number[42];
} cl_call;
/* 1 if anything changed */
int cl_call_update(cl_call *c, const char *json);
/* the BAP CallState for the cluster: 0 idle, 1 ringing, 2 active, 3 dialing;
 * talking = the call's audio is playing (an incoming call stays status 1) */
int cl_call_state(const cl_call *c, int talking);

#endif
