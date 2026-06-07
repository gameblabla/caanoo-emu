#define _POSIX_C_SOURCE 199309L
#include <EGL/egl.h>
#include <GLES/gl.h>

#include <stdint.h>
#include <stdio.h>
#include <time.h>

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1.0e-9;
}

static int fail_egl(const char *what) {
    fprintf(stderr, "%s failed 0x%x\n", what, eglGetError());
    return 1;
}

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) { return fail_egl("eglInitialize"); }
    (void)eglBindAPI(EGL_OPENGL_ES_API);

    EGLint attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, attrs, &cfg, 1, &ncfg) || ncfg < 1) { return fail_egl("eglChooseConfig"); }
    EGLint pbuf_attrs[] = { EGL_WIDTH, 256, EGL_HEIGHT, 256, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbuf_attrs);
    if (surf == EGL_NO_SURFACE) { return fail_egl("eglCreatePbufferSurface"); }
    EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (ctx == EGL_NO_CONTEXT) { return fail_egl("eglCreateContext"); }
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) { return fail_egl("eglMakeCurrent"); }

    glViewport(0, 0, 256, 256);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_BLEND);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);

    static const GLfloat pos[] = {
        -0.9f, -0.9f, 0.0f,
         0.9f, -0.9f, 0.0f,
         0.0f,  0.9f, 0.0f
    };
    static const GLubyte col[] = {
        255, 0, 0, 255,
        0, 255, 0, 255,
        0, 0, 255, 255
    };
    glVertexPointer(3, GL_FLOAT, 0, pos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, col);

    const int warmup = 100;
    const int iterations = 5000;
    for (int i = 0; i < warmup; ++i) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    double t_clear0 = now_sec();
    for (int i = 0; i < iterations; ++i) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    double t_clear1 = now_sec();

    double t_tri0 = now_sec();
    for (int i = 0; i < iterations; ++i) {
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    double t_tri1 = now_sec();

    double t_combo0 = now_sec();
    for (int i = 0; i < iterations; ++i) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    double t_combo1 = now_sec();

    unsigned char px[4] = {0,0,0,0};
    glReadPixels(128, 120, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "GL error 0x%x\n", err);
        return 1;
    }
    double clear_seconds = t_clear1 - t_clear0;
    double tri_seconds = t_tri1 - t_tri0;
    double combo_seconds = t_combo1 - t_combo0;
    double clear_mpix_per_sec = clear_seconds > 0.0 ? ((double)iterations * 256.0 * 256.0) / (clear_seconds * 1000000.0) : 0.0;
    double tri_draws_per_sec = tri_seconds > 0.0 ? (double)iterations / tri_seconds : 0.0;
    double combo_draws_per_sec = combo_seconds > 0.0 ? (double)iterations / combo_seconds : 0.0;
    printf("bench_pbuffer iterations=%d clear_seconds=%.6f clear_mpix_per_sec=%.1f tri_seconds=%.6f tri_draws_per_sec=%.1f combo_seconds=%.6f combo_draws_per_sec=%.1f center=%u,%u,%u,%u\n",
           iterations, clear_seconds, clear_mpix_per_sec, tri_seconds, tri_draws_per_sec,
           combo_seconds, combo_draws_per_sec,
           (unsigned)px[0], (unsigned)px[1], (unsigned)px[2], (unsigned)px[3]);

    (void)eglMakeCurrent(EGL_NO_DISPLAY, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    (void)eglDestroyContext(dpy, ctx);
    (void)eglDestroySurface(dpy, surf);
    (void)eglTerminate(dpy);
    return 0;
}
