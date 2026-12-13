/*
 * imgdump - copy a block device (e.g. the MMX app partition) to a file on SD,
 * with a progress bar, and verify the result by reading the file back.
 *
 *   imgdump [-s bytes] [-n] device outfile
 *
 * -s  device size, if it cannot be found with lseek(SEEK_END)
 * -n  no read-back verification
 *
 * Prints a progress line every 5 s. outfile.txt says "IN PROGRESS" until the
 * copy is flushed and a read-back CRC check passed, so an interrupted dump is
 * never mistaken for a complete one; then it holds size, CRC32 and the result.
 * Only the output files are written; the device is read-only.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHUNK (1024 * 1024)

static uint32_t crc_table[256];
static unsigned char buf[CHUNK];

static void crc_init(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
}

static uint32_t crc32_update(uint32_t crc, const unsigned char *p, size_t n)
{
    crc = ~crc;
    while (n--)
        crc = crc_table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void bar(const char *what, long long done, long long total, double t0)
{
    char b[21];
    int pct = total > 0 ? (int)(100 * done / total) : 0;
    double el = now_s() - t0, rate = el > 0 ? done / el : 0;
    int left = rate > 0 && total > done ? (int)((total - done) / rate) : 0;

    for (int i = 0; i < 20; i++)
        b[i] = i < pct / 5 ? '#' : '.';
    b[20] = '\0';
    printf("%s [%s] %3d%% %lld/%lld MB %.1f MB/s ~%d:%02d left\n", what, b, pct, done >> 20, total >> 20,
           rate / 1048576.0, left / 60, left % 60);
    fflush(stdout);
}

/* Read the whole file back and return its CRC; -1 on error. */
static int verify(const char *path, long long size, uint32_t *crc)
{
    int fd = open(path, O_RDONLY);
    long long done = 0;
    double t0 = now_s(), last = t0;
    ssize_t n;

    if (fd < 0)
        return -1;
    *crc = 0;
    while ((n = read(fd, buf, CHUNK)) > 0) {
        *crc = crc32_update(*crc, buf, (size_t)n);
        done += n;
        if (now_s() - last >= 5) {
            bar("verify", done, size, t0);
            last = now_s();
        }
    }
    close(fd);
    return n < 0 || done != size ? -1 : 0;
}

static void report(const char *out, const char *dev, long long size, uint32_t crc, const char *result)
{
    char path[1024];
    FILE *f;

    snprintf(path, sizeof(path), "%s.txt", out);
    f = fopen(path, "w");
    if (f) {
        fprintf(f, "device %s\nbytes %lld\ncrc32 %08x\nresult %s\n", dev, size, (unsigned)crc, result);
        fclose(f);
    }
    if (!size)
        return;
    printf("imgdump: %s (%lld bytes, crc32 %08x)\n", result, size, (unsigned)crc);
}

int main(int argc, char **argv)
{
    long long size = 0, done = 0;
    int opt, in, outfd, do_verify = 1;
    uint32_t crc = 0, crc2 = 0;
    double t0, last;
    ssize_t n;

    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "s:n")) != -1) {
        if (opt == 's')
            size = atoll(optarg);
        else if (opt == 'n')
            do_verify = 0;
        else
            break;
    }
    if (argc - optind != 2) {
        fprintf(stderr, "usage: imgdump [-s bytes] [-n] device outfile\n");
        return 2;
    }
    const char *dev = argv[optind], *out = argv[optind + 1];

    crc_init();
    in = open(dev, O_RDONLY);
    if (in < 0) {
        printf("imgdump: cannot open %s: %s\n", dev, strerror(errno));
        return 1;
    }
    {
        /* the device's own size wins; -s is only the fallback */
        off_t end = lseek(in, 0, SEEK_END);
        if (end > 0)
            size = (long long)end;
        lseek(in, 0, SEEK_SET);
    }
    report(out, dev, 0, 0, "IN PROGRESS (or interrupted)");
    outfd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (outfd < 0) {
        printf("imgdump: cannot create %s: %s\n", out, strerror(errno));
        return 1;
    }
    printf("imgdump: %s -> %s, %lld MB\n", dev, out, size >> 20);

    t0 = last = now_s();
    for (;;) {
        size_t want = CHUNK;
        if (size && size - done < (long long)want)
            want = (size_t)(size - done);
        if (want == 0)
            break;
        n = read(in, buf, want);
        if (n < 0) {
            printf("imgdump: read error at %lld: %s\n", done, strerror(errno));
            report(out, dev, done, crc, "FAILED (read error)");
            return 1;
        }
        if (n == 0)
            break;
        if (write(outfd, buf, (size_t)n) != n) {
            printf("imgdump: write error at %lld: %s (SD card full?)\n", done, strerror(errno));
            report(out, dev, done, crc, "FAILED (write error)");
            return 1;
        }
        crc = crc32_update(crc, buf, (size_t)n);
        done += n;
        if (now_s() - last >= 5) {
            bar("copy  ", done, size, t0);
            last = now_s();
        }
    }
    close(in);
    printf("imgdump: copied %lld MB in %.0f s, writing to card...\n", done >> 20, now_s() - t0);
    /* some QNX filesystems (e.g. /dev/shmem) have no fsync: sync() below covers them */
    if ((fsync(outfd) != 0 && errno != ENOSYS && errno != EINVAL) | (close(outfd) != 0)) {
        printf("imgdump: flush failed: %s\n", strerror(errno));
        report(out, dev, done, crc, "FAILED (flush)");
        return 1;
    }
    sync();

    if (do_verify) {
        printf("imgdump: verifying (reading the file back)...\n");
        if (verify(out, done, &crc2) != 0 || crc2 != crc) {
            report(out, dev, done, crc, "FAILED (read-back does not match)");
            return 1;
        }
    }
    report(out, dev, done, crc, do_verify ? "OK (verified)" : "OK (not verified)");
    return 0;
}
