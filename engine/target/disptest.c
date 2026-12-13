/*
 * disptest - can a third-party process put a window on the MIB1 High screen?
 *
 * Follows VW's own /eso/bin/apps/loadandshowimage: kdInitializeNV,
 * kdCreateWindow, caption "%d" = displayable ID (that tool uses 99), size
 * 800x480, kdRealizeWindow, EGL window surface, GLES2. Draws an animated
 * test pattern (colour bars + moving bar + blinking frame box) so the result
 * is unmistakable on a screenshot.
 *
 *   disptest [-i id] [-W w] [-H h] [-t secs] [-x cmd]... [-X cmd]...
 *     -i id   displayable ID / window caption (default 99)
 *     -t s    how long to draw (default 10)
 *     -x cmd  shell command run once the first frame is on the surface
 *             (e.g. DMRCClient -dc / -sc / -ts), in order
 *     -X cmd  shell command run after drawing stops (restore)
 *     -T s    watchdog (default t + 60)
 *     -e      log every OpenKODE event the window receives (touch test:
 *             touch the colour bars while they show)
 *
 * Libraries (libKD, libEGL, libGLESv2) are dlopen()ed: the binary starts
 * anywhere and reports exactly which step fails. Exit 0 = drew frames.
 */
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <KD/kd.h>
#include <KD/kd_qnx_input.h>

#define MAX_CMDS 16

/* ---- dynamically loaded entry points ---- */
static struct {
    KDint (*kdInitializeNV)(void);
    void (*kdTerminateNV)(void);
    KDWindow *(*kdCreateWindow)(EGLDisplay, EGLConfig, void *);
    KDint (*kdDestroyWindow)(KDWindow *);
    KDint (*kdSetWindowPropertyiv)(KDWindow *, KDint, const KDint32 *);
    KDint (*kdSetWindowPropertycv)(KDWindow *, KDint, const KDchar *);
    KDint (*kdRealizeWindow)(KDWindow *, EGLNativeWindowType *);
    KDint (*kdGetError)(void);
    const KDEvent *(*kdWaitEvent)(KDust); /* optional (-e) */

    EGLDisplay (*eglGetDisplay)(EGLNativeDisplayType);
    EGLBoolean (*eglInitialize)(EGLDisplay, EGLint *, EGLint *);
    EGLBoolean (*eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
    EGLSurface (*eglCreateWindowSurface)(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *);
    EGLContext (*eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
    EGLBoolean (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
    EGLBoolean (*eglSwapBuffers)(EGLDisplay, EGLSurface);
    EGLBoolean (*eglDestroySurface)(EGLDisplay, EGLSurface);
    EGLBoolean (*eglDestroyContext)(EGLDisplay, EGLContext);
    EGLBoolean (*eglTerminate)(EGLDisplay);
    EGLint (*eglGetError)(void);
    const char *(*eglQueryString)(EGLDisplay, EGLint);

    void (*glClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (*glClear)(GLbitfield);
    void (*glEnable)(GLenum);
    void (*glDisable)(GLenum);
    void (*glScissor)(GLint, GLint, GLsizei, GLsizei);
    void (*glViewport)(GLint, GLint, GLsizei, GLsizei);
    void (*glFinish)(void);
    const GLubyte *(*glGetString)(GLenum);
} f;

static void *lib_open(const char *const *names)
{
    for (; *names; names++) {
        void *h = dlopen(*names, RTLD_NOW | RTLD_GLOBAL);
        if (h) {
            printf("  loaded %s\n", *names);
            return h;
        }
        printf("  dlopen(%s): %s\n", *names, dlerror());
    }
    return NULL;
}

#define SYM(lib, name) do { *(void **)(&f.name) = dlsym(lib, #name); \
    if (!f.name) { printf("  missing symbol %s\n", #name); return -1; } } while (0)

static int load_libs(void)
{
    static const char *const kd[] = { "libKD.so", "/lib/libKD.so", NULL };
    static const char *const egl[] = { "libEGL.so", "/lib/libEGL.so", NULL };
    static const char *const gl[] = { "libGLESv2.so", "/lib/libGLESv2.so", NULL };
    void *hkd = lib_open(kd), *hegl, *hgl;

    if (!hkd)
        return -1;
    hegl = lib_open(egl);
    if (!hegl)
        return -1;
    hgl = lib_open(gl);
    if (!hgl)
        return -1;
    SYM(hkd, kdInitializeNV);
    SYM(hkd, kdTerminateNV);
    SYM(hkd, kdCreateWindow);
    SYM(hkd, kdDestroyWindow);
    SYM(hkd, kdSetWindowPropertyiv);
    SYM(hkd, kdSetWindowPropertycv);
    SYM(hkd, kdRealizeWindow);
    SYM(hkd, kdGetError);
    *(void **)(&f.kdWaitEvent) = dlsym(hkd, "kdWaitEvent");
    SYM(hegl, eglGetDisplay);
    SYM(hegl, eglInitialize);
    SYM(hegl, eglChooseConfig);
    SYM(hegl, eglCreateWindowSurface);
    SYM(hegl, eglCreateContext);
    SYM(hegl, eglMakeCurrent);
    SYM(hegl, eglSwapBuffers);
    SYM(hegl, eglDestroySurface);
    SYM(hegl, eglDestroyContext);
    SYM(hegl, eglTerminate);
    SYM(hegl, eglGetError);
    SYM(hegl, eglQueryString);
    SYM(hgl, glClearColor);
    SYM(hgl, glClear);
    SYM(hgl, glEnable);
    SYM(hgl, glDisable);
    SYM(hgl, glScissor);
    SYM(hgl, glViewport);
    SYM(hgl, glFinish);
    SYM(hgl, glGetString);
    return 0;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void on_watchdog(int sig)
{
    static const char msg[] = "RESULT WATCHDOG: disptest exceeded its time limit\n";
    (void)sig;
    if (write(1, msg, sizeof(msg) - 1) < 0) { /* nothing */ }
    _exit(4);
}

/* Drain the window's event queue; log what arrives (touch test). */
static long g_events, g_pointer;

static void log_events(double t0)
{
    const KDEvent *ev;
    if (!f.kdWaitEvent)
        return;
    while ((ev = f.kdWaitEvent(0)) != NULL) {
        double t = now_s() - t0;
        g_events++;
        switch (ev->type) {
        case KD_EVENT_INPUT_POINTER:
            g_pointer++;
            printf("EVENT %.2f pointer index %d select %d x %d y %d\n", t, (int)ev->data.inputpointer.index,
                   (int)ev->data.inputpointer.select, (int)ev->data.inputpointer.x, (int)ev->data.inputpointer.y);
            break;
        case KD_EVENT_INPUT:
            printf("EVENT %.2f input index %d value %d\n", t, (int)ev->data.input.index,
                   (int)ev->data.input.value.i);
            break;
        case KD_EVENT_KEYBOARD_QNX:
            printf("EVENT %.2f keyboard flags 0x%x cap 0x%x scan 0x%x sym 0x%x\n", t,
                   (unsigned)ev->data.keyboardqnx.flags, (unsigned)ev->data.keyboardqnx.key_cap,
                   (unsigned)ev->data.keyboardqnx.key_scan, (unsigned)ev->data.keyboardqnx.key_sym);
            break;
        default:
            printf("EVENT %.2f type %d\n", t, (int)ev->type);
            break;
        }
        if (g_events > 2000)
            return;
    }
}

static void run_cmds(char **cmds, int n, const char *what)
{
    int i;
    for (i = 0; i < n; i++) {
        int rc;
        printf("  %s: %s\n", what, cmds[i]);
        fflush(stdout);
        rc = system(cmds[i]);
        printf("  %s: exit %d\n", what, rc);
    }
}

/* Colour bars + moving vertical bar + blinking corner box. */
static void draw(int w, int h, long frame)
{
    static const float bars[8][3] = {
        { 1, 1, 1 }, { 1, 1, 0 }, { 0, 1, 1 }, { 0, 1, 0 },
        { 1, 0, 1 }, { 1, 0, 0 }, { 0, 0, 1 }, { 0, 0, 0 }
    };
    int i, bw = w / 8, x;

    f.glDisable(GL_SCISSOR_TEST);
    f.glClearColor(0.1f, 0.1f, 0.1f, 1);
    f.glClear(GL_COLOR_BUFFER_BIT);
    f.glEnable(GL_SCISSOR_TEST);
    for (i = 0; i < 8; i++) {
        f.glScissor(i * bw, h / 3, bw, (2 * h) / 3);
        f.glClearColor(bars[i][0], bars[i][1], bars[i][2], 1);
        f.glClear(GL_COLOR_BUFFER_BIT);
    }
    x = (int)((frame * 8) % (w > 40 ? w - 40 : 1));
    f.glScissor(x, 0, 40, h / 3);
    f.glClearColor(1, 1, 1, 1);
    f.glClear(GL_COLOR_BUFFER_BIT);
    f.glScissor(w - 80, 0, 80, 80);
    if ((frame / 15) % 2)
        f.glClearColor(1, 0, 0, 1);
    else
        f.glClearColor(0, 1, 0, 1);
    f.glClear(GL_COLOR_BUFFER_BIT);
    f.glDisable(GL_SCISSOR_TEST);
}

int main(int argc, char **argv)
{
    int id = 99, w = 800, h = 480, secs = 10, watchdog = -1, opt, ncmd = 0, nrest = 0, rc = 1, events = 0;
    char *cmds[MAX_CMDS], *rest[MAX_CMDS], caption[32];
    EGLDisplay dpy;
    EGLConfig cfg;
    EGLint ncfg = 0, major = 0, minor = 0;
    EGLSurface surf = EGL_NO_SURFACE;
    EGLContext ctx = EGL_NO_CONTEXT;
    EGLNativeWindowType native = 0;
    KDWindow *win = NULL;
    KDint32 size[2];
    long frames = 0;
    double t0;
    static const EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 5, EGL_GREEN_SIZE, 6, EGL_BLUE_SIZE, 5, EGL_NONE
    };
    static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };

    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "i:W:H:t:x:X:T:e")) != -1) {
        switch (opt) {
        case 'i': id = atoi(optarg); break;
        case 'W': w = atoi(optarg); break;
        case 'H': h = atoi(optarg); break;
        case 't': secs = atoi(optarg); break;
        case 'x': if (ncmd < MAX_CMDS) cmds[ncmd++] = optarg; break;
        case 'X': if (nrest < MAX_CMDS) rest[nrest++] = optarg; break;
        case 'T': watchdog = atoi(optarg); break;
        case 'e': events = 1; break;
        default:
            printf("usage: disptest [-i id] [-W w] [-H h] [-t secs] [-x cmd]... [-X cmd]... [-T secs] [-e]\n");
            return 2;
        }
    }
    signal(SIGALRM, on_watchdog);
    alarm((unsigned)(watchdog > 0 ? watchdog : secs + 60));
    printf("disptest: displayable %d, %dx%d, %d s\n", id, w, h, secs);

    if (load_libs()) {
        printf("RESULT FAIL step=load_libs\n");
        return 1;
    }
    if (f.kdInitializeNV() != 0)
        printf("  kdInitializeNV returned non-zero (continuing, as loadandshowimage does)\n");

    dpy = f.eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY || !f.eglInitialize(dpy, &major, &minor)) {
        printf("RESULT FAIL step=eglInitialize egl_error=0x%x\n", f.eglGetError());
        goto out_kd;
    }
    printf("  EGL %d.%d vendor '%s' version '%s'\n", major, minor,
           f.eglQueryString(dpy, EGL_VENDOR), f.eglQueryString(dpy, EGL_VERSION));
    if (!f.eglChooseConfig(dpy, cfg_attr, &cfg, 1, &ncfg) || ncfg < 1) {
        printf("RESULT FAIL step=eglChooseConfig egl_error=0x%x\n", f.eglGetError());
        goto out_egl;
    }

    win = f.kdCreateWindow(dpy, cfg, NULL);
    if (!win) {
        printf("RESULT FAIL step=kdCreateWindow kd_error=%d\n", (int)f.kdGetError());
        goto out_egl;
    }
    snprintf(caption, sizeof(caption), "%d", id);
    if (f.kdSetWindowPropertycv(win, KD_WINDOWPROPERTY_CAPTION, caption) != 0)
        printf("  kdSetWindowPropertycv(caption %s) failed: %d\n", caption, (int)f.kdGetError());
    size[0] = w;
    size[1] = h;
    if (f.kdSetWindowPropertyiv(win, KD_WINDOWPROPERTY_SIZE, size) != 0)
        printf("  kdSetWindowPropertyiv(size) failed: %d\n", (int)f.kdGetError());
    if (f.kdRealizeWindow(win, &native) != 0) {
        printf("RESULT FAIL step=kdRealizeWindow kd_error=%d\n", (int)f.kdGetError());
        goto out_win;
    }
    surf = f.eglCreateWindowSurface(dpy, cfg, native, NULL);
    if (surf == EGL_NO_SURFACE) {
        printf("RESULT FAIL step=eglCreateWindowSurface egl_error=0x%x\n", f.eglGetError());
        goto out_win;
    }
    ctx = f.eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (ctx == EGL_NO_CONTEXT || !f.eglMakeCurrent(dpy, surf, surf, ctx)) {
        printf("RESULT FAIL step=eglCreateContext/MakeCurrent egl_error=0x%x\n", f.eglGetError());
        goto out_surf;
    }
    printf("  GL renderer '%s' version '%s'\n", (const char *)f.glGetString(GL_RENDERER),
           (const char *)f.glGetString(GL_VERSION));
    f.glViewport(0, 0, w, h);

    t0 = now_s();
    while (now_s() - t0 < secs) {
        /* ~30 fps cap: eglSwapBuffers may not wait for vsync, and the HMI
         * shares the GPU - never spin. */
        double due = t0 + frames / 30.0, t = now_s();
        if (t < due) {
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = (long)((due - t) * 1e9);
            nanosleep(&ts, NULL);
        }
        draw(w, h, frames);
        if (!f.eglSwapBuffers(dpy, surf)) {
            printf("  eglSwapBuffers failed: 0x%x\n", f.eglGetError());
            break;
        }
        frames++;
        if (frames == 3) /* surface is live: show it / screenshot it */
            run_cmds(cmds, ncmd, "cmd");
        if (events)
            log_events(t0);
    }
    printf("RESULT drew %ld frames in %.1f s (%.1f fps) on displayable %d\n", frames,
           now_s() - t0, frames / (now_s() - t0 + 1e-9), id);
    if (events)
        printf("RESULT events %ld (pointer %ld)%s\n", g_events, g_pointer,
               f.kdWaitEvent ? "" : " - kdWaitEvent not available");
    rc = frames > 0 ? 0 : 3;

    f.eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    f.eglDestroyContext(dpy, ctx);
out_surf:
    f.eglDestroySurface(dpy, surf);
out_win:
    f.kdDestroyWindow(win);
out_egl:
    f.eglTerminate(dpy);
out_kd:
    f.kdTerminateNV();
    run_cmds(rest, nrest, "restore");
    return rc;
}
