#include <EGL/egl.h>
#include <GLES/gl.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

static void dump_ppm(const char *path) {
    GLubyte *rgba = (GLubyte *)malloc(64u * 64u * 4u);
    if (!rgba) { return; }
    glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n64 64\n255\n");
        for (int y = 63; y >= 0; --y) {
            for (int x = 0; x < 64; ++x) {
                const GLubyte *p = rgba + ((size_t)y * 64u + (size_t)x) * 4u;
                fputc(p[0], f); fputc(p[1], f); fputc(p[2], f);
            }
        }
        fclose(f);
    }
    free(rgba);
}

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
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const GLubyte pixels[8] = {
        255, 0, 0, 255,
        0, 255, 0, 255
    };
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_POINT_SPRITE_OES);
    glTexEnvi(GL_POINT_SPRITE_OES, GL_COORD_REPLACE_OES, GL_TRUE);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glPointSize(1.0f);

    const GLfloat verts[] = { 0.0f, 0.0f, 0.0f };
    const GLfloat sizes[] = { 15.0f };
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_POINT_SIZE_ARRAY_OES);
    glVertexPointer(3, GL_FLOAT, 0, verts);
    glPointSizePointerOES(GL_FLOAT, 0, sizes);
    glDrawArrays(GL_POINTS, 0, 1);

    GLint replace = 0;
    GLint size_type = 0;
    GLint size_stride = -1;
    GLvoid *size_ptr = NULL;
    glGetTexEnviv(GL_POINT_SPRITE_OES, GL_COORD_REPLACE_OES, &replace);
    glGetIntegerv(GL_POINT_SIZE_ARRAY_TYPE_OES, &size_type);
    glGetIntegerv(GL_POINT_SIZE_ARRAY_STRIDE_OES, &size_stride);
    glGetPointerv(GL_POINT_SIZE_ARRAY_POINTER_OES, &size_ptr);

    GLubyte left[4] = {0,0,0,0};
    GLubyte right[4] = {0,0,0,0};
    GLubyte outside[4] = {0,0,0,0};
    glReadPixels(28, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
    glReadPixels(36, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, right);
    glReadPixels(10, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, outside);
    dump_ppm("build/smoke_point_sprite.ppm");
    printf("point_sprite left=%u,%u,%u,%u right=%u,%u,%u,%u outside=%u,%u,%u,%u replace=%d size_type=0x%x stride=%d ptr_ok=%d\n",
           left[0], left[1], left[2], left[3],
           right[0], right[1], right[2], right[3],
           outside[0], outside[1], outside[2], outside[3], replace, size_type, size_stride, size_ptr == (GLvoid *)sizes);
    return (replace == GL_TRUE && size_type == GL_FLOAT && size_stride == 0 && size_ptr == (GLvoid *)sizes && left[0] > 200 && left[1] < 40 && right[1] > 200 && right[0] < 40 && outside[3] == 255 && outside[0] == 0 && outside[1] == 0 && outside[2] == 0) ? 0 : 2;
}
