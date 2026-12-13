/*
 * fake_iomedia - io-media-nvidia's graph interface for QEMU (QNX's real
 * io-media needs the Tegra): /dev/io-media/graphs/trackplayer/<name> with
 * the devctls target/iom.c sends (reconstructed from mme-generic). On
 * ATTACH_INPUT it opens the URL as fildes_streamer did in runs 12/13:
 * open (ENOENT -> "Unable to open ... does not exist", EIO), sniff 4 KB,
 * lseek back to 0 (fails -> "Couldn't find a parser", EIO), check the WAV
 * header; STOP waits for the player like io-media (run 15); an output stays
 * taken until detached or its graph closed (EIO for others); on PLAY a
 * thread plays it as io-media's NVIDIA WAV player does
 * (reader() below: its own open, 32 KB reads, a short read = the end) at
 * real-time pace into $FAKE_IOM_OUT.
 *
 *   fake_iomedia [also_root ...]   also_root: serve the same paths below
 *                                  that root too (QNET's /net/<node> alias:
 *                                  a process started with "on -f mmx" reaches
 *                                  io-media through it)
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static iofunc_attr_t g_attr, g_file;
static resmgr_connect_funcs_t g_cf;
static resmgr_io_funcs_t g_iof;
static int g_in = -1, g_playing;
static int g_out_busy; /* mixer:MIX_MP1_O attached to a graph that was not stopped and closed */
static pthread_t g_th;
static int g_th_on;
static unsigned long long g_read;

/* io-media's real player (run 14, from the firmware: CDemuxWav on
 * CNvFileHandleQnx) opens the URL again by itself, reads it through a cache
 * with ONE read() per refill (64 KB in the car, run 16), and takes any short
 * read as the end of the file (Read(): count != cache size -> EOF). */
#define NV_CACHE 0x10000 /* run 16: the car's io-media read 64 KB per read() (the firmware's 0x8000 is not what runs) */
static char g_url[512];

typedef struct {
    int fd;
    char cache[NV_CACHE];
    unsigned have, at;   /* bytes in the cache, read position in it */
    int eof;             /* a refill came back short */
    unsigned short_got;  /* what that refill returned */
} nvfile;

/* CNvFileHandleQnx::Read: n bytes or -1 (EOF/error) */
static int nv_read(nvfile *f, char *dst, unsigned n)
{
    while (n) {
        unsigned k;
        if (f->at == f->have) {
            long r;
            if (f->eof)
                return -1;
            r = (long)read(f->fd, f->cache, NV_CACHE);
            if (r < 0)
                return -1;
            f->have = (unsigned)r;
            f->at = 0;
            if (r != NV_CACHE) {
                f->eof = 1;
                f->short_got = (unsigned)r;
            }
            if (!r)
                return -1;
        }
        k = f->have - f->at < n ? f->have - f->at : n;
        memcpy(dst, f->cache + f->at, k);
        f->at += k;
        dst += k;
        n -= k;
    }
    return 0;
}

static unsigned le32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}

/* CDemuxWav::Configure: search the tags byte by byte as the firmware does */
static int nv_find(nvfile *f, const char *tag, unsigned limit)
{
    char w[4] = { 0, 0, 0, 0 };
    unsigned i;
    for (i = 0; i < limit; i++) {
        memmove(w, w + 1, 3);
        if (nv_read(f, w + 3, 1))
            return -1;
        if (!memcmp(w, tag, 4))
            return 0;
    }
    return -1;
}

static void *reader(void *arg)
{
    static nvfile f;
    static char buf[4096]; /* CDemuxWav: block align x 1024 */
    unsigned char u[16];
    const char *o = getenv("FAKE_IOM_OUT");
    FILE *out = o ? fopen(o, "ab") : NULL;
    const char *why = "stopped";
    unsigned rate = 48000, ch = 2, bps;
    unsigned long long data = 0;
    struct timespec t0, now;
    (void)arg;
    memset(&f, 0, sizeof(f));
    g_read = 0;
    f.fd = open(g_url, O_RDONLY);
    if (f.fd < 0) {
        why = "the player could not open the URL";
        goto end;
    }
    if (nv_find(&f, "RIFF", 0x3fff) || nv_read(&f, (char *)u, 8) || memcmp(u + 4, "WAVE", 4) ||
        nv_find(&f, "fmt ", 1 << 20) || nv_read(&f, (char *)u, 4) || le32(u) < 16 || nv_read(&f, (char *)u, 16)) {
        why = "no WAV header (or end of file inside it)";
        goto end;
    }
    /* after "fmt " and its size: format, channels, rate, byte rate, align, bits */
    ch = u[2] | u[3] << 8;
    rate = le32(u + 4);
    if (nv_find(&f, "data", 1 << 20) || nv_read(&f, (char *)u, 4)) {
        why = "no data chunk";
        goto end;
    }
    data = le32(u);
    bps = rate * ch * 2;
    printf("fake_iomedia: player: %u Hz %u ch, data size %llu\n", rate, ch, data);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    while (g_playing) {
        double el;
        if (g_read >= data) {
            why = "end of the WAV data";
            break;
        }
        if (nv_read(&f, buf, sizeof(buf))) {
            why = f.eof ? "END OF FILE: a short read" : "read error";
            break;
        }
        g_read += sizeof(buf);
        if (out)
            fwrite(buf, 1, sizeof(buf), out);
        /* real time, at most 0.5 s ahead */
        clock_gettime(CLOCK_MONOTONIC, &now);
        el = (double)(now.tv_sec - t0.tv_sec) + (double)(now.tv_nsec - t0.tv_nsec) / 1e9;
        if ((double)g_read > (el + 0.5) * bps) {
            double s = (double)g_read / bps - 0.5 - el;
            struct timespec ts;
            ts.tv_sec = (time_t)s;
            ts.tv_nsec = (long)((s - (double)ts.tv_sec) * 1e9);
            nanosleep(&ts, NULL);
        }
    }
end:
    if (f.eof && !strncmp(why, "END", 3))
        printf("fake_iomedia: player: refill got %u of %u bytes -> io-media stops (run 14)\n", f.short_got,
               NV_CACHE);
    printf("fake_iomedia: input ended after %llu bytes (%s)\n", g_read, why);
    if (f.fd >= 0)
        close(f.fd);
    if (out)
        fclose(out);
    return NULL;
}

static int attach_input(const char *url)
{
    char sniff[4096], h[44];
    struct stat st;
    int fd = open(url, O_RDONLY);
    if (fd < 0) {
        printf("fake_iomedia: Unable to open \"%s\" does not exist\n", url);
        return EIO;
    }
    if (fstat(fd, &st) != 0 || read(fd, sniff, sizeof(sniff)) <= 0 || lseek(fd, 0, SEEK_SET) != 0) {
        printf("fake_iomedia: sniff/lseek failed (%d): Couldn't find a parser for '%s'\n", errno, url);
        close(fd);
        return EIO;
    }
    if (read(fd, h, 44) != 44 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        printf("fake_iomedia: '%s' is not a WAV\n", url);
        close(fd);
        return EIO;
    }
    if (g_in >= 0)
        close(g_in);
    g_in = fd;
    snprintf(g_url, sizeof(g_url), "%s", url);
    printf("fake_iomedia: input %s (WAV, %u ch, %u Hz)\n", url, h[22] | h[23] << 8,
           (unsigned)(h[24] | h[25] << 8 | h[26] << 16 | h[27] << 24));
    return EOK;
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, void *ocb)
{
    int st = iofunc_devctl_default(ctp, msg, ocb);
    unsigned dcmd = (unsigned)msg->i.dcmd;
    char *data = (char *)_DEVCTL_DATA(msg->i);
    if (st != (int)_RESMGR_DEFAULT)
        return st;
    memset(&msg->o, 0, sizeof(msg->o));
    switch (dcmd) {
    case 0xC0040F00u: /* graph init */
        break;
    case 0x80080F20u: /* attach output: int type + device */
        if (g_out_busy) { /* run 15: EIO while a hung graph still had it */
            printf("fake_iomedia: output %s taken by another graph: EIO\n", data + 4);
            return EIO;
        }
        printf("fake_iomedia: output %s type %d\n", data + 4, *(int *)data);
        g_out_busy = 1;
        msg->o.ret_val = 1;
        break;
    case 0x80040F01u: /* attach input: u64 seq + url */
        if ((st = attach_input(data + 8)) != EOK)
            return st;
        break;
    case 0x00000F06u: /* play */
        if (g_in < 0)
            return EINVAL;
        g_playing = 1;
        g_th_on = pthread_create(&g_th, NULL, reader, NULL) == 0;
        printf("fake_iomedia: play\n");
        break;
    case 0x00000F07u: /* stop: as io-media, it waits for its player, which may
                       * be waiting for its next 32 KB (run 15: hung for good) */
        g_playing = 0;
        if (g_th_on) {
            printf("fake_iomedia: stop - waiting for the player\n");
            pthread_join(g_th, NULL);
            g_th_on = 0;
            printf("fake_iomedia: stop done\n");
        }
        break;
    case 0x00000F02u: /* detach input */
        break;
    case 0x80040F21u: /* detach output */
        g_out_busy = 0;
        break;
    default:
        return ENOSYS;
    }
    return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o));
}

/* a graph is a file created in the trackplayer directory */
static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    (void)handle;
    if (!msg->connect.path[0])
        return EISDIR;
    printf("fake_iomedia: graph %s\n", msg->connect.path);
    msg->connect.ioflag &= ~(O_CREAT | O_EXCL); /* every graph name is new to us */
    return iofunc_open_default(ctp, msg, &g_file, extra);
}

static int io_close(resmgr_context_t *ctp, void *reserved, void *ocb)
{
    g_playing = 0;
    g_out_busy = 0; /* a graph closed normally gives its output back */
    if (g_th_on) {
        if (g_in >= 0)
            close(g_in);
        g_in = -1;
        pthread_join(g_th, NULL); /* a waiting read ends when the stream closes (carplayd closes it first) */
        g_th_on = 0;
    }
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

int main(int argc, char **argv)
{
    dispatch_t *dpp = dispatch_create();
    dispatch_context_t *ctp;
    resmgr_attr_t ra;
    char path[256];
    int i;

    setvbuf(stdout, NULL, _IOLBF, 0);
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_cf, _RESMGR_IO_NFUNCS, &g_iof);
    g_cf.open = io_open;
    g_iof.devctl = io_devctl;
    g_iof.close_ocb = io_close;
    iofunc_attr_init(&g_attr, S_IFDIR | 0777, NULL, NULL);
    iofunc_attr_init(&g_file, S_IFREG | 0666, NULL, NULL);
    memset(&ra, 0, sizeof(ra));
    ra.nparts_max = 2;
    ra.msg_max_size = 4096;
    for (i = 0; i < argc; i++) { /* i = 0: the normal root */
        snprintf(path, sizeof(path), "%s/dev/io-media/graphs/trackplayer", i ? argv[i] : "");
        if (resmgr_attach(dpp, &ra, path, _FTYPE_ANY, _RESMGR_FLAG_DIR, &g_cf, &g_iof, &g_attr) < 0) {
            printf("fake_iomedia: attach %s: %s\n", path, strerror(errno));
            return 1;
        }
        printf("fake_iomedia: serving %s\n", path);
    }
    ctp = dispatch_context_alloc(dpp);
    for (;;)
        if (dispatch_block(ctp))
            dispatch_handler(ctp);
    return 0;
}
