#include <EGL/egl.h>
#include <stdio.h>
#include <stdint.h>

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0;
    EGLint minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) {
        fprintf(stderr, "eglInitialize failed: 0x%x\n", eglGetError());
        return 1;
    }

    EGLConfig cfg = NULL;
    EGLint num = 0;
    const EGLint attrs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES_BIT,
        EGL_NONE
    };
    if (!eglChooseConfig(dpy, attrs, &cfg, 1, &num) || num < 1) {
        fprintf(stderr, "eglChooseConfig failed: 0x%x num=%d\n", eglGetError(), num);
        return 1;
    }

    uintptr_t fake_window = 0x100u;
    G1VK_NativeWindow native = {
        G1VK_NATIVE_WINDOW_MAGIC,
        sizeof(G1VK_NativeWindow),
        G1VK_NATIVE_PLATFORM_XCB,
        64u,
        48u,
        (void *)&fake_window,
        NULL,
        fake_window
    };

    EGLSurface surf = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)&native, NULL);
    if (surf == EGL_NO_SURFACE) {
        fprintf(stderr, "eglCreateWindowSurface failed: 0x%x\n", eglGetError());
        return 1;
    }

    EGLint w = 0;
    EGLint h = 0;
    if (!eglQuerySurface(dpy, surf, EGL_WIDTH, &w) || !eglQuerySurface(dpy, surf, EGL_HEIGHT, &h)) {
        fprintf(stderr, "eglQuerySurface failed: 0x%x\n", eglGetError());
        return 1;
    }
    printf("wsi_descriptor egl %d.%d %dx%d platform=xcb no_x11_loader\n", major, minor, w, h);

    eglDestroySurface(dpy, surf);
    eglTerminate(dpy);
    return (w == 64 && h == 48) ? 0 : 1;
}
