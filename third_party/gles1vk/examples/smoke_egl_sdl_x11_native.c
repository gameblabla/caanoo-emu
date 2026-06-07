#include <EGL/egl.h>
#include <GLES/gl.h>
#include <stdint.h>
#include <stdio.h>

int main(void) {
    /* Reproduces the SDL2/X11 EGL call shape from the Rhythmos/Caanoo crash:
     *   eglGetDisplay(Display*)
     *   eglCreateWindowSurface(..., (EGLNativeWindowType)WindowXID, ...)
     * The fake values are not presented; this validates that EGL accepts the
     * native handle form without dereferencing the XID as a gles1vk descriptor.
     */
    void *fake_xdisplay = (void *)(uintptr_t)0x70000000u;
    EGLNativeWindowType fake_xwindow = (EGLNativeWindowType)(uintptr_t)0x05200002u;
    EGLDisplay dpy = eglGetDisplay((EGLNativeDisplayType)fake_xdisplay);
    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) {
        fprintf(stderr, "eglInitialize failed: 0x%x\n", eglGetError());
        return 1;
    }
    EGLConfig cfg = NULL;
    EGLint num = 0;
    const EGLint attrs[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES_BIT, EGL_NONE };
    if (!eglChooseConfig(dpy, attrs, &cfg, 1, &num) || num < 1) {
        fprintf(stderr, "eglChooseConfig failed: 0x%x num=%d\n", eglGetError(), num);
        return 1;
    }
    EGLSurface surf = eglCreateWindowSurface(dpy, cfg, fake_xwindow, NULL);
    if (surf == EGL_NO_SURFACE) {
        fprintf(stderr, "eglCreateWindowSurface SDL/X11 shape failed: 0x%x\n", eglGetError());
        return 1;
    }
    EGLint w = 0, h = 0;
    eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
    printf("sdl_x11_native egl %d.%d surface=%dx%d xid=0x%lx no_x11_link\n", major, minor, w, h, (unsigned long)(uintptr_t)fake_xwindow);
    eglDestroySurface(dpy, surf);
    eglTerminate(dpy);
    return (w > 0 && h > 0) ? 0 : 1;
}
