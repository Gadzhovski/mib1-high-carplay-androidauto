/*
 * vidplay - the CarPlay video path without the dongle: H.264 file ->
 * NVIDIA OMX hardware decoder -> GLES2 texture (YUV -> RGB shader) -> our
 * own window on the MIB screen (displayable 99, like disptest).
 *
 *   vidplay [omxdec decode options] [-i id] [-x cmd]... [-X cmd]... file.h264
 *     decode options as omxdec: -W -H -f -p -w -r -k -T ...
 *     -i id   displayable ID / window caption (default 99)
 *     -x cmd  shell command run once the first frame is on screen (DMRCClient -dc/-sc/-ts)
 *     -X cmd  shell command run after playback (restore)
 *     -z      rewrite pic_order_cnt_type 0 -> 2 (as carplayd)
 *     -O      off-screen: a pbuffer instead of the window (the display is not
 *             touched; same decode, upload and draw work)
 *     -E      zero-copy: the decoder writes each picture into a GL texture
 *             (EGL image, NVIDIA's 2D engine converts to RGB) - no CPU copy,
 *             no texture upload; PIXELS lines compare the picture with the
 *             normal path
 *
 * Every decoded frame is uploaded and drawn immediately (the decode loop is
 * paced with -p). Reports display rate, upload+draw+swap time per frame and
 * the decoder's feed->output latency (RESULT lines).
 *
 * NVIDIA's GLSL compiler (libcgdrv.so, loaded by libGLESv2 on the first
 * glCompileShader) is GNU C++ and expects the program to provide the GNU C++
 * runtime (__gxx_personality_v0, __cxxabiv1 typeinfo vtables, ...): on the MIB
 * the programs that use shaders (io-media-nvidia, ...) export it themselves.
 * vidplay is linked the same way (static libsupc++, --export-dynamic, see the
 * Makefile) and loads libcgdrv.so up front to report any missing symbol.
 */
#define OMXDEC_NO_MAIN
#include "omxdec.c"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <KD/kd.h>

#define MAX_CMDS 16

static struct {
    KDint (*kdInitializeNV)(void);
    void (*kdTerminateNV)(void);
    KDWindow *(*kdCreateWindow)(EGLDisplay, EGLConfig, void *);
    KDint (*kdDestroyWindow)(KDWindow *);
    KDint (*kdSetWindowPropertyiv)(KDWindow *, KDint, const KDint32 *);
    KDint (*kdSetWindowPropertycv)(KDWindow *, KDint, const KDchar *);
    KDint (*kdRealizeWindow)(KDWindow *, EGLNativeWindowType *);
    KDint (*kdGetError)(void);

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
    EGLSurface (*eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *);
    void (*(*eglGetProcAddress)(const char *))(void);

    GLuint (*glCreateShader)(GLenum);
    void (*glShaderSource)(GLuint, GLsizei, const char *const *, const GLint *);
    void (*glCompileShader)(GLuint);
    void (*glGetShaderiv)(GLuint, GLenum, GLint *);
    void (*glGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, char *);
    GLuint (*glCreateProgram)(void);
    void (*glAttachShader)(GLuint, GLuint);
    void (*glBindAttribLocation)(GLuint, GLuint, const char *);
    void (*glLinkProgram)(GLuint);
    void (*glGetProgramiv)(GLuint, GLenum, GLint *);
    void (*glUseProgram)(GLuint);
    GLint (*glGetUniformLocation)(GLuint, const char *);
    void (*glUniform1i)(GLint, GLint);
    void (*glGenTextures)(GLsizei, GLuint *);
    void (*glBindTexture)(GLenum, GLuint);
    void (*glActiveTexture)(GLenum);
    void (*glTexParameteri)(GLenum, GLenum, GLint);
    void (*glPixelStorei)(GLenum, GLint);
    void (*glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (*glTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
    void (*glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
    void (*glEnableVertexAttribArray)(GLuint);
    void (*glDrawArrays)(GLenum, GLint, GLsizei);
    void (*glViewport)(GLint, GLint, GLsizei, GLsizei);
    void (*glClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (*glClear)(GLbitfield);
    void (*glEnable)(GLenum);
    void (*glDisable)(GLenum);
    void (*glScissor)(GLint, GLint, GLsizei, GLsizei);
    GLenum (*glGetError)(void);
    const GLubyte *(*glGetString)(GLenum);
    void (*glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
    void (*glFinish)(void);
    void (*glDeleteTextures)(GLsizei, const GLuint *);
} f;

/* EGL_KHR_image_base / EGL_KHR_gl_texture_2D_image (both in the MIB's libEGL) */
typedef void *VpEGLImage;
static VpEGLImage (*p_eglCreateImageKHR)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *);
static EGLBoolean (*p_eglDestroyImageKHR)(EGLDisplay, VpEGLImage);
#define VP_EGL_GL_TEXTURE_2D_KHR 0x30B1
#define VP_EGL_GL_TEXTURE_LEVEL_KHR 0x30BC
static int g_offscreen, g_zero_copy;
static GLuint g_prog_yuv, g_prog_rgb;
#define VP_MAX_IMG 32
static GLuint g_img_tex[VP_MAX_IMG];
static VpEGLImage g_img[VP_MAX_IMG];
static int g_nimg;

static EGLDisplay g_dpy;
static EGLSurface g_surf;
static GLuint g_tex[3];
static unsigned g_tex_w, g_tex_h;
static char *g_cmds[MAX_CMDS];
static int g_ncmd;
static long g_shown;
/* carplayd demo: a red square where the screen was last touched (window pixels, top-left origin) */
static volatile int g_mark_on, g_mark_x, g_mark_y;
static unsigned g_win_h;
/* the window can be closed and opened again while the EGL display and GL
 * context (shaders, textures) stay: carplayd closes it before the display
 * switches away from our context (run 8: DMRCClient -sc hung while our window
 * was drawing; with the window closed - vidplay, runs 6/7 - it worked) */
static int g_win_alive, g_win_id;
static unsigned g_win_w;
static EGLConfig g_cfg;
static double g_draw_sum, g_draw_max, g_t_first_shown, g_t_start;
static double g_up_dt, g_swap_dt; /* the last frame: upload + draw calls, eglSwapBuffers */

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

static int load_gfx(void)
{
    static const char *const kd[] = { "libKD.so", "/lib/libKD.so", NULL };
    static const char *const egl[] = { "libEGL.so", "/lib/libEGL.so", NULL };
    static const char *const gl[] = { "libGLESv2.so", "/lib/libGLESv2.so", NULL };
    void *hkd = lib_open(kd), *hegl = hkd ? lib_open(egl) : NULL, *hgl = hegl ? lib_open(gl) : NULL;

    if (!hgl)
        return -1;
    SYM(hkd, kdInitializeNV); SYM(hkd, kdTerminateNV); SYM(hkd, kdCreateWindow); SYM(hkd, kdDestroyWindow);
    SYM(hkd, kdSetWindowPropertyiv); SYM(hkd, kdSetWindowPropertycv); SYM(hkd, kdRealizeWindow); SYM(hkd, kdGetError);
    SYM(hegl, eglGetDisplay); SYM(hegl, eglInitialize); SYM(hegl, eglChooseConfig); SYM(hegl, eglCreateWindowSurface);
    SYM(hegl, eglCreateContext); SYM(hegl, eglMakeCurrent); SYM(hegl, eglSwapBuffers); SYM(hegl, eglDestroySurface);
    SYM(hegl, eglDestroyContext); SYM(hegl, eglTerminate); SYM(hegl, eglGetError);
    SYM(hgl, glCreateShader); SYM(hgl, glShaderSource); SYM(hgl, glCompileShader); SYM(hgl, glGetShaderiv);
    SYM(hgl, glGetShaderInfoLog); SYM(hgl, glCreateProgram); SYM(hgl, glAttachShader); SYM(hgl, glBindAttribLocation);
    SYM(hgl, glLinkProgram); SYM(hgl, glGetProgramiv); SYM(hgl, glUseProgram); SYM(hgl, glGetUniformLocation);
    SYM(hgl, glUniform1i); SYM(hgl, glGenTextures); SYM(hgl, glBindTexture); SYM(hgl, glActiveTexture);
    SYM(hgl, glTexParameteri); SYM(hgl, glPixelStorei); SYM(hgl, glTexImage2D); SYM(hgl, glTexSubImage2D);
    SYM(hgl, glVertexAttribPointer); SYM(hgl, glEnableVertexAttribArray); SYM(hgl, glDrawArrays);
    SYM(hgl, glViewport); SYM(hgl, glClearColor); SYM(hgl, glClear); SYM(hgl, glGetError); SYM(hgl, glGetString);
    SYM(hgl, glEnable); SYM(hgl, glDisable); SYM(hgl, glScissor);
    SYM(hgl, glReadPixels); SYM(hgl, glFinish); SYM(hgl, glDeleteTextures);
    SYM(hegl, eglCreatePbufferSurface); SYM(hegl, eglGetProcAddress);
    return 0;
}

static void run_cmds(char **cmds, int n, const char *what)
{
    for (int i = 0; i < n; i++) {
        int rc;
        printf("  %s: %s\n", what, cmds[i]);
        fflush(stdout);
        rc = system(cmds[i]);
        printf("  %s: exit %d\n", what, rc);
    }
}

static const char *const vs_src =
    "attribute vec2 pos;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "  uv = vec2(pos.x * 0.5 + 0.5, 0.5 - pos.y * 0.5);\n"
    "  gl_Position = vec4(pos, 0.0, 1.0);\n"
    "}\n";

/* BT.601 limited range, as H.264 streams without VUI colour info are */
static const char *const fs_src =
    "precision mediump float;\n"
    "varying vec2 uv;\n"
    "uniform sampler2D ty, tu, tv;\n"
    "void main() {\n"
    "  float y = 1.1643 * (texture2D(ty, uv).r - 0.0625);\n"
    "  float u = texture2D(tu, uv).r - 0.5;\n"
    "  float v = texture2D(tv, uv).r - 0.5;\n"
    "  gl_FragColor = vec4(y + 1.5958 * v, y - 0.39173 * u - 0.81290 * v, y + 2.017 * u, 1.0);\n"
    "}\n";

/* zero-copy: the 2D engine writes the picture into the texture bottom-up
 * (GL's convention: row 0 = the bottom; run 22 showed it upside down with
 * vs_src), so the texture is read with v flipped */
static const char *const vs_rgb_src =
    "attribute vec2 pos;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "  uv = vec2(pos.x * 0.5 + 0.5, 0.5 + pos.y * 0.5);\n"
    "  gl_Position = vec4(pos, 0.0, 1.0);\n"
    "}\n";

/* zero-copy: the decoder's picture is already RGB in the texture */
static const char *const fs_rgb_src =
    "precision mediump float;\n"
    "varying vec2 uv;\n"
    "uniform sampler2D t;\n"
    "void main() {\n"
    "  gl_FragColor = vec4(texture2D(t, uv).rgb, 1.0);\n"
    "}\n";

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = f.glCreateShader(type);
    GLint ok = 0;
    f.glShaderSource(s, 1, &src, NULL);
    f.glCompileShader(s);
    f.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        f.glGetShaderInfoLog(s, sizeof(log), NULL, log);
        printf("  shader compile failed: %s\n", log);
        return 0;
    }
    return s;
}

/* Load the GLSL compiler ourselves first: a missing runtime symbol is then
 * reported by dlerror() instead of an empty shader log. */
static int preflight_compiler(void)
{
    static const char *const names[] = { "libcgdrv.so", "/mnt/app/root/lib-target/libcgdrv.so", NULL };
    for (int i = 0; names[i]; i++) {
        /* lazy, like libGLESv2: __aeabi_unwind_cpp_pr1 is exported by nothing on
         * the MIB and is only needed if the compiler throws */
        void *h = dlopen(names[i], RTLD_LAZY | RTLD_GLOBAL);
        if (h) {
            printf("  shader compiler %s loaded\n", names[i]);
            return 0;
        }
        printf("  dlopen(%s): %s\n", names[i], dlerror());
    }
    return -1;
}

static int setup_gl(int w, int h)
{
    static const GLfloat quad[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    GLuint vs = compile(GL_VERTEX_SHADER, vs_src), fs = compile(GL_FRAGMENT_SHADER, fs_src), prog;
    GLint ok = 0;

    if (!vs || !fs)
        return -1;
    prog = f.glCreateProgram();
    f.glAttachShader(prog, vs);
    f.glAttachShader(prog, fs);
    f.glBindAttribLocation(prog, 0, "pos");
    f.glLinkProgram(prog);
    f.glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        printf("  program link failed\n");
        return -1;
    }
    if (g_zero_copy) { /* the RGB program for the EGL image textures */
        GLuint fs2 = compile(GL_FRAGMENT_SHADER, fs_rgb_src), vs2 = compile(GL_VERTEX_SHADER, vs_rgb_src);
        GLint ok2 = 0;
        if (fs2 && vs2) {
            g_prog_rgb = f.glCreateProgram();
            f.glAttachShader(g_prog_rgb, vs2);
            f.glAttachShader(g_prog_rgb, fs2);
            f.glBindAttribLocation(g_prog_rgb, 0, "pos");
            f.glLinkProgram(g_prog_rgb);
            f.glGetProgramiv(g_prog_rgb, GL_LINK_STATUS, &ok2);
        }
        if (!ok2) { /* zero-copy off, the YUV path still works */
            printf("RESULT zero-copy: RGB shader failed - off\n");
            g_zero_copy = 0;
        } else {
            f.glUseProgram(g_prog_rgb);
            f.glUniform1i(f.glGetUniformLocation(g_prog_rgb, "t"), 0);
        }
    }
    g_prog_yuv = prog;
    f.glUseProgram(prog);
    f.glUniform1i(f.glGetUniformLocation(prog, "ty"), 0);
    f.glUniform1i(f.glGetUniformLocation(prog, "tu"), 1);
    f.glUniform1i(f.glGetUniformLocation(prog, "tv"), 2);
    f.glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
    f.glEnableVertexAttribArray(0);
    f.glGenTextures(3, g_tex);
    for (int i = 0; i < 3; i++) {
        f.glActiveTexture(GL_TEXTURE0 + i);
        f.glBindTexture(GL_TEXTURE_2D, g_tex[i]);
        f.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        f.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        f.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        f.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    f.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    f.glViewport(0, 0, w, h);
    f.glClearColor(0, 0, 0, 1);
    return 0;
}

/* upload one plane: rows of pw bytes, stride ps (row by row if padded) */
static void upload(int unit, const unsigned char *p, unsigned pw, unsigned ph, unsigned ps, int alloc)
{
    f.glActiveTexture(GL_TEXTURE0 + unit);
    f.glBindTexture(GL_TEXTURE_2D, g_tex[unit]);
    if (alloc)
        f.glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, (GLsizei)pw, (GLsizei)ph, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, NULL);
    if (ps == pw) {
        f.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)pw, (GLsizei)ph, GL_LUMINANCE, GL_UNSIGNED_BYTE, p);
    } else {
        for (unsigned y = 0; y < ph; y++)
            f.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, (GLint)y, (GLsizei)pw, 1, GL_LUMINANCE, GL_UNSIGNED_BYTE, p + (size_t)y * ps);
    }
}

/* frames 30, 60, 90: the mean colour of the row a quarter from the top of
 * what was drawn (the same with and without zero-copy if the picture is the
 * same; run 22: the middle row looked the same upside down) */
static void probe_pixels(long n, int zc)
{
    static unsigned char row[4 * 2048];
    unsigned long sum[3] = { 0, 0, 0 };
    unsigned w = g_win_w && g_win_w <= 2048 ? g_win_w : 0, x;

    if ((n != 30 && n != 60 && n != 90) || !w)
        return;
    f.glReadPixels(0, (GLint)(g_win_h * 3 / 4), (GLsizei)w, 1, GL_RGBA, GL_UNSIGNED_BYTE, row);
    for (x = 0; x < w; x++) {
        sum[0] += row[4 * x];
        sum[1] += row[4 * x + 1];
        sum[2] += row[4 * x + 2];
    }
    printf("PIXELS frame %ld mean %lu %lu %lu%s\n", n, sum[0] / w, sum[1] / w, sum[2] / w,
           zc ? " (zero-copy)" : ""); /* run 21: was "want", printed on the copy path too */
}

/* decoder output -> screen (called from the decode loop, GL thread) */
static void show_frame(long n, const unsigned char *p, size_t len)
{
    unsigned w = g_out_w, h = g_out_h, st = g_out_stride, sl = g_out_slice;
    size_t ysz = (size_t)st * sl, csz = (size_t)(st / 2) * (sl / 2);
    double t0 = now_s(), dt;
    int alloc = w != g_tex_w || h != g_tex_h;

    if (!g_win_alive)
        return; /* window closed (carplayd: car screen shown) */
    if (!w || !h || ysz + 2 * csz > len) {
        if (n < 3)
            printf("  frame %ld: unexpected layout %ux%u stride %u slice %u len %lu\n", n, w, h, st, sl,
                   (unsigned long)len);
        return;
    }
    if (n == 0)
        printf("  output %ux%u stride %u slice %u colour 0x%x\n", w, h, st, sl, g_out_color);
    upload(0, p, w, h, st, alloc);
    upload(1, p + ysz, w / 2, h / 2, st / 2, alloc);
    upload(2, p + ysz + csz, w / 2, h / 2, st / 2, alloc);
    g_tex_w = w;
    g_tex_h = h;
    f.glClear(GL_COLOR_BUFFER_BIT);
    f.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (g_mark_on) {
        f.glEnable(GL_SCISSOR_TEST);
        f.glScissor(g_mark_x - 20, (GLint)g_win_h - g_mark_y - 20, 40, 40);
        f.glClearColor(1, 0, 0, 1);
        f.glClear(GL_COLOR_BUFFER_BIT);
        f.glClearColor(0, 0, 0, 1);
        f.glDisable(GL_SCISSOR_TEST);
    }
    probe_pixels(n, 0);
    g_up_dt = now_s() - t0;
    if (!f.eglSwapBuffers(g_dpy, g_surf))
        printf("  eglSwapBuffers failed: 0x%x\n", f.eglGetError());
    dt = now_s() - t0;
    g_swap_dt = dt - g_up_dt;
    g_draw_sum += dt;
    if (dt > g_draw_max)
        g_draw_max = dt;
    if (!g_shown)
        g_t_first_shown = now_s() - g_t_start;
    g_shown++;
    if (g_shown == 3)
        run_cmds(g_cmds, g_ncmd, "cmd");
    if (n == 0 && f.glGetError() != GL_NO_ERROR)
        printf("  GL error after first frame\n");
}

/* ---- window + GL (also used by carplayd) ---- */
static EGLContext g_ctx = EGL_NO_CONTEXT;
static KDWindow *g_win;
/* run 21: carplayd closes its window until the phone is there; without a
 * current context the NVIDIA driver makes no texture (glGenTextures -> 0,
 * eglCreateImageKHR 0x300C) and zero-copy was refused for the session. With
 * the window closed the context stays current on this small pbuffer (same
 * config) - nothing on the display; if the config has no pbuffers, the
 * images wait until the window is open (egl_images_create returns 1). */
static EGLSurface g_pbuf = EGL_NO_SURFACE;

/* a GL context is current on this thread (window or the small pbuffer) */
static int vp_gl_ready(void)
{
    return g_win_alive || g_pbuf != EGL_NO_SURFACE;
}

/* ---- zero-copy: decoder -> EGL image (GL texture) ---- */
static void egl_unuse(void)
{
    int i;
    for (i = 0; i < g_nimg; i++) {
        if (g_img[i])
            p_eglDestroyImageKHR(g_dpy, g_img[i]);
        f.glDeleteTextures(1, &g_img_tex[i]);
    }
    g_nimg = 0;
}

/* GL thread: n RGBA textures of w x h and an EGL image of each (0 = done,
 * 1 = no GL context now: try again later, -1 = failed) */
static int egl_images_create(OMX_U32 n, OMX_U32 w, OMX_U32 h)
{
    static const EGLint attr[] = { VP_EGL_GL_TEXTURE_LEVEL_KHR, 0, EGL_NONE };
    unsigned char *zero;
    OMX_U32 i;

    egl_unuse();
    if (!vp_gl_ready()) {
        printf("  zero-copy: no GL surface (window closed, no pbuffer) - the images wait for the window\n");
        return 1;
    }
    zero = calloc((size_t)w * h, 4);
    if (!zero)
        return -1;
    f.glActiveTexture(GL_TEXTURE0);
    for (i = 0; i < n && i < VP_MAX_IMG; i++) {
        f.glGenTextures(1, &g_img_tex[i]);
        f.glBindTexture(GL_TEXTURE_2D, g_img_tex[i]);
        f.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        f.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        f.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        f.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        /* with pixels: the texture's memory exists before EGL looks at it */
        f.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);
        if (!g_img_tex[i]) { /* no context after all: as the car in run 21 */
            printf("RESULT zero-copy: glGenTextures gave texture 0 (%lux%lu, no GL context?)\n", (unsigned long)w,
                   (unsigned long)h);
            free(zero);
            return -1;
        }
        g_img[i] = p_eglCreateImageKHR(g_dpy, g_ctx, VP_EGL_GL_TEXTURE_2D_KHR,
                                       (EGLClientBuffer)(uintptr_t)g_img_tex[i], attr);
        g_nimg = (int)i + 1;
        if (!g_img[i]) {
            printf("RESULT zero-copy: eglCreateImageKHR(texture %u, %lux%lu) failed egl_error=0x%x\n", g_img_tex[i],
                   (unsigned long)w, (unsigned long)h, f.eglGetError());
            free(zero);
            return -1;
        }
    }
    free(zero);
    return n <= VP_MAX_IMG ? 0 : -1;
}

/* the images to the decoder (any thread): OMX_UseEGLImage per buffer */
static int egl_images_register(OMX_U32 n, OMX_BUFFERHEADERTYPE **arr, int *count)
{
    OMX_U32 i;
    *count = 0;
    for (i = 0; i < n && (int)i < g_nimg; i++) {
        OMX_ERRORTYPE e = OMX_UseEGLImage(g_h, &arr[i], OUT_PORT, NULL, g_img[i]);
        if (e != OMX_ErrorNone) {
            printf("RESULT zero-copy: OMX_UseEGLImage #%lu failed 0x%08x %s\n", (unsigned long)i, (unsigned)e,
                   err_name(e));
            return -1;
        }
        *count = (int)i + 1;
    }
    return (OMX_U32)*count == n ? 0 : -1;
}

/* n output buffers of w x h for the decoder (vidplay: decoder thread = GL thread) */
static int egl_use(OMX_U32 n, OMX_U32 w, OMX_U32 h, OMX_BUFFERHEADERTYPE **arr, int *count)
{
    int rc;
    *count = 0;
    rc = egl_images_create(n, w, h);
    if (rc > 0)
        return 1;
    if (rc || egl_images_register(n, arr, count))
        return -1;
    printf("  zero-copy: %d EGL image buffers %lux%lu\n", *count, (unsigned long)w, (unsigned long)h);
    return 0;
}

/* a decoded picture in EGL image texture: draw it (no upload); refilled at once */
static int egl_frame(long n, OMX_BUFFERHEADERTYPE *b)
{
    double t0 = now_s(), dt;
    int i;

    if (!g_win_alive)
        return 0;
    for (i = 0; i < g_nimg && i < g_nout; i++)
        if (g_out[i] == b)
            break;
    if (i >= g_nimg || i >= g_nout) {
        if (n < 3)
            printf("  frame %ld: buffer not one of ours\n", n);
        return 0;
    }
    f.glUseProgram(g_prog_rgb);
    f.glActiveTexture(GL_TEXTURE0);
    f.glBindTexture(GL_TEXTURE_2D, g_img_tex[i]);
    f.glClear(GL_COLOR_BUFFER_BIT);
    f.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    f.glFinish(); /* the GPU is done with the texture before the decoder gets it back */
    probe_pixels(n, 1);
    g_up_dt = now_s() - t0;
    if (!f.eglSwapBuffers(g_dpy, g_surf))
        printf("  eglSwapBuffers failed: 0x%x\n", f.eglGetError());
    dt = now_s() - t0;
    g_swap_dt = dt - g_up_dt;
    g_draw_sum += dt;
    if (dt > g_draw_max)
        g_draw_max = dt;
    if (!g_shown)
        g_t_first_shown = now_s() - g_t_start;
    g_shown++;
    if (n == 0 && f.glGetError() != GL_NO_ERROR)
        printf("  GL error after first frame\n");
    return 0;
}

/* Opens a KD window on displayable id (caption) with an EGL/GLES2 surface and
 * the YUV shader. 0 on success; on failure everything is closed again. */
static int vp_open(int id, unsigned w, unsigned h)
{
    char caption[32];
    EGLConfig cfg;
    EGLint ncfg = 0, major = 0, minor = 0;
    EGLNativeWindowType native = 0;
    KDint32 size[2];

    g_win_h = h;
    static const EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 5, EGL_GREEN_SIZE, 6, EGL_BLUE_SIZE, 5, EGL_NONE
    };
    static const EGLint pb_cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 5, EGL_GREEN_SIZE, 6, EGL_BLUE_SIZE, 5, EGL_NONE
    };
    static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };

    if (load_gfx()) {
        printf("RESULT FAIL step=load_gfx\n");
        return -1;
    }
    if (f.kdInitializeNV() != 0)
        printf("  kdInitializeNV returned non-zero (continuing)\n");
    g_dpy = f.eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g_dpy == EGL_NO_DISPLAY || !f.eglInitialize(g_dpy, &major, &minor) ||
        !f.eglChooseConfig(g_dpy, g_offscreen ? pb_cfg_attr : cfg_attr, &cfg, 1, &ncfg) || ncfg < 1) {
        printf("RESULT FAIL step=egl egl_error=0x%x\n", f.eglGetError());
        goto out_kd;
    }
    if (g_zero_copy) {
        *(void **)&p_eglCreateImageKHR = (void *)f.eglGetProcAddress("eglCreateImageKHR");
        *(void **)&p_eglDestroyImageKHR = (void *)f.eglGetProcAddress("eglDestroyImageKHR");
        if (!p_eglCreateImageKHR || !p_eglDestroyImageKHR) {
            printf("RESULT zero-copy: eglCreateImageKHR not available - off\n");
            g_zero_copy = 0; /* the picture the normal way */
        }
    }
    if (g_offscreen) { /* a pbuffer: nothing on the display changes */
        const EGLint pb_attr[] = { EGL_WIDTH, (EGLint)w, EGL_HEIGHT, (EGLint)h, EGL_NONE };
        g_win = NULL;
        g_surf = f.eglCreatePbufferSurface(g_dpy, cfg, pb_attr);
        printf("  off-screen pbuffer %ux%u\n", w, h);
        goto have_surface;
    }
    g_win = f.kdCreateWindow(g_dpy, cfg, NULL);
    if (!g_win) {
        printf("RESULT FAIL step=kdCreateWindow kd_error=%d\n", (int)f.kdGetError());
        goto out_egl;
    }
    snprintf(caption, sizeof(caption), "%d", id);
    f.kdSetWindowPropertycv(g_win, KD_WINDOWPROPERTY_CAPTION, caption);
    size[0] = (KDint32)w;
    size[1] = (KDint32)h;
    f.kdSetWindowPropertyiv(g_win, KD_WINDOWPROPERTY_SIZE, size);
    if (f.kdRealizeWindow(g_win, &native) != 0) {
        printf("RESULT FAIL step=kdRealizeWindow kd_error=%d\n", (int)f.kdGetError());
        goto out_win;
    }
    g_surf = f.eglCreateWindowSurface(g_dpy, cfg, native, NULL);
have_surface:
    g_ctx = g_surf == EGL_NO_SURFACE ? EGL_NO_CONTEXT : f.eglCreateContext(g_dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (g_ctx == EGL_NO_CONTEXT || !f.eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx)) {
        printf("RESULT FAIL step=surface/context egl_error=0x%x\n", f.eglGetError());
        goto out_surf;
    }
    printf("  GL renderer '%s'\n", (const char *)f.glGetString(GL_RENDERER));
    if (preflight_compiler())
        printf("  shader compiler preflight failed (continuing; shaders will tell)\n");
    if (setup_gl((int)w, (int)h)) {
        printf("RESULT FAIL step=shaders\n");
        goto out_ctx;
    }
    g_cfg = cfg;
    g_win_id = id;
    g_win_w = w;
    g_win_alive = 1;
    if (g_win) { /* for GL work while the window is closed (zero-copy images) */
        static const EGLint pb_attr[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
        g_pbuf = f.eglCreatePbufferSurface(g_dpy, cfg, pb_attr);
        if (g_pbuf == EGL_NO_SURFACE)
            printf("  GL while hidden: no pbuffer for this config (egl_error=0x%x) - zero-copy waits for the window\n",
                   f.eglGetError());
        else
            printf("  GL while hidden: pbuffer 16x16\n");
    }
    return 0;

out_ctx:
    f.eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    f.eglDestroyContext(g_dpy, g_ctx);
out_surf:
    f.eglDestroySurface(g_dpy, g_surf);
out_win:
    if (g_win)
        f.kdDestroyWindow(g_win);
out_egl:
    f.eglTerminate(g_dpy);
out_kd:
    f.kdTerminateNV();
    return -1;
}

/* close only the window (and its surface); 0 = done */
static int vp_hide(void)
{
    if (!g_win_alive)
        return 0;
    /* the context stays current on the pbuffer (zero-copy images can be made) */
    if (g_pbuf != EGL_NO_SURFACE && !f.eglMakeCurrent(g_dpy, g_pbuf, g_pbuf, g_ctx)) {
        printf("  GL while hidden: pbuffer not usable (egl_error=0x%x) - off\n", f.eglGetError());
        f.eglDestroySurface(g_dpy, g_pbuf);
        g_pbuf = EGL_NO_SURFACE;
    }
    if (g_pbuf == EGL_NO_SURFACE)
        f.eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    f.eglDestroySurface(g_dpy, g_surf);
    f.kdDestroyWindow(g_win);
    g_surf = EGL_NO_SURFACE;
    g_win = NULL;
    g_win_alive = 0;
    printf("  window closed\n");
    return 0;
}

/* open the window again (same displayable, size, GL context); 0 = done */
static int vp_show(void)
{
    char caption[32];
    EGLNativeWindowType native = 0;
    KDint32 size[2];

    if (g_win_alive)
        return 0;
    g_win = f.kdCreateWindow(g_dpy, g_cfg, NULL);
    if (!g_win) {
        printf("  window: kdCreateWindow failed kd_error=%d\n", (int)f.kdGetError());
        return -1;
    }
    snprintf(caption, sizeof(caption), "%d", g_win_id);
    f.kdSetWindowPropertycv(g_win, KD_WINDOWPROPERTY_CAPTION, caption);
    size[0] = (KDint32)g_win_w;
    size[1] = (KDint32)g_win_h;
    f.kdSetWindowPropertyiv(g_win, KD_WINDOWPROPERTY_SIZE, size);
    if (f.kdRealizeWindow(g_win, &native) != 0) {
        printf("  window: kdRealizeWindow failed kd_error=%d\n", (int)f.kdGetError());
        f.kdDestroyWindow(g_win);
        g_win = NULL;
        return -1;
    }
    g_surf = f.eglCreateWindowSurface(g_dpy, g_cfg, native, NULL);
    if (g_surf == EGL_NO_SURFACE || !f.eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx)) {
        printf("  window: surface failed egl_error=0x%x\n", f.eglGetError());
        if (g_surf != EGL_NO_SURFACE)
            f.eglDestroySurface(g_dpy, g_surf);
        f.kdDestroyWindow(g_win);
        g_surf = EGL_NO_SURFACE;
        g_win = NULL;
        return -1;
    }
    f.glViewport(0, 0, (GLsizei)g_win_w, (GLsizei)g_win_h);
    g_win_alive = 1;
    printf("  window open again\n");
    return 0;
}

static void vp_close(void)
{
    if (!g_win_alive) { /* closed by vp_hide: only the context (+ pbuffer) and display remain */
        f.eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (g_pbuf != EGL_NO_SURFACE)
            f.eglDestroySurface(g_dpy, g_pbuf);
        g_pbuf = EGL_NO_SURFACE;
        f.eglDestroyContext(g_dpy, g_ctx);
        f.eglTerminate(g_dpy);
        f.kdTerminateNV();
        return;
    }
    f.eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    f.eglDestroyContext(g_dpy, g_ctx);
    f.eglDestroySurface(g_dpy, g_surf);
    if (g_pbuf != EGL_NO_SURFACE)
        f.eglDestroySurface(g_dpy, g_pbuf);
    g_pbuf = EGL_NO_SURFACE;
    if (g_win)
        f.kdDestroyWindow(g_win);
    f.eglTerminate(g_dpy);
    f.kdTerminateNV();
}

#ifndef VIDPLAY_NO_MAIN
static int g_vp_poc2; /* -z */

int main(int argc, char **argv)
{
    const char *lib = "libnvomx.so", *comp = DEFAULT_COMPONENT;
    dec_opts o = { NULL, 0, 0, 800, 480, 30, 1, 0, 1, REL_OFF, 40 }; /* paced by default */
    int opt, watchdog = 120, id = 99, nrest = 0, rc = 1;
    char *rest[MAX_CMDS];
    OMX_ERRORTYPE e;

    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "k:W:H:f:Pc:l:T:wr:i:x:X:zOE")) != -1) {
        switch (opt) {
        case 'z': g_vp_poc2 = 1; o.wp = 1; break;
        case 'O': g_offscreen = 1; break;
        case 'E': g_zero_copy = 1; break;
        case 'k': o.crc_frames = atoi(optarg); break;
        case 'W': o.w = (unsigned)atoi(optarg); break;
        case 'H': o.h = (unsigned)atoi(optarg); break;
        case 'f': o.fps = (unsigned)atoi(optarg); break;
        case 'P': o.paced = 0; break; /* -P: as fast as possible */
        case 'c': comp = optarg; break;
        case 'l': lib = optarg; break;
        case 'T': watchdog = atoi(optarg); break;
        case 'w': o.wp = 1; break;
        case 'r': o.repeat = atoi(optarg); break;
        case 'i': id = atoi(optarg); break;
        case 'x': if (g_ncmd < MAX_CMDS) g_cmds[g_ncmd++] = optarg; break;
        case 'X': if (nrest < MAX_CMDS) rest[nrest++] = optarg; break;
        default:
            printf("usage: vidplay [-W w] [-H h] [-f fps] [-P] [-w] [-z] [-O] [-E] [-r N] [-k N] [-i id] [-x cmd]... [-X cmd]...\n"
                   "               [-c comp] [-l lib] [-T secs] file.h264\n");
            return 2;
        }
    }
    if (optind >= argc) {
        printf("vidplay: no input file\n");
        return 2;
    }
    signal(SIGALRM, on_watchdog);
    alarm((unsigned)watchdog);
    printf("vidplay: %s -> %s %d, %ux%u@%u %s%s%s%s\n", argv[optind], g_offscreen ? "off-screen, not" : "displayable",
           id, o.w, o.h, o.fps, o.paced ? "paced" : "unpaced", o.wp ? ", h264wp" : "", g_vp_poc2 ? ", POC 2" : "",
           g_zero_copy ? ", zero-copy" : "");

    /* window first: the decoder's first frame goes straight to the screen */
    if (vp_open(id, o.w, o.h)) {
        run_cmds(rest, nrest, "restore");
        return 1;
    }

    /* decoder */
    h264wp_init(&g_wp);
    g_wp.poc2 = g_vp_poc2;
    if (load_omx(lib))
        goto out;
    e = omx.init();
    if (e == OMX_ErrorNone)
        e = omx.get_handle(&g_h, (OMX_STRING)comp, NULL, &g_cbs);
    if (e != OMX_ErrorNone) {
        printf("RESULT FAIL step=omx 0x%08x %s\n", (unsigned)e, err_name(e));
        goto out;
    }
    detect_version();
    g_frame_hook = show_frame;
    if (g_zero_copy) { /* still on after the window/GL setup */
        g_out_use = egl_use;
        g_out_unuse = egl_unuse;
        g_frame_buf_hook = egl_frame;
    }
    g_t_start = now_s();
    rc = decode(argv[optind], &o);
    {
        double el = now_s() - g_t_start;
        printf("RESULT shown %ld frames in %.1f s (%.1f fps), first on screen after %.3f s\n", g_shown, el,
               el > 0 ? g_shown / el : 0.0, g_t_first_shown);
        if (g_shown)
            printf("RESULT upload+draw+swap per frame: avg %.1f ms, max %.1f ms\n", 1000.0 * g_draw_sum / g_shown,
                   1000.0 * g_draw_max);
    }
    omx.free_handle(g_h);
    if (omx.deinit)
        omx.deinit();
out:
    vp_close();
    run_cmds(rest, nrest, "restore");
    return rc;
}
#endif /* VIDPLAY_NO_MAIN */
