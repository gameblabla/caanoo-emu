#include <EGL/egl.h>
#include <GLES/gl.h>
#include <stdio.h>
#include <stdint.h>

static uint64_t etc1_solid_4bit_block(unsigned r, unsigned g, unsigned b) {
    r &= 15u; g &= 15u; b &= 15u;
    uint64_t v = 0u;
    v |= (uint64_t)r << 60u; /* subblock 0 red */
    v |= (uint64_t)r << 56u; /* subblock 1 red */
    v |= (uint64_t)g << 52u; /* subblock 0 green */
    v |= (uint64_t)g << 48u; /* subblock 1 green */
    v |= (uint64_t)b << 44u; /* subblock 0 blue */
    v |= (uint64_t)b << 40u; /* subblock 1 blue */
    /* individual mode, no flip, modifier table 0, all selector bits 0. */
    return v;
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

    GLint num_formats = 0;
    GLint fmt = 0;
    glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &num_formats);
    glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, &fmt);
    if (num_formats < 1 || fmt != GL_ETC1_RGB8_OES) {
        printf("etc1 format query failed n=%d fmt=0x%x\n", num_formats, fmt);
        return 2;
    }

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    uint64_t block = etc1_solid_4bit_block(0, 15, 0);
    GLubyte encoded[8];
    for (int i = 0; i < 8; ++i) {
        encoded[i] = (GLubyte)((block >> (56 - i * 8)) & 0xffu);
    }
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_ETC1_RGB8_OES, 4, 4, 0, 8, encoded);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        printf("etc1 upload error=0x%x\n", err);
        return 3;
    }

    glViewport(0, 0, 64, 64);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);

    const GLfloat verts[] = { -1.f,-1.f,0.f, 1.f,-1.f,0.f, 1.f,1.f,0.f, -1.f,1.f,0.f };
    const GLfloat uv[] = { 0.f,0.f, 1.f,0.f, 1.f,1.f, 0.f,1.f };
    const GLushort idx[] = { 0,1,2, 0,2,3 };
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, verts);
    glTexCoordPointer(2, GL_FLOAT, 0, uv);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, idx);

    GLubyte image[64 * 64 * 4];
    glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, image);
    FILE *fp = fopen("build/smoke_etc1.ppm", "wb");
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
    printf("etc1 center=%u,%u,%u,%u formats=%d first=0x%x\n", rgba[0], rgba[1], rgba[2], rgba[3], num_formats, fmt);
    return (rgba[1] >= 240 && rgba[0] <= 16 && rgba[2] <= 16 && rgba[3] == 255) ? 0 : 4;
}
