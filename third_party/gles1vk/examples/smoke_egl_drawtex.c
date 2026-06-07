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

    glViewport(0, 0, 64, 64);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    GLubyte pixels[4 * 4 * 4];
    for (int i = 0; i < 16; ++i) {
        pixels[i * 4 + 0] = 16;
        pixels[i * 4 + 1] = 220;
        pixels[i * 4 + 2] = 48;
        pixels[i * 4 + 3] = 255;
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    GLint crop[] = {0, 0, 4, 4};
    glTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_CROP_RECT_OES, crop);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glColor4f(1.f, 1.f, 1.f, 1.f);
    glDrawTexiOES(16, 16, 0, 32, 32);

    GLubyte image[64 * 64 * 4];
    glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, image);
    FILE *fp = fopen("build/smoke_drawtex.ppm", "wb");
    if (fp) {
        fprintf(fp, "P6\n64 64\n255\n");
        for (int yy = 63; yy >= 0; --yy) {
            for (int xx = 0; xx < 64; ++xx) {
                const GLubyte *p = image + ((size_t)yy * 64u + (size_t)xx) * 4u;
                fputc(p[0], fp);
                fputc(p[1], fp);
                fputc(p[2], fp);
            }
        }
        fclose(fp);
    }

    GLubyte center[4] = {0,0,0,0};
    GLubyte corner[4] = {0,0,0,0};
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center);
    glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
    printf("drawtex center=%u,%u,%u,%u corner=%u,%u,%u,%u\n",
           center[0], center[1], center[2], center[3], corner[0], corner[1], corner[2], corner[3]);
    return (center[1] > 180 && center[3] == 255 && corner[0] == 0 && corner[1] == 0 && corner[2] == 0) ? 0 : 2;
}
