/*
 * h264wp_file - apply the h264wp fix-up (src/h264wp.h) to an Annex-B file.
 *
 *   h264wp_file [-p] [-s] in.h264 out.h264
 *   -p  also pic_order_cnt_type 0 -> 2
 *   -s  after every picture a "nothing changed" picture (h264wp_skip; needs
 *       POC type 2, so with -p for a type-0 stream)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "h264wp.h"

static h264wp_ctx ctx;

int main(int argc, char **argv)
{
    FILE *f;
    uint8_t *in, *out;
    long size;
    size_t n, o = 0, i = 0, start = 0;
    int have = 0;

    int poc2 = 0, skip = 0, after_pic = 0;
    unsigned long skip_fail = 0;
    while (argc > 3 && argv[1][0] == '-') {
        if (!strcmp(argv[1], "-p"))
            poc2 = 1;
        else if (!strcmp(argv[1], "-s"))
            skip = 1;
        else
            break;
        argv++;
        argc--;
    }
    if (argc != 3) {
        fprintf(stderr, "usage: h264wp_file [-p] [-s] in.h264 out.h264\n");
        return 2;
    }
    f = fopen(argv[1], "rb");
    if (!f || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0) {
        perror(argv[1]);
        return 1;
    }
    rewind(f);
    n = (size_t)size;
    in = malloc(n + 1);
    out = malloc(n * 8 + 4096);
    if (!in || !out || fread(in, 1, n, f) != n) {
        perror("read");
        return 1;
    }
    fclose(f);
    h264wp_init(&ctx);
    ctx.poc2 = poc2;

    /* split at 00 00 01 start codes; each NAL is written with a 4-byte start code */
    while (i + 3 <= n || have) {
        size_t sc = n, next = n;
        for (size_t j = i; j + 3 <= n; j++)
            if (in[j] == 0 && in[j + 1] == 0 && in[j + 2] == 1) {
                sc = j;
                next = j + 3;
                break;
            }
        if (have) {
            size_t end = sc;
            size_t w;
            while (end > start && in[end - 1] == 0)
                end--; /* zero bytes before the next start code */
            if (skip && end > start) {
                unsigned t = in[start] & 0x1Fu;
                /* a slice continuing the picture starts with first_mb_in_slice != 0,
                 * i.e. its first RBSP bit is 0 (ue(v) of 0 is the single bit 1) */
                int cont = (t == 1 || t == 5) && end > start + 1 && !(in[start + 1] & 0x80);
                if (after_pic && !cont) {
                    size_t k = h264wp_skip(&ctx, out + o, n * 8 + 4096 - o);
                    if (k)
                        o += k;
                    else
                        skip_fail++;
                }
                after_pic = t == 1 || t == 5;
            }
            memcpy(out + o, "\0\0\0\1", 4);
            o += 4;
            w = h264wp_nal(&ctx, in + start, end - start, out + o, n * 8 + 4096 - o);
            if (!w) {
                fprintf(stderr, "output buffer too small\n");
                return 1;
            }
            o += w;
        }
        if (sc == n) {
            if (skip && after_pic) {
                size_t k = h264wp_skip(&ctx, out + o, n * 8 + 4096 - o);
                if (k)
                    o += k;
                else
                    skip_fail++;
            }
            break;
        }
        start = next;
        have = 1;
        i = next;
    }
    f = fopen(argv[2], "wb");
    if (!f || fwrite(out, 1, o, f) != o || fclose(f) != 0) {
        perror(argv[2]);
        return 1;
    }
    printf("h264wp: %lu NALs, %lu PPS fixed, %lu P slices fixed, %lu SPS / %lu slices to POC type 2, %lu errors, "
           "%lu skip pictures (%lu not possible), %lu -> %lu bytes\n", ctx.nals, ctx.pps_fixed, ctx.slices_fixed,
           ctx.poc2_sps, ctx.poc2_slices, ctx.errors, ctx.skips, skip_fail, (unsigned long)n, (unsigned long)o);
    free(in);
    free(out);
    return ctx.errors ? 1 : 0;
}
