#include <EGL/egl.h>
#include <GLES/gl.h>
#include "../src/gles1vk_internal.h"

#include <stdint.h>
#include <stdio.h>

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) {
        fprintf(stderr, "eglInitialize failed\n");
        return 1;
    }
    EGLConfig cfg;
    EGLint n = 0;
    eglChooseConfig(dpy, NULL, &cfg, 1, &n);
    const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    const EGLint surf_attr[] = { EGL_WIDTH, 8, EGL_HEIGHT, 8, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, surf_attr);
    if (ctx == EGL_NO_CONTEXT || surf == EGL_NO_SURFACE || !eglMakeCurrent(dpy, surf, surf, ctx)) {
        fprintf(stderr, "egl setup failed\n");
        return 1;
    }

    glClearColor(1.0f, 0.25f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, 8, 8, 0);
    GLenum err = glGetError();
    G1VK_Context *gctx = g1vk_context_current();
    G1VK_Texture *t = g1vk_bound_texture_2d(gctx);
    if (err != GL_NO_ERROR || !t || !t->levels[0].defined || !t->levels[3].defined) {
        fprintf(stderr, "copytex/mipmap failed err=0x%x\n", err);
        return 1;
    }
    const uint8_t *p0 = t->levels[0].pixels;
    const uint8_t *p3 = t->levels[3].pixels;
    printf("copytex_mipmap level0=%dx%d rgba=%u,%u,%u,%u level3=%dx%d rgba=%u,%u,%u,%u\n",
           t->levels[0].width, t->levels[0].height, p0[0], p0[1], p0[2], p0[3],
           t->levels[3].width, t->levels[3].height, p3[0], p3[1], p3[2], p3[3]);

    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(dpy, surf);
    eglDestroyContext(dpy, ctx);
    eglTerminate(dpy);
    return 0;
}
