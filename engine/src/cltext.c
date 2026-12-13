#include "cltext.h"

#include <stdlib.h>
#include <string.h>

/* "key": position just after the colon, or NULL */
static const char *find_key(const char *json, const char *key)
{
    size_t kl = strlen(key);
    const char *p = json;
    while ((p = strchr(p, '"')) != NULL) {
        if (!strncmp(p + 1, key, kl) && p[1 + kl] == '"') {
            const char *q = p + 2 + kl;
            while (*q == ' ')
                q++;
            if (*q == ':')
                return q + 1;
        }
        /* skip this string (a key or a value) */
        p++;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1])
                p++;
            p++;
        }
        if (!*p)
            return NULL;
        p++;
    }
    return NULL;
}

static size_t put_utf8(char *out, size_t n, size_t cap, unsigned long cp)
{
    char b[4];
    size_t k, i;
    if (cp < 0x80) {
        b[0] = (char)cp;
        k = 1;
    } else if (cp < 0x800) {
        b[0] = (char)(0xC0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3F));
        k = 2;
    } else {
        b[0] = (char)(0xE0 | (cp >> 12));
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        k = 3;
    }
    for (i = 0; i < k && n + 1 < cap; i++)
        out[n++] = b[i];
    return n;
}

int cl_json_str(const char *json, const char *key, char *out, size_t cap)
{
    const char *p = json ? find_key(json, key) : NULL;
    size_t n = 0;
    if (!cap)
        return 0;
    out[0] = 0;
    if (!p)
        return 0;
    while (*p == ' ')
        p++;
    if (*p != '"')
        return 0;
    p++;
    while (*p && *p != '"') {
        unsigned long cp;
        if (*p != '\\') {
            if (n + 1 < cap)
                out[n++] = *p;
            p++;
            continue;
        }
        p++;
        switch (*p) {
        case 'n': case 'r': case 't': cp = ' '; break;
        case 'b': case 'f': cp = ' '; break;
        case 'u': {
            char h[5];
            int i;
            for (i = 0; i < 4 && p[1 + i]; i++)
                h[i] = p[1 + i];
            h[i] = 0;
            cp = strtoul(h, NULL, 16);
            p += i;
            break;
        }
        case 0: cp = 0; p--; break;
        default: cp = (unsigned char)*p; break;
        }
        if (cp)
            n = put_utf8(out, n, cap, cp);
        p++;
    }
    out[n] = 0;
    return 1;
}

int cl_json_int(const char *json, const char *key, long *out)
{
    const char *p = json ? find_key(json, key) : NULL;
    char *end;
    long v;
    if (!p)
        return 0;
    while (*p == ' ')
        p++;
    v = strtol(p, &end, 10);
    if (end == p)
        return 0;
    *out = v;
    return 1;
}

/* Cyrillic U+0400..U+045F -> Latin (Bulgarian official transliteration for
 * the Bulgarian letters; Russian/Ukrainian extras); index = cp - 0x400 */
static const char *const cyr[96] = {
    /* 0400 */ "E", "Yo", "Dj", "G", "Ye", "Dz", "I", "Yi", "J", "Lj", "Nj", "C", "K", "I", "U", "Dz",
    /* 0410 */ "A", "B", "V", "G", "D", "E", "Zh", "Z", "I", "Y", "K", "L", "M", "N", "O", "P",
    /* 0420 */ "R", "S", "T", "U", "F", "H", "Ts", "Ch", "Sh", "Sht", "A", "Y", "Y", "E", "Yu", "Ya",
    /* 0430 */ "a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p",
    /* 0440 */ "r", "s", "t", "u", "f", "h", "ts", "ch", "sh", "sht", "a", "y", "y", "e", "yu", "ya",
    /* 0450 */ "e", "yo", "dj", "g", "ye", "dz", "i", "yi", "j", "lj", "nj", "c", "k", "i", "u", "dz",
};

/* U+00C0..U+00FF without accents */
static const char lat1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

static const char *latin_of(unsigned long cp, char *one)
{
    if (cp >= 0x400 && cp < 0x460)
        return cyr[cp - 0x400];
    if (cp >= 0xC0 && cp <= 0xFF) {
        if (cp == 0xDF)
            return "ss";
        one[0] = lat1[cp - 0xC0];
        one[1] = 0;
        return one;
    }
    if (cp >= 0x100 && cp < 0x180) { /* Latin Extended-A: the base letter, roughly */
        static const char ext[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
        one[0] = ext[cp - 0x100];
        one[1] = 0;
        return one;
    }
    switch (cp) {
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: return "'";
    case 0x201C: case 0x201D: case 0x201E: case 0x00AB: case 0x00BB: return "\"";
    case 0x2013: case 0x2014: case 0x2212: return "-";
    case 0x2026: return "...";
    case 0x00A0: case 0x2009: case 0x202F: return " ";
    case 0x2116: return "No";
    default: return "";
    }
}

size_t cl_latin(const char *utf8, char *out, size_t cap)
{
    const unsigned char *p = (const unsigned char *)utf8;
    size_t n = 0;
    if (!cap)
        return 0;
    while (*p) {
        unsigned long cp;
        int more;
        char one[2];
        const char *s;
        if (*p < 0x80) {
            cp = *p++;
        } else {
            if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; more = 1; }
            else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; more = 2; }
            else if ((*p & 0xF8) == 0xF0) { cp = *p & 0x07; more = 3; }
            else { p++; continue; } /* a stray continuation byte */
            p++;
            while (more-- > 0 && (*p & 0xC0) == 0x80)
                cp = (cp << 6) | (*p++ & 0x3F);
        }
        if (cp < 0x20 || cp == 0x7F)
            cp = ' ';
        if (cp < 0x80) {
            one[0] = (char)cp;
            one[1] = 0;
            s = one;
        } else {
            s = latin_of(cp, one);
        }
        while (*s && n + 1 < cap)
            out[n++] = *s++;
    }
    out[n] = 0;
    return n;
}

static int song_set(char *dst, size_t cap, const char *utf8)
{
    char lat[100];
    size_t i;
    cl_latin(utf8, lat, sizeof(lat) < cap ? sizeof(lat) : cap);
    for (i = 0; lat[i]; i++)
        if (lat[i] == '|')
            lat[i] = '/';
    if (!strcmp(dst, lat))
        return 0;
    strcpy(dst, lat);
    return 1;
}

int cl_song_update(cl_song *s, const char *json)
{
    char name[300], artist[300], album[300], lyrics[300];
    int has_name = cl_json_str(json, "MediaSongName", name, sizeof(name));
    int has_artist = cl_json_str(json, "MediaArtistName", artist, sizeof(artist));
    int has_album = cl_json_str(json, "MediaAlbumName", album, sizeof(album));
    int has_lyrics = cl_json_str(json, "MediaLyrics", lyrics, sizeof(lyrics));
    int ch = 0;
    if (has_artist && !strcmp(artist, "Listening on iPhone"))
        return 0; /* a passing status line, not the track */
    if (has_name) {
        ch |= song_set(s->title, sizeof(s->title), name);
        if (has_artist)
            ch |= song_set(s->artist, sizeof(s->artist), artist);
        if (has_album)
            ch |= song_set(s->album, sizeof(s->album), album);
    } else if (has_lyrics && has_artist && lyrics[0]) {
        /* a new track without its name: the title is in MediaLyrics */
        ch |= song_set(s->title, sizeof(s->title), lyrics);
        ch |= song_set(s->artist, sizeof(s->artist), artist);
        ch |= song_set(s->album, sizeof(s->album), has_album ? album : "");
    } else {
        if (has_artist)
            ch |= song_set(s->artist, sizeof(s->artist), artist);
        if (has_album)
            ch |= song_set(s->album, sizeof(s->album), album);
    }
    return ch;
}

int cl_call_update(cl_call *c, const char *json)
{
    char name[300], num[100], d[42];
    long st, dir;
    int ch = 0;
    size_t i, k = 0;
    if (cl_json_int(json, "CallStatus", &st) && st != c->status) {
        c->status = st;
        ch = 1;
    }
    if (cl_json_int(json, "CallDirection", &dir) && dir != c->direction) {
        c->direction = dir;
        ch = 1;
    }
    if (cl_json_str(json, "CallName", name, sizeof(name)))
        ch |= song_set(c->name, sizeof(c->name), name);
    if (cl_json_str(json, "CallNumber", num, sizeof(num))) {
        for (i = 0; num[i] && k < sizeof(d) - 1; i++) /* digits, + * # only */
            if ((num[i] >= '0' && num[i] <= '9') || num[i] == '+' || num[i] == '*' || num[i] == '#')
                d[k++] = num[i];
        d[k] = 0;
        if (strcmp(c->number, d)) {
            strcpy(c->number, d);
            ch = 1;
        }
    }
    if (c->status == 0 && (c->name[0] || c->number[0])) { /* ended: nothing kept */
        c->name[0] = c->number[0] = 0;
        ch = 1;
    }
    return ch;
}

int cl_call_state(const cl_call *c, int talking)
{
    switch (c->status) {
    case 0: return 0;
    case 1: return talking ? 2 : 1; /* incoming: ringing, then active once it is heard */
    case 2:
    case 3: return 3;               /* outgoing: dialing / alerting */
    default: return 2;              /* 4 = active (and anything newer) */
    }
}
