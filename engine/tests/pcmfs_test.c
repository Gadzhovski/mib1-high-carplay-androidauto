/*
 * pcmfs_test - target/pcmfs.c on real QNX (make pcmfs-qemu): a client that
 * reads like io-media's fildes_streamer did in run 12 (open64, fstat64, a
 * sniff, lseek64 back to 0, then streaming reads with timer_timeout), while
 * a writer streams a counting pattern. Every read must come back complete:
 * io-media's player takes a short read as the end of the file (run 14). PASS/FAIL lines, exit 0 if all pass.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "pcmfs.h"

#define PATH "/dev/mibcp/test_stream.wav"
#define BPS 192000 /* 48 kHz stereo 16 bit */

static int fails;
static pcmfs *g_f;
static volatile int g_stop;
static volatile uint64_t g_written;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        fails++;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* 44-byte WAV header, then 16-bit words counting up */
static void *writer(void *arg)
{
    unsigned char h[44];
    uint16_t buf[2048];
    uint16_t v = 0;
    (void)arg;
    memset(h, 0, sizeof(h));
    memcpy(h, "RIFF", 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    memcpy(h + 36, "data", 4);
    g_written += (uint64_t)pcmfs_write(g_f, h, sizeof(h), 1000);
    while (!g_stop) {
        size_t i, off = 0;
        for (i = 0; i < 2048; i++)
            buf[i] = v++;
        while (off < sizeof(buf) && !g_stop) { /* the rest again, as audio_out's iom_put does */
            long n = pcmfs_write(g_f, (const uint8_t *)buf + off, sizeof(buf) - off, 200);
            off += (size_t)n;
            g_written += (uint64_t)n;
        }
    }
    return NULL;
}

/* read with a kernel timeout, as fildes_streamer does */
static long tread(int fd, void *b, size_t n, unsigned ms)
{
    struct timespec t = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    timer_timeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &t, NULL);
    return (long)read(fd, b, n);
}

/* io-media's sniff on a stream that is still filling: the 4 KB read waits
 * and is answered by the writer's thread; the lseek back to 0 right after must
 * not be undone (rehearsal 2026-11-04: header read from 4096, EIO; shows
 * only with 2 CPU cores, as the MIB has: QEMU_SMP=2) */
static void *slow_writer(void *arg)
{
    static unsigned char h[44] = "RIFF....WAVEfmt ";
    static unsigned char d[8192];
    pcmfs *f = arg;
    pcmfs_write(f, h, sizeof(h), 1000);
    usleep(20000); /* the reader is waiting for 4 KB by now */
    pcmfs_write(f, d, sizeof(d), 1000);
    return NULL;
}

static void test_sniff_race(void)
{
    int i, ok = 0;
    for (i = 0; i < 200; i++) {
        pcmfs *f = pcmfs_open("/dev/mibcp/race.wav");
        pthread_t th;
        char sniff[4096], hdr[4];
        int fd;
        if (!f)
            break;
        pthread_create(&th, NULL, slow_writer, f);
        fd = open("/dev/mibcp/race.wav", O_RDONLY);
        if (fd >= 0 && read(fd, sniff, sizeof(sniff)) == (long)sizeof(sniff) && lseek(fd, 0, SEEK_SET) == 0 &&
            read(fd, hdr, 4) == 4 && !memcmp(hdr, "RIFF", 4))
            ok++;
        if (fd >= 0)
            close(fd);
        pthread_join(th, NULL);
        pcmfs_close(f);
    }
    printf("     (sniff + seek back: %d of 200 header reads correct)\n", ok);
    check(ok == 200, "a waiting sniff read, then lseek 0: the header is read again (200 x, 2 cores as the MIB)");
}

int main(void)
{
    pthread_t th;
    struct stat64 st;
    unsigned char sniff[4096], h[44];
    static uint16_t chunk[4096];
    int fd, ok = 1;
    uint16_t expect;
    double t0;
    uint64_t got = 0, lead_max = 0, w_before, pos;
    long n;

    setvbuf(stdout, NULL, _IOLBF, 0);
    g_f = pcmfs_open(PATH);
    check(g_f != NULL, "pcmfs serves " PATH);
    if (!g_f)
        return 1;
    pthread_create(&th, NULL, writer, NULL);
    usleep(200000);
    check(g_written <= PCMFS_LEAD + 4096 + 44, "before any read the writer is held at the lead (<= 64 KB)");

    fd = open64(PATH, O_RDONLY);
    if (fd < 0)
        printf("open64: %s\n", strerror(errno));
    check(fd >= 0, "open64 like io-media");
    check(fstat64(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0x70000000LL,
          "fstat64: a regular file of huge size");
    check(read(fd, sniff, sizeof(sniff)) == (long)sizeof(sniff), "sniff read of 4 KB");
    check(lseek64(fd, 0, SEEK_SET) == 0, "lseek64 back to 0 works (run 12: a FIFO gave ESPIPE)");
    check(read(fd, h, 44) == 44 && !memcmp(h, "RIFF", 4) && !memcmp(h + 36, "data", 4) && !memcmp(h, sniff, 44),
          "the header is read again after the seek");

    /* stream 4 s in real time (8 KB reads), checking every word */
    expect = 0;
    t0 = now_s();
    while (now_s() - t0 < 4.0) {
        size_t i;
        n = tread(fd, chunk, sizeof(chunk), 2000);
        if (n != (long)sizeof(chunk)) {
            ok = 0;
            printf("read returned %ld (%s)\n", n, n < 0 ? strerror(errno) : "");
            break;
        }
        for (i = 0; i < (size_t)n / 2; i++)
            if (chunk[i] != expect++) {
                printf("word %u of this read (n %ld): got %u, expected %u\n", (unsigned)i, n, chunk[i],
                       (unsigned)(uint16_t)(expect - 1));
                ok = 0;
                break;
            }
        if (!ok) {
            printf("pattern broken at byte %llu\n", (unsigned long long)got);
            break;
        }
        got += (uint64_t)n;
        pos = 44 + got;
        if (g_written > pos && g_written - pos > lead_max)
            lead_max = g_written - pos;
        {
            double ahead = (double)got / BPS - (now_s() - t0);
            if (ahead > 0)
                usleep((useconds_t)(ahead * 1e6));
        }
    }
    check(ok && got > 3 * BPS, "4 s streamed in complete 8 KB reads, every sample in order");
    printf("     (%llu bytes, writer ahead at most %llu bytes)\n", (unsigned long long)got,
           (unsigned long long)lead_max);
    check(lead_max <= PCMFS_LEAD + sizeof(chunk) * 2, "the writer stays within the lead (latency ~0.33 s)");
    check(pcmfs_read_pos(g_f) >= 44 + got, "read position reported to the writer");

    /* the reader pauses: the writer must wait, not run away */
    w_before = g_written;
    usleep(1000000);
    check(g_written - w_before <= PCMFS_LEAD + 8192, "reader pauses 1 s -> writer waits");

    /* io-media's player: 32 KB reads at the stream's live end, and one larger
     * than the writer's lead - all complete, in order */
    {
        static uint16_t big[96 * 1024 / 2];
        size_t sizes[3] = { 32768, 32768, sizeof(big) }, k, i;
        int whole = 1;
        lseek64(fd, (off64_t)(44 + got), SEEK_SET);
        for (k = 0; k < 3 && whole; k++) {
            double t1 = now_s();
            n = tread(fd, big, sizes[k], 3000);
            printf("     (read of %u bytes: %ld in %.2f s)\n", (unsigned)sizes[k], n, now_s() - t1);
            whole = n == (long)sizes[k];
            for (i = 0; whole && i < sizes[k] / 2; i++)
                whole = big[i] == expect++;
        }
        check(whole, "32 KB reads and a 96 KB read (more than the lead) come back complete, in order");
    }

    /* a seek back into the kept start still works mid-stream */
    check(lseek64(fd, 0, SEEK_SET) == 0 && read(fd, h, 4) == 4 && !memcmp(h, "RIFF", 4),
          "seek to 0 mid-stream still reads the header");

    /* a read past the data waits; closing the stream ends it with EOF */
    g_stop = 1;
    pthread_join(th, NULL);
    lseek64(fd, (off64_t)g_written, SEEK_SET);
    {
        double t1 = now_s();
        n = tread(fd, chunk, 1024, 500);
        printf("     (timed read: %ld, %s, %.2f s)\n", n, n < 0 ? strerror(errno) : "-", now_s() - t1);
        check(n < 0 && (errno == ETIMEDOUT || errno == EINTR) && now_s() - t1 >= 0.4,
              "a read past the data waits; its timeout returns ETIMEDOUT (unblock handled)");
    }
    {
        pthread_t closer;
        double t1;
        int r;
        lseek64(fd, (off64_t)g_written, SEEK_SET);
        t1 = now_s();
        r = pthread_create(&closer, NULL, (void *(*)(void *))(void *)pcmfs_close, g_f);
        n = tread(fd, chunk, 1024, 3000);
        if (r == 0)
            pthread_join(closer, NULL);
        check(n == 0 || (n < 0 && errno == EBADF), "closing the stream ends a waiting read (no hang)");
        check(now_s() - t1 < 2.0, "... at once");
    }
    close(fd);
    check(access(PATH, F_OK) != 0, "the path is gone after pcmfs_close");
    test_sniff_race();
    printf("pcmfs_test: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
