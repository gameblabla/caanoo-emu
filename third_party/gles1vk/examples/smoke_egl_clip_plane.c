#include <EGL/egl.h>
#include <GLES/gl.h>

#include <stdio.h>
#include <stdlib.h>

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
    EGLint pbuf_attrs[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbuf_attrs);
    if (surf == EGL_NO_SURFACE) { return fail_egl("eglCreatePbufferSurface"); }
    EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (ctx == EGL_NO_CONTEXT) { return fail_egl("eglCreateContext"); }
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) { return fail_egl("eglMakeCurrent"); }

    glViewport(0, 0, 64, 64);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    GLfloat eq[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    glClipPlanef(GL_CLIP_PLANE0, eq);
    glEnable(GL_CLIP_PLANE0);

    static const GLfloat pos[] = {
        -0.90f, -0.80f, 0.0f, -0.20f, -0.80f, 0.0f, -0.55f, 0.80f, 0.0f,
         0.20f, -0.80f, 0.0f,  0.90f, -0.80f, 0.0f,  0.55f, 0.80f, 0.0f
    };
    static const GLubyte col[] = {
        0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255,
        255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255
    };
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, col);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    unsigned char left[4] = {0,0,0,0};
    unsigned char right[4] = {0,0,0,0};
    glReadPixels(16, 28, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
    glReadPixels(48, 28, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, right);

    unsigned char *image = (unsigned char *)malloc(64u * 64u * 4u);
    if (image) {
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, image);
        FILE *fp = fopen("build/smoke_clip_plane.ppm", "wb");
        if (fp) {
            fprintf(fp, "P6\n64 64\n255\n");
            for (int y = 63; y >= 0; --y) {
                for (int x = 0; x < 64; ++x) {
                    const unsigned char *px = image + ((size_t)y * 64u + (size_t)x) * 4u;
                    fputc(px[0], fp);
                    fputc(px[1], fp);
                    fputc(px[2], fp);
                }
            }
            fclose(fp);
        }
        free(image);
    }

    GLfloat got[4] = {0,0,0,0};
    glGetClipPlanef(GL_CLIP_PLANE0, got);
    GLint max_planes = 0;
    glGetIntegerv(GL_MAX_CLIP_PLANES, &max_planes);
    GLboolean enabled = glIsEnabled(GL_CLIP_PLANE0);
    GLfloat light_diffuse_set[4] = {0.25f, 0.50f, 0.75f, 1.0f};
    GLfloat light_diffuse_get[4] = {0,0,0,0};
    glLightfv(GL_LIGHT0, GL_DIFFUSE, light_diffuse_set);
    glGetLightfv(GL_LIGHT0, GL_DIFFUSE, light_diffuse_get);
    GLfloat material_set[4] = {0.125f, 0.25f, 0.5f, 1.0f};
    GLfixed material_get_x[4] = {0,0,0,0};
    GLfixed current_color_x[4] = {0,0,0,0};
    glMaterialfv(GL_FRONT, GL_AMBIENT, material_set);
    glGetMaterialxv(GL_FRONT, GL_AMBIENT, material_get_x);
    glGetFixedv(GL_CURRENT_COLOR, current_color_x);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "GL error 0x%x\n", err);
        return 1;
    }
    printf("clip_plane left=%u,%u,%u,%u right=%u,%u,%u,%u max=%d enabled=%u eq=%.1f,%.1f,%.1f,%.1f\n",
           (unsigned)left[0], (unsigned)left[1], (unsigned)left[2], (unsigned)left[3],
           (unsigned)right[0], (unsigned)right[1], (unsigned)right[2], (unsigned)right[3],
           max_planes, (unsigned)enabled, got[0], got[1], got[2], got[3]);

    if (left[0] != 0 || left[1] != 0 || left[2] != 0 || left[3] != 255) {
        fprintf(stderr, "left triangle should have been clipped\n");
        return 1;
    }
    if (right[0] < 180 || right[1] > 40 || right[2] > 40 || right[3] != 255) {
        fprintf(stderr, "right triangle should remain visible\n");
        return 1;
    }
    if (max_planes < 6 || !enabled) {
        fprintf(stderr, "clip plane query failed\n");
        return 1;
    }
    if (light_diffuse_get[0] < 0.24f || light_diffuse_get[2] < 0.74f ||
        material_get_x[0] < 8000 || material_get_x[2] < 32000 ||
        current_color_x[0] != 65536 || current_color_x[3] != 65536) {
        fprintf(stderr, "fixed-function query failed\n");
        return 1;
    }

    (void)eglMakeCurrent(EGL_NO_DISPLAY, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    (void)eglDestroyContext(dpy, ctx);
    (void)eglDestroySurface(dpy, surf);
    (void)eglTerminate(dpy);
    return 0;
}
