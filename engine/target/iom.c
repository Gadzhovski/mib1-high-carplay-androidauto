/* iom.c - see iom.h */
#include "iom.h"
#include "cpustat.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifdef __QNX__
#include <devctl.h>
#include <dirent.h>
#include <sys/neutrino.h>
#include <sys/uio.h>
#include <time.h>

/* io-media never gets more than this for a request that ends playback (run
 * 15: STOP hung for good); ETIMEDOUT then, the caller goes on */
#define IOM_TIMEOUT_NS 2000000000ULL

static void limit_next(void)
{
    uint64_t ns = IOM_TIMEOUT_NS;
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL);
}

/* devctl commands (mme-generic: iom_* wrappers) */
#define DCMD_GRAPH_INIT    0xC0040F00u /* int 1 after creating the graph file */
#define DCMD_ATTACH_INPUT  0x80040F01u /* u64 seq + URL */
#define DCMD_DETACH_INPUT  0x00000F02u
#define DCMD_PLAY          0x00000F06u
#define DCMD_STOP          0x00000F07u
#define DCMD_ATTACH_OUTPUT 0x80080F20u /* int type + device; returns the output id */
#define DCMD_DETACH_OUTPUT 0x80040F21u /* int output id */

static int rc_errno(int rc)
{
    if (rc == EOK)
        return 0;
    errno = rc;
    return -1;
}

static int send_int(int g, unsigned dcmd, int v)
{
    return rc_errno(devctl(g, (int)dcmd, &v, sizeof(v), NULL));
}

int iom_graph_create(const char *type, const char *name)
{
    char path[256];
    int g, fl;
    snprintf(path, sizeof(path), "/dev/io-media/graphs/%s/%s", type, name);
    g = open(path, O_RDWR | O_CREAT | O_EXCL, 0626);
    if (g < 0)
        return -1;
    fl = fcntl(g, F_GETFD);
    if (fl >= 0)
        fcntl(g, F_SETFD, fl | FD_CLOEXEC);
    if (send_int(g, DCMD_GRAPH_INIT, 1) < 0) {
        int e = errno;
        close(g);
        unlink(path); /* as the MME does when the init fails */
        errno = e;
        return -1;
    }
    return g;
}

int iom_attach_output(int g, const char *device, int type)
{
    iov_t sv[2];
    int id = -1;
    SETIOV(&sv[0], &type, sizeof(type));
    SETIOV(&sv[1], device, strlen(device) + 1);
    if (rc_errno(devctlv(g, (int)DCMD_ATTACH_OUTPUT, 2, 0, sv, NULL, &id)) < 0)
        return -1;
    return id;
}

int iom_detach_output(int g, int id)
{
    limit_next();
    return send_int(g, DCMD_DETACH_OUTPUT, id);
}

int iom_attach_input(int g, const char *url, uint64_t seq)
{
    iov_t sv[2];
    SETIOV(&sv[0], &seq, sizeof(seq));
    SETIOV(&sv[1], url, strlen(url) + 1);
    return rc_errno(devctlv(g, (int)DCMD_ATTACH_INPUT, 2, 0, sv, sv, NULL));
}

int iom_detach_input(int g)
{
    limit_next();
    return rc_errno(devctl(g, (int)DCMD_DETACH_INPUT, NULL, 0, NULL));
}

int iom_play(int g)
{
    return rc_errno(devctl(g, (int)DCMD_PLAY, NULL, 0, NULL));
}

int iom_stop(int g)
{
    limit_next();
    return rc_errno(devctl(g, (int)DCMD_STOP, NULL, 0, NULL));
}

void iom_graph_destroy(int g)
{
    if (g >= 0) {
        limit_next();
        close(g);
    }
}

int iom_remove_stale(const char *type, const char *prefix, const char *keep)
{
    char dir[200], path[456];
    DIR *d;
    struct dirent *e;
    int n = 0;
    snprintf(dir, sizeof(dir), "/dev/io-media/graphs/%s", type);
    d = opendir(dir);
    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        int g;
        if (strncmp(e->d_name, prefix, strlen(prefix)) != 0 || (keep && !strcmp(e->d_name, keep)))
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        printf("io-media: stale graph %s - removing\n", path);
        g = open(path, O_RDWR);
        if (g >= 0) {
            iom_stop(g);
            iom_detach_input(g);
            iom_detach_output(g, 1); /* our graphs have one output */
            iom_graph_destroy(g);
        }
        unlink(path);
        n++;
    }
    closedir(d);
    return n;
}

void iom_list_graphs(char *out, size_t cap)
{
    DIR *d = opendir("/dev/io-media/graphs"), *sd;
    struct dirent *e, *f;
    size_t n = 0;
    char dir[300];
    out[0] = 0;
    if (!d) {
        snprintf(out, cap, "(no /dev/io-media/graphs)");
        return;
    }
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        snprintf(dir, sizeof(dir), "/dev/io-media/graphs/%s", e->d_name);
        sd = opendir(dir);
        if (!sd)
            continue;
        while ((f = readdir(sd)) != NULL)
            if (f->d_name[0] != '.' && n + 2 < cap) {
                int k = snprintf(out + n, cap - n, "%s%s/%s", n ? " " : "", e->d_name, f->d_name);
                n = k > 0 && (size_t)k < cap - n ? n + (size_t)k : cap - 1;
            }
        closedir(sd);
    }
    closedir(d);
    if (!n)
        snprintf(out, cap, "none");
}

int iom_stop_graphs(const char *type)
{
    char dir[200], path[456];
    DIR *d;
    struct dirent *e;
    int n = 0;
    snprintf(dir, sizeof(dir), "/dev/io-media/graphs/%s", type);
    d = opendir(dir);
    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        int g, rc;
        if (e->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        g = open(path, O_RDWR);
        if (g < 0) {
            printf("io-media: %s: open failed (%s)\n", path, strerror(errno));
            continue;
        }
        rc = iom_stop(g);
        printf("io-media: %s stopped%s\n", path, rc < 0 ? " - refused" : "");
        close(g); /* not destroyed: the car's media engine owns it */
        n += rc == 0;
    }
    closedir(d);
    return n;
}

#else /* PC stand-in: one graph, its input copied to $IOM_MOCK_OUT */

#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>

static struct {
    int used;
    char url[256];
    int playing, reader_on;
    pthread_t reader;
    int stale_removed; /* $IOM_MOCK_STALE: a leftover graph holds the output until removed */
    int a2dp_stopped;  /* $IOM_MOCK_A2DP: the car's BT player holds the output until stopped (run 22) */
} mk;

static void mlog(const char *fmt, ...)
{
    const char *p = getenv("IOM_MOCK_LOG");
    FILE *f = p ? fopen(p, "a") : NULL;
    va_list ap;
    if (!f)
        return;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

/* io-media reading the input: here as fast as it comes, optionally paced
 * ($IOM_MOCK_BPS bytes per second, like a real output) */
static void *reader(void *arg)
{
    cpu_name_thread("iom mock");
    const char *op = getenv("IOM_MOCK_OUT");
    const char *bps_s = getenv("IOM_MOCK_BPS");
    double bps = bps_s ? atof(bps_s) : 0;
    long total = 0;
    FILE *out = op ? fopen(op, "wb") : NULL;
    int fd = open(mk.url, O_RDONLY);
    char buf[4096];
    (void)arg;
    if (fd < 0) {
        mlog("reader: open %s failed", mk.url);
        if (out)
            fclose(out);
        return NULL;
    }
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n <= 0)
            break;
        if (out)
            fwrite(buf, 1, (size_t)n, out);
        total += n;
        if (bps > 0) {
            struct timespec ts = { 0, (long)(n / bps * 1e9) };
            nanosleep(&ts, NULL);
        }
    }
    mlog("reader: end after %ld bytes", total);
    close(fd);
    if (out)
        fclose(out);
    return NULL;
}

int iom_graph_create(const char *type, const char *name)
{
    if (getenv("IOM_MOCK_FAIL")) { /* io-media refuses (tests of the fallback) */
        mlog("create refused");
        errno = ENOENT;
        return -1;
    }
    if (mk.used) {
        errno = EEXIST;
        return -1;
    }
    mk.used = 1;
    mlog("create /dev/io-media/graphs/%s/%s", type, name);
    return 100;
}

int iom_attach_output(int g, const char *device, int type)
{
    mlog("attach_output %d %s %d", g, device, type);
    if (getenv("IOM_MOCK_STALE") && !mk.stale_removed) { /* run 15: EIO while a stale graph had it */
        mlog("attach_output refused: output taken");
        errno = EIO;
        return -1;
    }
    if (getenv("IOM_MOCK_A2DP") && !mk.a2dp_stopped) {
        mlog("attach_output refused: a2dp_player has it");
        errno = EIO;
        return -1;
    }
    return 7;
}

int iom_detach_output(int g, int id)
{
    mlog("detach_output %d %d", g, id);
    return 0;
}

int iom_attach_input(int g, const char *url, uint64_t seq)
{
    snprintf(mk.url, sizeof(mk.url), "%s", url);
    mlog("attach_input %d %s %llu", g, url, (unsigned long long)seq);
    /* io-media opens and sniffs the input while attaching */
    mk.reader_on = pthread_create(&mk.reader, NULL, reader, NULL) == 0;
    return 0;
}

int iom_detach_input(int g)
{
    mlog("detach_input %d", g);
    return 0;
}

int iom_play(int g)
{
    mlog("play %d", g);
    mk.playing = 1;
    return 0;
}

int iom_stop(int g)
{
    mlog("stop %d", g);
    mk.playing = 0;
    return 0;
}

int iom_remove_stale(const char *type, const char *prefix, const char *keep)
{
    if (!getenv("IOM_MOCK_STALE") || mk.stale_removed)
        return 0;
    mlog("remove_stale %s %s* except %s", type, prefix, keep ? keep : "-");
    mk.stale_removed = 1;
    return 1;
}

void iom_list_graphs(char *out, size_t cap)
{
    snprintf(out, cap, "%s", getenv("IOM_MOCK_A2DP") ? "a2dp_player/mock_bt mixer/mix" : "mixer/mix");
}

int iom_stop_graphs(const char *type)
{
    if (!getenv("IOM_MOCK_A2DP") || strcmp(type, "a2dp_player"))
        return 0;
    mlog("stop_graphs %s", type);
    mk.a2dp_stopped = 1;
    return 1;
}

void iom_graph_destroy(int g)
{
    mlog("destroy %d", g);
    if (mk.reader_on)
        pthread_join(mk.reader, NULL); /* the writer closed the FIFO first */
    mk.reader_on = 0;
    mk.used = 0;
}

#endif
