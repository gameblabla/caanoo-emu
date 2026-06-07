#include <EGL/egl.h>
#include "gles1vk_internal.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define G1VK_THREAD_LOCAL _Thread_local
#else
#define G1VK_THREAD_LOCAL __thread
#endif


typedef struct G1VK_EglDisplay {
    uint32_t magic;
    bool initialized;
    EGLNativeDisplayType native;
    uint32_t native_platform;
} G1VK_EglDisplay;

typedef struct G1VK_EglConfig {
    uint32_t magic;
    EGLint id;
} G1VK_EglConfig;

typedef struct G1VK_EglContext {
    uint32_t magic;
    G1VK_Context *gles;
    EGLint client_version;
    bool destroyed;
} G1VK_EglContext;

typedef enum G1VK_EglSurfaceKind {
    G1VK_EGL_SURFACE_PBUFFER = 1,
    G1VK_EGL_SURFACE_VULKAN_WINDOW = 2
} G1VK_EglSurfaceKind;

typedef struct G1VK_EglSurface {
    uint32_t magic;
    EGLint width;
    EGLint height;
    G1VK_Framebuffer fb;
    bool destroyed;
    G1VK_EglSurfaceKind kind;
    G1VK_NativeWindow native;
    G1VK_Context *wsi_owner;
    G1VK_VkWindowSurface wsi;
} G1VK_EglSurface;

#define G1VK_EGL_DISPLAY_MAGIC 0x31445645u
#define G1VK_EGL_CONFIG_MAGIC  0x31434645u
#define G1VK_EGL_CONTEXT_MAGIC 0x31584645u
#define G1VK_EGL_SURFACE_MAGIC 0x31534645u

static G1VK_EglDisplay g_display = { G1VK_EGL_DISPLAY_MAGIC, false, EGL_DEFAULT_DISPLAY, G1VK_NATIVE_PLATFORM_XLIB };
static G1VK_EglConfig g_config = { G1VK_EGL_CONFIG_MAGIC, 1 };
static G1VK_THREAD_LOCAL EGLint g_last_error = EGL_SUCCESS;
static G1VK_THREAD_LOCAL G1VK_EglDisplay *g_current_display;
static G1VK_THREAD_LOCAL G1VK_EglContext *g_current_context;
static G1VK_THREAD_LOCAL G1VK_EglSurface *g_current_draw;
static G1VK_THREAD_LOCAL G1VK_EglSurface *g_current_read;
static G1VK_THREAD_LOCAL EGLint g_bound_api = EGL_OPENGL_ES_API;

static void set_error(EGLint err) {
    g_last_error = err;
}

static G1VK_EglDisplay *display_from(EGLDisplay dpy) {
    G1VK_EglDisplay *d = (G1VK_EglDisplay *)dpy;
    return (d && d->magic == G1VK_EGL_DISPLAY_MAGIC) ? d : NULL;
}

static G1VK_EglConfig *config_from(EGLConfig cfg) {
    G1VK_EglConfig *c = (G1VK_EglConfig *)cfg;
    return (c && c->magic == G1VK_EGL_CONFIG_MAGIC) ? c : NULL;
}

static G1VK_EglContext *context_from(EGLContext ctx) {
    G1VK_EglContext *c = (G1VK_EglContext *)ctx;
    return (c && c->magic == G1VK_EGL_CONTEXT_MAGIC && !c->destroyed) ? c : NULL;
}

static G1VK_EglSurface *surface_from(EGLSurface surf) {
    G1VK_EglSurface *s = (G1VK_EglSurface *)surf;
    return (s && s->magic == G1VK_EGL_SURFACE_MAGIC && !s->destroyed) ? s : NULL;
}

static bool initialized_display(EGLDisplay dpy, G1VK_EglDisplay **out) {
    G1VK_EglDisplay *d = display_from(dpy);
    if (!d) {
        set_error(EGL_BAD_DISPLAY);
        return false;
    }
    if (!d->initialized) {
        set_error(EGL_NOT_INITIALIZED);
        return false;
    }
    if (out) {
        *out = d;
    }
    return true;
}

static EGLint config_attrib_value(EGLint attribute) {
    switch (attribute) {
        case EGL_BUFFER_SIZE: return 32;
        case EGL_ALPHA_SIZE: return 8;
        case EGL_BLUE_SIZE: return 8;
        case EGL_GREEN_SIZE: return 8;
        case EGL_RED_SIZE: return 8;
        case EGL_DEPTH_SIZE: return 24;
        case EGL_STENCIL_SIZE: return 8;
        case EGL_CONFIG_CAVEAT: return EGL_NONE;
        case EGL_CONFIG_ID: return 1;
        case EGL_LEVEL: return 0;
        case EGL_MAX_PBUFFER_HEIGHT: return 4096;
        case EGL_MAX_PBUFFER_PIXELS: return 4096 * 4096;
        case EGL_MAX_PBUFFER_WIDTH: return 4096;
        case EGL_NATIVE_RENDERABLE: return EGL_TRUE;
        case EGL_NATIVE_VISUAL_ID: return 0;
        case EGL_NATIVE_VISUAL_TYPE: return EGL_NONE;
        case EGL_SAMPLES: return 0;
        case EGL_SAMPLE_BUFFERS: return 0;
        case EGL_SURFACE_TYPE: return EGL_PBUFFER_BIT | EGL_WINDOW_BIT;
        case EGL_TRANSPARENT_TYPE: return EGL_NONE;
        case EGL_BIND_TO_TEXTURE_RGB: return EGL_FALSE;
        case EGL_BIND_TO_TEXTURE_RGBA: return EGL_FALSE;
        case EGL_MIN_SWAP_INTERVAL: return 0;
        case EGL_MAX_SWAP_INTERVAL: return 1;
        case EGL_LUMINANCE_SIZE: return 0;
        case EGL_ALPHA_MASK_SIZE: return 0;
        case EGL_COLOR_BUFFER_TYPE: return 0x308E; /* EGL_RGB_BUFFER */
        case EGL_RENDERABLE_TYPE: return EGL_OPENGL_ES_BIT;
        case EGL_CONFORMANT: return EGL_OPENGL_ES_BIT;
        default: return INT32_MIN;
    }
}

static bool attrib_list_matches_config(const EGLint *attrib_list) {
    if (!attrib_list) {
        return true;
    }
    for (const EGLint *a = attrib_list; a[0] != EGL_NONE; a += 2) {
        EGLint attr = a[0];
        EGLint requested = a[1];
        EGLint actual = config_attrib_value(attr);
        if (actual == INT32_MIN) {
            set_error(EGL_BAD_ATTRIBUTE);
            return false;
        }
        switch (attr) {
            case EGL_SURFACE_TYPE:
            case EGL_RENDERABLE_TYPE:
            case EGL_CONFORMANT:
                if ((actual & requested) != requested) {
                    return false;
                }
                break;
            case EGL_CONFIG_ID:
                if (requested != actual) {
                    return false;
                }
                break;
            case EGL_RED_SIZE:
            case EGL_GREEN_SIZE:
            case EGL_BLUE_SIZE:
            case EGL_ALPHA_SIZE:
            case EGL_DEPTH_SIZE:
            case EGL_STENCIL_SIZE:
            case EGL_BUFFER_SIZE:
            case EGL_SAMPLES:
                if (actual < requested) {
                    return false;
                }
                break;
            default:
                /* For uninteresting exact-valued attributes, reject only on mismatch. */
                if (requested != actual && requested != EGL_NONE) {
                    return false;
                }
                break;
        }
    }
    return true;
}

G1VK_EXPORT EGLint EGLAPIENTRY eglGetError(void) {
    EGLint err = g_last_error;
    g_last_error = EGL_SUCCESS;
    return err;
}

static uint32_t default_window_width(void) {
    const char *e = getenv("G1VK_DEFAULT_WINDOW_WIDTH");
    long v = e ? strtol(e, NULL, 10) : 0;
    return (v > 0 && v <= G1VK_MAX_TEXTURE_SIZE_VALUE) ? (uint32_t)v : 640u;
}

static uint32_t default_window_height(void) {
    const char *e = getenv("G1VK_DEFAULT_WINDOW_HEIGHT");
    long v = e ? strtol(e, NULL, 10) : 0;
    return (v > 0 && v <= G1VK_MAX_TEXTURE_SIZE_VALUE) ? (uint32_t)v : 480u;
}

static uint32_t native_platform_from_environment(void) {
    const char *forced = getenv("G1VK_NATIVE_PLATFORM");
    const char *driver = getenv("SDL_VIDEODRIVER");
    const char *name = (forced && forced[0]) ? forced : driver;
    if (name) {
        if (strcmp(name, "wayland") == 0 || strcmp(name, "wl") == 0) {
            return G1VK_NATIVE_PLATFORM_WAYLAND;
        }
        if (strcmp(name, "android") == 0) {
            return G1VK_NATIVE_PLATFORM_ANDROID;
        }
        if (strcmp(name, "xcb") == 0) {
            return G1VK_NATIVE_PLATFORM_XCB;
        }
        if (strcmp(name, "x11") == 0 || strcmp(name, "xlib") == 0) {
            return G1VK_NATIVE_PLATFORM_XLIB;
        }
    }
    return G1VK_NATIVE_PLATFORM_XLIB;
}

G1VK_EXPORT EGLDisplay EGLAPIENTRY eglGetDisplay(EGLNativeDisplayType display_id) {
    g_display.native = display_id;
    /* SDL2 may call plain eglGetDisplay(native_display) rather than
     * eglGetPlatformDisplayEXT(), especially through sdl12-compat.  Do not
     * assume Xlib in that case: with SDL_VIDEODRIVER=wayland the native_display
     * is a wl_display*, and treating it as Display* crashes inside libX11/
     * vendor GLX during Vulkan WSI creation.
     */
    g_display.native_platform = native_platform_from_environment();
    set_error(EGL_SUCCESS);
    return (EGLDisplay)&g_display;
}

G1VK_EXPORT EGLDisplay EGLAPIENTRY eglGetPlatformDisplayEXT(EGLint platform, void *native_display, const EGLint *attrib_list) {
    if (attrib_list && attrib_list[0] != EGL_NONE) {
        set_error(EGL_BAD_ATTRIBUTE);
        return EGL_NO_DISPLAY;
    }
    switch (platform) {
        case EGL_PLATFORM_X11_EXT:
        case EGL_PLATFORM_XCB_EXT:
        case EGL_PLATFORM_WAYLAND_EXT: {
            EGLDisplay ret = eglGetDisplay((EGLNativeDisplayType)native_display);
            G1VK_EglDisplay *d = display_from(ret);
            if (d) {
                d->native_platform = (platform == EGL_PLATFORM_XCB_EXT) ? G1VK_NATIVE_PLATFORM_XCB :
                                     (platform == EGL_PLATFORM_WAYLAND_EXT) ? G1VK_NATIVE_PLATFORM_WAYLAND :
                                     G1VK_NATIVE_PLATFORM_XLIB;
            }
            return ret;
        }
        default:
            set_error(EGL_BAD_PARAMETER);
            return EGL_NO_DISPLAY;
    }
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglInitialize(EGLDisplay dpy, EGLint *major, EGLint *minor) {
    G1VK_EglDisplay *d = display_from(dpy);
    if (!d) {
        set_error(EGL_BAD_DISPLAY);
        return EGL_FALSE;
    }
    d->initialized = true;
    if (major) { *major = 1; }
    if (minor) { *minor = 4; }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglTerminate(EGLDisplay dpy) {
    G1VK_EglDisplay *d = display_from(dpy);
    if (!d) {
        set_error(EGL_BAD_DISPLAY);
        return EGL_FALSE;
    }
    d->initialized = false;
    d->native = EGL_DEFAULT_DISPLAY;
    d->native_platform = G1VK_NATIVE_PLATFORM_XLIB;
    if (g_current_display == d) {
        g1vk_context_make_current(NULL);
        g_current_display = NULL;
        g_current_context = NULL;
        g_current_draw = NULL;
        g_current_read = NULL;
    }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT const char *EGLAPIENTRY eglQueryString(EGLDisplay dpy, EGLint name) {
    if (name != EGL_CLIENT_APIS) {
        if (!initialized_display(dpy, NULL)) {
            return NULL;
        }
    }
    switch (name) {
        case EGL_VENDOR: return "gles1vk";
        case EGL_VERSION: return "1.4 gles1vk-3.1";
        case EGL_EXTENSIONS: return "EGL_EXT_platform_base EGL_EXT_platform_x11 EGL_KHR_platform_x11 EGL_EXT_platform_xcb EGL_EXT_platform_wayland";
        case EGL_CLIENT_APIS: return "OpenGL_ES";
        default:
            set_error(EGL_BAD_PARAMETER);
            return NULL;
    }
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglBindAPI(EGLint api) {
    if (api != EGL_OPENGL_ES_API) {
        set_error(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    g_bound_api = api;
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLint EGLAPIENTRY eglQueryAPI(void) {
    return g_bound_api;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglGetConfigs(EGLDisplay dpy, EGLConfig *configs, EGLint config_size, EGLint *num_config) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    if (!num_config || config_size < 0) {
        set_error(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    *num_config = 1;
    if (configs && config_size > 0) {
        configs[0] = (EGLConfig)&g_config;
    }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglChooseConfig(EGLDisplay dpy, const EGLint *attrib_list, EGLConfig *configs, EGLint config_size, EGLint *num_config) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    if (!num_config || config_size < 0) {
        set_error(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    bool match = attrib_list_matches_config(attrib_list);
    if (g_last_error != EGL_SUCCESS) {
        return EGL_FALSE;
    }
    *num_config = match ? 1 : 0;
    if (match && configs && config_size > 0) {
        configs[0] = (EGLConfig)&g_config;
    }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglGetConfigAttrib(EGLDisplay dpy, EGLConfig config, EGLint attribute, EGLint *value) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    if (!config_from(config)) {
        set_error(EGL_BAD_CONFIG);
        return EGL_FALSE;
    }
    if (!value) {
        set_error(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    EGLint v = config_attrib_value(attribute);
    if (v == INT32_MIN) {
        set_error(EGL_BAD_ATTRIBUTE);
        return EGL_FALSE;
    }
    *value = v;
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLContext EGLAPIENTRY eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint *attrib_list) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_NO_CONTEXT;
    }
    if (!config_from(config)) {
        set_error(EGL_BAD_CONFIG);
        return EGL_NO_CONTEXT;
    }
    if (share_context != EGL_NO_CONTEXT && !context_from(share_context)) {
        set_error(EGL_BAD_CONTEXT);
        return EGL_NO_CONTEXT;
    }
    EGLint version = 1;
    if (attrib_list) {
        for (const EGLint *a = attrib_list; a[0] != EGL_NONE; a += 2) {
            if (a[0] == EGL_CONTEXT_CLIENT_VERSION) {
                version = a[1];
            } else {
                set_error(EGL_BAD_ATTRIBUTE);
                return EGL_NO_CONTEXT;
            }
        }
    }
    if (version != 1) {
        set_error(EGL_BAD_MATCH);
        return EGL_NO_CONTEXT;
    }
    G1VK_EglContext *c = (G1VK_EglContext *)calloc(1, sizeof(*c));
    if (!c) {
        set_error(EGL_BAD_ALLOC);
        return EGL_NO_CONTEXT;
    }
    c->magic = G1VK_EGL_CONTEXT_MAGIC;
    c->client_version = version;
    c->gles = g1vk_context_create();
    if (!c->gles) {
        free(c);
        set_error(EGL_BAD_ALLOC);
        return EGL_NO_CONTEXT;
    }
    set_error(EGL_SUCCESS);
    return (EGLContext)c;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    G1VK_EglContext *c = context_from(ctx);
    if (!c) {
        set_error(EGL_BAD_CONTEXT);
        return EGL_FALSE;
    }
    if (g_current_context == c) {
        g1vk_context_make_current(NULL);
        g_current_context = NULL;
        g_current_draw = NULL;
        g_current_read = NULL;
    }
    c->destroyed = true;
    g1vk_destroy_context(c->gles);
    c->gles = NULL;
    free(c);
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

static EGLSurface create_pbuffer(EGLDisplay dpy, EGLConfig config, const EGLint *attrib_list) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_NO_SURFACE;
    }
    if (!config_from(config)) {
        set_error(EGL_BAD_CONFIG);
        return EGL_NO_SURFACE;
    }
    EGLint width = 1;
    EGLint height = 1;
    if (attrib_list) {
        for (const EGLint *a = attrib_list; a[0] != EGL_NONE; a += 2) {
            switch (a[0]) {
                case EGL_WIDTH: width = a[1]; break;
                case EGL_HEIGHT: height = a[1]; break;
                case EGL_LARGEST_PBUFFER:
                case EGL_TEXTURE_FORMAT:
                case EGL_TEXTURE_TARGET:
                case EGL_MIPMAP_TEXTURE:
                case EGL_MIPMAP_LEVEL:
                    /* Accepted but not acted on in this pbuffer-only bootstrap. */
                    break;
                default:
                    set_error(EGL_BAD_ATTRIBUTE);
                    return EGL_NO_SURFACE;
            }
        }
    }
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) {
        set_error(EGL_BAD_ATTRIBUTE);
        return EGL_NO_SURFACE;
    }
    G1VK_EglSurface *s = (G1VK_EglSurface *)calloc(1, sizeof(*s));
    if (!s) {
        set_error(EGL_BAD_ALLOC);
        return EGL_NO_SURFACE;
    }
    s->magic = G1VK_EGL_SURFACE_MAGIC;
    s->kind = G1VK_EGL_SURFACE_PBUFFER;
    s->width = width;
    s->height = height;
    if (!g1vk_framebuffer_alloc(&s->fb, (uint32_t)width, (uint32_t)height)) {
        free(s);
        set_error(EGL_BAD_ALLOC);
        return EGL_NO_SURFACE;
    }
    set_error(EGL_SUCCESS);
    return (EGLSurface)s;
}

G1VK_EXPORT EGLSurface EGLAPIENTRY eglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint *attrib_list) {
    return create_pbuffer(dpy, config, attrib_list);
}


static bool validate_window_attribs(const EGLint *attrib_list) {
    if (!attrib_list) {
        return true;
    }
    for (const EGLint *a = attrib_list; a[0] != EGL_NONE; a += 2) {
        switch (a[0]) {
            case EGL_RENDER_BUFFER:
            case EGL_VG_COLORSPACE:
            case EGL_VG_ALPHA_FORMAT:
                break;
            default:
                set_error(EGL_BAD_ATTRIBUTE);
                return false;
        }
    }
    return true;
}

static bool native_window_from_descriptor(EGLNativeWindowType win, G1VK_NativeWindow *out) {
    if (!win || !out) {
        return false;
    }
    uintptr_t addr = (uintptr_t)win;
    /* Do not blindly dereference EGLNativeWindowType. SDL2/X11 passes a small
     * integer Window XID here, not a pointer. The previous code segfaulted by
     * treating that XID as G1VK_NativeWindow*. Descriptor support is therefore
     * limited to plausibly aligned pointers on the default/custom descriptor
     * path; normal platform handles are handled separately below.
     */
    if (addr < 65536u || (addr & (sizeof(void*) - 1u)) != 0u) {
        return false;
    }
    const G1VK_NativeWindow *native = (const G1VK_NativeWindow *)win;
    if (native->magic != G1VK_NATIVE_WINDOW_MAGIC || native->struct_size < sizeof(*native)) {
        return false;
    }
    if (native->width == 0u || native->height == 0u || native->width > G1VK_MAX_TEXTURE_SIZE_VALUE || native->height > G1VK_MAX_TEXTURE_SIZE_VALUE) {
        return false;
    }
    switch (native->platform) {
        case G1VK_NATIVE_PLATFORM_XCB:
            if (!native->display || native->window == 0u) {
                return false;
            }
            break;
        case G1VK_NATIVE_PLATFORM_WAYLAND:
            if (!native->display || !native->surface) {
                return false;
            }
            break;
        case G1VK_NATIVE_PLATFORM_XLIB:
            if (!native->display || native->window == 0u) {
                return false;
            }
            break;
        case G1VK_NATIVE_PLATFORM_ANDROID:
            if (!native->surface) {
                return false;
            }
            break;
        case G1VK_NATIVE_PLATFORM_VULKAN_SURFACE_PROVIDER: {
            const G1VK_VulkanSurfaceProvider *provider = (const G1VK_VulkanSurfaceProvider *)native->display;
            if (!provider ||
                provider->magic != G1VK_VULKAN_SURFACE_PROVIDER_MAGIC ||
                provider->struct_size < sizeof(*provider) ||
                !provider->get_instance_extensions ||
                !provider->create_surface) {
                return false;
            }
            break;
        }
        default:
            return false;
    }
    *out = *native;
    return true;
}

static bool native_window_from_platform(G1VK_EglDisplay *d, EGLNativeWindowType win, G1VK_NativeWindow *out) {
    if (!d || !win || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->magic = G1VK_NATIVE_WINDOW_MAGIC;
    out->struct_size = sizeof(*out);
    out->platform = d->native_platform ? d->native_platform : G1VK_NATIVE_PLATFORM_XLIB;
    out->width = default_window_width();
    out->height = default_window_height();
    if (out->platform == G1VK_NATIVE_PLATFORM_XLIB || out->platform == G1VK_NATIVE_PLATFORM_XCB) {
        if (!d->native) { return false; }
        out->display = d->native;
        out->window = (uintptr_t)win;
        return out->window != 0u;
    }
    if (out->platform == G1VK_NATIVE_PLATFORM_WAYLAND) {
        if (!d->native) { return false; }
        out->display = d->native;
        out->surface = win;
        return out->surface != NULL;
    }
    if (out->platform == G1VK_NATIVE_PLATFORM_ANDROID) {
        out->surface = win;
        return out->surface != NULL;
    }
    return false;
}

G1VK_EXPORT EGLSurface EGLAPIENTRY eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config, EGLNativeWindowType win, const EGLint *attrib_list) {
    G1VK_EglDisplay *d = NULL;
    if (!initialized_display(dpy, &d)) {
        return EGL_NO_SURFACE;
    }
    if (!config_from(config)) {
        set_error(EGL_BAD_CONFIG);
        return EGL_NO_SURFACE;
    }
    if (!validate_window_attribs(attrib_list)) {
        return EGL_NO_SURFACE;
    }

    G1VK_NativeWindow native;
    bool have_native = false;
    if (d->native != EGL_DEFAULT_DISPLAY) {
        have_native = native_window_from_platform(d, win, &native);
    }
    if (!have_native) {
        have_native = native_window_from_descriptor(win, &native);
    }
    if (!have_native) {
        set_error(EGL_BAD_NATIVE_WINDOW);
        return EGL_NO_SURFACE;
    }

    G1VK_EglSurface *s = (G1VK_EglSurface *)calloc(1, sizeof(*s));
    if (!s) {
        set_error(EGL_BAD_ALLOC);
        return EGL_NO_SURFACE;
    }
    s->magic = G1VK_EGL_SURFACE_MAGIC;
    s->kind = G1VK_EGL_SURFACE_VULKAN_WINDOW;
    s->width = (EGLint)native.width;
    s->height = (EGLint)native.height;
    s->native = native;

    /* Until Vulkan graphics command emission lands, keep the existing CPU
     * framebuffer attached for GLES pbuffer-equivalent draw/readback tests.
     * Window presentation is Vulkan-WSI only; no X11/Wayland software blit is
     * present in this layer.
     */
    if (!g1vk_framebuffer_alloc(&s->fb, native.width, native.height)) {
        free(s);
        set_error(EGL_BAD_ALLOC);
        return EGL_NO_SURFACE;
    }
    set_error(EGL_SUCCESS);
    return (EGLSurface)s;
}

G1VK_EXPORT EGLSurface EGLAPIENTRY eglCreatePlatformWindowSurfaceEXT(EGLDisplay dpy, EGLConfig config, void *native_window, const EGLint *attrib_list) {
    return eglCreateWindowSurface(dpy, config, (EGLNativeWindowType)native_window, attrib_list);
}

G1VK_EXPORT EGLSurface EGLAPIENTRY eglCreatePlatformPixmapSurfaceEXT(EGLDisplay dpy, EGLConfig config, void *native_pixmap, const EGLint *attrib_list) {
    (void)dpy;
    (void)config;
    (void)native_pixmap;
    (void)attrib_list;
    set_error(EGL_BAD_NATIVE_PIXMAP);
    return EGL_NO_SURFACE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglDestroySurface(EGLDisplay dpy, EGLSurface surface) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    G1VK_EglSurface *s = surface_from(surface);
    if (!s) {
        set_error(EGL_BAD_SURFACE);
        return EGL_FALSE;
    }
    if (g_current_draw == s || g_current_read == s) {
        g1vk_context_set_framebuffers(g_current_context ? g_current_context->gles : NULL, NULL, NULL);
        if (g_current_draw == s) { g_current_draw = NULL; }
        if (g_current_read == s) { g_current_read = NULL; }
    }
    s->destroyed = true;
    if (s->wsi_owner) {
        g1vk_vk_destroy_window_surface(s->wsi_owner, &s->wsi);
        s->wsi_owner = NULL;
    }
    g1vk_framebuffer_free(&s->fb);
    free(s);
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    if (draw == EGL_NO_SURFACE && read == EGL_NO_SURFACE && ctx == EGL_NO_CONTEXT) {
        if (dpy != EGL_NO_DISPLAY) {
            G1VK_EglDisplay *d = NULL;
            if (!initialized_display(dpy, &d)) {
                return EGL_FALSE;
            }
            (void)d;
        }
        g1vk_context_make_current(NULL);
        g_current_display = NULL;
        g_current_context = NULL;
        g_current_draw = NULL;
        g_current_read = NULL;
        set_error(EGL_SUCCESS);
        return EGL_TRUE;
    }
    G1VK_EglDisplay *d = NULL;
    if (!initialized_display(dpy, &d)) {
        return EGL_FALSE;
    }
    G1VK_EglContext *c = context_from(ctx);
    G1VK_EglSurface *draw_s = surface_from(draw);
    G1VK_EglSurface *read_s = surface_from(read);
    if (!c) {
        set_error(EGL_BAD_CONTEXT);
        return EGL_FALSE;
    }
    if (!draw_s || !read_s) {
        set_error(EGL_BAD_SURFACE);
        return EGL_FALSE;
    }
    g_current_display = d;
    g_current_context = c;
    g_current_draw = draw_s;
    g_current_read = read_s;
    g1vk_context_make_current(c->gles);
    g1vk_context_set_framebuffers(c->gles, &draw_s->fb, &read_s->fb);
    g1vk_context_set_window_surface(c->gles, draw_s->kind == G1VK_EGL_SURFACE_VULKAN_WINDOW ? &draw_s->wsi : NULL);
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}


static bool ensure_window_wsi_surface(G1VK_EglSurface *s) {
    if (!s || s->kind != G1VK_EGL_SURFACE_VULKAN_WINDOW) {
        return true;
    }
    G1VK_Context *ctx = g_current_context ? g_current_context->gles : NULL;
    if (!ctx) {
        return false;
    }
    if (s->wsi.surface != VK_NULL_HANDLE) {
        return true;
    }
    bool pending_clear = s->wsi.direct_clear_pending;
    bool pending_render_clear = s->wsi.direct_render_clear_valid;
    bool pending_gpu_draw = s->wsi.direct_gpu_draw_pending;
    uint32_t pending_draw_count = s->wsi.direct_frame_draw_count;
    GLfloat pending_color[4] = {
        s->wsi.direct_clear_color[0], s->wsi.direct_clear_color[1],
        s->wsi.direct_clear_color[2], s->wsi.direct_clear_color[3]
    };
    GLfloat pending_render_color[4] = {
        s->wsi.direct_render_clear_color[0], s->wsi.direct_render_clear_color[1],
        s->wsi.direct_render_clear_color[2], s->wsi.direct_render_clear_color[3]
    };
    if (!g1vk_vk_create_window_surface(ctx, &s->native, &s->wsi)) {
        return false;
    }
    if (pending_clear) {
        g1vk_vk_window_surface_set_clear(&s->wsi, pending_color);
    }
    if (pending_render_clear) {
        s->wsi.direct_render_clear_valid = true;
        memcpy(s->wsi.direct_render_clear_color, pending_render_color, sizeof(pending_render_color));
    }
    s->wsi.direct_gpu_draw_pending = pending_gpu_draw;
    s->wsi.direct_frame_draw_count = pending_draw_count;
    s->wsi_owner = ctx;
    return true;
}

static uint32_t env_u32_default(const char *name, uint32_t def) {
    const char *v = getenv(name);
    if (!v || !*v) { return def; }
    char *end = NULL;
    unsigned long n = strtoul(v, &end, 10);
    if (!end || end == v || n == 0ul || n > 16384ul) { return def; }
    return (uint32_t)n;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    G1VK_EglSurface *s = surface_from(surface);
    if (!s) {
        set_error(EGL_BAD_SURFACE);
        return EGL_FALSE;
    }
    if (s->kind == G1VK_EGL_SURFACE_VULKAN_WINDOW) {
        if (!ensure_window_wsi_surface(s)) {
            set_error(EGL_BAD_NATIVE_WINDOW);
            return EGL_FALSE;
        }
        G1VK_Context *ctx = g_current_context ? g_current_context->gles : NULL;
        uint64_t swap_begin = g1vk_profile_now_ns();
        uint32_t present_width = env_u32_default("G1VK_DEFAULT_WINDOW_WIDTH", s->native.width ? s->native.width : (uint32_t)s->width);
        uint32_t present_height = env_u32_default("G1VK_DEFAULT_WINDOW_HEIGHT", s->native.height ? s->native.height : (uint32_t)s->height);
        if (!ctx || !g1vk_vk_window_surface_ensure_swapchain(ctx, &s->wsi, present_width, present_height)) {
            set_error(EGL_BAD_NATIVE_WINDOW);
            return EGL_FALSE;
        }
        /* Keep the GLES drawable at the Caanoo logical size. Window resizing and
         * fullscreen scaling are applied during presentation, not by mutating
         * the guest framebuffer dimensions. This preserves 320x240 viewport
         * semantics and works for non-GL SDL native windows, including Android.
         */
        bool presented = false;
        if (ctx && ctx->vk_frame_draw_count > 0u && !ctx->vk_frame_cpu_fallback) {
            presented = g1vk_vk_window_surface_present_queued_draws(ctx, &s->wsi);
        }
        if (!presented) {
            if (ctx) {
                ctx->vk_fastpath_fallback_frames++;
                const char *fp_log = getenv("G1VK_LOG_FASTPATH");
                if (fp_log && *fp_log && strcmp(fp_log, "0") != 0) {
                    fprintf(stderr, "gles1vk-fastpath: framebuffer-present fallback frame queued=%u cpu_fallback=%d total_fallback_frames=%llu total_fallback_draws=%llu\n",
                            ctx->vk_frame_draw_count, ctx->vk_frame_cpu_fallback ? 1 : 0,
                            (unsigned long long)ctx->vk_fastpath_fallback_frames,
                            (unsigned long long)ctx->vk_fastpath_fallback_draws);
                }
            }
            if (g1vk_cpu_fallbacks_disabled(ctx)) {
                g1vk_warn_unimplemented_cpu_fallback(ctx, "eglSwapBuffers", "framebuffer-present");
                const GLfloat *clear_color = ctx ? ctx->clear_color : NULL;
                GLfloat black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                if (s->wsi.direct_render_clear_valid) {
                    clear_color = s->wsi.direct_render_clear_color;
                } else if (!clear_color) {
                    clear_color = black;
                }
                s->wsi.direct_clear_pending = false;
                s->wsi.direct_gpu_draw_pending = false;
                s->wsi.direct_render_clear_valid = false;
                s->wsi.direct_frame_draw_count = 0u;
                if (!g1vk_vk_window_surface_present_clear(ctx, &s->wsi, clear_color)) {
                    set_error(EGL_BAD_NATIVE_WINDOW);
                    return EGL_FALSE;
                }
                if (ctx) { g1vk_vk_frame_reset(ctx); }
            } else {
                s->wsi.direct_clear_pending = false;
                s->wsi.direct_gpu_draw_pending = false;
                s->wsi.direct_render_clear_valid = false;
                s->wsi.direct_frame_draw_count = 0u;
                if (!g1vk_vk_window_surface_present_framebuffer(ctx, &s->wsi, &s->fb)) {
                    set_error(EGL_BAD_NATIVE_WINDOW);
                    return EGL_FALSE;
                }
                if (ctx) {
                    g1vk_vk_frame_reset(ctx);
                }
            }
        }
        if (ctx) {
            ctx->last_presented_texture_shadow_serial = ctx->texture_shadow_update_serial;
            g1vk_profile_add_ns(ctx, &ctx->profile.egl_swap_ns, swap_begin);
            g1vk_profile_frame_end(ctx);
        }
    }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglSwapInterval(EGLDisplay dpy, EGLint interval) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    if (interval < 0) {
        set_error(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglQuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint *value) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    G1VK_EglSurface *s = surface_from(surface);
    if (!s) {
        set_error(EGL_BAD_SURFACE);
        return EGL_FALSE;
    }
    if (!value) {
        set_error(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    switch (attribute) {
        case EGL_WIDTH: *value = s->width; break;
        case EGL_HEIGHT: *value = s->height; break;
        case EGL_TEXTURE_FORMAT: *value = EGL_NO_TEXTURE; break;
        case EGL_TEXTURE_TARGET: *value = EGL_NO_TEXTURE; break;
        case EGL_MIPMAP_TEXTURE: *value = EGL_FALSE; break;
        default:
            set_error(EGL_BAD_ATTRIBUTE);
            return EGL_FALSE;
    }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLDisplay EGLAPIENTRY eglGetCurrentDisplay(void) {
    return g_current_display ? (EGLDisplay)g_current_display : EGL_NO_DISPLAY;
}

G1VK_EXPORT EGLContext EGLAPIENTRY eglGetCurrentContext(void) {
    return g_current_context ? (EGLContext)g_current_context : EGL_NO_CONTEXT;
}

G1VK_EXPORT EGLSurface EGLAPIENTRY eglGetCurrentSurface(EGLint readdraw) {
    if (readdraw == EGL_DRAW) {
        return g_current_draw ? (EGLSurface)g_current_draw : EGL_NO_SURFACE;
    }
    if (readdraw == EGL_READ) {
        return g_current_read ? (EGLSurface)g_current_read : EGL_NO_SURFACE;
    }
    set_error(EGL_BAD_PARAMETER);
    return EGL_NO_SURFACE;
}

static __eglMustCastToProperFunctionPointerType cast_proc(void *p) {
    union {
        void *obj;
        __eglMustCastToProperFunctionPointerType fn;
    } u;
    u.obj = p;
    return u.fn;
}

#define G1VK_EGL_PROC_ENTRY(name) \
    if (strcmp(procname, #name) == 0) { return cast_proc((void *)(uintptr_t)&name); }

G1VK_EXPORT __eglMustCastToProperFunctionPointerType EGLAPIENTRY eglGetProcAddress(const char *procname) {
    if (!procname) {
        set_error(EGL_BAD_PARAMETER);
        return NULL;
    }

    G1VK_EGL_PROC_ENTRY(eglGetError)
    G1VK_EGL_PROC_ENTRY(eglGetDisplay)
    G1VK_EGL_PROC_ENTRY(eglInitialize)
    G1VK_EGL_PROC_ENTRY(eglTerminate)
    G1VK_EGL_PROC_ENTRY(eglQueryString)
    G1VK_EGL_PROC_ENTRY(eglGetPlatformDisplayEXT)
    G1VK_EGL_PROC_ENTRY(eglCreatePlatformWindowSurfaceEXT)
    G1VK_EGL_PROC_ENTRY(eglCreatePlatformPixmapSurfaceEXT)
    G1VK_EGL_PROC_ENTRY(eglBindAPI)
    G1VK_EGL_PROC_ENTRY(eglQueryAPI)
    G1VK_EGL_PROC_ENTRY(eglGetConfigs)
    G1VK_EGL_PROC_ENTRY(eglChooseConfig)
    G1VK_EGL_PROC_ENTRY(eglGetConfigAttrib)
    G1VK_EGL_PROC_ENTRY(eglCreateContext)
    G1VK_EGL_PROC_ENTRY(eglDestroyContext)
    G1VK_EGL_PROC_ENTRY(eglCreatePbufferSurface)
    G1VK_EGL_PROC_ENTRY(eglCreateWindowSurface)
    G1VK_EGL_PROC_ENTRY(eglCreatePixmapSurface)
    G1VK_EGL_PROC_ENTRY(eglCreatePbufferFromClientBuffer)
    G1VK_EGL_PROC_ENTRY(eglDestroySurface)
    G1VK_EGL_PROC_ENTRY(eglMakeCurrent)
    G1VK_EGL_PROC_ENTRY(eglSwapBuffers)
    G1VK_EGL_PROC_ENTRY(eglSwapInterval)
    G1VK_EGL_PROC_ENTRY(eglQuerySurface)
    G1VK_EGL_PROC_ENTRY(eglGetCurrentDisplay)
    G1VK_EGL_PROC_ENTRY(eglGetCurrentContext)
    G1VK_EGL_PROC_ENTRY(eglGetCurrentSurface)
    G1VK_EGL_PROC_ENTRY(eglQueryContext)
    G1VK_EGL_PROC_ENTRY(eglBindTexImage)
    G1VK_EGL_PROC_ENTRY(eglReleaseTexImage)
    G1VK_EGL_PROC_ENTRY(eglSurfaceAttrib)
    G1VK_EGL_PROC_ENTRY(eglCopyBuffers)
    G1VK_EGL_PROC_ENTRY(eglWaitClient)
    G1VK_EGL_PROC_ENTRY(eglWaitGL)
    G1VK_EGL_PROC_ENTRY(eglWaitNative)
    G1VK_EGL_PROC_ENTRY(eglReleaseThread)
    G1VK_EGL_PROC_ENTRY(eglGetProcAddress)

    void *p = dlsym(RTLD_DEFAULT, procname);
    if (!p) {
        void *gles = dlopen("libGLESv1_CM.so.1", RTLD_LAZY | RTLD_NOLOAD);
        if (gles) {
            p = dlsym(gles, procname);
            dlclose(gles);
        }
    }
    return cast_proc(p);
}

#undef G1VK_EGL_PROC_ENTRY

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglQueryContext(EGLDisplay dpy, EGLContext ctx, EGLint attribute, EGLint *value) {
    if (!initialized_display(dpy, NULL)) {
        return EGL_FALSE;
    }
    G1VK_EglContext *c = context_from(ctx);
    if (!c) {
        set_error(EGL_BAD_CONTEXT);
        return EGL_FALSE;
    }
    if (!value) {
        set_error(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    switch (attribute) {
        case EGL_CONTEXT_CLIENT_TYPE:
            *value = EGL_OPENGL_ES_API;
            break;
        case EGL_CONTEXT_CLIENT_VERSION:
            *value = c->client_version;
            break;
        case EGL_CONFIG_ID:
            *value = 1;
            break;
        default:
            set_error(EGL_BAD_ATTRIBUTE);
            return EGL_FALSE;
    }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLSurface EGLAPIENTRY eglCreatePixmapSurface(EGLDisplay dpy, EGLConfig config, EGLNativePixmapType pixmap, const EGLint *attrib_list) {
    (void)config;
    (void)pixmap;
    (void)attrib_list;
    if (!initialized_display(dpy, NULL)) {
        return EGL_NO_SURFACE;
    }
    set_error(EGL_BAD_NATIVE_PIXMAP);
    return EGL_NO_SURFACE;
}

G1VK_EXPORT EGLSurface EGLAPIENTRY eglCreatePbufferFromClientBuffer(EGLDisplay dpy, EGLenum buftype, EGLClientBuffer buffer, EGLConfig config, const EGLint *attrib_list) {
    (void)buftype;
    (void)buffer;
    (void)config;
    (void)attrib_list;
    if (!initialized_display(dpy, NULL)) {
        return EGL_NO_SURFACE;
    }
    set_error(EGL_BAD_PARAMETER);
    return EGL_NO_SURFACE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglBindTexImage(EGLDisplay dpy, EGLSurface surface, EGLint buffer) {
    if (!initialized_display(dpy, NULL)) { return EGL_FALSE; }
    if (!surface_from(surface)) { set_error(EGL_BAD_SURFACE); return EGL_FALSE; }
    if (buffer != EGL_BACK_BUFFER) { set_error(EGL_BAD_PARAMETER); return EGL_FALSE; }
    set_error(EGL_BAD_MATCH);
    return EGL_FALSE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglReleaseTexImage(EGLDisplay dpy, EGLSurface surface, EGLint buffer) {
    if (!initialized_display(dpy, NULL)) { return EGL_FALSE; }
    if (!surface_from(surface)) { set_error(EGL_BAD_SURFACE); return EGL_FALSE; }
    if (buffer != EGL_BACK_BUFFER) { set_error(EGL_BAD_PARAMETER); return EGL_FALSE; }
    set_error(EGL_BAD_MATCH);
    return EGL_FALSE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglSurfaceAttrib(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint value) {
    (void)value;
    if (!initialized_display(dpy, NULL)) { return EGL_FALSE; }
    if (!surface_from(surface)) { set_error(EGL_BAD_SURFACE); return EGL_FALSE; }
    switch (attribute) {
        case EGL_MIPMAP_LEVEL:
        case EGL_SWAP_BEHAVIOR:
            set_error(EGL_SUCCESS);
            return EGL_TRUE;
        default:
            set_error(EGL_BAD_ATTRIBUTE);
            return EGL_FALSE;
    }
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglCopyBuffers(EGLDisplay dpy, EGLSurface surface, EGLNativePixmapType target) {
    (void)target;
    if (!initialized_display(dpy, NULL)) { return EGL_FALSE; }
    if (!surface_from(surface)) { set_error(EGL_BAD_SURFACE); return EGL_FALSE; }
    set_error(EGL_BAD_NATIVE_PIXMAP);
    return EGL_FALSE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglWaitClient(void) {
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglWaitGL(void) {
    return eglWaitClient();
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglWaitNative(EGLint engine) {
    if (engine != EGL_CORE_NATIVE_ENGINE) {
        set_error(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}

G1VK_EXPORT EGLBoolean EGLAPIENTRY eglReleaseThread(void) {
    if (g_current_context && g_current_context->gles) {
        g1vk_context_make_current(NULL);
    }
    g_current_display = NULL;
    g_current_context = NULL;
    g_current_draw = NULL;
    g_current_read = NULL;
    g_bound_api = EGL_OPENGL_ES_API;
    set_error(EGL_SUCCESS);
    return EGL_TRUE;
}
