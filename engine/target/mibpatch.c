/*
 * mibpatch - recognises the unit's own start file and makes our patched one
 * from it, on the unit, by fingerprint (no Volkswagen file on the card).
 *
 *   mibpatch id FILE KIND         KIND: lsd.sh | bundles.properties | lsd.jxe
 *                                 prints "<original|patched|older> <firmware>" or
 *                                 "unknown"; exit 0 known, 1 unknown, 2 error
 *   mibpatch make KIND IN OUT     IN must be a known original: our patch (the
 *                                 recipe of tools/mib/hook/make_hook_files.py)
 *                                 -> OUT only if the result's fingerprint is
 *                                 exactly the expected one; "ok <firmware>"
 *   mibpatch unmake IN OUT        lsd.sh: ours (current or earlier) -> the
 *                                 original, only if its fingerprint is a known
 *                                 original of the same firmware
 *   mibpatch firmware NAME        "<train> <HMI> <driven|checked>" (exit 1: unknown)
 *   mibpatch list                 every known firmware
 *   mibpatch sha1 FILE
 *
 * The data (our patch text, the fingerprints of known_firmwares.txt) comes
 * from mibpatch_data.h (tools/mib/hook/gen_mibpatch.py). Never writes
 * anything but OUT; OUT is written completely or not at all (removed).
 */
#define _POSIX_C_SOURCE 200112L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

#include "mibpatch_data.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

/* ---- SHA-1 (FIPS 180-1) ---- */
typedef struct { uint32_t h[5]; uint64_t n; unsigned char b[64]; size_t k; } sha1_ctx;

static uint32_t rol(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }

static void sha1_block(sha1_ctx *c, const unsigned char *p)
{
    uint32_t w[80], a, b, d, e, f, k, t, cc;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (i = 16; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3]; e = c->h[4];
    for (i = 0; i < 80; i++) {
        if (i < 20) { f = (b & cc) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ cc ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDC; }
        else { f = b ^ cc ^ d; k = 0xCA62C1D6; }
        t = rol(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = rol(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

static void sha1_init(sha1_ctx *c)
{
    c->h[0] = 0x67452301; c->h[1] = 0xEFCDAB89; c->h[2] = 0x98BADCFE; c->h[3] = 0x10325476; c->h[4] = 0xC3D2E1F0;
    c->n = 0; c->k = 0;
}

static void sha1_update(sha1_ctx *c, const unsigned char *p, size_t n)
{
    c->n += n;
    while (n) {
        size_t m = 64 - c->k < n ? 64 - c->k : n;
        memcpy(c->b + c->k, p, m);
        c->k += m; p += m; n -= m;
        if (c->k == 64) { sha1_block(c, c->b); c->k = 0; }
    }
}

static void sha1_hex(sha1_ctx *c, char out[41])
{
    unsigned char pad[72];
    uint64_t bits = c->n * 8;
    size_t padn = (c->k < 56 ? 56 : 120) - c->k;
    int i;
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    for (i = 0; i < 8; i++)
        pad[padn + i] = (unsigned char)(bits >> (56 - 8 * i));
    sha1_update(c, pad, padn + 8);
    for (i = 0; i < 20; i++)
        sprintf(out + 2 * i, "%02x", (unsigned)(c->h[i / 4] >> (24 - 8 * (i % 4))) & 0xff);
    out[40] = 0;
}

static void sha1_mem(const char *p, size_t n, char out[41])
{
    sha1_ctx c;
    sha1_init(&c);
    sha1_update(&c, (const unsigned char *)p, n);
    sha1_hex(&c, out);
}

static int sha1_file(const char *path, char out[41])
{
    unsigned char buf[65536];
    size_t n;
    sha1_ctx c;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    sha1_init(&c);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        sha1_update(&c, buf, n);
    fclose(f);
    sha1_hex(&c, out);
    return 0;
}

/* ---- text ---- */
typedef struct { char *p; size_t n, cap; } buf;

static void put(buf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2;
        b->p = realloc(b->p, b->cap);
        if (!b->p) { fprintf(stderr, "out of memory\n"); exit(2); }
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static void puts_(buf *b, const char *s) { put(b, s, strlen(s)); }

static char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    buf b = {NULL, 0, 0};
    char tmp[8192];
    size_t k;
    if (!f)
        return NULL;
    put(&b, "", 0);
    while ((k = fread(tmp, 1, sizeof(tmp), f)) > 0)
        put(&b, tmp, k);
    fclose(f);
    *n = b.n;
    return b.p;
}

/* occurrences of s in [p, p+n) (non-overlapping, as Python's str.count) */
static int count(const char *p, size_t n, const char *s)
{
    size_t m = strlen(s), i = 0;
    int c = 0;
    while (m && i + m <= n) {
        if (!memcmp(p + i, s, m)) { c++; i += m; }
        else i++;
    }
    return c;
}

static const char *find(const char *p, size_t n, const char *s)
{
    size_t m = strlen(s), i;
    for (i = 0; m && i + m <= n; i++)
        if (!memcmp(p + i, s, m))
            return p + i;
    return NULL;
}

/* lines starting with pre (Python: text.split("\n") then startswith) */
static int lines_starting(const char *p, size_t n, const char *pre, size_t *at)
{
    size_t i = 0, m = strlen(pre);
    int c = 0;
    while (i <= n) {
        size_t e = i;
        while (e < n && p[e] != '\n') e++;
        if (e - i >= m && !memcmp(p + i, pre, m)) { if (!c) *at = i; c++; }
        if (e >= n) break;
        i = e + 1;
    }
    return c;
}

/* make_hook_files.patch_lsd */
static int patch_lsd(const char *p, size_t n, buf *o, const char **why)
{
    const char *a, *b2;
    size_t at, i;
    buf t = {NULL, 0, 0};
    if (find(p, n, "MIBCP_DIR")) { *why = "already patched"; return -1; }
    if (count(p, n, LSD_BUNDLES_COMMENT) != 1 || count(p, n, LSD_BUNDLES_LINE) != 1) {
        *why = "expected line not found exactly once"; return -1;
    }
    a = find(p, n, LSD_BUNDLES_COMMENT);
    put(&t, p, (size_t)(a - p));
    puts_(&t, LSD_BLOCK);
    put(&t, a, n - (size_t)(a - p));
    b2 = find(t.p, t.n, LSD_BUNDLES_LINE);
    put(o, "", 0);
    put(o, t.p, (size_t)(b2 - t.p));
    puts_(o, LSD_BUNDLES_NEW);
    i = (size_t)(b2 - t.p) + strlen(LSD_BUNDLES_LINE);
    put(o, t.p + i, t.n - i);
    free(t.p);
    if (lines_starting(o->p, o->n, LSD_BCP_PREFIX, &at) != 1) { *why = "BOOTCLASSPATH line not found exactly once"; return -1; }
    i = at;
    while (i < o->n && o->p[i] != '\n') i++;
    { /* append $MIBCP_BCP to that line */
        buf u = {NULL, 0, 0};
        put(&u, o->p, i);
        puts_(&u, "$MIBCP_BCP");
        put(&u, o->p + i, o->n - i);
        free(o->p);
        *o = u;
    }
    return 0;
}

static int isws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

/* make_hook_files.patch_bundles */
static int patch_bundles(const char *p, size_t n, buf *o, const char **why)
{
    size_t at, e, s0, s1;
    if (lines_starting(p, n, BUN_LATELOAD, &at) != 1) { *why = "Lateload line not found exactly once"; return -1; }
    if (find(p, n, "Bundle.Name.97") || find(p, n, "Bundle.Activator.97")) { *why = "bundle id 97 already used"; return -1; }
    e = at;
    while (e < n && p[e] != '\n') e++;
    s0 = at + strlen(BUN_LATELOAD);
    s1 = e;
    while (s0 < s1 && isws(p[s0])) s0++;
    while (s1 > s0 && isws(p[s1 - 1])) s1--;
    put(o, "", 0);
    put(o, p, at);
    puts_(o, BUN_LATELOAD);
    put(o, p + s0, s1 - s0);
    puts_(o, ",97");
    put(o, p + e, n - e);
    if (!o->n || o->p[o->n - 1] != '\n')
        puts_(o, "\n");
    puts_(o, BUN_TAIL);
    return 0;
}

/* an earlier or current lsd.sh of ours -> the original (inverse of patch_lsd;
 * the block between our marker and the bundles comment is dropped whatever
 * its version) */
static int unpatch_lsd(const char *p, size_t n, buf *o, const char **why)
{
    const char *a = find(p, n, "## mibcarplay HMI hook"), *b2, *c;
    buf t = {NULL, 0, 0};
    size_t i;
    if (!a) { *why = "not our start file"; return -1; }
    b2 = find(a, n - (size_t)(a - p), LSD_BUNDLES_COMMENT);
    if (!b2) { *why = "bundles comment not found"; return -1; }
    put(&t, p, (size_t)(a - p));
    put(&t, b2, n - (size_t)(b2 - p));
    c = find(t.p, t.n, LSD_BUNDLES_NEW);
    if (!c) { *why = "our bundles line not found"; free(t.p); return -1; }
    put(o, "", 0);
    put(o, t.p, (size_t)(c - t.p));
    puts_(o, LSD_BUNDLES_LINE);
    i = (size_t)(c - t.p) + strlen(LSD_BUNDLES_NEW);
    put(o, t.p + i, t.n - i);
    free(t.p);
    c = find(o->p, o->n, "GEM.jar$MIBCP_BCP");
    if (!c) { *why = "our class path not found"; return -1; }
    memmove((char *)c + 7, c + 7 + 10, o->n - (size_t)(c + 7 + 10 - o->p) + 1);
    o->n -= 10;
    return 0;
}

/* ---- the table ---- */
static int lookup(const char *file, const char *sha, const char **state, const char **name)
{
    size_t i;
    for (i = 0; i < N(KNOWN); i++)
        if (!strcmp(KNOWN[i].file, file) && !strcmp(KNOWN[i].sha1, sha)) {
            *state = KNOWN[i].state;
            *name = KNOWN[i].name;
            return 1;
        }
    return 0;
}

static const char *expected(const char *file, const char *state, const char *name)
{
    size_t i;
    for (i = 0; i < N(KNOWN); i++)
        if (!strcmp(KNOWN[i].file, file) && !strcmp(KNOWN[i].state, state) && !strcmp(KNOWN[i].name, name))
            return KNOWN[i].sha1;
    return NULL;
}

static int write_all(const char *path, const char *p, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    if (fwrite(p, 1, n, f) != n || fflush(f) != 0) {
        fclose(f);
        unlink(path);
        return -1;
    }
    fsync(fileno(f));
    if (fclose(f) != 0) {
        unlink(path);
        return -1;
    }
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: mibpatch id FILE KIND | make KIND IN OUT | unmake IN OUT | firmware NAME | list | sha1 FILE\n");
    return 2;
}

int main(int argc, char **argv)
{
    char sha[41];
    const char *state, *name, *why = "";
    size_t i;
    if (argc < 2)
        return usage();
    if (!strcmp(argv[1], "sha1") && argc == 3) {
        if (sha1_file(argv[2], sha)) { perror(argv[2]); return 2; }
        printf("%s\n", sha);
        return 0;
    }
    if (!strcmp(argv[1], "list")) {
        for (i = 0; i < N(FIRMWARES); i++)
            printf("%s %s %s %s\n", FIRMWARES[i].name, FIRMWARES[i].train, FIRMWARES[i].hmi, FIRMWARES[i].state);
        return 0;
    }
    if (!strcmp(argv[1], "firmware") && argc == 3) {
        for (i = 0; i < N(FIRMWARES); i++)
            if (!strcmp(FIRMWARES[i].name, argv[2])) {
                printf("%s %s %s\n", FIRMWARES[i].train, FIRMWARES[i].hmi, FIRMWARES[i].state);
                return 0;
            }
        return 1;
    }
    if (!strcmp(argv[1], "id") && argc == 4) {
        if (sha1_file(argv[2], sha)) { perror(argv[2]); return 2; }
        if (lookup(argv[3], sha, &state, &name)) {
            printf("%s %s\n", state, name);
            return 0;
        }
        printf("unknown\n");
        return 1;
    }
    if ((!strcmp(argv[1], "make") && argc == 5) || (!strcmp(argv[1], "unmake") && argc == 4)) {
        int mk = argv[1][0] == 'm';
        const char *kind = mk ? argv[2] : "lsd.sh", *in = argv[mk ? 3 : 2], *out = argv[mk ? 4 : 3];
        const char *want;
        size_t n;
        char *p;
        buf o = {NULL, 0, 0};
        int rc;
        if (strcmp(kind, "lsd.sh") && strcmp(kind, "bundles.properties"))
            return usage();
        p = slurp(in, &n);
        if (!p) { perror(in); return 2; }
        sha1_mem(p, n, sha);
        if (!lookup(kind, sha, &state, &name)) {
            fprintf(stderr, "%s: not a known %s (fingerprint %s) - nothing made\n", in, kind, sha);
            return 1;
        }
        if (mk && strcmp(state, "original")) {
            fprintf(stderr, "%s: is %s %s, not an original - nothing made\n", in, state, name);
            return 1;
        }
        if (!mk && strcmp(state, "patched") && strcmp(state, "older")) {
            fprintf(stderr, "%s: is %s %s, not ours - nothing made\n", in, state, name);
            return 1;
        }
        if (mk)
            rc = !strcmp(kind, "lsd.sh") ? patch_lsd(p, n, &o, &why) : patch_bundles(p, n, &o, &why);
        else
            rc = unpatch_lsd(p, n, &o, &why);
        free(p);
        if (rc) {
            fprintf(stderr, "%s: %s - nothing made\n", in, why);
            return 1;
        }
        sha1_mem(o.p, o.n, sha);
        want = expected(kind, mk ? "patched" : "original", name);
        if (!want || strcmp(want, sha)) {
            fprintf(stderr, "%s: the result's fingerprint %s is not the expected %s - nothing made\n", in, sha,
                    want ? want : "(none)");
            free(o.p);
            return 1;
        }
        if (write_all(out, o.p, o.n)) {
            perror(out);
            free(o.p);
            return 2;
        }
        free(o.p);
        printf("ok %s\n", name);
        return 0;
    }
    return usage();
}
