/* pcmfs.c - see pcmfs.h */
#include "pcmfs.h"
#include "cpustat.h"

#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <limits.h>
#include <unistd.h>

int pcmfs_global_path(const char *path, char *out, size_t cap)
{
    char root[PATH_MAX];
    int n;
    /* realpath("/") names our root as the system sees it (QEMU, from a
     * chroot: "/proc/boot"; getcwd() after chdir("/") only says "/") */
    if (!realpath("/", root))
        return -1;
    if (!strcmp(root, "/"))
        root[0] = 0;
    n = snprintf(out, cap, "%s%s", root, path);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

#ifdef __QNX__

#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h> /* SETIOV */

#define MAX_PENDING 8
#define STREAM_SIZE 0x7FFFFFF0LL /* what stat() says: never "the end" */

typedef struct {
    int rcvid;
    iofunc_ocb_t *ocb;
    size_t nbytes;
    unsigned t_in; /* ms, when it came */
} pending_t;

typedef struct {
    unsigned t_ms, off, n, wait_ms;
} readlog_t;

struct pcmfs {
    char path[128];
    dispatch_t *dpp;
    int id;
    pthread_t th;
    int th_ok;
    iofunc_attr_t attr;
    resmgr_connect_funcs_t cf;
    resmgr_io_funcs_t iof;

    pthread_mutex_t mx;
    pthread_cond_t cv;
    uint8_t *head, *ring;
    uint64_t end;      /* bytes written */
    uint64_t rpos;     /* highest offset handed to a reader */
    uint64_t need;     /* end of the furthest waiting read: the writer goes that far */
    int closed;
    pending_t pend[MAX_PENDING];
    int npend;

    /* what the readers did (pcmfs_report) */
    struct timespec t0;
    unsigned opens, reads, waited, max_wait, unblocked, behind, nmin, nmax;
    readlog_t log[PCMFS_LOG];
};

/* the resource manager's handlers only get the ocb: one stream per process
 * per path is plenty, the attr leads back to us */
#define F_OF(ocb) ((pcmfs *)((char *)(ocb)->attr - offsetof(pcmfs, attr)))

static unsigned now_ms(pcmfs *f)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)((t.tv_sec - f->t0.tv_sec) * 1000 + (t.tv_nsec - f->t0.tv_nsec) / 1000000);
}

/* how much of a read must be there before it is answered: all of it (run 14:
 * io-media's player takes a short read as the end of the file), within what
 * the ring can hold */
static size_t full_of(size_t nbytes)
{
    return nbytes < PCMFS_RING / 2 ? nbytes : PCMFS_RING / 2;
}

/* reply to a read at the ocb's offset with what is there (mx held); bytes */
static long reply_data(pcmfs *f, int rcvid, iofunc_ocb_t *ocb, size_t want, unsigned t_in)
{
    iov_t iov[3];
    int parts = 0;
    uint64_t off = (uint64_t)ocb->offset, avail;
    size_t n, left;

    if (off < f->end)
        avail = f->end - off;
    else
        avail = 0;
    if (off >= PCMFS_HEAD && f->end > PCMFS_RING && off < f->end - PCMFS_RING) {
        f->behind++;
        return -EIO; /* gone from the ring: the reader fell a whole ring behind */
    }
    n = avail < want ? (size_t)avail : want;
    {
        unsigned t = now_ms(f), w = t - t_in;
        if (f->reads < PCMFS_LOG) {
            readlog_t *l = &f->log[f->reads];
            l->t_ms = t;
            l->off = (unsigned)off;
            l->n = (unsigned)want;
            l->wait_ms = w;
        }
        f->reads++;
        f->waited += w > 0;
        if (w > f->max_wait)
            f->max_wait = w;
        if (f->reads == 1 || want < f->nmin)
            f->nmin = (unsigned)want;
        if (want > f->nmax)
            f->nmax = (unsigned)want;
    }
    left = n;
    if (left && off < PCMFS_HEAD) { /* the kept start */
        size_t k = PCMFS_HEAD - off < left ? (size_t)(PCMFS_HEAD - off) : left;
        SETIOV(&iov[parts], f->head + off, k); /* SETIOV evaluates its arguments twice */
        parts++;
        off += k;
        left -= k;
    }
    while (left && parts < 3) { /* the ring, maybe across its end */
        size_t at = (size_t)(off % PCMFS_RING), k = PCMFS_RING - at < left ? PCMFS_RING - at : left;
        SETIOV(&iov[parts], f->ring + at, k);
        parts++;
        off += k;
        left -= k;
    }
    /* the offset moves BEFORE the reply: a waiting read is answered by the
     * writer's thread, and the reader may lseek right after the reply (io-media's
     * sniff: 4 KB, then back to 0) - updated afterwards, the seek was lost and
     * the header read came from 4096 (rehearsal: "not a WAV", EIO) */
    ocb->offset += (off_t)n;
    if ((uint64_t)ocb->offset > f->rpos) {
        f->rpos = (uint64_t)ocb->offset;
        pthread_cond_broadcast(&f->cv); /* room for the writer */
    }
    MsgReplyv(rcvid, (int)n, iov, parts);
    return (long)n;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, void *vocb)
{
    iofunc_ocb_t *ocb = vocb;
    pcmfs *f = F_OF(ocb);
    int st;
    long n;

    if ((st = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK)
        return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    pthread_mutex_lock(&f->mx);
    if ((uint64_t)ocb->offset + full_of(msg->i.nbytes) <= f->end || f->closed || msg->i.nbytes == 0) {
        /* all there (or the end: what is left, 0 bytes = end of file) */
        n = reply_data(f, ctp->rcvid, ocb, msg->i.nbytes, now_ms(f));
        pthread_mutex_unlock(&f->mx);
        return n < 0 ? (int)-n : (int)_RESMGR_NOREPLY;
    }
    if (f->npend == MAX_PENDING) {
        pthread_mutex_unlock(&f->mx);
        return EAGAIN;
    }
    f->pend[f->npend].rcvid = ctp->rcvid; /* answered by the writer */
    f->pend[f->npend].ocb = ocb;
    f->pend[f->npend].nbytes = msg->i.nbytes;
    f->pend[f->npend].t_in = now_ms(f);
    f->npend++;
    if ((uint64_t)ocb->offset + full_of(msg->i.nbytes) > f->need) {
        f->need = (uint64_t)ocb->offset + full_of(msg->i.nbytes);
        pthread_cond_broadcast(&f->cv); /* the writer may go further */
    }
    pthread_mutex_unlock(&f->mx);
    return _RESMGR_NOREPLY;
}

/* a waiting reader's own timeout or signal (fildes_streamer uses
 * timer_timeout on its reads) */
static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, void *vocb)
{
    iofunc_ocb_t *ocb = vocb;
    pcmfs *f = F_OF(ocb);
    int i;
    pthread_mutex_lock(&f->mx);
    for (i = 0; i < f->npend; i++) {
        if (f->pend[i].rcvid == ctp->rcvid) {
            f->unblocked++;
            MsgError(ctp->rcvid, EINTR);
            f->pend[i] = f->pend[--f->npend];
            pthread_mutex_unlock(&f->mx);
            return _RESMGR_NOREPLY;
        }
    }
    pthread_mutex_unlock(&f->mx);
    return iofunc_unblock_default(ctp, msg, ocb);
}

static int io_close_ocb(resmgr_context_t *ctp, void *reserved, void *vocb)
{
    iofunc_ocb_t *ocb = vocb;
    pcmfs *f = F_OF(ocb);
    int i;
    pthread_mutex_lock(&f->mx);
    for (i = 0; i < f->npend;) {
        if (f->pend[i].ocb == ocb) {
            MsgError(f->pend[i].rcvid, EBADF);
            f->pend[i] = f->pend[--f->npend];
        } else {
            i++;
        }
    }
    pthread_mutex_unlock(&f->mx);
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

/* answer the waiting readers whose whole read is now there (mx held) */
static void serve(pcmfs *f)
{
    int i;
    for (i = 0; i < f->npend;) {
        pending_t *p = &f->pend[i];
        if ((uint64_t)p->ocb->offset + full_of(p->nbytes) <= f->end || f->closed) {
            long n = reply_data(f, p->rcvid, p->ocb, p->nbytes, p->t_in);
            if (n < 0)
                MsgError(p->rcvid, (int)-n);
            *p = f->pend[--f->npend];
        } else {
            i++;
        }
    }
}

static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    int r = iofunc_open_default(ctp, msg, handle, extra);
    if (r == EOK) {
        pcmfs *f = (pcmfs *)((char *)handle - offsetof(pcmfs, attr));
        pthread_mutex_lock(&f->mx);
        f->opens++;
        pthread_mutex_unlock(&f->mx);
    }
    if (getenv("PCMFS_DEBUG"))
        printf("pcmfs: open '%s' -> %d\n", msg->connect.path, r);
    return r;
}

static void *loop(void *arg)
{
    pcmfs *f = (pcmfs *)arg;
    cpu_name_thread("pcmfs");
    dispatch_context_t *ctp = dispatch_context_alloc(f->dpp);
    if (!ctp)
        return NULL;
    for (;;) { /* ended by pthread_cancel in pcmfs_close (MsgReceive is a cancellation point) */
        if (dispatch_block(ctp))
            dispatch_handler(ctp);
    }
    return NULL;
}

pcmfs *pcmfs_open(const char *path)
{
    resmgr_attr_t ra;
    pcmfs *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    snprintf(f->path, sizeof(f->path), "%s", path);
    clock_gettime(CLOCK_MONOTONIC, &f->t0);
    f->head = malloc(PCMFS_HEAD);
    f->ring = malloc(PCMFS_RING);
    f->dpp = dispatch_create();
    if (!f->head || !f->ring || !f->dpp)
        goto fail;
    pthread_mutex_init(&f->mx, NULL);
    {
        pthread_condattr_t ca;
        pthread_condattr_init(&ca);
        pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
        pthread_cond_init(&f->cv, &ca);
        pthread_condattr_destroy(&ca);
    }
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &f->cf, _RESMGR_IO_NFUNCS, &f->iof);
    f->cf.open = io_open;
    f->iof.read = io_read;
    f->iof.unblock = io_unblock;
    f->iof.close_ocb = io_close_ocb;
    iofunc_attr_init(&f->attr, S_IFREG | 0444, NULL, NULL);
    f->attr.nbytes = STREAM_SIZE;
    memset(&ra, 0, sizeof(ra));
    ra.nparts_max = 3;
    /* _RESMGR_FLAG_SELF: our own tests open it from this process (io-media is another) */
    f->id = resmgr_attach(f->dpp, &ra, f->path, _FTYPE_ANY, _RESMGR_FLAG_SELF, &f->cf, &f->iof, &f->attr);
    if (f->id < 0) {
        printf("pcmfs: resmgr_attach %s: %s\n", f->path, strerror(errno));
        goto fail;
    }
    f->th_ok = pthread_create(&f->th, NULL, loop, f) == 0;
    if (!f->th_ok) {
        resmgr_detach(f->dpp, f->id, _RESMGR_DETACH_ALL);
        goto fail;
    }
    return f;
fail:
    if (f->dpp)
        dispatch_destroy(f->dpp);
    free(f->head);
    free(f->ring);
    free(f);
    return NULL;
}

long pcmfs_write(pcmfs *f, const void *buf, size_t len, unsigned timeout_ms)
{
    const uint8_t *p = buf;
    size_t done = 0;
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    until.tv_sec += timeout_ms / 1000 + until.tv_nsec / 1000000000L;
    until.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&f->mx);
    while (done < len) {
        /* at most PCMFS_LEAD ahead of the reader: that is the stream's
         * latency (the ring only has to be larger); further when a waiting
         * read wants more, it is answered only when all of it is there */
        uint64_t need = f->need < f->rpos + PCMFS_RING / 2 ? f->need : f->rpos + PCMFS_RING / 2; /* never past the ring */
        uint64_t limit = f->rpos + PCMFS_LEAD > need ? f->rpos + PCMFS_LEAD : need;
        size_t k;
        if (f->end >= limit) {
            if (pthread_cond_timedwait(&f->cv, &f->mx, &until) == ETIMEDOUT)
                break;
            continue;
        }
        k = len - done < limit - f->end ? len - done : (size_t)(limit - f->end);
        while (k) {
            size_t n = k;
            if (f->end < PCMFS_HEAD) {
                if (n > PCMFS_HEAD - f->end)
                    n = (size_t)(PCMFS_HEAD - f->end);
                memcpy(f->head + f->end, p + done, n);
            } else {
                size_t at = (size_t)(f->end % PCMFS_RING);
                if (n > PCMFS_RING - at)
                    n = PCMFS_RING - at;
                memcpy(f->ring + at, p + done, n);
            }
            /* the kept start is also in the ring's place: one copy is enough
             * because reads below PCMFS_HEAD always come from head */
            f->end += n;
            done += n;
            k -= n;
        }
        serve(f);
    }
    pthread_mutex_unlock(&f->mx);
    return (long)done;
}

void pcmfs_report(pcmfs *f, const char *tag)
{
    unsigned i;
    if (!f)
        return;
    pthread_mutex_lock(&f->mx);
    printf("pcmfs %s: %u opens, %u reads of %u..%u bytes, %u waited (longest %u ms), %u interrupted, %u fell behind, "
           "read up to %llu of %llu bytes\n",
           tag, f->opens, f->reads, f->nmin, f->nmax, f->waited, f->max_wait, f->unblocked, f->behind,
           (unsigned long long)f->rpos, (unsigned long long)f->end);
    for (i = 0; i < f->reads && i < PCMFS_LOG; i++)
        printf("pcmfs %s: read %2u at %6u ms: offset %8u, %6u bytes, waited %4u ms\n", tag, i + 1, f->log[i].t_ms,
               f->log[i].off, f->log[i].n, f->log[i].wait_ms);
    pthread_mutex_unlock(&f->mx);
}

void pcmfs_finish(pcmfs *f)
{
    if (!f)
        return;
    pthread_mutex_lock(&f->mx);
    f->closed = 1;
    serve(f); /* waiting readers: what is left, then end of file */
    pthread_mutex_unlock(&f->mx);
}

uint64_t pcmfs_read_pos(pcmfs *f)
{
    uint64_t r;
    pthread_mutex_lock(&f->mx);
    r = f->rpos;
    pthread_mutex_unlock(&f->mx);
    return r;
}

void pcmfs_close(pcmfs *f)
{
    if (!f)
        return;
    pthread_mutex_lock(&f->mx);
    f->closed = 1;
    serve(f); /* waiting readers: end of file */
    pthread_mutex_unlock(&f->mx);
    resmgr_detach(f->dpp, f->id, _RESMGR_DETACH_ALL);
    if (f->th_ok) {
        pthread_cancel(f->th);
        pthread_join(f->th, NULL);
    }
    dispatch_destroy(f->dpp);
    free(f->head);
    free(f->ring);
    free(f);
}

#else /* PC: a FIFO at path (tests of everything around it) */

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

struct pcmfs {
    char path[128];
    int fd;
    uint64_t written;
};

pcmfs *pcmfs_open(const char *path)
{
    pcmfs *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    snprintf(f->path, sizeof(f->path), "%s", path);
    unlink(path);
    if (mkfifo(path, 0600) < 0 || (f->fd = open(path, O_RDWR | O_NONBLOCK)) < 0) {
        printf("pcmfs: %s: %s\n", f->path, strerror(errno));
        unlink(path);
        free(f);
        return NULL;
    }
    return f;
}

long pcmfs_write(pcmfs *f, const void *buf, size_t len, unsigned timeout_ms)
{
    const uint8_t *p = buf;
    size_t done = 0;
    unsigned waited = 0;
    while (done < len) {
        ssize_t w = write(f->fd, p + done, len - done);
        if (w > 0) {
            done += (size_t)w;
            continue;
        }
        if (w < 0 && errno != EAGAIN && errno != EINTR)
            break;
        if (waited >= timeout_ms)
            break;
        {
            struct pollfd pf = { f->fd, POLLOUT, 0 };
            poll(&pf, 1, 20);
        }
        waited += 20;
    }
    f->written += done;
    return (long)done;
}

void pcmfs_report(pcmfs *f, const char *tag)
{
    (void)f;
    (void)tag;
}

void pcmfs_finish(pcmfs *f)
{
    (void)f; /* a FIFO ends when it is closed */
}

uint64_t pcmfs_read_pos(pcmfs *f)
{
    /* a FIFO holds up to 64 KB on Linux: what is past that was read */
    return f->written > 65536 ? f->written - 65536 : 0;
}

void pcmfs_close(pcmfs *f)
{
    if (!f)
        return;
    close(f->fd);
    unlink(f->path);
    free(f);
}

#endif
