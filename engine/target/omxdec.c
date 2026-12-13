/*
 * omxdec - H.264 hardware decode test for the MIB1 High MMX (Tegra 2),
 * talking to NVIDIA's OpenMAX IL component directly (no MME/media player).
 *
 *   omxdec -q                 list OMX components/roles, ports and the
 *                             profile/levels the decoder reports
 *   omxdec [opts] file.h264   decode an Annex-B stream and report results
 *   omxdec -s file.h264       split only (no decoder; runs anywhere)
 *
 * Decode options:
 *   -W w -H h -f fps   stream geometry/rate (default 800x480@30)
 *   -p                 paced: feed at real time (fps) and measure latency
 *   -o file -n N       dump the first N decoded frames (raw output buffers)
 *   -k N               print an Adler-32 checksum for the first N frames
 *   -c name            component (default OMX.Nvidia.h264.decode)
 *   -l lib             OMX core library (default libnvomx.so)
 *   -v hex             force OMX version word (default: auto 1.1.2 / 1.1 / 1.0)
 *   -T secs            watchdog: abort after secs (default 120)
 *   -w                 rewrite the stream with h264wp (src/h264wp.c) on the way in:
 *                      works around the Tegra High-profile/no-weighted-prediction bug
 *   -r N               play the stream N times (one decoder session; longer runs)
 *   -R how             release the picture the decoder holds when no new one came
 *                      for -D ms (default 40): off, aud (access unit delimiter),
 *                      eoseq (end of sequence), eos (end of stream), skip (a
 *                      "nothing changed" picture, h264wp_skip: needs -z)
 *                      (docs/NVDEC_RESEARCH.md); its pictures are not counted
 *   -D ms              see -R
 *
 * Built with -DOMXDEC_NO_MAIN it is a library for vidplay (decode + display),
 * which sets g_frame_hook to receive every decoded frame.
 *
 * Exit codes: 0 ok, 1 setup error, 3 decode errors/no frames, 4 watchdog.
 * Lines starting with RESULT/FRAME/PROFILE are meant for automatic parsing.
 *
 * Run with: LD_LIBRARY_PATH=/mnt/app/root/lib-target:/lib:/usr/lib ./omxdec ...
 * libnvomx.so is dlopen()ed so the binary does not depend on one firmware
 * build. Khronos OMX IL 1.1.2 headers; sizeof(OMX_BUFFERHEADERTYPE) == 80
 * matches libnvomx's nSize checks.
 */
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#include "h264wp.h"
#include "OMX_Core.h"
#include "OMX_Component.h"
#include "OMX_Video.h"

#define DEFAULT_COMPONENT "OMX.Nvidia.h264.decode"
#define MAX_BUFS      32
#define IN_PORT       0
#define OUT_PORT      1
#define MAX_TRACK     4096

typedef OMX_ERRORTYPE (*omx_init_fn)(void);
typedef OMX_ERRORTYPE (*omx_deinit_fn)(void);
typedef OMX_ERRORTYPE (*omx_gethandle_fn)(OMX_HANDLETYPE *, OMX_STRING, OMX_PTR, OMX_CALLBACKTYPE *);
typedef OMX_ERRORTYPE (*omx_freehandle_fn)(OMX_HANDLETYPE);
typedef OMX_ERRORTYPE (*omx_compenum_fn)(OMX_STRING, OMX_U32, OMX_U32);
typedef OMX_ERRORTYPE (*omx_roles_fn)(OMX_STRING, OMX_U32 *, OMX_U8 **);

static struct {
    omx_init_fn init;
    omx_deinit_fn deinit;
    omx_gethandle_fn get_handle;
    omx_freehandle_fn free_handle;
    omx_compenum_fn comp_enum;
    omx_roles_fn roles;
} omx;

static OMX_HANDLETYPE g_h;
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;

/* state shared with callbacks (protected by g_mx) */
static OMX_BUFFERHEADERTYPE *g_in[MAX_BUFS], *g_out[MAX_BUFS];
static int g_nin, g_nout;
static OMX_BUFFERHEADERTYPE *g_in_free[MAX_BUFS];
static int g_in_free_n;
static OMX_BUFFERHEADERTYPE *g_out_done[MAX_BUFS];
static int g_out_done_n;
static int g_out_owned; /* output buffers currently held by the component */
static int g_cmd_done_cmd = -1, g_cmd_done_data = -1;
static int g_port_changed;
static int g_eos;
static int g_errors;
static OMX_ERRORTYPE g_last_err;

static unsigned version_word = 0x00020101u; /* 1.1.2.0 */
static h264wp_ctx g_wp;
static unsigned char g_wp_buf[1 << 20];

/* decoded picture layout (output port after reconfiguration) */
static unsigned g_out_w, g_out_h, g_out_stride, g_out_slice, g_out_color;
/* called for every decoded frame (vidplay); frame index, data, length */
static void (*g_frame_hook)(long n, const unsigned char *p, size_t len);
/* zero-copy (vidplay -E): the output buffers are EGL images (GL textures).
 * libnvomx (Ghidra): UseEGLImage -> a buffer header without pBuffer whose
 * pPlatformPrivate flag is 1; the decoder's output then goes to the image's
 * surface with NvDdk2dBlit (2D engine, YUV -> RGB) instead of NvRmMemRead /
 * memcpy into our memory. nFilledLen is not set on that path.
 * Run 21: the copy path leaks - libnvomx maps the picture's three planes
 * (NvRmMemMap, 392+108+108 KB) for every frame it copies into our buffer and
 * never unmaps them; ~9 MB of address space per second, carplayd ran out
 * after ~3.5 min (SIGSEGV in memcpy). The EGL image path (NvDdk2dBlit) maps
 * nothing. g_out_use: 0 = the buffers are EGL images, 1 = not possible now
 * (no GL surface yet: normal buffers this time, zero-copy is asked again at
 * the next port setup), -1 = refused (the copy path for the session). */
static int (*g_out_use)(OMX_U32 n, OMX_U32 w, OMX_U32 h, OMX_BUFFERHEADERTYPE **arr, int *count);
static int g_out_egl; /* the output port's buffers are EGL images now */
static void (*g_out_unuse)(void);
/* a decoded picture; returns 1 if the hook keeps the buffer (it gives it back
 * with fill_buffer later), 0 to have it refilled at once */
static int (*g_frame_buf_hook)(long n, OMX_BUFFERHEADERTYPE *b);
/* before the output buffers are taken back (port change, end): the hook
 * stops giving buffers back and lets go of the pictures it holds */
static void (*g_out_quiesce)(void);
static int egl_logged; /* the first returned EGL buffers are printed (what the real decoder sets) */
/* Live input (carplayd): decode(NULL, ...) takes access units from here.
 * Returns 1 with an AU (valid until the next call), 0 if none is ready yet,
 * -1 to end the stream. */
static int (*g_au_source)(const unsigned char **au, size_t *len);
static int version_forced;

#define INIT_PARAM(p) do { memset(&(p), 0, sizeof(p)); (p).nSize = sizeof(p); \
                           (p).nVersion.nVersion = version_word; } while (0)

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static double cpu_s(void)
{
    struct tms t;
    long hz = sysconf(_SC_CLK_TCK);
    times(&t);
    return hz > 0 ? (double)(t.tms_utime + t.tms_stime) / (double)hz : 0.0;
}

static void on_watchdog(int sig)
{
    static const char msg[] = "RESULT WATCHDOG: test exceeded its time limit, aborting\n";
    (void)sig;
    if (write(1, msg, sizeof(msg) - 1) < 0) { /* nothing to do */ }
    _exit(4);
}

/* Seeded with 0 like FFmpeg's framecrc muxer (av_adler32_update(0, ...)), so
 * frames can be compared with `ffmpeg -i x.h264 -f framecrc -` on the PC. */
static unsigned long adler32(const unsigned char *p, size_t n)
{
    unsigned long a = 0, b = 0;
    while (n--) {
        a = (a + *p++) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static const char *err_name(OMX_ERRORTYPE e)
{
    switch ((unsigned)e) {
    case OMX_ErrorNone: return "None";
    case OMX_ErrorInsufficientResources: return "InsufficientResources";
    case OMX_ErrorUndefined: return "Undefined";
    case OMX_ErrorInvalidComponentName: return "InvalidComponentName";
    case OMX_ErrorComponentNotFound: return "ComponentNotFound";
    case OMX_ErrorInvalidComponent: return "InvalidComponent";
    case OMX_ErrorBadParameter: return "BadParameter";
    case OMX_ErrorNotImplemented: return "NotImplemented";
    case OMX_ErrorUnderflow: return "Underflow";
    case OMX_ErrorOverflow: return "Overflow";
    case OMX_ErrorHardware: return "Hardware";
    case OMX_ErrorInvalidState: return "InvalidState";
    case OMX_ErrorStreamCorrupt: return "StreamCorrupt";
    case OMX_ErrorPortsNotCompatible: return "PortsNotCompatible";
    case OMX_ErrorUnsupportedSetting: return "UnsupportedSetting";
    case OMX_ErrorUnsupportedIndex: return "UnsupportedIndex";
    case OMX_ErrorBadPortIndex: return "BadPortIndex";
    case OMX_ErrorVersionMismatch: return "VersionMismatch";
    case OMX_ErrorFormatNotDetected: return "FormatNotDetected";
    case OMX_ErrorNoMore: return "NoMore";
    case OMX_ErrorIncorrectStateOperation: return "IncorrectStateOperation";
    default: return "?";
    }
}

/* ---------------- callbacks ---------------- */

static OMX_ERRORTYPE cb_event(OMX_HANDLETYPE h, OMX_PTR app, OMX_EVENTTYPE ev,
                              OMX_U32 d1, OMX_U32 d2, OMX_PTR data)
{
    (void)h; (void)app; (void)data;
    pthread_mutex_lock(&g_mx);
    switch (ev) {
    case OMX_EventCmdComplete:
        g_cmd_done_cmd = (int)d1;
        g_cmd_done_data = (int)d2;
        break;
    case OMX_EventPortSettingsChanged:
        printf("  event: port settings changed (port %lu, 0x%lx)\n", (unsigned long)d1, (unsigned long)d2);
        if (d1 == OUT_PORT)
            g_port_changed = 1;
        break;
    case OMX_EventBufferFlag:
        if (d2 & OMX_BUFFERFLAG_EOS)
            g_eos = 1;
        break;
    case OMX_EventError:
        g_errors++;
        g_last_err = (OMX_ERRORTYPE)d1;
        if (g_errors <= 20)
            printf("  event: ERROR 0x%08lx %s (data %lu)\n", (unsigned long)d1,
                   err_name((OMX_ERRORTYPE)d1), (unsigned long)d2);
        break;
    default:
        printf("  event: %d 0x%lx 0x%lx\n", (int)ev, (unsigned long)d1, (unsigned long)d2);
        break;
    }
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mx);
    return OMX_ErrorNone;
}

static OMX_ERRORTYPE cb_empty_done(OMX_HANDLETYPE h, OMX_PTR app, OMX_BUFFERHEADERTYPE *b)
{
    (void)h; (void)app;
    pthread_mutex_lock(&g_mx);
    if (g_in_free_n < MAX_BUFS)
        g_in_free[g_in_free_n++] = b;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mx);
    return OMX_ErrorNone;
}

static OMX_ERRORTYPE cb_fill_done(OMX_HANDLETYPE h, OMX_PTR app, OMX_BUFFERHEADERTYPE *b)
{
    (void)h; (void)app;
    pthread_mutex_lock(&g_mx);
    g_out_owned--;
    if (g_out_done_n < MAX_BUFS)
        g_out_done[g_out_done_n++] = b;
    if (b->nFlags & OMX_BUFFERFLAG_EOS)
        g_eos = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mx);
    return OMX_ErrorNone;
}

static OMX_CALLBACKTYPE g_cbs = { cb_event, cb_empty_done, cb_fill_done };

static void timed_wait_ms(long ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += ms * 1000000L;
    while (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(&g_cv, &g_mx, &ts);
}

/* 1 once the decoder reached Executing (carplayd: a decoder that never did
 * is ended and started again, not kept on a black screen) */
static int g_dec_running;

/* Wait for CmdComplete(cmd,data) - returns 0 on success, -1 on timeout. */
static int wait_cmd(int cmd, int data, double timeout)
{
    double end = now_s() + timeout;
    int ok = 0;

    pthread_mutex_lock(&g_mx);
    while (!(g_cmd_done_cmd == cmd && g_cmd_done_data == data)) {
        timed_wait_ms(50);
        if (now_s() > end) { ok = -1; break; }
    }
    g_cmd_done_cmd = g_cmd_done_data = -1;
    pthread_mutex_unlock(&g_mx);
    if (ok)
        printf("  timeout waiting for command %d/%d\n", cmd, data);
    return ok;
}

static OMX_ERRORTYPE get_port_raw(int port, OMX_PARAM_PORTDEFINITIONTYPE *def)
{
    INIT_PARAM(*def);
    def->nPortIndex = (OMX_U32)port;
    return OMX_GetParameter(g_h, OMX_IndexParamPortDefinition, def);
}

static int get_port(int port, OMX_PARAM_PORTDEFINITIONTYPE *def)
{
    OMX_ERRORTYPE e = get_port_raw(port, def);
    if (e != OMX_ErrorNone) {
        printf("  GetParameter(PortDefinition %d) failed: 0x%08x %s\n", port, (unsigned)e, err_name(e));
        return -1;
    }
    return 0;
}

/* Find an OMX spec version the component accepts (1.1.2, 1.1.0, 1.0). */
static void detect_version(void)
{
    static const unsigned candidates[] = { 0x00020101u, 0x00000101u, 0x00000001u };
    OMX_PARAM_PORTDEFINITIONTYPE d;
    unsigned i;

    if (version_forced)
        return;
    for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        OMX_ERRORTYPE e;
        version_word = candidates[i];
        e = get_port_raw(IN_PORT, &d);
        if (e != OMX_ErrorVersionMismatch) {
            printf("  OMX version word 0x%08x accepted (%s)\n", version_word, err_name(e));
            return;
        }
        printf("  OMX version word 0x%08x -> VersionMismatch\n", version_word);
    }
    version_word = candidates[0];
}

static void print_port(const OMX_PARAM_PORTDEFINITIONTYPE *d)
{
    printf("  port %lu %s: %lu buffers (min %lu) x %lu bytes, %s, video %lux%lu stride %ld slice %lu "
           "compression %d color 0x%x\n",
           (unsigned long)d->nPortIndex, d->eDir == OMX_DirInput ? "IN " : "OUT",
           (unsigned long)d->nBufferCountActual, (unsigned long)d->nBufferCountMin,
           (unsigned long)d->nBufferSize, d->bEnabled ? "enabled" : "disabled",
           (unsigned long)d->format.video.nFrameWidth, (unsigned long)d->format.video.nFrameHeight,
           (long)d->format.video.nStride, (unsigned long)d->format.video.nSliceHeight,
           (int)d->format.video.eCompressionFormat, (unsigned)d->format.video.eColorFormat);
}

static const char *profile_name(unsigned p)
{
    switch (p) {
    case OMX_VIDEO_AVCProfileBaseline: return "Baseline";
    case OMX_VIDEO_AVCProfileMain: return "Main";
    case OMX_VIDEO_AVCProfileExtended: return "Extended";
    case OMX_VIDEO_AVCProfileHigh: return "High";
    case OMX_VIDEO_AVCProfileHigh10: return "High10";
    case OMX_VIDEO_AVCProfileHigh422: return "High422";
    case OMX_VIDEO_AVCProfileHigh444: return "High444";
    default: return "?";
    }
}

static void list_components(void)
{
    char name[OMX_MAX_STRINGNAME_SIZE];
    OMX_U32 i;

    if (!omx.comp_enum) {
        printf("components: OMX_ComponentNameEnum not exported\n");
        return;
    }
    printf("components:\n");
    for (i = 0; i < 200; i++) {
        OMX_U32 nroles = 0, r;
        if (omx.comp_enum(name, sizeof(name), i) != OMX_ErrorNone)
            break;
        printf("  %s", name);
        if (omx.roles && omx.roles(name, &nroles, NULL) == OMX_ErrorNone && nroles > 0 && nroles < 16) {
            OMX_U8 *roles[16], buf[16][OMX_MAX_STRINGNAME_SIZE];
            for (r = 0; r < nroles; r++)
                roles[r] = buf[r];
            if (omx.roles(name, &nroles, roles) == OMX_ErrorNone)
                for (r = 0; r < nroles; r++)
                    printf("%s%s", r ? "," : "  roles: ", (char *)roles[r]);
        }
        printf("\n");
    }
}

static void query(void)
{
    OMX_PARAM_PORTDEFINITIONTYPE d;
    OMX_VIDEO_PARAM_PROFILELEVELTYPE pl;
    OMX_VIDEO_PARAM_AVCTYPE avc;
    OMX_ERRORTYPE e;
    unsigned i;

    if (get_port(IN_PORT, &d) == 0) print_port(&d);
    if (get_port(OUT_PORT, &d) == 0) print_port(&d);

    printf("profile/level query (OMX_IndexParamVideoProfileLevelQuerySupported):\n");
    for (i = 0; i < 64; i++) {
        INIT_PARAM(pl);
        pl.nPortIndex = IN_PORT;
        pl.nProfileIndex = i;
        e = OMX_GetParameter(g_h, OMX_IndexParamVideoProfileLevelQuerySupported, &pl);
        if (e != OMX_ErrorNone) {
            printf("  [%u] -> 0x%08x %s%s\n", i, (unsigned)e, err_name(e),
                   i == 0 ? " (query not supported)" : " (end)");
            break;
        }
        printf("PROFILE [%u] 0x%lx %s, level 0x%lx\n", i, (unsigned long)pl.eProfile,
               profile_name((unsigned)pl.eProfile), (unsigned long)pl.eLevel);
    }

    INIT_PARAM(pl);
    pl.nPortIndex = IN_PORT;
    e = OMX_GetParameter(g_h, OMX_IndexParamVideoProfileLevelCurrent, &pl);
    printf("current profile/level: %s profile 0x%lx level 0x%lx\n", err_name(e),
           (unsigned long)pl.eProfile, (unsigned long)pl.eLevel);

    INIT_PARAM(avc);
    avc.nPortIndex = IN_PORT;
    e = OMX_GetParameter(g_h, OMX_IndexParamVideoAvc, &avc);
    printf("AVC param: %s profile 0x%lx level 0x%lx cabac %d\n", err_name(e),
           (unsigned long)avc.eProfile, (unsigned long)avc.eLevel, (int)avc.bEntropyCodingCABAC);
}

/* ---------------- Annex-B access unit splitter ---------------- */

typedef struct {
    const unsigned char *d;
    size_t n, pos;
} au_reader;

static size_t start_code(const unsigned char *d, size_t n, size_t p)
{
    if (p + 3 <= n && d[p] == 0 && d[p + 1] == 0 && d[p + 2] == 1) return 3;
    if (p + 4 <= n && d[p] == 0 && d[p + 1] == 0 && d[p + 2] == 0 && d[p + 3] == 1) return 4;
    return 0;
}

static size_t next_nal(const unsigned char *d, size_t n, size_t from)
{
    size_t p;
    for (p = from; p + 3 <= n; p++)
        if (start_code(d, n, p))
            return p;
    return n;
}

/* Next access unit: a new AU starts at a slice with first_mb_in_slice == 0
 * (first slice-header bit set), including the SPS/PPS/SEI/AUD before it. */
static int next_au(au_reader *r, const unsigned char **au, size_t *len)
{
    size_t p = r->pos, start = r->pos, pending = 0;
    int have_slice = 0;

    if (p >= r->n)
        return 0;
    while (p < r->n) {
        size_t sc = start_code(r->d, r->n, p);
        size_t hdr = p + sc;
        int type = hdr < r->n ? (r->d[hdr] & 0x1f) : 0;
        size_t next = next_nal(r->d, r->n, hdr + 1);

        if (type == 1 || type == 5) {
            int first_mb0 = hdr + 1 < r->n && (r->d[hdr + 1] & 0x80);
            if (have_slice && first_mb0) {
                size_t end = pending ? pending : p;
                *au = r->d + start;
                *len = end - start;
                r->pos = end;
                return 1;
            }
            have_slice = 1;
            pending = 0;
        } else if (have_slice && !pending) {
            pending = p;
        }
        p = next;
    }
    *au = r->d + start;
    *len = r->n - start;
    r->pos = r->n;
    return 1;
}

static unsigned char *read_file(const char *file, size_t *size)
{
    FILE *f = fopen(file, "rb");
    unsigned char *data;

    if (!f) { perror(file); return NULL; }
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    data = malloc(*size ? *size : 1);
    if (!data || fread(data, 1, *size, f) != *size) {
        printf("read %s failed\n", file);
        fclose(f);
        free(data);
        return NULL;
    }
    fclose(f);
    return data;
}

/* -s: split only (no OMX) - prints the access-unit count; also runs on the host. */
static int split_only(const char *file)
{
    size_t size, len, max = 0, total = 0;
    const unsigned char *au;
    unsigned char *data = read_file(file, &size);
    au_reader rd;
    long n = 0;

    if (!data)
        return 1;
    rd.d = data; rd.n = size; rd.pos = 0;
    while (next_au(&rd, &au, &len)) {
        n++;
        total += len;
        if (len > max) max = len;
    }
    printf("SPLIT %s: %ld access units, %lu bytes (file %lu), largest %lu\n", file, n,
           (unsigned long)total, (unsigned long)size, (unsigned long)max);
    free(data);
    return total == size ? 0 : 1;
}

/* ---------------- decode ---------------- */

static int alloc_port_buffers(int port, OMX_BUFFERHEADERTYPE **arr, int *count)
{
    OMX_PARAM_PORTDEFINITIONTYPE d;
    unsigned i;

    if (get_port(port, &d))
        return -1;
    if (port == OUT_PORT)
        g_out_egl = 0;
    if (port == OUT_PORT && g_out_use) {
        int k, rc = g_out_use(d.nBufferCountActual < MAX_BUFS ? d.nBufferCountActual : MAX_BUFS,
                              d.format.video.nFrameWidth, d.format.video.nFrameHeight, arr, count);
        if (rc == 0) {
            g_out_egl = 1;
            return 0;
        }
        if (rc > 0 && *count == 0) {
            printf("  zero-copy: not now - normal buffers until the next port setup\n");
            goto normal;
        }
        /* refused (no EGL image support, an OMX error): the copy path for the
         * rest of the session - give back what was registered */
        for (k = 0; k < *count; k++)
            OMX_FreeBuffer(g_h, (OMX_U32)port, arr[k]);
        *count = 0;
        if (g_out_unuse)
            g_out_unuse();
        g_out_use = NULL;
        g_out_unuse = NULL;
        g_frame_buf_hook = NULL;
        g_out_quiesce = NULL;
        printf("RESULT zero-copy: refused by the decoder - the copy path is used\n");
    }
normal:
    for (i = 0; i < d.nBufferCountActual && i < MAX_BUFS; i++) {
        OMX_ERRORTYPE e = OMX_AllocateBuffer(g_h, &arr[i], (OMX_U32)port, NULL, d.nBufferSize);
        if (e != OMX_ErrorNone) {
            printf("  AllocateBuffer(port %d #%u) failed: 0x%08x %s\n", port, i, (unsigned)e, err_name(e));
            *count = (int)i;
            return -1;
        }
    }
    *count = (int)i;
    return 0;
}

static void free_port_buffers(int port, OMX_BUFFERHEADERTYPE **arr, int *count)
{
    int i;
    for (i = 0; i < *count; i++)
        OMX_FreeBuffer(g_h, (OMX_U32)port, arr[i]);
    *count = 0;
    if (port == OUT_PORT && g_out_unuse && g_out_egl)
        g_out_unuse(); /* the images go after the decoder has let go of them */
    if (port == OUT_PORT)
        g_out_egl = 0;
}

static void fill_buffer(OMX_BUFFERHEADERTYPE *b)
{
    b->nFilledLen = 0;
    pthread_mutex_lock(&g_mx);
    g_out_owned++;
    pthread_mutex_unlock(&g_mx);
    if (OMX_FillThisBuffer(g_h, b) != OMX_ErrorNone) {
        pthread_mutex_lock(&g_mx);
        g_out_owned--;
        pthread_mutex_unlock(&g_mx);
    }
}

static void queue_all_outputs(void)
{
    int i;
    for (i = 0; i < g_nout; i++)
        fill_buffer(g_out[i]);
}

/* Output port reconfiguration after the decoder has parsed the SPS. */
static int handle_port_change(void)
{
    OMX_PARAM_PORTDEFINITIONTYPE d;

    double end;

    printf("  reconfiguring output port\n");
    if (g_out_quiesce)
        g_out_quiesce();
    OMX_SendCommand(g_h, OMX_CommandPortDisable, OUT_PORT, NULL);
    /* The component still owns the buffers it was given: they may only be
     * freed after it has handed every one of them back. */
    end = now_s() + 5.0;
    pthread_mutex_lock(&g_mx);
    while (g_out_owned > 0 && now_s() < end)
        timed_wait_ms(20);
    if (g_out_owned > 0)
        printf("  warning: %d output buffers not returned before free\n", g_out_owned);
    g_out_done_n = 0;
    pthread_mutex_unlock(&g_mx);
    free_port_buffers(OUT_PORT, g_out, &g_nout);
    if (wait_cmd(OMX_CommandPortDisable, OUT_PORT, 5.0))
        return -1;
    if (get_port(OUT_PORT, &d) == 0) {
        print_port(&d);
        g_out_w = d.format.video.nFrameWidth;
        g_out_h = d.format.video.nFrameHeight;
        g_out_stride = d.format.video.nStride > 0 ? (unsigned)d.format.video.nStride : g_out_w;
        g_out_slice = d.format.video.nSliceHeight ? d.format.video.nSliceHeight : g_out_h;
        g_out_color = (unsigned)d.format.video.eColorFormat;
    }
    OMX_SendCommand(g_h, OMX_CommandPortEnable, OUT_PORT, NULL);
    if (alloc_port_buffers(OUT_PORT, g_out, &g_nout))
        return -1;
    if (wait_cmd(OMX_CommandPortEnable, OUT_PORT, 5.0))
        return -1;
    queue_all_outputs();
    return 0;
}

typedef struct {
    const char *dump;
    int dump_frames;
    int crc_frames;
    unsigned w, h, fps;
    int paced;
    int wp;      /* -w: h264wp rewrite */
    int repeat;  /* -r: play the stream this many times */
    int release; /* -R: REL_* */
    int release_ms;
} dec_opts;

/* -R: how the picture the decoder holds is released (docs/NVDEC_RESEARCH.md) */
enum { REL_OFF, REL_AUD, REL_EOSEQ, REL_EOS, REL_SKIP };
static const char *const g_rel_names[] = {"off", "aud", "eoseq", "eos", "skip"};
static int rel_mode(const char *s)
{
    for (int i = 0; i < 5; i++)
        if (!strcmp(s, g_rel_names[i]))
            return i;
    return -1;
}

/* the delay from feeding a picture to getting it back (g_mx): since the last
 * dec_delay_take, for the live stats */
static long g_dly_n, g_rel_sent, g_rel_pics, g_rel_fail, g_dec_inside;
static double g_dly_sum, g_dly_max;

static __attribute__((unused)) void dec_delay_take(long *n, double *avg_ms, double *max_ms)
{
    pthread_mutex_lock(&g_mx);
    *n = g_dly_n;
    *avg_ms = g_dly_n ? 1000.0 * g_dly_sum / g_dly_n : 0;
    *max_ms = 1000.0 * g_dly_max;
    g_dly_n = 0;
    g_dly_sum = g_dly_max = 0;
    pthread_mutex_unlock(&g_mx);
}

/* -R: one releasing buffer after the picture fed with timestamp ts; its
 * timestamp is ts + 1 (not a multiple of the frame step: not a real picture) */
static int feed_release(OMX_BUFFERHEADERTYPE *ib, int how, OMX_TICKS ts)
{
    static const unsigned char aud[] = {0, 0, 0, 1, 0x09, 0xF0}, eoseq[] = {0, 0, 0, 1, 0x0A},
                               eos[] = {0, 0, 0, 1, 0x0B};
    size_t n = 0;
    switch (how) {
    case REL_AUD: memcpy(ib->pBuffer, aud, n = sizeof(aud)); break;
    case REL_EOSEQ: memcpy(ib->pBuffer, eoseq, n = sizeof(eoseq)); break;
    case REL_EOS: memcpy(ib->pBuffer, eos, n = sizeof(eos)); break;
    case REL_SKIP: n = h264wp_skip(&g_wp, ib->pBuffer, ib->nAllocLen); break;
    default: break;
    }
    if (!n) {
        g_rel_fail++;
        return 0;
    }
    ib->nOffset = 0;
    ib->nFilledLen = (OMX_U32)n;
    ib->nTimeStamp = ts + 1;
    ib->nFlags = OMX_BUFFERFLAG_ENDOFFRAME;
    g_rel_sent++;
    OMX_EmptyThisBuffer(g_h, ib);
    return 1;
}

/* Rewrite one access unit with h264wp into g_wp_buf (4-byte start codes). */
static size_t wp_au(const unsigned char *au, size_t len)
{
    size_t o = 0, p = 0;
    while (p < len) {
        size_t s = p, e, n;
        while (s + 3 <= len && !(au[s] == 0 && au[s + 1] == 0 && au[s + 2] == 1))
            s++;
        if (s + 3 > len)
            break;
        s += 3;
        e = s;
        while (e + 3 <= len && !(au[e] == 0 && au[e + 1] == 0 && au[e + 2] == 1))
            e++;
        if (e + 3 > len)
            e = len;
        p = e;
        while (e > s && au[e - 1] == 0)
            e--;
        if (o + 4 > sizeof(g_wp_buf))
            return 0;
        memcpy(g_wp_buf + o, "\0\0\0\1", 4);
        o += 4;
        n = h264wp_nal(&g_wp, au + s, e - s, g_wp_buf + o, sizeof(g_wp_buf) - o);
        if (!n)
            return 0;
        o += n;
    }
    return o;
}

static int decode(const char *file, const dec_opts *o)
{
    OMX_PARAM_PORTDEFINITIONTYPE d;
    unsigned char *data;
    size_t size, fed_bytes = 0;
    au_reader rd;
    FILE *out = NULL;
    long frames_in = 0, frames_out = 0, dumped = 0, empty_out = 0;
    double t0, t_first = 0, last_progress, cpu0, frame_dur;
    static double sent_at[MAX_TRACK];
    double lat_sum = 0, lat_max = 0;
    long lat_n = 0;
    OMX_TICKS ts = 0, rel_ts = 0;
    int done_input = 0, loops = 0, rel_pending = 0;
    double rel_last = 0;
    unsigned fps = o->fps ? o->fps : 30;
    OMX_TICKS step = 1000000 / fps;

    if (file) {
        data = read_file(file, &size);
        if (!data)
            return 1;
    } else if (g_au_source) {
        data = NULL;
        size = 0;
    } else {
        return 1;
    }
    rd.d = data; rd.n = size; rd.pos = 0;
    if (o->dump && o->dump_frames > 0) {
        out = fopen(o->dump, "wb");
        if (!out) { perror(o->dump); return 1; }
    }
    frame_dur = 1.0 / fps;

    /* input port: H.264 at the expected size */
    if (get_port(IN_PORT, &d)) return 1;
    d.format.video.nFrameWidth = o->w;
    d.format.video.nFrameHeight = o->h;
    d.format.video.xFramerate = fps << 16;
    d.format.video.eCompressionFormat = OMX_VIDEO_CodingAVC;
    if (OMX_SetParameter(g_h, OMX_IndexParamPortDefinition, &d) != OMX_ErrorNone)
        printf("  note: SetParameter(input port) rejected, using defaults\n");
    get_port(IN_PORT, &d); print_port(&d);
    get_port(OUT_PORT, &d); print_port(&d);

    OMX_SendCommand(g_h, OMX_CommandStateSet, OMX_StateIdle, NULL);
    if (alloc_port_buffers(IN_PORT, g_in, &g_nin) || alloc_port_buffers(OUT_PORT, g_out, &g_nout))
        return 1;
    if (wait_cmd(OMX_CommandStateSet, OMX_StateIdle, 5.0)) return 1;
    OMX_SendCommand(g_h, OMX_CommandStateSet, OMX_StateExecuting, NULL);
    if (wait_cmd(OMX_CommandStateSet, OMX_StateExecuting, 5.0)) return 1;
    g_dec_running = 1;
    printf("  executing: %d input x %lu B, %d output buffers, %s\n", g_nin,
           g_nin ? (unsigned long)g_in[0]->nAllocLen : 0UL, g_nout,
           o->paced ? "paced (real time)" : "as fast as possible");

    pthread_mutex_lock(&g_mx);
    for (g_in_free_n = 0; g_in_free_n < g_nin; g_in_free_n++)
        g_in_free[g_in_free_n] = g_in[g_in_free_n];
    pthread_mutex_unlock(&g_mx);
    queue_all_outputs();

    t0 = last_progress = now_s();
    cpu0 = cpu_s();
    for (;;) {
        OMX_BUFFERHEADERTYPE *ib = NULL, *ob[MAX_BUFS];
        int nob = 0, i, changed, eos;
        int may_feed = !done_input && (!file || !o->paced || now_s() - t0 >= frames_in * frame_dur);
        /* -R: a picture inside, none fed for release_ms */
        int want_rel = o->release && rel_pending && !done_input && frames_out < frames_in &&
                       now_s() - rel_last >= o->release_ms / 1000.0;

        pthread_mutex_lock(&g_mx);
        if ((may_feed || want_rel) && g_in_free_n > 0)
            ib = g_in_free[--g_in_free_n];
        for (i = 0; i < g_out_done_n; i++)
            ob[nob++] = g_out_done[i];
        g_out_done_n = 0;
        changed = g_port_changed;
        g_port_changed = 0;
        eos = g_eos;
        if (!ib && !nob && !changed && !eos)
            timed_wait_ms(o->paced ? 2 : 20);
        pthread_mutex_unlock(&g_mx);

        if (changed) {
            if (handle_port_change())
                break;
            nob = 0; /* buffers collected above were just freed */
        }

        for (i = 0; i < nob; i++) {
            OMX_BUFFERHEADERTYPE *b = ob[i];
            /* an EGL image buffer carries no length: every buffer handed back
             * while executing (not the EOS marker) is a decoded picture */
            int pic = b->nFilledLen > 0 || (g_out_egl && !(b->nFlags & OMX_BUFFERFLAG_EOS)), kept = 0;
            int released = pic && o->release && b->nTimeStamp % step == 1; /* -R's own picture */
            if (g_out_egl && egl_logged < 6) {
                egl_logged++;
                printf("EGLBUF %d: len %lu flags 0x%lx ts %lld\n", egl_logged, (unsigned long)b->nFilledLen,
                       (unsigned long)b->nFlags, (long long)b->nTimeStamp);
            }
            if (released) {
                g_rel_pics++; /* the same picture again: not shown, not counted */
            } else if (pic) {
                long idx = (long)(b->nTimeStamp / step);
                double t = now_s();
                if (!frames_out)
                    t_first = t - t0;
                if (idx >= 0 && idx < frames_in && idx >= frames_in - MAX_TRACK && sent_at[idx % MAX_TRACK] > 0) {
                    double lat = t - sent_at[idx % MAX_TRACK];
                    sent_at[idx % MAX_TRACK] = 0; /* each picture once (a stale timestamp is not counted again) */
                    lat_sum += lat;
                    lat_n++;
                    if (lat > lat_max) lat_max = lat;
                    pthread_mutex_lock(&g_mx);
                    g_dly_sum += lat;
                    g_dly_n++;
                    if (lat > g_dly_max)
                        g_dly_max = lat;
                    pthread_mutex_unlock(&g_mx);
                }
                if (frames_out < o->crc_frames && b->pBuffer)
                    printf("FRAME %ld ts %lld len %lu adler32 %08lx\n", frames_out,
                           (long long)b->nTimeStamp, (unsigned long)b->nFilledLen,
                           adler32(b->pBuffer + b->nOffset, b->nFilledLen));
                frames_out++;
                last_progress = t;
                if (g_out_egl && g_frame_buf_hook)
                    kept = g_frame_buf_hook(frames_out - 1, b);
                else if (g_frame_hook)
                    g_frame_hook(frames_out - 1, b->pBuffer + b->nOffset, b->nFilledLen);
                if (out && dumped < o->dump_frames && b->pBuffer) {
                    fwrite(b->pBuffer + b->nOffset, 1, b->nFilledLen, out);
                    dumped++;
                }
            } else {
                empty_out++;
            }
            if (!kept && !(b->nFlags & OMX_BUFFERFLAG_EOS))
                fill_buffer(b);
        }

        if (ib && !file) {
            /* live: no AU yet -> give the buffer back and wait; never EOS on an empty queue */
            const unsigned char *au = NULL;
            size_t len = 0;
            int got = g_au_source(&au, &len);
            if (got > 0 && o->wp) {
                size_t n = wp_au(au, len);
                if (n) {
                    au = g_wp_buf;
                    len = n;
                }
            }
            if (got > 0 && len <= ib->nAllocLen) {
                memcpy(ib->pBuffer, au, len);
                ib->nOffset = 0;
                ib->nFilledLen = (OMX_U32)len;
                ib->nTimeStamp = ts;
                ib->nFlags = OMX_BUFFERFLAG_ENDOFFRAME;
                sent_at[frames_in % MAX_TRACK] = now_s();
                rel_ts = ts;
                rel_pending = 1;
                rel_last = now_s();
                ts += step;
                frames_in++;
                fed_bytes += len;
                OMX_EmptyThisBuffer(g_h, ib);
            } else if (!got && want_rel) {
                rel_pending = 0;
                if (!feed_release(ib, o->release, rel_ts)) {
                    pthread_mutex_lock(&g_mx);
                    g_in_free[g_in_free_n++] = ib;
                    pthread_mutex_unlock(&g_mx);
                }
            } else if (got < 0) {
                ib->nFilledLen = 0;
                ib->nFlags = OMX_BUFFERFLAG_EOS;
                done_input = 1;
                OMX_EmptyThisBuffer(g_h, ib);
            } else {
                if (got > 0)
                    printf("  access unit of %lu B exceeds input buffer - dropped\n", (unsigned long)len);
                pthread_mutex_lock(&g_mx);
                g_in_free[g_in_free_n++] = ib;
                if (!got)
                    timed_wait_ms(5);
                pthread_mutex_unlock(&g_mx);
            }
            ib = NULL;
        }

        if (ib && !may_feed) { /* file, paced: taken only for -R */
            rel_pending = 0;
            if (!feed_release(ib, o->release, rel_ts)) {
                pthread_mutex_lock(&g_mx);
                g_in_free[g_in_free_n++] = ib;
                pthread_mutex_unlock(&g_mx);
            }
            ib = NULL;
        }

        if (ib) {
            const unsigned char *au = NULL;
            size_t len = 0;
            int got = next_au(&rd, &au, &len);
            if (!got && rd.pos >= rd.n && ++loops < (o->repeat > 0 ? o->repeat : 1)) {
                rd.pos = 0; /* play again: the stream starts with SPS/PPS/IDR */
                got = next_au(&rd, &au, &len);
            }
            if (got && o->wp) {
                size_t n = wp_au(au, len);
                if (n) {
                    au = g_wp_buf;
                    len = n;
                }
            }
            if (got && len <= ib->nAllocLen) {
                memcpy(ib->pBuffer, au, len);
                ib->nOffset = 0;
                ib->nFilledLen = (OMX_U32)len;
                ib->nTimeStamp = ts;
                ib->nFlags = OMX_BUFFERFLAG_ENDOFFRAME;
                sent_at[frames_in % MAX_TRACK] = now_s();
                rel_ts = ts;
                rel_pending = 1;
                rel_last = now_s();
                ts += step;
                frames_in++;
                fed_bytes += len;
                if (rd.pos >= rd.n && loops + 1 >= (o->repeat > 0 ? o->repeat : 1)) {
                    ib->nFlags |= OMX_BUFFERFLAG_EOS;
                    done_input = 1;
                }
            } else {
                if (len > ib->nAllocLen)
                    printf("  access unit of %lu B exceeds input buffer\n", (unsigned long)len);
                ib->nFilledLen = 0;
                ib->nFlags = OMX_BUFFERFLAG_EOS;
                done_input = 1;
            }
            OMX_EmptyThisBuffer(g_h, ib);
        }

        pthread_mutex_lock(&g_mx);
        g_dec_inside = frames_in - frames_out;
        pthread_mutex_unlock(&g_mx);
        if (eos || (done_input && frames_out >= frames_in))
            break;
        if (file && now_s() - last_progress > 5.0) {
            printf("  no output for 5 s - stopping\n");
            break;
        }
    }

    {
        double el = now_s() - t0, cpu = cpu_s() - cpu0;
        printf("RESULT %s: fed %ld frames (%lu bytes), decoded %ld frames, %ld empty, %d errors%s%s\n",
               file ? file : "live", frames_in, (unsigned long)fed_bytes, frames_out, empty_out, g_errors,
               g_errors ? ", last " : "", g_errors ? err_name(g_last_err) : "");
        printf("RESULT time %.2f s, first frame after %.3f s, %.1f fps, process CPU %.0f%% of one core\n",
               el, t_first, el > 0 ? (double)frames_out / el : 0.0, el > 0 ? 100.0 * cpu / el : 0.0);
        if (lat_n)
            printf("RESULT latency feed->output: avg %.1f ms, max %.1f ms over %ld frames\n",
                   1000.0 * lat_sum / lat_n, 1000.0 * lat_max, lat_n);
        if (o->release)
            printf("RESULT release %s after %d ms: %ld sent, %ld pictures back, %ld not possible\n",
                   g_rel_names[o->release], o->release_ms, g_rel_sent, g_rel_pics, g_rel_fail);
        if (o->wp)
            printf("RESULT h264wp: %lu PPS fixed, %lu P slices fixed, %lu SPS / %lu slices to POC type 2, %lu errors\n",
                   g_wp.pps_fixed, g_wp.slices_fixed, g_wp.poc2_sps, g_wp.poc2_slices, g_wp.errors);
        printf("RESULT verdict: %s\n",
               frames_out >= frames_in - 2 && frames_out > 0 && g_errors == 0 ? "DECODED_OK"
               : frames_out > 0 ? "PARTIAL" : "NO_OUTPUT");
    }

    if (g_out_quiesce)
        g_out_quiesce();
    OMX_SendCommand(g_h, OMX_CommandStateSet, OMX_StateIdle, NULL);
    wait_cmd(OMX_CommandStateSet, OMX_StateIdle, 5.0);
    OMX_SendCommand(g_h, OMX_CommandStateSet, OMX_StateLoaded, NULL);
    free_port_buffers(IN_PORT, g_in, &g_nin);
    free_port_buffers(OUT_PORT, g_out, &g_nout);
    wait_cmd(OMX_CommandStateSet, OMX_StateLoaded, 5.0);
    if (out) fclose(out);
    free(data);
    return frames_out > 0 && g_errors == 0 ? 0 : 3;
}

static int load_omx(const char *lib)
{
    void *dl = dlopen(lib, RTLD_NOW | RTLD_GLOBAL);
    if (!dl) {
        printf("dlopen(%s) failed: %s\n", lib, dlerror());
        return -1;
    }
    omx.init = (omx_init_fn)dlsym(dl, "OMX_Init");
    omx.deinit = (omx_deinit_fn)dlsym(dl, "OMX_Deinit");
    omx.get_handle = (omx_gethandle_fn)dlsym(dl, "OMX_GetHandle");
    omx.free_handle = (omx_freehandle_fn)dlsym(dl, "OMX_FreeHandle");
    omx.comp_enum = (omx_compenum_fn)dlsym(dl, "OMX_ComponentNameEnum");
    omx.roles = (omx_roles_fn)dlsym(dl, "OMX_GetRolesOfComponent");
    if (!omx.init || !omx.get_handle || !omx.free_handle) {
        printf("missing OMX symbols in %s\n", lib);
        return -1;
    }
    return 0;
}

#ifndef OMXDEC_NO_MAIN
static void usage(void)
{
    printf("usage: omxdec -q\n"
           "       omxdec -s file.h264   (split only, no decoder)\n"
           "       omxdec [-W w] [-H h] [-f fps] [-p] [-o out.yuv -n N] [-k N] [-c comp] [-l lib]\n"
           "              [-v hexver] [-T secs] [-w] [-r N] file.h264\n");
    exit(2);
}

static int g_poc2; /* -z */

int main(int argc, char **argv)
{
    const char *lib = "libnvomx.so", *comp = DEFAULT_COMPONENT;
    dec_opts o = { NULL, 10, 10, 800, 480, 30, 0, 0, 1, REL_OFF, 40 };
    int opt, do_query = 0, rc, watchdog = 120;
    OMX_ERRORTYPE e;

    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "qs:o:n:k:W:H:f:pc:l:v:T:wzr:R:D:")) != -1) {
        switch (opt) {
        case 'q': do_query = 1; break;
        case 's': return split_only(optarg);
        case 'o': o.dump = optarg; break;
        case 'n': o.dump_frames = atoi(optarg); break;
        case 'k': o.crc_frames = atoi(optarg); break;
        case 'W': o.w = (unsigned)atoi(optarg); break;
        case 'H': o.h = (unsigned)atoi(optarg); break;
        case 'f': o.fps = (unsigned)atoi(optarg); break;
        case 'p': o.paced = 1; break;
        case 'c': comp = optarg; break;
        case 'l': lib = optarg; break;
        case 'v': version_word = (unsigned)strtoul(optarg, NULL, 16); version_forced = 1; break;
        case 'T': watchdog = atoi(optarg); break;
        case 'w': o.wp = 1; break;
        case 'z': o.wp = 1; g_poc2 = 1; break; /* h264wp also pic_order_cnt_type 0 -> 2 */
        case 'r': o.repeat = atoi(optarg); break;
        case 'R':
            if ((o.release = rel_mode(optarg)) < 0) {
                fprintf(stderr, "-R: off, aud, eoseq, eos or skip\n");
                return 1;
            }
            break;
        case 'D': o.release_ms = atoi(optarg); break;
        default: usage();
        }
    }
    if (!do_query && optind >= argc)
        usage();

    signal(SIGALRM, on_watchdog);
    alarm((unsigned)watchdog);

    printf("omxdec: component %s, sizeof(BUFFERHEADER)=%u, watchdog %d s\n", comp,
           (unsigned)sizeof(OMX_BUFFERHEADERTYPE), watchdog);
    h264wp_init(&g_wp);
    g_wp.poc2 = g_poc2;
    if (o.release_ms <= 0)
        o.release_ms = 40;
    if (o.release == REL_SKIP && !(o.wp && g_poc2))
        fprintf(stderr, "-R skip needs -z (pic_order_cnt_type 2)\n");
    if (load_omx(lib))
        return 1;
    e = omx.init();
    if (e != OMX_ErrorNone) {
        printf("OMX_Init failed: 0x%08x %s\n", (unsigned)e, err_name(e));
        return 1;
    }
    if (do_query)
        list_components();
    e = omx.get_handle(&g_h, (OMX_STRING)comp, NULL, &g_cbs);
    if (e != OMX_ErrorNone) {
        printf("OMX_GetHandle(%s) failed: 0x%08x %s\n", comp, (unsigned)e, err_name(e));
        if (omx.deinit)
            omx.deinit();
        return 1;
    }
    detect_version();

    if (do_query) {
        query();
        rc = 0;
    } else {
        rc = decode(argv[optind], &o);
    }

    omx.free_handle(g_h);
    if (omx.deinit)
        omx.deinit();
    return rc;
}
#endif /* OMXDEC_NO_MAIN */
