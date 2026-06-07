#include <EGL/egl.h>
#include <GLES/gl.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void die(const char *msg) {
    fprintf(stderr, "%s\n", msg);
    exit(1);
}

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY) die("eglGetDisplay failed");
    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) die("eglInitialize failed");
    if (!eglBindAPI(EGL_OPENGL_ES_API)) die("eglBindAPI failed");

    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    const EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16,
        EGL_NONE
    };
    if (!eglChooseConfig(dpy, cfg_attr, &cfg, 1, &ncfg) || ncfg < 1) die("eglChooseConfig failed");
    const EGLint pb_attr[] = { EGL_WIDTH, 96, EGL_HEIGHT, 96, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb_attr);
    if (surf == EGL_NO_SURFACE) die("eglCreatePbufferSurface failed");
    const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (ctx == EGL_NO_CONTEXT) die("eglCreateContext failed");
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) die("eglMakeCurrent failed");

    glViewport(0, 0, 96, 96);
    glClearColor(0.0f, 0.0f, 0.05f, 1.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    GLfloat light_pos[4] = {0.0f, 0.0f, 1.0f, 0.0f};
    GLfloat white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    glLightfv(GL_LIGHT0, GL_POSITION, light_pos);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, white);
    GLfloat ambient[4] = {0.08f, 0.08f, 0.08f, 1.0f};
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, ambient);
    GLfloat mat_diffuse[4] = {0.95f, 0.50f, 0.18f, 1.0f};
    GLfloat mat_spec[4] = {0.30f, 0.30f, 0.30f, 1.0f};
    glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, mat_diffuse);
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, mat_spec);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 24.0f);

    glEnable(GL_FOG);
    GLfloat fog_color[4] = {0.10f, 0.18f, 0.35f, 1.0f};
    glFogfv(GL_FOG_COLOR, fog_color);
    glFogf(GL_FOG_MODE, (GLfloat)GL_LINEAR);
    glFogf(GL_FOG_START, 0.0f);
    glFogf(GL_FOG_END, 1.0f);

    const GLfloat verts[] = {
        -0.80f, -0.80f, -0.30f,
         0.85f, -0.70f, -0.30f,
         0.00f,  0.85f, -0.30f
    };
    const GLfloat norms[] = {
         0.0f, 0.0f, 1.0f,
         0.0f, 0.0f, 1.0f,
         0.0f, 0.0f, 1.0f
    };
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, verts);
    glNormalPointer(GL_FLOAT, 0, norms);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    uint8_t pixels[96 * 96 * 4];
    glReadPixels(0, 0, 96, 96, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    uint8_t *center = pixels + ((48u * 96u + 48u) * 4u);
    printf("lighting_fog center=%u,%u,%u,%u\n", center[0], center[1], center[2], center[3]);

    FILE *f = fopen("build/smoke_lighting_fog.ppm", "wb");
    if (f) {
        fprintf(f, "P6\n96 96\n255\n");
        for (int y = 95; y >= 0; --y) {
            for (int x = 0; x < 96; ++x) {
                const uint8_t *p = pixels + ((size_t)y * 96u + (size_t)x) * 4u;
                fwrite(p, 1, 3, f);
            }
        }
        fclose(f);
    }

    eglDestroySurface(dpy, surf);
    eglDestroyContext(dpy, ctx);
    eglTerminate(dpy);
    return 0;
}
