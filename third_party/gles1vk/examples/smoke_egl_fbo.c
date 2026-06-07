#include <EGL/egl.h>
#include <GLES/gl.h>
#include <stdio.h>
#include <stdint.h>

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) { puts("egl init failed"); return 1; }
    EGLConfig cfg = 0;
    EGLint n = 0;
    EGLint attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES_BIT, EGL_NONE };
    if (!eglChooseConfig(dpy, attrs, &cfg, 1, &n) || n < 1) { puts("choose config failed"); return 1; }
    EGLint pba[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pba);
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, NULL);
    if (!surf || !ctx || !eglMakeCurrent(dpy, surf, surf, ctx)) { puts("make current failed"); return 1; }

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    GLuint fbo = 0;
    glGenFramebuffersOES(1, &fbo);
    glBindFramebufferOES(GL_FRAMEBUFFER_OES, fbo);
    glFramebufferTexture2DOES(GL_FRAMEBUFFER_OES, GL_COLOR_ATTACHMENT0_OES, GL_TEXTURE_2D, tex, 0);
    GLenum status = glCheckFramebufferStatusOES(GL_FRAMEBUFFER_OES);
    if (status != GL_FRAMEBUFFER_COMPLETE_OES) {
        printf("fbo incomplete 0x%x\n", status);
        return 2;
    }
    glViewport(0, 0, 32, 32);
    glClearColor(0.0f, 0.25f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glBindFramebufferOES(GL_FRAMEBUFFER_OES, 0);
    glViewport(0, 0, 64, 64);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);

    const GLfloat verts[] = { -1.f,-1.f,0.f,  1.f,-1.f,0.f,  1.f,1.f,0.f,  -1.f,1.f,0.f };
    const GLfloat uv[] = { 0.f,0.f,  1.f,0.f,  1.f,1.f,  0.f,1.f };
    const GLushort idx[] = { 0,1,2, 0,2,3 };
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, verts);
    glTexCoordPointer(2, GL_FLOAT, 0, uv);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, idx);

    GLubyte image[64 * 64 * 4];
    glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, image);
    FILE *fp = fopen("build/smoke_fbo.ppm", "wb");
    if (fp) {
        fprintf(fp, "P6\n64 64\n255\n");
        for (int y = 63; y >= 0; --y) {
            for (int x = 0; x < 64; ++x) {
                const GLubyte *p = image + ((size_t)y * 64u + (size_t)x) * 4u;
                fwrite(p, 1, 3, fp);
            }
        }
        fclose(fp);
    }
    GLubyte rgba[4] = {0,0,0,0};
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    printf("fbo center=%u,%u,%u,%u status=0x%x\n", rgba[0], rgba[1], rgba[2], rgba[3], status);
    return (rgba[1] >= 60 && rgba[2] >= 240 && rgba[3] == 255) ? 0 : 3;
}
