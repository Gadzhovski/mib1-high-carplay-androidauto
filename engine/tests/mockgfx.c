/*
 * mockgfx - fake libKD / libEGL / libGLESv2 for testing disptest's call
 * sequence on the PC. Every call is logged to stderr ("GFX name args") and
 * succeeds. Built three times as libKD.so, libEGL.so and libGLESv2.so.
 * MOCKGFX_MAIN_ONLY=1: kdCreateWindow fails outside the main thread (tests
 * carplayd's way back when the display thread cannot get a window).
 * Pixels: textures keep their content (RGBA, or LUMINANCE planes), the last
 * glDrawArrays is remembered and glReadPixels computes the row from it - the
 * YUV shader (vidplay's, BT.601) or a plain RGB texture (zero-copy). EGL
 * images of GL textures (eglCreateImageKHR via eglGetProcAddress) are handed
 * to the mock decoder through mockgfx_image_rgba(). Built three times; the
 * copies share one state, found with dlsym in the global scope (QNX binds a
 * library's own calls locally, so plain calls would see three states).
 * Like the NVIDIA driver (run 21): GL objects need a context current on the
 * calling thread - without one glGenTextures gives 0 and eglCreateImageKHR
 * fails with EGL_BAD_PARAMETER (0x300C); eglMakeCurrent with a context needs
 * a surface (EGL 1.4, no surfaceless contexts). MOCKGFX_NO_PBUFFER=1: no
 * config supports pbuffers (eglCreatePbufferSurface fails, EGL_BAD_MATCH).
 * Orientation (run 22): the 2D engine writes an EGL image's picture bottom-up
 * (texture row 0 = the picture's bottom); a vertex shader with
 * "0.5 + pos.y" reads v flipped, "0.5 - pos.y" (vidplay's vs_src) not -
 * glReadPixels shows what each combination puts on the screen.
 */
#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#ifndef __QNX__
#include <sys/syscall.h>
#endif

/* One write() per line: QNX's unbuffered stderr writes a formatted line in
 * pieces, and the pieces landed inside carplayd's own log lines (its output
 * goes to the same file) - the rehearsal then missed "held picture released
 * after a pause, by skip" now and then (2026-12-12). */
static void gfx_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void gfx_log(const char *fmt, ...)
{
    char b[512];
    va_list ap;
    int n;

    memcpy(b, "GFX ", 4);
    va_start(ap, fmt);
    n = vsnprintf(b + 4, sizeof(b) - 5, fmt, ap);
    va_end(ap);
    if (n < 0)
        n = 0;
    n += 4;
    if (n > (int)sizeof(b) - 1)
        n = (int)sizeof(b) - 1;
    b[n++] = '\n';
    if (write(2, b, (size_t)n) < 0) { /* nothing to do: a log line */ }
}
#define LOG(...) gfx_log(__VA_ARGS__)

typedef void *P;
static int dummy_window, dummy_display, dummy_config, dummy_surface, dummy_context;

/* ---- KD (NVIDIA extension + standard) ---- */
int kdInitializeNV(void) { LOG("kdInitializeNV"); return 0; }
void kdTerminateNV(void) { LOG("kdTerminateNV"); }
/* the process's first thread (the library may be loaded from another one) */
static int in_main_thread(void)
{
#ifdef __QNX__
    return pthread_self() == 1;
#else
    return syscall(SYS_gettid) == getpid();
#endif
}
P kdCreateWindow(P dpy, P cfg, P user)
{
    (void)user;
    if (getenv("MOCKGFX_MAIN_ONLY") && !in_main_thread()) {
        LOG("kdCreateWindow refused outside the main thread");
        return NULL;
    }
    LOG("kdCreateWindow dpy=%p cfg=%p", dpy, cfg);
    return &dummy_window;
}
int kdDestroyWindow(P w) { LOG("kdDestroyWindow %p", w); return 0; }
int kdSetWindowPropertyiv(P w, int pname, const int *v) { (void)w; LOG("kdSetWindowPropertyiv pname=%d v=%d,%d", pname, v[0], v[1]); return 0; }
int kdSetWindowPropertycv(P w, int pname, const char *v) { (void)w; LOG("kdSetWindowPropertycv pname=%d v='%s'", pname, v); return 0; }
int kdRealizeWindow(P w, P *native) { LOG("kdRealizeWindow %p", w); *native = &dummy_window; return 0; }
int kdGetError(void) { return 0; }

/* ---- EGL ---- */
P eglGetDisplay(P native) { LOG("eglGetDisplay %p", native); return &dummy_display; }
unsigned eglInitialize(P d, int *maj, int *min) { (void)d; *maj = 1; *min = 4; LOG("eglInitialize"); return 1; }
/* the EGL error and which thread has the context current (shared state, below) */
static void set_err(int e);
static void set_current(int on);
static int ctx_here(void);
#define EGL_SURFACE_TYPE_ 0x3033
#define EGL_PBUFFER_BIT_ 0x0001
unsigned eglChooseConfig(P d, const int *attr, P *cfg, int n, int *num)
{
    int i, pb = 0;
    (void)d; (void)n;
    for (i = 0; attr && attr[i] != 0x3038 /* EGL_NONE */; i += 2)
        if (attr[i] == EGL_SURFACE_TYPE_ && (attr[i + 1] & EGL_PBUFFER_BIT_))
            pb = 1;
    *num = pb && getenv("MOCKGFX_NO_PBUFFER") ? 0 : 1;
    *cfg = &dummy_config;
    LOG("eglChooseConfig%s -> %d", pb ? " (pbuffer)" : "", *num);
    return 1;
}
P eglCreatePbufferSurface(P d, P c, const int *a)
{
    (void)d; (void)c;
    if (getenv("MOCKGFX_NO_PBUFFER")) {
        LOG("eglCreatePbufferSurface refused (no pbuffer config)");
        set_err(0x3009); /* EGL_BAD_MATCH */
        return NULL;
    }
    LOG("eglCreatePbufferSurface %dx%d", a ? a[1] : -1, a ? a[3] : -1);
    return &dummy_surface;
}
P eglCreateWindowSurface(P d, P c, P native, const int *a) { (void)d; (void)c; (void)a; LOG("eglCreateWindowSurface native=%p", native); return &dummy_surface; }
P eglCreateContext(P d, P c, P share, const int *a) { (void)d; (void)c; (void)share; LOG("eglCreateContext client_version=%d", a && a[0] == 0x3098 ? a[1] : -1); return &dummy_context; }
unsigned eglMakeCurrent(P d, P dr, P rd, P ctx)
{
    (void)d; (void)rd;
    LOG("eglMakeCurrent surf=%p ctx=%p", dr, ctx);
    if (ctx && !dr) { /* EGL 1.4 without surfaceless contexts */
        set_err(0x3009);
        return 0;
    }
    set_current(ctx != NULL);
    return 1;
}
unsigned eglSwapBuffers(P d, P s) { (void)d; (void)s; static int n; if (++n <= 3 || n % 100 == 0) LOG("eglSwapBuffers #%d", n); return 1; }
unsigned eglDestroySurface(P d, P s) { (void)d; LOG("eglDestroySurface %p", s); return 1; }
unsigned eglDestroyContext(P d, P c) { (void)d; LOG("eglDestroyContext %p", c); return 1; }
unsigned eglTerminate(P d) { (void)d; LOG("eglTerminate"); return 1; }
int eglGetError(void);
P mockgfx_create_image(P d, P ctx, int target, P buffer, const int *a);
unsigned mockgfx_destroy_image(P d, P img);
typedef void (*fnp)(void);
fnp eglGetProcAddress(const char *n)
{
    LOG("eglGetProcAddress %s", n);
    if (!strcmp(n, "eglCreateImageKHR")) return (fnp)mockgfx_create_image;
    if (!strcmp(n, "eglDestroyImageKHR")) return (fnp)mockgfx_destroy_image;
    return NULL;
}
const char *eglQueryString(P d, int name) { (void)d; return name == 0x3053 ? "mockgfx" : "1.4 mock"; }

/* ---- GLES2 ---- */
void glClearColor(float r, float g, float b, float a) { (void)r; (void)g; (void)b; (void)a; }
void glClear(unsigned m) { (void)m; }
void glEnable(unsigned c) { (void)c; }
void glDisable(unsigned c) { (void)c; }
void glScissor(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
void glFinish(void) { }
const unsigned char *glGetString(unsigned n) { (void)n; return (const unsigned char *)"mock"; }

/* ---- GLES2 used by vidplay (shaders, textures, draw) ---- */
static unsigned adler(const unsigned char *p, long n)
{
    unsigned a = 1, b = 0;
    while (n-- > 0) {
        a = (a + *p++) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}
static unsigned next_id = 1, bound_tex;
static int uploads;

/* ---- texture content and the last draw (state in the first loaded copy) ---- */
#define MT 64
struct mtex { unsigned id; int w, h, rgba; unsigned char *px, *yuv; }; /* yuv: a picture the mock decoder put there (converted when read) */
struct mstate { struct mtex t[MT]; unsigned unit, bound[4], cur_prog, yuv_prog, yuv_fs, draw_prog, draw_tex[3]; int vw, vh;
                int egl_err, cur_on; pthread_t cur_thread;
                unsigned flip_sh[8], flip_prog[8]; int nflip_sh, nflip_prog; };
struct mstate *mockgfx_state(void) { static struct mstate st; return &st; }
static struct mstate *S(void)
{
    static struct mstate *p;
    if (!p) {
        void *h = dlopen(NULL, RTLD_NOW);
        struct mstate *(*fn)(void) = h ? (struct mstate *(*)(void))dlsym(h, "mockgfx_state") : NULL;
        p = fn ? fn() : mockgfx_state();
    }
    return p;
}
static void set_err(int e) { S()->egl_err = e; }
int eglGetError(void) { struct mstate *st = S(); int e = st->egl_err ? st->egl_err : 0x3000; st->egl_err = 0; return e; }
static void set_current(int on) { struct mstate *st = S(); st->cur_on = on; st->cur_thread = pthread_self(); }
static int ctx_here(void) { struct mstate *st = S(); return st->cur_on && pthread_equal(st->cur_thread, pthread_self()); }
struct mtex *mockgfx_tex(unsigned id, int create)
{
    struct mstate *st = S();
    int i;
    for (i = 0; i < MT; i++)
        if (st->t[i].id == id)
            return &st->t[i];
    for (i = 0; create && i < MT; i++)
        if (!st->t[i].id) {
            st->t[i].id = id;
            return &st->t[i];
        }
    return NULL;
}
/* BT.601 limited range, as vidplay's shader */
void mockgfx_yuv_px(int y, int u, int v, unsigned char *o)
{
    float fy = 1.1643f * (y / 255.0f - 0.0625f), fu = u / 255.0f - 0.5f, fv = v / 255.0f - 0.5f;
    float c[3] = { fy + 1.5958f * fv, fy - 0.39173f * fu - 0.81290f * fv, fy + 2.017f * fu };
    for (int k = 0; k < 3; k++)
        o[k] = (unsigned char)(c[k] < 0 ? 0 : c[k] > 1 ? 255 : (int)(c[k] * 255.0f + 0.5f));
    o[3] = 255;
}
struct mimg { int magic; unsigned tex; };
P mockgfx_create_image(P d, P ctx, int target, P buffer, const int *a)
{
    struct mimg *m;
    struct mtex *t = mockgfx_tex((unsigned)(uintptr_t)buffer, 0);
    (void)d; (void)ctx; (void)a;
    if (target != 0x30B1 || !t || !t->rgba || !ctx_here()) {
        LOG("eglCreateImageKHR refused (target 0x%x, texture %u, %s)", target, (unsigned)(uintptr_t)buffer,
            ctx_here() ? "context current" : "no context current");
        set_err(0x300C); /* EGL_BAD_PARAMETER, as the car (run 21) */
        return NULL;
    }
    m = calloc(1, sizeof(*m));
    m->magic = 0x1a6e;
    m->tex = t->id;
    LOG("eglCreateImageKHR texture %u %dx%d", t->id, t->w, t->h);
    return m;
}
unsigned mockgfx_destroy_image(P d, P img) { (void)d; free(img); return 1; }
/* for the mock decoder: where a yuv420p picture for an EGL image goes (the
 * 2D engine's RGB conversion happens when the texture is read back) */
int mockgfx_image_yuv(P img, unsigned char **yuv, int *w, int *h)
{
    struct mimg *m = (struct mimg *)img;
    struct mtex *t = m && m->magic == 0x1a6e ? mockgfx_tex(m->tex, 0) : NULL;
    if (!t || !t->rgba) return -1;
    if (!t->yuv) t->yuv = malloc((size_t)t->w * t->h * 3 / 2);
    if (!t->yuv) return -1;
    *yuv = t->yuv; *w = t->w; *h = t->h;
    return 0;
}
unsigned glCreateShader(unsigned t) { (void)t; return next_id++; }
void glShaderSource(unsigned s, int n, const char *const *src, const int *len)
{
    struct mstate *st = S();
    (void)n; (void)len;
    if (src && src[0] && strstr(src[0], "sampler2D ty")) st->yuv_fs = s;
    if (src && src[0] && strstr(src[0], "0.5 + pos.y") && st->nflip_sh < 8) st->flip_sh[st->nflip_sh++] = s;
}
void glCompileShader(unsigned s) { (void)s; }
void glGetShaderiv(unsigned s, unsigned p, int *v) { (void)s; (void)p; *v = 1; }
void glGetShaderInfoLog(unsigned s, int n, int *len, char *log) { (void)s; (void)n; if (len) *len = 0; if (log) log[0] = 0; }
unsigned glCreateProgram(void) { return next_id++; }
void glAttachShader(unsigned p, unsigned s)
{
    struct mstate *st = S();
    if (s && s == st->yuv_fs) st->yuv_prog = p;
    for (int i = 0; i < st->nflip_sh; i++)
        if (st->flip_sh[i] == s && st->nflip_prog < 8) st->flip_prog[st->nflip_prog++] = p;
}
static int prog_flipped(unsigned p)
{
    struct mstate *st = S();
    for (int i = 0; i < st->nflip_prog; i++)
        if (st->flip_prog[i] == p) return 1;
    return 0;
}
void glBindAttribLocation(unsigned p, unsigned i, const char *n) { (void)p; (void)i; (void)n; }
void glLinkProgram(unsigned p) { LOG("glLinkProgram %u", p); }
void glGetProgramiv(unsigned p, unsigned n, int *v) { (void)p; (void)n; *v = 1; }
void glGetProgramInfoLog(unsigned p, int n, int *len, char *log) { (void)p; (void)n; if (len) *len = 0; if (log) log[0] = 0; }
void glUseProgram(unsigned p) { S()->cur_prog = p; }
int glGetUniformLocation(unsigned p, const char *n) { (void)p; (void)n; return 1; }
void glUniform1i(int l, int v) { (void)l; (void)v; }
void glGenTextures(int n, unsigned *t) { int here = ctx_here(); for (int i = 0; i < n; i++) t[i] = here ? next_id++ : 0; }
void glBindTexture(unsigned target, unsigned t)
{ struct mstate *st = S(); (void)target; bound_tex = t; if (st->unit < 4) st->bound[st->unit] = t; }
void glActiveTexture(unsigned u) { S()->unit = u - 0x84C0; }
void glDeleteTextures(int n, const unsigned *t)
{
    for (int i = 0; i < n; i++) {
        struct mtex *m = mockgfx_tex(t[i], 0);
        if (m) { free(m->px); free(m->yuv); memset(m, 0, sizeof(*m)); }
    }
}
void glTexParameteri(unsigned t, unsigned p, int v) { (void)t; (void)p; (void)v; }
void glPixelStorei(unsigned p, int v) { (void)p; (void)v; }
void glTexImage2D(unsigned t, int l, int ifmt, int w, int h, int b, unsigned fmt, unsigned type, const void *px)
{
    struct mstate *st = S();
    struct mtex *m = mockgfx_tex(st->unit < 4 ? st->bound[st->unit] : bound_tex, 1);
    int bpp = fmt == 0x1908 ? 4 : 1; /* GL_RGBA : GL_LUMINANCE */
    (void)t; (void)l; (void)ifmt; (void)b; (void)type;
    LOG("glTexImage2D tex=%u %dx%d", bound_tex, w, h);
    if (!m || !ctx_here() || !bound_tex) return;
    free(m->px);
    m->w = w; m->h = h; m->rgba = bpp == 4;
    m->px = calloc((size_t)w * h, (size_t)bpp);
    if (px && m->px) memcpy(m->px, px, (size_t)w * h * bpp);
}
void glTexSubImage2D(unsigned t, int l, int x, int y, int w, int h, unsigned fmt, unsigned type, const void *px)
{
    (void)t; (void)l; (void)fmt; (void)type;
    /* first frame: checksum each plane (rows are contiguous w bytes, or a single row when y advances) */
    if (uploads < 3 && x == 0 && y == 0)
        LOG("glTexSubImage2D tex=%u %dx%d adler32 %08x", bound_tex, w, h, adler((const unsigned char *)px, (long)w * h));
    if (x == 0 && y == 0)
        uploads++;
    {
        struct mstate *st = S();
        struct mtex *m = mockgfx_tex(st->unit < 4 ? st->bound[st->unit] : bound_tex, 0);
        int bpp = fmt == 0x1908 ? 4 : 1;
        if (m && m->px && px && x + w <= m->w && y + h <= m->h)
            for (int r = 0; r < h; r++)
                memcpy(m->px + ((size_t)(y + r) * m->w + x) * bpp, (const unsigned char *)px + (size_t)r * w * bpp,
                       (size_t)w * bpp);
    }
}
void glVertexAttribPointer(unsigned i, int n, unsigned t, unsigned char norm, int stride, const void *p) { (void)i; (void)n; (void)t; (void)norm; (void)stride; (void)p; }
void glEnableVertexAttribArray(unsigned i) { (void)i; }
void glDrawArrays(unsigned m, int f, int c)
{
    struct mstate *st = S();
    (void)m; (void)f; (void)c;
    st->draw_prog = st->cur_prog;
    for (int i = 0; i < 3; i++) st->draw_tex[i] = st->bound[i];
}
void glViewport(int x, int y, int w, int h) { LOG("glViewport %d %d %d %d", x, y, w, h); S()->vw = w; S()->vh = h; }
/* the row y (from the bottom) of the last draw; the shader maps the
 * texture's top row to the top of the window */
void glReadPixels(int x, int y, int w, int h, unsigned fmt, unsigned type, void *out)
{
    struct mstate *st = S();
    unsigned char *o = (unsigned char *)out;
    (void)fmt; (void)type; (void)h;
    memset(o, 0, (size_t)w * 4);
    if (st->vh <= 0) return;
    if (st->draw_prog && st->draw_prog == st->yuv_prog) {
        struct mtex *ty = mockgfx_tex(st->draw_tex[0], 0), *tu = mockgfx_tex(st->draw_tex[1], 0), *tv = mockgfx_tex(st->draw_tex[2], 0);
        if (!ty || !tu || !tv || !ty->px || !tu->px || !tv->px) return;
        int ry = (st->vh - 1 - y) * ty->h / st->vh;
        for (int i = 0; i < w; i++) {
            int cx = (x + i) * ty->w / st->vw;
            mockgfx_yuv_px(ty->px[(size_t)ry * ty->w + cx], tu->px[(size_t)(ry / 2) * tu->w + cx / 2],
                           tv->px[(size_t)(ry / 2) * tv->w + cx / 2], o + 4 * i);
        }
    } else {
        struct mtex *t = mockgfx_tex(st->draw_tex[0], 0);
        if (!t || !t->px || !t->rgba) return;
        int tr = (st->vh - 1 - y) * t->h / st->vh; /* the texture row the shader reads there */
        if (prog_flipped(st->draw_prog)) tr = t->h - 1 - tr;
        int ry = t->yuv ? t->h - 1 - tr : tr; /* EGL image: written bottom-up by the 2D engine */
        for (int i = 0; i < w; i++) {
            int cx = (x + i) * t->w / st->vw;
            if (t->yuv) {
                const unsigned char *U = t->yuv + (size_t)t->w * t->h, *V = U + (size_t)t->w * t->h / 4;
                mockgfx_yuv_px(t->yuv[(size_t)ry * t->w + cx], U[(size_t)(ry / 2) * (t->w / 2) + cx / 2],
                               V[(size_t)(ry / 2) * (t->w / 2) + cx / 2], o + 4 * i);
            } else
                memcpy(o + 4 * i, t->px + ((size_t)ry * t->w + cx) * 4, 4);
        }
    }
}
unsigned glGetError(void) { return 0; }

/* ---- KD events (disptest -e): a few fake touches, then an empty queue ---- */
struct mock_event { uint64_t ts; int32_t type; void *user; int32_t d[8]; };
const void *kdWaitEvent(uint64_t timeout)
{
    static struct mock_event ev;
    static int n;
    (void)timeout;
    if (++n % 20 || n > 100)
        return NULL;
    ev.type = 57; /* KD_EVENT_INPUT_POINTER */
    ev.d[0] = 0; ev.d[1] = 1; ev.d[2] = 100 + n; ev.d[3] = 240; /* index select x y */
    return &ev;
}
