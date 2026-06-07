/*
 * Clean SDL 1.2 EGL helper derived from eglport-code-0-r7 and the compact
 * Caanoo/GCW0 eglport.c variant supplied with this project.
 *
 * Supported paths:
 *   - PLATFORM=x11  : SDL 1.2 window, SDL_SysWMinfo X11 Display/Window.
 *   - PLATFORM=gcw0 : OpenDingux/GCW0-style default display/window handle 0.
 *   - PLATFORM=caanoo : Caanoo/Wiz-style dummy native window allocation.
 *
 * Build with third_party/eglport/Makefile.sdl12 or root Makefile.sdl12.
 */
#include "eglport.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(EGLPORT_USE_SDL_X11)
#include <SDL/SDL.h>
#include <SDL/SDL_syswm.h>
static SDL_SysWMinfo g_sdl_wm;
#endif

#ifndef EGL_OPENGL_ES2_BIT
#define EGL_OPENGL_ES2_BIT 0x0004
#endif

#if defined(EGLPORT_GLES2)
#define EGLPORT_RENDERABLE_TYPE EGL_OPENGL_ES2_BIT
#define EGLPORT_CONTEXT_MAJOR 2
#else
#define EGLPORT_RENDERABLE_TYPE EGL_OPENGL_ES_BIT
#define EGLPORT_CONTEXT_MAJOR 1
#endif

enum {
    CFG_VSYNC = 0,
    CFG_RED_SIZE,
    CFG_GREEN_SIZE,
    CFG_BLUE_SIZE,
    CFG_ALPHA_SIZE,
    CFG_DEPTH_SIZE,
    CFG_STENCIL_SIZE,
    CFG_BUFFER_SIZE,
    CFG_TOTAL
};

static EGLint g_cfg[CFG_TOTAL];
static EGLDisplay g_display = EGL_NO_DISPLAY;
static EGLConfig g_config = 0;
static EGLContext g_context = EGL_NO_CONTEXT;
static EGLSurface g_surface = EGL_NO_SURFACE;
static EGLNativeDisplayType g_native_display = (EGLNativeDisplayType)0;
static EGLNativeWindowType g_native_window = (EGLNativeWindowType)0;
static void *g_owned_native_window = NULL;

static const char *egl_error_name(EGLint e) {
    switch (e) {
        case EGL_SUCCESS: return "EGL_SUCCESS";
        case EGL_NOT_INITIALIZED: return "EGL_NOT_INITIALIZED";
        case EGL_BAD_ACCESS: return "EGL_BAD_ACCESS";
        case EGL_BAD_ALLOC: return "EGL_BAD_ALLOC";
        case EGL_BAD_ATTRIBUTE: return "EGL_BAD_ATTRIBUTE";
        case EGL_BAD_CONFIG: return "EGL_BAD_CONFIG";
        case EGL_BAD_CONTEXT: return "EGL_BAD_CONTEXT";
        case EGL_BAD_CURRENT_SURFACE: return "EGL_BAD_CURRENT_SURFACE";
        case EGL_BAD_DISPLAY: return "EGL_BAD_DISPLAY";
        case EGL_BAD_MATCH: return "EGL_BAD_MATCH";
        case EGL_BAD_NATIVE_PIXMAP: return "EGL_BAD_NATIVE_PIXMAP";
        case EGL_BAD_NATIVE_WINDOW: return "EGL_BAD_NATIVE_WINDOW";
        case EGL_BAD_PARAMETER: return "EGL_BAD_PARAMETER";
        case EGL_BAD_SURFACE: return "EGL_BAD_SURFACE";
        case EGL_CONTEXT_LOST: return "EGL_CONTEXT_LOST";
        default: return "EGL_UNKNOWN";
    }
}

static int check_egl(const char *what) {
    EGLint e = eglGetError();
    if (e != EGL_SUCCESS) {
        fprintf(stderr, "EGLport: %s failed: %s (0x%x)\n", what, egl_error_name(e), e);
        return 1;
    }
    return 0;
}

static void set_defaults(uint16_t depth, bool vsync) {
    if (depth != 32) depth = 16;
    g_cfg[CFG_VSYNC] = vsync ? 1 : 0;
    g_cfg[CFG_RED_SIZE] = (depth == 16) ? 5 : 8;
    g_cfg[CFG_GREEN_SIZE] = (depth == 16) ? 6 : 8;
    g_cfg[CFG_BLUE_SIZE] = (depth == 16) ? 5 : 8;
    g_cfg[CFG_ALPHA_SIZE] = (depth == 16) ? 0 : 8;
    g_cfg[CFG_DEPTH_SIZE] = (depth == 16) ? 16 : 24;
    g_cfg[CFG_STENCIL_SIZE] = 0;
    g_cfg[CFG_BUFFER_SIZE] = (depth == 16) ? 16 : 32;
}

static int get_native_display(void) {
#if defined(EGLPORT_USE_SDL_X11)
    SDL_VERSION(&g_sdl_wm.version);
    if (SDL_GetWMInfo(&g_sdl_wm) <= 0) {
        fprintf(stderr, "EGLport: SDL_GetWMInfo failed for X11 display\n");
        return 1;
    }
    g_native_display = (EGLNativeDisplayType)g_sdl_wm.info.x11.display;
    if (!g_native_display) {
        fprintf(stderr, "EGLport: SDL/X11 display is null\n");
        return 1;
    }
#else
    g_native_display = EGL_DEFAULT_DISPLAY;
#endif
    return 0;
}

static int get_native_window(uint16_t width, uint16_t height) {
    (void)width;
    (void)height;
#if defined(EGLPORT_USE_SDL_X11)
    /* Refresh WM info after SDL_SetVideoMode; some SDL builds do not populate
     * the window field until the video surface exists. */
    SDL_VERSION(&g_sdl_wm.version);
    if (SDL_GetWMInfo(&g_sdl_wm) <= 0) {
        fprintf(stderr, "EGLport: SDL_GetWMInfo failed for X11 window\n");
        return 1;
    }
    g_native_window = (EGLNativeWindowType)g_sdl_wm.info.x11.window;
    if (!g_native_window) {
        fprintf(stderr, "EGLport: SDL/X11 window is null\n");
        return 1;
    }
#elif defined(EGLPORT_PLATFORM_CAANOO) || defined(EGLPORT_PLATFORM_WIZ)
    g_owned_native_window = calloc(1, 16 * 1024);
    if (!g_owned_native_window) {
        fprintf(stderr, "EGLport: failed to allocate Caanoo/Wiz native window block\n");
        return 1;
    }
    g_native_window = (EGLNativeWindowType)g_owned_native_window;
#elif defined(EGLPORT_PLATFORM_GCW0) || defined(GCW0) || defined(GCW)
    /* GCW0/OpenDingux EGL stacks historically accept a null native window. */
    g_native_window = (EGLNativeWindowType)0;
#else
    g_native_window = (EGLNativeWindowType)0;
#endif
    return 0;
}

static void free_native_window(void) {
    free(g_owned_native_window);
    g_owned_native_window = NULL;
    g_native_window = (EGLNativeWindowType)0;
}

int8_t EGL_OpenEx(uint16_t width, uint16_t height, uint16_t depth, bool vsync) {
    if (g_display != EGL_NO_DISPLAY || g_context != EGL_NO_CONTEXT || g_surface != EGL_NO_SURFACE) {
        fprintf(stderr, "EGLport: EGL is already open\n");
        return 1;
    }

    set_defaults(depth, vsync);

    if (get_native_display() != 0) return 1;
    g_display = eglGetDisplay(g_native_display);
    if (g_display == EGL_NO_DISPLAY) return (int8_t)(check_egl("eglGetDisplay") || 1);

    EGLint major = 0, minor = 0;
    if (eglInitialize(g_display, &major, &minor) != EGL_TRUE) return (int8_t)(check_egl("eglInitialize") || 1);
    fprintf(stderr, "EGLport: EGL %d.%d initialized\n", major, minor);

#if defined(EGL_VERSION_1_2)
    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) return (int8_t)(check_egl("eglBindAPI") || 1);
#endif

    const EGLint attribs[] = {
        EGL_RED_SIZE, g_cfg[CFG_RED_SIZE],
        EGL_GREEN_SIZE, g_cfg[CFG_GREEN_SIZE],
        EGL_BLUE_SIZE, g_cfg[CFG_BLUE_SIZE],
        EGL_ALPHA_SIZE, g_cfg[CFG_ALPHA_SIZE],
        EGL_DEPTH_SIZE, g_cfg[CFG_DEPTH_SIZE],
        EGL_STENCIL_SIZE, g_cfg[CFG_STENCIL_SIZE],
        EGL_BUFFER_SIZE, g_cfg[CFG_BUFFER_SIZE],
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGLPORT_RENDERABLE_TYPE,
        EGL_NONE
    };
    EGLint found = 0;
    if (eglChooseConfig(g_display, attribs, &g_config, 1, &found) != EGL_TRUE || found <= 0) {
        check_egl("eglChooseConfig");
        fprintf(stderr, "EGLport: no matching EGL config\n");
        return 1;
    }

    const EGLint ctx_attribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, EGLPORT_CONTEXT_MAJOR,
        EGL_NONE
    };
    g_context = eglCreateContext(g_display, g_config, EGL_NO_CONTEXT, ctx_attribs);
    if (g_context == EGL_NO_CONTEXT) return (int8_t)(check_egl("eglCreateContext") || 1);

    if (get_native_window(width, height) != 0) return 1;
    g_surface = eglCreateWindowSurface(g_display, g_config, g_native_window, NULL);
    if (g_surface == EGL_NO_SURFACE) return (int8_t)(check_egl("eglCreateWindowSurface") || 1);

    if (eglMakeCurrent(g_display, g_surface, g_surface, g_context) != EGL_TRUE) {
        return (int8_t)(check_egl("eglMakeCurrent") || 1);
    }
    eglSwapInterval(g_display, g_cfg[CFG_VSYNC] ? 1 : 0);
    fprintf(stderr, "EGLport: opened %ux%u depth=%u vsync=%d\n", width, height, depth, g_cfg[CFG_VSYNC]);
    return 0;
}

int8_t EGL_Open(uint16_t width, uint16_t height) {
    return EGL_OpenEx(width, height, 16, true);
}

void EGL_Close(void) {
    if (g_display != EGL_NO_DISPLAY) {
        eglMakeCurrent(g_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (g_surface != EGL_NO_SURFACE) eglDestroySurface(g_display, g_surface);
        if (g_context != EGL_NO_CONTEXT) eglDestroyContext(g_display, g_context);
        eglTerminate(g_display);
    }
    g_surface = EGL_NO_SURFACE;
    g_context = EGL_NO_CONTEXT;
    g_config = 0;
    g_display = EGL_NO_DISPLAY;
    free_native_window();
}

void EGL_SwapBuffers(void) {
    if (g_display != EGL_NO_DISPLAY && g_surface != EGL_NO_SURFACE) {
        eglSwapBuffers(g_display, g_surface);
    }
}
