#define _POSIX_C_SOURCE 199309L
#include <EGL/egl.h>
#include <GLES/gl.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1.0e-9;
}

static int env_int(const char *name, int defv) {
    const char *v = getenv(name);
    if (!v || !*v) { return defv; }
    char *endp = NULL;
    long n = strtol(v, &endp, 10);
    return endp != v ? (int)n : defv;
}

static int fail_egl(const char *what) {
    fprintf(stderr, "%s failed 0x%x\n", what, eglGetError());
    return 1;
}

static void fill_pattern(uint8_t *dst, int w, int h, int frame, int salt) {
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            size_t o = ((size_t)y * (size_t)w + (size_t)x) * 4u;
            dst[o + 0u] = (uint8_t)((x + frame + salt) & 255);
            dst[o + 1u] = (uint8_t)((y * 2 + frame * 3 + salt) & 255);
            dst[o + 2u] = (uint8_t)(((x ^ y) + frame * 5 + salt) & 255);
            dst[o + 3u] = (uint8_t)(180 + ((x + y + frame + salt) & 63));
        }
    }
}

static void draw_quad(float x0, float y0, float x1, float y1, float alpha) {
    const GLfloat v[] = {
        x0, y0, 0.0f,
        x1, y0, 0.0f,
        x1, y1, 0.0f,
        x0, y1, 0.0f
    };
    const GLfloat t[] = {
        0.0f, 0.0f,
        1.0f, 0.0f,
        1.0f, 1.0f,
        0.0f, 1.0f
    };
    const GLubyte c[] = {
        255, 255, 255, (GLubyte)(alpha * 255.0f),
        255, 255, 255, (GLubyte)(alpha * 255.0f),
        255, 255, 255, (GLubyte)(alpha * 255.0f),
        255, 255, 255, (GLubyte)(alpha * 255.0f)
    };
    glVertexPointer(3, GL_FLOAT, 0, v);
    glTexCoordPointer(2, GL_FLOAT, 0, t);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, c);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
}

int main(void) {
    const int frames = env_int("G1VK_BENCH_FRAMES", 900);
    const int warmup = env_int("G1VK_BENCH_WARMUP", 60);
    const int tex_w = env_int("G1VK_BENCH_TEX_W", 512);
    const int tex_h = env_int("G1VK_BENCH_TEX_H", 512);
    const int uploads = env_int("G1VK_BENCH_UPLOADS", 2);
    const int quads = env_int("G1VK_BENCH_QUADS", 11);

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
    EGLint pbuf_attrs[] = { EGL_WIDTH, 320, EGL_HEIGHT, 240, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbuf_attrs);
    if (surf == EGL_NO_SURFACE) { return fail_egl("eglCreatePbufferSurface"); }
    EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (ctx == EGL_NO_CONTEXT) { return fail_egl("eglCreateContext"); }
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) { return fail_egl("eglMakeCurrent"); }

    glViewport(0, 0, 320, 240);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof(0.0f, 320.0f, 240.0f, 0.0f, -1.0f, 1.0f);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_TEXTURE_2D);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);

    GLuint tex[2] = {0u, 0u};
    glGenTextures(2, tex);
    uint8_t *pixels[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i) {
        pixels[i] = (uint8_t *)malloc((size_t)tex_w * (size_t)tex_h * 4u);
        if (!pixels[i]) { fprintf(stderr, "out of memory\n"); return 2; }
        fill_pattern(pixels[i], tex_w, tex_h, 0, i * 37);
        glBindTexture(GL_TEXTURE_2D, tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tex_w, tex_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels[i]);
    }

    double upload_seconds = 0.0;
    double draw_seconds = 0.0;
    double swap_seconds = 0.0;
    double total_seconds = 0.0;
    int measured = 0;

    for (int frame = 0; frame < warmup + frames; ++frame) {
        double t0 = now_sec();
        glClearColor(0.02f, 0.02f, 0.02f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        double t_upload0 = now_sec();
        for (int u = 0; u < uploads; ++u) {
            int ti = u & 1;
            fill_pattern(pixels[ti], tex_w, tex_h, frame, ti * 37);
            glBindTexture(GL_TEXTURE_2D, tex[ti]);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, tex_w, tex_h, GL_RGBA, GL_UNSIGNED_BYTE, pixels[ti]);
        }
        double t_upload1 = now_sec();

        for (int q = 0; q < quads; ++q) {
            glBindTexture(GL_TEXTURE_2D, tex[q & 1]);
            if ((q % 3) == 0) {
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD);
            } else if ((q % 3) == 1) {
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            } else {
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE);
                glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_ADD);
                glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA, GL_MODULATE);
            }
            float x = (float)((q * 23) % 220);
            float y = (float)((q * 17) % 150);
            draw_quad(x, y, x + 96.0f, y + 72.0f, 0.75f);
        }
        double t_draw1 = now_sec();
        (void)eglSwapBuffers(dpy, surf);
        double t_swap1 = now_sec();
        if (frame >= warmup) {
            upload_seconds += t_upload1 - t_upload0;
            draw_seconds += t_draw1 - t_upload1;
            swap_seconds += t_swap1 - t_draw1;
            total_seconds += t_swap1 - t0;
            measured++;
        }
    }

    unsigned char px[4] = {0,0,0,0};
    glReadPixels(160, 120, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    GLenum err = glGetError();
    double fps = total_seconds > 0.0 ? (double)measured / total_seconds : 0.0;
    printf("bench_titlepath frames=%d warmup=%d tex=%dx%d uploads=%d quads=%d fps=%.2f avg_ms=%.3f upload_ms=%.3f draw_ms=%.3f swap_ms=%.3f px=%u,%u,%u,%u glerr=0x%x\n",
           measured, warmup, tex_w, tex_h, uploads, quads, fps,
           measured ? total_seconds * 1000.0 / (double)measured : 0.0,
           measured ? upload_seconds * 1000.0 / (double)measured : 0.0,
           measured ? draw_seconds * 1000.0 / (double)measured : 0.0,
           measured ? swap_seconds * 1000.0 / (double)measured : 0.0,
           (unsigned)px[0], (unsigned)px[1], (unsigned)px[2], (unsigned)px[3], (unsigned)err);

    for (int i = 0; i < 2; ++i) { free(pixels[i]); }
    (void)eglMakeCurrent(EGL_NO_DISPLAY, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    (void)eglDestroyContext(dpy, ctx);
    (void)eglDestroySurface(dpy, surf);
    (void)eglTerminate(dpy);
    return err == GL_NO_ERROR ? 0 : 1;
}
