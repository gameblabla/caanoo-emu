#include <EGL/egl.h>
#include <GLES/gl.h>

#include <stdio.h>

static int fail_egl(const char *what) {
    fprintf(stderr, "%s failed 0x%x\n", what, eglGetError());
    return 1;
}

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) return fail_egl("eglInitialize");
    (void)eglBindAPI(EGL_OPENGL_ES_API);

    EGLint attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_STENCIL_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, attrs, &cfg, 1, &ncfg) || ncfg < 1) return fail_egl("eglChooseConfig");
    EGLint pbuf_attrs[] = { EGL_WIDTH, 48, EGL_HEIGHT, 48, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbuf_attrs);
    if (surf == EGL_NO_SURFACE) return fail_egl("eglCreatePbufferSurface");
    EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (ctx == EGL_NO_CONTEXT) return fail_egl("eglCreateContext");
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) return fail_egl("eglMakeCurrent");

    glViewport(0, 0, 48, 48);
    glDepthRangef(0.0f, 1.0f);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepthf(1.0f);
    glClearStencil(0);
    glStencilMask(0xffu);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    static const GLfloat pos[] = {
        -0.80f, -0.80f, 0.0f,
         0.80f, -0.80f, 0.0f,
         0.00f,  0.80f, 0.0f
    };
    static const GLubyte white[] = {
        255,255,255,255,
        255,255,255,255,
        255,255,255,255
    };
    static const GLubyte red[] = {
        255,0,0,255,
        255,0,0,255,
        255,0,0,255
    };
    static const GLubyte blue[] = {
        0,0,255,255,
        0,0,255,255,
        0,0,255,255
    };

    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pos);

    /* Pass 1: stamp stencil=1 while color writes are disabled. */
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 0xffu);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, white);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    /* Pass 2: color only where the stencil triangle was stamped. */
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilFunc(GL_EQUAL, 1, 0xffu);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, red);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    /* Pass 3: depth should reject the farther blue triangle after red writes depth. */
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glClear(GL_DEPTH_BUFFER_BIT);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, red);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    static const GLfloat pos_far[] = {
        -0.80f, -0.80f, 0.5f,
         0.80f, -0.80f, 0.5f,
         0.00f,  0.80f, 0.5f
    };
    glVertexPointer(3, GL_FLOAT, 0, pos_far);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, blue);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    unsigned char center[4] = {0,0,0,0};
    unsigned char outside[4] = {0,0,0,0};
    glReadPixels(24, 21, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center);
    glReadPixels(2, 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, outside);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "GL error 0x%x\n", err);
        return 1;
    }
    printf("stencil_depth center=%u,%u,%u,%u outside=%u,%u,%u,%u\n",
           (unsigned)center[0], (unsigned)center[1], (unsigned)center[2], (unsigned)center[3],
           (unsigned)outside[0], (unsigned)outside[1], (unsigned)outside[2], (unsigned)outside[3]);
    if (center[0] < 200 || center[1] > 40 || center[2] > 40 || center[3] != 255) {
        fprintf(stderr, "center should remain red after stencil/depth passes\n");
        return 1;
    }
    if (outside[0] != 0 || outside[1] != 0 || outside[2] != 0 || outside[3] != 255) {
        fprintf(stderr, "outside pixel should remain clear\n");
        return 1;
    }

    (void)eglMakeCurrent(EGL_NO_DISPLAY, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    (void)eglDestroyContext(dpy, ctx);
    (void)eglDestroySurface(dpy, surf);
    (void)eglTerminate(dpy);
    return 0;
}
