/*
 * mockomx - a stand-in for NVIDIA's libnvomx.so to exercise omxdec's OpenMAX
 * state machine on the PC and under QEMU (no Tegra needed).
 *
 * Behaves like the real component where it matters for the client:
 *  - checks nSize/nVersion of every parameter struct (libnvomx checks nSize)
 *  - Loaded/Idle/Executing transitions complete only when buffers are
 *    allocated / returned, like the spec requires
 *  - output port starts at a wrong size and raises PortSettingsChanged after
 *    the first input buffer, forcing the client's disable/realloc/enable path
 *  - all callbacks come from a worker thread
 * "Decoding" = copying frames from a raw yuv420p file named by
 * MOCKOMX_YUV (made on the PC with ffmpeg), so the client's frame
 * checksums can be compared with ffmpeg's framecrc.
 *
 * UseEGLImage as libnvomx (Ghidra, FUN_000168b4/000165d4/00021c18): a buffer
 * header without pBuffer, pPlatformPrivate -> 1; a decoded frame goes into the
 * image (here: converted to RGBA into the mock GL texture, mockgfx), nFilledLen
 * stays 0. MOCKOMX_LOOP=1: the yuv file starts again at its end. MOCKOMX_NO_EGL=1: UseEGLImage refused (as without the EGL link).
 * MOCKOMX_LEAK_KB=n: like libnvomx's copy into a normal buffer (FUN_00024e28,
 * run 21) every copied frame maps n KB and never unmaps it; frames blitted
 * into EGL images map nothing (FUN_00025804).
 *
 * Env: MOCKOMX_YUV=path  MOCKOMX_W=800 MOCKOMX_H=480  MOCKOMX_FAIL=cabac (optional:
 *      raise OMX_ErrorStreamCorrupt for every frame, to test error reporting)
 *      MOCKOMX_BUSY_FILE=path: while that file exists, Loaded -> Idle is
 *      refused as the car's decoder did while the HMI was starting (drives
 *      4-7, 2026-11-06): event ERROR 0x80001000 InsufficientResources (data 2),
 *      no CmdComplete, the component stays Loaded
 */
#include <dlfcn.h>
#include <pthread.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <time.h>

#include "OMX_Core.h"
#include "OMX_Component.h"
#include "OMX_Video.h"

#define NAME "OMX.Nvidia.h264.decode"
#define MAXB 16
#define IN 0
#define OUT 1

typedef struct {
    OMX_PARAM_PORTDEFINITIONTYPE def;
    OMX_BUFFERHEADERTYPE *bufs[MAXB];
    int nbufs;
    OMX_BUFFERHEADERTYPE *queue[MAXB]; /* buffers owned by the component */
    int nq;
} port_t;

typedef struct {
    OMX_COMPONENTTYPE comp;
    OMX_CALLBACKTYPE cb;
    OMX_PTR app;
    OMX_STATETYPE state, target;
    port_t port[2];
    int out_enabled_target; /* -1 none, 0 disabling, 1 enabling */
    int changed_pending, changed_sent;
    pthread_t th;
    pthread_mutex_t mx;
    pthread_cond_t cv;
    int quit;
    FILE *yuv;
    unsigned w, h;
    int fail;
    int leak_kb; /* MOCKOMX_LEAK_KB */
    int hold; /* MOCKOMX_HOLD=n: a frame comes out only once n newer ones are in (a DPB that is not bumped) */
    OMX_TICKS pending_ts[64];
    int npending;
    int eos_in;
} mock_t;

static int check_hdr(const void *p, OMX_U32 size)
{
    const OMX_U32 *s = (const OMX_U32 *)p;
    const OMX_VERSIONTYPE *v = (const OMX_VERSIONTYPE *)(s + 1);
    if (s[0] != size)
        return 0;
    return v->s.nVersionMajor == 1 && v->s.nVersionMinor == 1;
}

static void init_hdr(void *p, OMX_U32 size)
{
    OMX_U32 *s = (OMX_U32 *)p;
    OMX_VERSIONTYPE *v = (OMX_VERSIONTYPE *)(s + 1);
    s[0] = size;
    v->nVersion = 0x00020101u;
}

static OMX_ERRORTYPE get_parameter(OMX_HANDLETYPE h, OMX_INDEXTYPE idx, OMX_PTR p)
{
    mock_t *m = (mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate;
    switch ((int)idx) {
    case OMX_IndexParamPortDefinition: {
        OMX_PARAM_PORTDEFINITIONTYPE *d = (OMX_PARAM_PORTDEFINITIONTYPE *)p;
        if (!check_hdr(p, sizeof(*d)))
            return OMX_ErrorBadParameter;
        if (d->nPortIndex > 1)
            return OMX_ErrorBadPortIndex;
        pthread_mutex_lock(&m->mx);
        *d = m->port[d->nPortIndex].def;
        pthread_mutex_unlock(&m->mx);
        return OMX_ErrorNone;
    }
    case OMX_IndexParamVideoProfileLevelQuerySupported: {
        static const OMX_U32 prof[] = { OMX_VIDEO_AVCProfileBaseline, OMX_VIDEO_AVCProfileMain,
                                        OMX_VIDEO_AVCProfileHigh };
        OMX_VIDEO_PARAM_PROFILELEVELTYPE *pl = (OMX_VIDEO_PARAM_PROFILELEVELTYPE *)p;
        if (!check_hdr(p, sizeof(*pl)))
            return OMX_ErrorBadParameter;
        if (pl->nProfileIndex >= 3)
            return OMX_ErrorNoMore;
        pl->eProfile = prof[pl->nProfileIndex];
        pl->eLevel = OMX_VIDEO_AVCLevel31;
        return OMX_ErrorNone;
    }
    default:
        return OMX_ErrorUnsupportedIndex;
    }
}

static OMX_ERRORTYPE set_parameter(OMX_HANDLETYPE h, OMX_INDEXTYPE idx, OMX_PTR p)
{
    mock_t *m = (mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate;
    if ((int)idx == OMX_IndexParamPortDefinition) {
        OMX_PARAM_PORTDEFINITIONTYPE *d = (OMX_PARAM_PORTDEFINITIONTYPE *)p;
        if (!check_hdr(p, sizeof(*d)))
            return OMX_ErrorBadParameter;
        if (d->nPortIndex != IN)
            return OMX_ErrorUnsupportedSetting;
        pthread_mutex_lock(&m->mx);
        m->port[IN].def.format.video.nFrameWidth = d->format.video.nFrameWidth;
        m->port[IN].def.format.video.nFrameHeight = d->format.video.nFrameHeight;
        pthread_mutex_unlock(&m->mx);
        return OMX_ErrorNone;
    }
    return OMX_ErrorUnsupportedIndex;
}

static OMX_ERRORTYPE get_state(OMX_HANDLETYPE h, OMX_STATETYPE *s)
{
    *s = ((mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate)->state;
    return OMX_ErrorNone;
}

static OMX_ERRORTYPE send_command(OMX_HANDLETYPE h, OMX_COMMANDTYPE cmd, OMX_U32 p1, OMX_PTR data)
{
    mock_t *m = (mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate;
    (void)data;
    pthread_mutex_lock(&m->mx);
    if (cmd == OMX_CommandStateSet)
        m->target = (OMX_STATETYPE)p1;
    else if (cmd == OMX_CommandPortDisable && p1 == OUT)
        m->out_enabled_target = 0;
    else if (cmd == OMX_CommandPortEnable && p1 == OUT)
        m->out_enabled_target = 1;
    else {
        pthread_mutex_unlock(&m->mx);
        return OMX_ErrorBadParameter;
    }
    pthread_cond_broadcast(&m->cv);
    pthread_mutex_unlock(&m->mx);
    return OMX_ErrorNone;
}

static OMX_ERRORTYPE allocate_buffer(OMX_HANDLETYPE h, OMX_BUFFERHEADERTYPE **pb, OMX_U32 port,
                                     OMX_PTR app, OMX_U32 size)
{
    mock_t *m = (mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate;
    OMX_BUFFERHEADERTYPE *b;
    port_t *pt;
    if (port > 1)
        return OMX_ErrorBadPortIndex;
    pt = &m->port[port];
    if (size < pt->def.nBufferSize || pt->nbufs >= MAXB)
        return OMX_ErrorBadParameter;
    b = calloc(1, sizeof(*b));
    init_hdr(b, sizeof(*b));
    b->pBuffer = malloc(size);
    b->nAllocLen = size;
    b->pAppPrivate = app;
    if (port == IN) b->nInputPortIndex = IN; else b->nOutputPortIndex = OUT;
    pthread_mutex_lock(&m->mx);
    pt->bufs[pt->nbufs++] = b;
    pthread_cond_broadcast(&m->cv);
    pthread_mutex_unlock(&m->mx);
    *pb = b;
    return OMX_ErrorNone;
}

static OMX_U32 g_egl_flag = 1; /* what pPlatformPrivate points to for an EGL image buffer */
typedef int (*image_yuv_fn)(void *, unsigned char **, int *, int *);
static image_yuv_fn g_image_yuv;

static OMX_ERRORTYPE use_egl_image(OMX_HANDLETYPE h, OMX_BUFFERHEADERTYPE **pb, OMX_U32 port, OMX_PTR app,
                                   void *img)
{
    mock_t *m = (mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate;
    OMX_BUFFERHEADERTYPE *b;
    port_t *pt;
    if (!pb || !img) /* libnvomx: 0x80001005 BadParameter */
        return OMX_ErrorBadParameter;
    if (getenv("MOCKOMX_NO_EGL")) /* no EGL link: 0x8000100a NotImplemented */
        return OMX_ErrorNotImplemented;
    if (port != OUT)
        return OMX_ErrorBadPortIndex;
    if (!g_image_yuv) {
        void *self = dlopen(NULL, RTLD_NOW);
        g_image_yuv = self ? (image_yuv_fn)dlsym(self, "mockgfx_image_yuv") : NULL;
        if (!g_image_yuv)
            return OMX_ErrorNotImplemented;
    }
    pt = &m->port[port];
    if (pt->nbufs >= MAXB)
        return OMX_ErrorBadParameter;
    b = calloc(1, sizeof(*b));
    init_hdr(b, sizeof(*b));
    b->pBuffer = NULL;
    b->nAllocLen = pt->def.nBufferSize;
    b->pAppPrivate = app;
    b->pPlatformPrivate = &g_egl_flag;
    b->pOutputPortPrivate = img;
    b->nOutputPortIndex = OUT;
    pthread_mutex_lock(&m->mx);
    pt->bufs[pt->nbufs++] = b;
    pthread_cond_broadcast(&m->cv);
    pthread_mutex_unlock(&m->mx);
    *pb = b;
    return OMX_ErrorNone;
}

/* the 2D engine's blit into the image (mockgfx converts to RGB on read-back) */
static int blit_to_image(mock_t *m, OMX_BUFFERHEADERTYPE *b, const unsigned char *yuv)
{
    unsigned char *dst;
    int w, h;
    if (g_image_yuv(b->pOutputPortPrivate, &dst, &w, &h) || w != (int)m->w || h != (int)m->h)
        return -1;
    memcpy(dst, yuv, (size_t)w * h * 3 / 2);
    return 0;
}

/* one frame from MOCKOMX_YUV; with MOCKOMX_LOOP the file starts again at its end */
static int read_frame(mock_t *m, unsigned char *p, size_t frame)
{
    if (fread(p, 1, frame, m->yuv) == frame)
        return 1;
    if (!getenv("MOCKOMX_LOOP"))
        return 0;
    rewind(m->yuv);
    return fread(p, 1, frame, m->yuv) == frame;
}

static OMX_ERRORTYPE free_buffer(OMX_HANDLETYPE h, OMX_U32 port, OMX_BUFFERHEADERTYPE *b)
{
    mock_t *m = (mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate;
    port_t *pt = &m->port[port];
    int i;
    pthread_mutex_lock(&m->mx);
    for (i = 0; i < pt->nbufs; i++)
        if (pt->bufs[i] == b) {
            pt->bufs[i] = pt->bufs[--pt->nbufs];
            break;
        }
    pthread_cond_broadcast(&m->cv);
    pthread_mutex_unlock(&m->mx);
    free(b->pBuffer); /* NULL for an EGL image buffer */
    free(b);
    return OMX_ErrorNone;
}

static OMX_ERRORTYPE queue_buf(mock_t *m, int port, OMX_BUFFERHEADERTYPE *b)
{
    if (b->nSize != sizeof(OMX_BUFFERHEADERTYPE)) /* the check libnvomx does (0x50) */
        return OMX_ErrorBadParameter;
    pthread_mutex_lock(&m->mx);
    if (m->state != OMX_StateExecuting && m->state != OMX_StateIdle) {
        pthread_mutex_unlock(&m->mx);
        return OMX_ErrorIncorrectStateOperation;
    }
    m->port[port].queue[m->port[port].nq++] = b;
    pthread_cond_broadcast(&m->cv);
    pthread_mutex_unlock(&m->mx);
    return OMX_ErrorNone;
}

static OMX_ERRORTYPE empty_this(OMX_HANDLETYPE h, OMX_BUFFERHEADERTYPE *b)
{
    return queue_buf((mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate, IN, b);
}

static OMX_ERRORTYPE fill_this(OMX_HANDLETYPE h, OMX_BUFFERHEADERTYPE *b)
{
    return queue_buf((mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate, OUT, b);
}

/* return every queued buffer of a port to the client (called unlocked) */
static void flush_port(mock_t *m, int port)
{
    for (;;) {
        OMX_BUFFERHEADERTYPE *b = NULL;
        pthread_mutex_lock(&m->mx);
        if (m->port[port].nq > 0)
            b = m->port[port].queue[--m->port[port].nq];
        pthread_mutex_unlock(&m->mx);
        if (!b)
            break;
        if (port == IN) {
            m->cb.EmptyBufferDone(&m->comp, m->app, b);
        } else {
            b->nFilledLen = 0;
            m->cb.FillBufferDone(&m->comp, m->app, b);
        }
    }
}

static int stalled(void)
{
    const char *f = getenv("MOCKOMX_STALL_FILE");
    return f && access(f, F_OK) == 0;
}

static void *worker(void *arg)
{
    mock_t *m = (mock_t *)arg;
    size_t frame = (size_t)m->w * m->h * 3 / 2;
    unsigned char *scratch = malloc(frame);

    pthread_mutex_lock(&m->mx);
    while (!m->quit) {
        struct timespec ts;
        int did = 0;

        /* state transitions */
        if (m->target != m->state) {
            OMX_STATETYPE t = m->target;
            int ok = 0;
            if (m->state == OMX_StateLoaded && t == OMX_StateIdle)
                ok = (OMX_U32)m->port[IN].nbufs == m->port[IN].def.nBufferCountActual &&
                     (OMX_U32)m->port[OUT].nbufs == m->port[OUT].def.nBufferCountActual;
            if (ok && m->state == OMX_StateLoaded && getenv("MOCKOMX_BUSY_FILE")) {
                FILE *bf = fopen(getenv("MOCKOMX_BUSY_FILE"), "r");
                if (bf) {
                    fclose(bf);
                    m->target = m->state;
                    pthread_mutex_unlock(&m->mx);
                    m->cb.EventHandler(&m->comp, m->app, OMX_EventError, (OMX_U32)OMX_ErrorInsufficientResources, 2, NULL);
                    pthread_mutex_lock(&m->mx);
                    continue;
                }
            }
            else if (m->state == OMX_StateIdle && t == OMX_StateExecuting)
                ok = 1;
            else if (m->state == OMX_StateExecuting && t == OMX_StateIdle) {
                pthread_mutex_unlock(&m->mx);
                flush_port(m, IN);
                flush_port(m, OUT);
                pthread_mutex_lock(&m->mx);
                ok = 1;
            } else if (m->state == OMX_StateIdle && t == OMX_StateLoaded)
                ok = m->port[IN].nbufs == 0 && m->port[OUT].nbufs == 0;
            if (ok) {
                m->state = t;
                pthread_mutex_unlock(&m->mx);
                m->cb.EventHandler(&m->comp, m->app, OMX_EventCmdComplete, OMX_CommandStateSet, t, NULL);
                pthread_mutex_lock(&m->mx);
                did = 1;
            }
        }
        /* output port disable / enable */
        if (m->out_enabled_target == 0) {
            pthread_mutex_unlock(&m->mx);
            flush_port(m, OUT);
            pthread_mutex_lock(&m->mx);
            if (m->port[OUT].nbufs == 0) {
                m->port[OUT].def.bEnabled = OMX_FALSE;
                m->out_enabled_target = -1;
                pthread_mutex_unlock(&m->mx);
                m->cb.EventHandler(&m->comp, m->app, OMX_EventCmdComplete, OMX_CommandPortDisable, OUT, NULL);
                pthread_mutex_lock(&m->mx);
                did = 1;
            }
        } else if (m->out_enabled_target == 1 &&
                   (OMX_U32)m->port[OUT].nbufs == m->port[OUT].def.nBufferCountActual) {
            m->port[OUT].def.bEnabled = OMX_TRUE;
            m->out_enabled_target = -1;
            m->changed_pending = 0;
            pthread_mutex_unlock(&m->mx);
            m->cb.EventHandler(&m->comp, m->app, OMX_EventCmdComplete, OMX_CommandPortEnable, OUT, NULL);
            pthread_mutex_lock(&m->mx);
            did = 1;
        }

        if (m->state == OMX_StateExecuting) {
            /* consume one input buffer */
            /* MOCKOMX_STALL_FILE: while it exists the decoder takes no input
             * (the car's decoder paused ~1 s while the unit was busy, drives 11-13) */
            if (m->port[IN].nq > 0 && m->npending < 64 && !stalled()) {
                OMX_BUFFERHEADERTYPE *b = m->port[IN].queue[0];
                memmove(m->port[IN].queue, m->port[IN].queue + 1, (size_t)--m->port[IN].nq * sizeof(b));
                if (b->nFilledLen > 0)
                    m->pending_ts[m->npending++] = b->nTimeStamp;
                if (b->nFlags & OMX_BUFFERFLAG_EOS)
                    m->eos_in = 1;
                if (!m->changed_sent) { /* first data: real size differs from the initial port */
                    m->changed_sent = 1;
                    m->changed_pending = 1;
                    m->port[OUT].def.format.video.nFrameWidth = m->w;
                    m->port[OUT].def.format.video.nFrameHeight = m->h;
                    m->port[OUT].def.format.video.nStride = (OMX_S32)m->w;
                    m->port[OUT].def.format.video.nSliceHeight = m->h;
                    m->port[OUT].def.nBufferSize = (OMX_U32)frame;
                    pthread_mutex_unlock(&m->mx);
                    m->cb.EventHandler(&m->comp, m->app, OMX_EventPortSettingsChanged, OUT, 0, NULL);
                    pthread_mutex_lock(&m->mx);
                }
                pthread_mutex_unlock(&m->mx);
                m->cb.EmptyBufferDone(&m->comp, m->app, b);
                if (m->fail)
                    m->cb.EventHandler(&m->comp, m->app, OMX_EventError, (OMX_U32)OMX_ErrorStreamCorrupt, 0, NULL);
                pthread_mutex_lock(&m->mx);
                did = 1;
            }
            /* produce one output frame */
            if (!m->changed_pending && m->port[OUT].def.bEnabled && m->port[OUT].nq > 0 &&
                (m->npending > m->hold || m->eos_in)) {
                OMX_BUFFERHEADERTYPE *b = m->port[OUT].queue[0];
                int last = m->npending <= 1 && m->eos_in && m->port[IN].nq == 0;
                memmove(m->port[OUT].queue, m->port[OUT].queue + 1, (size_t)--m->port[OUT].nq * sizeof(b));
                b->nOffset = 0;
                b->nFlags = 0;
                b->nFilledLen = 0;
                if (b->pPlatformPrivate == &g_egl_flag) { /* EGL image: blit, no length */
                    if (m->npending > 0 && !m->fail) {
                        if (!m->yuv)
                            memset(scratch, 0x80, frame);
                        if ((!m->yuv || read_frame(m, scratch, frame)) && !blit_to_image(m, b, scratch))
                            b->nTimeStamp = m->pending_ts[0];
                    }
                } else {
                    if (m->npending > 0 && !m->fail && m->leak_kb) /* never unmapped (address space only) */
                        (void)mmap(NULL, (size_t)m->leak_kb * 1024, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0);
                    if (m->npending > 0 && !m->fail && !m->yuv) { /* no MOCKOMX_YUV: a grey frame */
                        memset(b->pBuffer, 0x80, frame);
                        b->nFilledLen = (OMX_U32)frame;
                        b->nTimeStamp = m->pending_ts[0];
                    } else if (m->npending > 0 && !m->fail && read_frame(m, b->pBuffer, frame)) {
                        b->nFilledLen = (OMX_U32)frame;
                        b->nTimeStamp = m->pending_ts[0];
                    }
                }
                if (m->npending > 0)
                    memmove(m->pending_ts, m->pending_ts + 1, (size_t)--m->npending * sizeof(OMX_TICKS));
                if (last) {
                    b->nFlags |= OMX_BUFFERFLAG_EOS;
                    m->eos_in = 0;
                }
                pthread_mutex_unlock(&m->mx);
                m->cb.FillBufferDone(&m->comp, m->app, b);
                if (last)
                    m->cb.EventHandler(&m->comp, m->app, OMX_EventBufferFlag, OUT, OMX_BUFFERFLAG_EOS, NULL);
                pthread_mutex_lock(&m->mx);
                did = 1;
            }
        }
        if (!did) {
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 5 * 1000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&m->cv, &m->mx, &ts);
        }
    }
    pthread_mutex_unlock(&m->mx);
    free(scratch);
    return NULL;
}

static OMX_ERRORTYPE deinit(OMX_HANDLETYPE h)
{
    mock_t *m = (mock_t *)((OMX_COMPONENTTYPE *)h)->pComponentPrivate;
    pthread_mutex_lock(&m->mx);
    m->quit = 1;
    pthread_cond_broadcast(&m->cv);
    pthread_mutex_unlock(&m->mx);
    pthread_join(m->th, NULL);
    if (m->yuv) fclose(m->yuv);
    free(m);
    return OMX_ErrorNone;
}

OMX_ERRORTYPE OMX_Init(void) { return OMX_ErrorNone; }
OMX_ERRORTYPE OMX_Deinit(void) { return OMX_ErrorNone; }

OMX_ERRORTYPE OMX_ComponentNameEnum(OMX_STRING name, OMX_U32 len, OMX_U32 idx)
{
    if (idx > 0)
        return OMX_ErrorNoMore;
    snprintf(name, len, "%s", NAME);
    return OMX_ErrorNone;
}

OMX_ERRORTYPE OMX_GetRolesOfComponent(OMX_STRING name, OMX_U32 *n, OMX_U8 **roles)
{
    (void)name;
    if (roles)
        strcpy((char *)roles[0], "video_decoder.avc");
    *n = 1;
    return OMX_ErrorNone;
}

OMX_ERRORTYPE OMX_GetHandle(OMX_HANDLETYPE *h, OMX_STRING name, OMX_PTR app, OMX_CALLBACKTYPE *cb)
{
    mock_t *m;
    const char *yuv = getenv("MOCKOMX_YUV"), *f = getenv("MOCKOMX_FAIL");

    if (strcmp(name, NAME) != 0)
        return OMX_ErrorComponentNotFound;
    m = calloc(1, sizeof(*m));
    m->w = getenv("MOCKOMX_W") ? (unsigned)atoi(getenv("MOCKOMX_W")) : 800;
    m->h = getenv("MOCKOMX_H") ? (unsigned)atoi(getenv("MOCKOMX_H")) : 480;
    m->fail = f && *f;
    m->hold = getenv("MOCKOMX_HOLD") ? atoi(getenv("MOCKOMX_HOLD")) : 0;
    m->leak_kb = getenv("MOCKOMX_LEAK_KB") ? atoi(getenv("MOCKOMX_LEAK_KB")) : 0;
    m->yuv = yuv ? fopen(yuv, "rb") : NULL;
    if (yuv && !m->yuv)
        fprintf(stderr, "mockomx: cannot open %s\n", yuv);
    m->cb = *cb;
    m->app = app;
    m->state = m->target = OMX_StateLoaded;
    m->out_enabled_target = -1;
    pthread_mutex_init(&m->mx, NULL);
    pthread_cond_init(&m->cv, NULL);

    init_hdr(&m->port[IN].def, sizeof(OMX_PARAM_PORTDEFINITIONTYPE));
    m->port[IN].def.nPortIndex = IN;
    m->port[IN].def.eDir = OMX_DirInput;
    m->port[IN].def.nBufferCountActual = m->port[IN].def.nBufferCountMin = 4;
    m->port[IN].def.nBufferSize = 512 * 1024;
    m->port[IN].def.bEnabled = OMX_TRUE;
    m->port[IN].def.eDomain = OMX_PortDomainVideo;
    m->port[IN].def.format.video.eCompressionFormat = OMX_VIDEO_CodingAVC;

    init_hdr(&m->port[OUT].def, sizeof(OMX_PARAM_PORTDEFINITIONTYPE));
    m->port[OUT].def.nPortIndex = OUT;
    m->port[OUT].def.eDir = OMX_DirOutput;
    m->port[OUT].def.nBufferCountActual = m->port[OUT].def.nBufferCountMin = 6;
    m->port[OUT].def.nBufferSize = 176 * 144 * 3 / 2; /* wrong on purpose -> PortSettingsChanged */
    m->port[OUT].def.bEnabled = OMX_TRUE;
    m->port[OUT].def.eDomain = OMX_PortDomainVideo;
    m->port[OUT].def.format.video.nFrameWidth = 176;
    m->port[OUT].def.format.video.nFrameHeight = 144;
    m->port[OUT].def.format.video.eColorFormat = OMX_COLOR_FormatYUV420Planar;

    init_hdr(&m->comp, sizeof(m->comp));
    m->comp.pComponentPrivate = m;
    m->comp.GetParameter = get_parameter;
    m->comp.SetParameter = set_parameter;
    m->comp.GetState = get_state;
    m->comp.SendCommand = send_command;
    m->comp.AllocateBuffer = allocate_buffer;
    m->comp.UseEGLImage = use_egl_image;
    m->comp.FreeBuffer = free_buffer;
    m->comp.EmptyThisBuffer = empty_this;
    m->comp.FillThisBuffer = fill_this;
    m->comp.ComponentDeInit = deinit;
    pthread_create(&m->th, NULL, worker, m);
    *h = &m->comp;
    return OMX_ErrorNone;
}

OMX_ERRORTYPE OMX_FreeHandle(OMX_HANDLETYPE h)
{
    return ((OMX_COMPONENTTYPE *)h)->ComponentDeInit(h);
}
