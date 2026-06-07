#include <EGL/egl.h>
#include <GLES/gl.h>

#include <stdio.h>

static int fail_egl(const char *what) {
    fprintf(stderr, "%s failed 0x%x\n", what, eglGetError());
    return 1;
}

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0;
    EGLint minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) {
        return fail_egl("eglInitialize");
    }
    (void)eglBindAPI(EGL_OPENGL_ES_API);

    EGLint attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, attrs, &cfg, 1, &ncfg) || ncfg < 1) {
        return fail_egl("eglChooseConfig");
    }
    EGLint pbuf_attrs[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbuf_attrs);
    if (surf == EGL_NO_SURFACE) {
        return fail_egl("eglCreatePbufferSurface");
    }
    EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (ctx == EGL_NO_CONTEXT) {
        return fail_egl("eglCreateContext");
    }
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) {
        return fail_egl("eglMakeCurrent");
    }

    glViewport(0, 0, 64, 64);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    static const GLfloat pos[] = {
        -0.85f, -0.85f, 0.0f,
         0.85f, -0.85f, 0.0f,
         0.00f,  0.85f, 0.0f
    };
    static const GLubyte col[] = {
        255, 0, 0, 255,
        0, 255, 0, 255,
        0, 0, 255, 255
    };
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, col);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    unsigned char center[4] = {0, 0, 0, 0};
    unsigned char corner[4] = {0, 0, 0, 0};
    glReadPixels(32, 28, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center);
    glReadPixels(2, 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "GL error 0x%x\n", err);
        return 1;
    }
    printf("egl %d.%d draw center=%u,%u,%u,%u corner=%u,%u,%u,%u\n", major, minor,
           (unsigned)center[0], (unsigned)center[1], (unsigned)center[2], (unsigned)center[3],
           (unsigned)corner[0], (unsigned)corner[1], (unsigned)corner[2], (unsigned)corner[3]);

    if (center[3] != 255 || (center[0] + center[1] + center[2]) < 160u) {
        fprintf(stderr, "center pixel was not rasterized\n");
        return 1;
    }
    if (corner[0] != 0 || corner[1] != 0 || corner[2] != 0 || corner[3] != 255) {
        fprintf(stderr, "corner pixel should remain clear\n");
        return 1;
    }

    (void)eglMakeCurrent(EGL_NO_DISPLAY, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    (void)eglDestroyContext(dpy, ctx);
    (void)eglDestroySurface(dpy, surf);
    (void)eglTerminate(dpy);
    return 0;
}
