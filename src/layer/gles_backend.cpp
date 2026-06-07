#include "runtime.h"
#include "movie_decoder.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <dlfcn.h>
#include <deque>
#include <iostream>
#include <fstream>
#include <limits.h>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>
#include <unordered_map>

#if defined(CAANOO_HAVE_SDL2_HEADERS)
#include <SDL.h>
/* We use SDL2 only for portable window creation and input, but need the
 * platform-native handles for gles1vk's own EGL/Vulkan WSI path. The bundled
 * SDL2 headers are source-distribution headers and do not carry a generated
 * SDL_config.h, so SDL_syswm.h would otherwise omit X11/Wayland fields even
 * when the runtime SDL2 supports them. Enable just the two desktop backends
 * we consume here.
 */
#ifndef SDL_VIDEO_DRIVER_X11
#define SDL_VIDEO_DRIVER_X11 1
#endif
#ifndef SDL_VIDEO_DRIVER_WAYLAND
#define SDL_VIDEO_DRIVER_WAYLAND 1
#endif
#ifndef SDL_VIDEO_DRIVER_ANDROID
#define SDL_VIDEO_DRIVER_ANDROID 1
#endif
#include <SDL_syswm.h>
#endif

namespace caanoo {
namespace {

using EGLBoolean = int;
using EGLenum = unsigned int;
using EGLint = int;
using EGLDisplay = void*;
using EGLConfig = void*;
using EGLSurface = void*;
using EGLContext = void*;
using GLbitfield = unsigned int;
using GLboolean = unsigned char;
using GLclampf = float;
using GLenum = unsigned int;
using GLfloat = float;
using GLfixed = int;
using GLint = int;
using GLsizei = int;
using GLuint = unsigned int;

#if !defined(CAANOO_HAVE_SDL2_HEADERS)
struct SDL_Window;
using SDL_GLContext = void*;
using SDL_bool = int;
#ifndef SDL_FALSE
#define SDL_FALSE 0
#define SDL_TRUE 1
#endif
struct SDL_Event { uint32_t type; uint8_t storage[64]; };
enum {
    SDL_INIT_VIDEO = 0x00000020u,
    SDL_WINDOWPOS_CENTERED = 0x2FFF0000u,
    SDL_WINDOW_SHOWN = 0x00000004u,
    SDL_WINDOW_OPENGL = 0x00000002u,
    SDL_WINDOW_VULKAN = 0x10000000u,
    SDL_WINDOW_RESIZABLE = 0x00000020u,
    SDL_WINDOW_FULLSCREEN = 0x00000001u,
    SDL_WINDOW_FULLSCREEN_DESKTOP = (SDL_WINDOW_FULLSCREEN | 0x00001000u),
    SDL_QUIT = 0x100u,
    SDL_WINDOWEVENT = 0x200u,
    SDL_WINDOWEVENT_RESIZED = 0x05u,
    SDL_WINDOWEVENT_SIZE_CHANGED = 0x06u,
    SDL_WINDOWEVENT_CLOSE = 0x0Eu,
    SDL_KEYDOWN = 0x300u,
    SDL_KEYUP = 0x301u,
    SDLK_BACKSPACE = 8,
    SDLK_TAB = 9,
    SDLK_RETURN = 13,
    SDLK_ESCAPE = 27,
    SDLK_LEFT = 1073741904,
    SDLK_RIGHT = 1073741903,
    SDLK_UP = 1073741906,
    SDLK_DOWN = 1073741905,
    SDLK_KP_ENTER = 1073741912,
    SDLK_F7 = 1073741888,
    SDLK_F11 = 1073741892,
    KMOD_ALT = 0x0300,
    KMOD_CTRL = 0x00c0,
    SDL_GL_RED_SIZE = 0,
    SDL_GL_GREEN_SIZE = 1,
    SDL_GL_BLUE_SIZE = 2,
    SDL_GL_ALPHA_SIZE = 3,
    SDL_GL_BUFFER_SIZE = 4,
    SDL_GL_DOUBLEBUFFER = 5,
    SDL_GL_DEPTH_SIZE = 6,
    SDL_GL_CONTEXT_MAJOR_VERSION = 17,
    SDL_GL_CONTEXT_MINOR_VERSION = 18,
    SDL_GL_CONTEXT_PROFILE_MASK = 21,
    SDL_GL_CONTEXT_PROFILE_ES = 0x0004
};
static int sdlEventKeySym(const SDL_Event&) { return 0; }
static int sdlEventKeyMod(const SDL_Event&) { return 0; }
#else
static int sdlEventKeySym(const SDL_Event &ev) { return ev.key.keysym.sym; }
static int sdlEventKeyMod(const SDL_Event &ev) { return ev.key.keysym.mod; }
#endif

enum : EGLint {
    EGL_FALSE_ = 0,
    EGL_TRUE_ = 1,
    EGL_NONE_ = 0x3038,
    EGL_CONTEXT_CLIENT_VERSION_ = 0x3098,
    EGL_OPENGL_ES_API_ = 0x30A0,
    EGL_SURFACE_TYPE_ = 0x3033,
    EGL_WINDOW_BIT_ = 0x0004,
    EGL_RENDERABLE_TYPE_ = 0x3040,
    EGL_OPENGL_ES_BIT_ = 0x0001,
    EGL_RED_SIZE_ = 0x3024,
    EGL_GREEN_SIZE_ = 0x3023,
    EGL_BLUE_SIZE_ = 0x3022,
    EGL_ALPHA_SIZE_ = 0x3021,
    EGL_DEPTH_SIZE_ = 0x3025,
    EGL_STENCIL_SIZE_ = 0x3026,
    EGL_PLATFORM_X11_EXT_ = 0x31D5,
    EGL_PLATFORM_WAYLAND_EXT_ = 0x31D8,
    EGL_PLATFORM_XCB_EXT_ = 0x31DC,
};

enum : uint32_t {
    G1VK_NATIVE_WINDOW_MAGIC_ = 0x314B5657u,
    G1VK_NATIVE_PLATFORM_XCB_ = 1u,
    G1VK_NATIVE_PLATFORM_WAYLAND_ = 2u,
    G1VK_NATIVE_PLATFORM_XLIB_ = 3u,
    G1VK_NATIVE_PLATFORM_ANDROID_ = 4u,
    G1VK_NATIVE_PLATFORM_VULKAN_SURFACE_PROVIDER_ = 5u,
    G1VK_VULKAN_SURFACE_PROVIDER_MAGIC_ = 0x31535647u,
};

struct G1vkVulkanSurfaceProvider {
    uint32_t magic = G1VK_VULKAN_SURFACE_PROVIDER_MAGIC_;
    uint32_t struct_size = sizeof(G1vkVulkanSurfaceProvider);
    void *userdata = nullptr;
    uint32_t (*get_instance_extensions)(void *userdata, uint32_t *count, const char **names) = nullptr;
    uint32_t (*create_surface)(void *userdata, void *vk_instance, uint64_t *vk_surface) = nullptr;
};

struct G1vkNativeWindowDescriptor {
    uint32_t magic = G1VK_NATIVE_WINDOW_MAGIC_;
    uint32_t struct_size = sizeof(G1vkNativeWindowDescriptor);
    uint32_t platform = 0;
    uint32_t width = 320;
    uint32_t height = 240;
    void *display = nullptr;
    void *surface = nullptr;
    uintptr_t window = 0;
};

template <class T>
static T sym(void *lib, const char *name) {
    return reinterpret_cast<T>(dlsym(lib, name));
}

static float rf(uint32_t v) {
    float f;
    std::memcpy(&f, &v, sizeof(f));
    return f;
}

static std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    return s;
}


static bool ansiEnabled() {
    return isatty(STDERR_FILENO) && std::getenv("NO_COLOR") == nullptr;
}

static std::string ansi(const char *code) {
    return ansiEnabled() ? std::string("\033[") + code + "m" : std::string();
}

static bool containsNoCase(const std::string &haystack, const std::string &needle) {
    return lower(haystack).find(lower(needle)) != std::string::npos;
}

static const void *armPtr(Runtime &r, uint32_t p, size_t min_size = 1) {
    if (!p) return nullptr;
    if (!r.mem().isMapped(p, (uint32_t)std::max<size_t>(1, min_size))) return reinterpret_cast<const void*>((uintptr_t)p);
    return r.mem().ptr(p, (uint32_t)std::max<size_t>(1, min_size));
}

static std::string exeDir() {
#if defined(__linux__)
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = 0;
        char *slash = std::strrchr(buf, '/');
        if (slash) { *slash = 0; return std::string(buf); }
    }
#endif
    return ".";
}

static std::vector<std::string> libraryCandidates(const char *basename) {
    std::string dir = exeDir();
    std::vector<std::string> out;
    out.push_back(dir + "/../third_party/build/lib/" + basename);
    out.push_back(dir + "/third_party/build/lib/" + basename);
    out.push_back(std::string("./third_party/build/lib/") + basename);
    out.push_back(std::string("third_party/build/lib/") + basename);
    out.push_back(basename);
    return out;
}


static std::vector<std::string> systemLibraryCandidates(const char *basename) {
    /* Used by --gles-backend mesa.  Do not probe the bundled third_party EGL/GLES
     * directory first: when libEGL.so is gles1vk, forced-Mesa mode would still
     * create a gles1vk context.  Absolute system paths bypass that local bundle
     * where possible; the bare SONAME remains a last-resort fallback for unusual
     * distro layouts.
     */
    std::vector<std::string> out;
    out.push_back(std::string("/usr/lib/x86_64-linux-gnu/") + basename);
    out.push_back(std::string("/usr/lib/aarch64-linux-gnu/") + basename);
    out.push_back(std::string("/usr/lib/arm-linux-gnueabihf/") + basename);
    out.push_back(std::string("/usr/lib64/") + basename);
    out.push_back(std::string("/usr/lib/") + basename);
    out.push_back(std::string("/lib/x86_64-linux-gnu/") + basename);
    out.push_back(std::string("/lib/aarch64-linux-gnu/") + basename);
    out.push_back(std::string("/lib/arm-linux-gnueabihf/") + basename);
    out.push_back(std::string("/lib64/") + basename);
    out.push_back(std::string("/lib/") + basename);
    out.push_back(basename);
    return out;
}

static void *dlopenCandidates(const std::vector<std::string> &names) {
    for (const auto &n : names) {
        void *h = dlopen(n.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (h) return h;
    }
    return nullptr;
}

static std::string loadedPathForSymbol(void *handle, const char *symbol_name) {
    if (!handle || !symbol_name) return std::string();
    void *symbol = dlsym(handle, symbol_name);
    Dl_info info{};
    if (symbol && dladdr(symbol, &info) && info.dli_fname) return info.dli_fname;
    return std::string();
}

static std::string loadedPathForAddress(void *symbol) {
    Dl_info info{};
    if (symbol && dladdr(symbol, &info) && info.dli_fname) return info.dli_fname;
    return std::string();
}

static bool isAbsolutePath(const std::string &path) {
    return !path.empty() && path[0] == '/';
}

class GlesStub {
public:
    static void registerAll(Runtime &rt) {
        rt.registerHostcall("eglGetDisplay", [](Runtime&){ return 1u; });
        rt.registerHostcall("eglInitialize", [](Runtime&r){ if(r.r(1))r.mem().write32(r.r(1),1); if(r.r(2))r.mem().write32(r.r(2),4); return 1u; });
        rt.registerHostcall("eglGetConfigs", [](Runtime&r){ if(r.r(3))r.mem().write32(r.r(3),1); return 1u; });
        rt.registerHostcall("eglChooseConfig", [](Runtime&r){ if(r.r(2))r.mem().write32(r.r(2),1); if(r.stackArg(0))r.mem().write32(r.stackArg(0),1); return 1u; });
        for (auto name: {"eglCreateContext","eglCreateWindowSurface"}) rt.registerHostcall(name, [](Runtime&){ return 1u; });
        for (auto name: {"eglMakeCurrent","eglDestroyContext","eglDestroySurface","eglTerminate"}) rt.registerHostcall(name, [](Runtime&){ return 1u; });
        rt.registerHostcall("OS_CreateWindow", [](Runtime&){ return 1u; });
        rt.registerHostcall("eglSwapBuffers", [](Runtime&r){ r.presentFrame(); return 1u; });
        for (auto name: {"glAlphaFunc","glBindTexture","glBlendFunc","glClear","glClearColor","glColorPointer","glCompressedTexImage2D","glDeleteTextures","glDisable","glDisableClientState","glDrawArrays","glEnable","glEnableClientState","glFrustumx","glLoadIdentity","glMatrixMode","glOrthox","glRotatef","glScalef","glShadeModel","glTexCoordPointer","glTexEnvf","glTexEnvfv","glTexImage2D","glTexParameteri","glTextureDither","glTranslatef","glVertexPointer","glViewport"}) rt.registerHostcall(name, [](Runtime&){ return 0u; });
        rt.registerHostcall("glGenTextures", [](Runtime&r){ uint32_t n=r.r(0), p=r.r(1); for(uint32_t i=0;i<n;i++) r.mem().write32(p+i*4, i+1); return 0u; });
    }
};

enum class ScaleMode { KeepAspect = 0, Integer = 1, Stretch = 2 };

static ScaleMode parseScaleMode(const std::string &mode, bool *ok = nullptr) {
    std::string m = lower(mode);
    if (m == "keep-aspect" || m == "aspect" || m == "letterbox" || m == "default") { if (ok) *ok = true; return ScaleMode::KeepAspect; }
    if (m == "integer" || m == "integer-scale" || m == "pixel-perfect") { if (ok) *ok = true; return ScaleMode::Integer; }
    if (m == "stretch" || m == "fill") { if (ok) *ok = true; return ScaleMode::Stretch; }
    if (ok) *ok = false;
    return ScaleMode::KeepAspect;
}

static const char *scaleModeName(ScaleMode m) {
    switch (m) {
        case ScaleMode::Integer: return "integer";
        case ScaleMode::Stretch: return "stretch";
        case ScaleMode::KeepAspect:
        default: return "keep-aspect";
    }
}

class Sdl2Gles1 {
public:
    static Sdl2Gles1 &instance() {
        static Sdl2Gles1 g;
        return g;
    }

    struct GuestSdl12Event {
        uint8_t bytes[64]{};
    };

    static uint16_t clampU16Coord(int v, int maxv) {
        if (v < 0) v = 0;
        if (v > maxv) v = maxv;
        return (uint16_t)v;
    }

    bool load(bool verbose, bool force_mesa_provider = false) {
        /* The Qt frontend keeps this backend in-process across run/stop cycles.
         * Keep provider selection explicit: Mesa must never inherit bundled
         * gles1vk through SDL_GL, while the bundled gles1vk path must retain the
         * descriptor ABI that the standalone SDL2 executable already uses.
         */
        if (load_attempted_ && available_ && force_mesa_provider_ == force_mesa_provider) return true;
        if (load_attempted_ && force_mesa_provider_ != force_mesa_provider) {
            terminate(true);
            if (gles_) { dlclose(gles_); gles_ = nullptr; }
            if (egl_) { dlclose(egl_); egl_ = nullptr; }
            gl_loaded_ = false;
            logged_gl_provider_ = false;
            egl_loaded_ = false;
            egl_ready_ = false;
            available_ = false;
            using_gles1vk_ = false;
            egl_provider_path_.clear();
            gles_provider_path_.clear();
        }
        load_attempted_ = true;
        force_mesa_provider_ = force_mesa_provider;
        if (!sdl2_) {
            sdl2_ = dlopenCandidates(libraryCandidates("libSDL2-2.0.so.0"));
            if (!sdl2_) sdl2_ = dlopenCandidates(libraryCandidates("libSDL2.so"));
            if (!sdl2_) {
                if (verbose) std::cerr << "gles: SDL2/EGL backend unavailable: could not load libSDL2\n";
                return false;
            }
            SDL_InitSubSystem = sym<decltype(SDL_InitSubSystem)>(sdl2_, "SDL_InitSubSystem");
            SDL_QuitSubSystem = sym<decltype(SDL_QuitSubSystem)>(sdl2_, "SDL_QuitSubSystem");
            SDL_SetHint = sym<decltype(SDL_SetHint)>(sdl2_, "SDL_SetHint");
            SDL_CreateWindow = sym<decltype(SDL_CreateWindow)>(sdl2_, "SDL_CreateWindow");
            SDL_CreateWindowFrom = sym<decltype(SDL_CreateWindowFrom)>(sdl2_, "SDL_CreateWindowFrom");
            SDL_DestroyWindow = sym<decltype(SDL_DestroyWindow)>(sdl2_, "SDL_DestroyWindow");
            SDL_SetWindowFullscreen = sym<decltype(SDL_SetWindowFullscreen)>(sdl2_, "SDL_SetWindowFullscreen");
            SDL_GetWindowFlags = sym<decltype(SDL_GetWindowFlags)>(sdl2_, "SDL_GetWindowFlags");
            SDL_SetWindowMinimumSize = sym<decltype(SDL_SetWindowMinimumSize)>(sdl2_, "SDL_SetWindowMinimumSize");
            SDL_SetWindowResizable = sym<decltype(SDL_SetWindowResizable)>(sdl2_, "SDL_SetWindowResizable");
            SDL_GetWindowSize = sym<decltype(SDL_GetWindowSize)>(sdl2_, "SDL_GetWindowSize");
            SDL_GL_SetAttribute = sym<decltype(SDL_GL_SetAttribute)>(sdl2_, "SDL_GL_SetAttribute");
            SDL_GL_LoadLibrary = sym<decltype(SDL_GL_LoadLibrary)>(sdl2_, "SDL_GL_LoadLibrary");
#if defined(CAANOO_HAVE_SDL2_HEADERS)
            SDL_GetWindowWMInfo = sym<decltype(SDL_GetWindowWMInfo)>(sdl2_, "SDL_GetWindowWMInfo");
#endif
            SDL_GL_CreateContext = sym<decltype(SDL_GL_CreateContext)>(sdl2_, "SDL_GL_CreateContext");
            SDL_GL_DeleteContext = sym<decltype(SDL_GL_DeleteContext)>(sdl2_, "SDL_GL_DeleteContext");
            SDL_GL_MakeCurrent = sym<decltype(SDL_GL_MakeCurrent)>(sdl2_, "SDL_GL_MakeCurrent");
            SDL_GL_SwapWindow = sym<decltype(SDL_GL_SwapWindow)>(sdl2_, "SDL_GL_SwapWindow");
            SDL_GL_SetSwapInterval = sym<decltype(SDL_GL_SetSwapInterval)>(sdl2_, "SDL_GL_SetSwapInterval");
            SDL_GL_GetProcAddress = sym<decltype(SDL_GL_GetProcAddress)>(sdl2_, "SDL_GL_GetProcAddress");
            SDL_GL_GetDrawableSize = sym<decltype(SDL_GL_GetDrawableSize)>(sdl2_, "SDL_GL_GetDrawableSize");
            SDL_PollEvent = sym<decltype(SDL_PollEvent)>(sdl2_, "SDL_PollEvent");
            SDL_PumpEvents_p = sym<decltype(SDL_PumpEvents_p)>(sdl2_, "SDL_PumpEvents");
            SDL_GetError = sym<decltype(SDL_GetError)>(sdl2_, "SDL_GetError");
            SDL_GetCurrentVideoDriver = sym<decltype(SDL_GetCurrentVideoDriver)>(sdl2_, "SDL_GetCurrentVideoDriver");
            SDL_Vulkan_LoadLibrary = sym<decltype(SDL_Vulkan_LoadLibrary)>(sdl2_, "SDL_Vulkan_LoadLibrary");
            SDL_Vulkan_GetInstanceExtensions = sym<decltype(SDL_Vulkan_GetInstanceExtensions)>(sdl2_, "SDL_Vulkan_GetInstanceExtensions");
            SDL_Vulkan_CreateSurface = sym<decltype(SDL_Vulkan_CreateSurface)>(sdl2_, "SDL_Vulkan_CreateSurface");
            SDL_Vulkan_GetDrawableSize = sym<decltype(SDL_Vulkan_GetDrawableSize)>(sdl2_, "SDL_Vulkan_GetDrawableSize");
            if (!SDL_InitSubSystem || !SDL_CreateWindow || !SDL_PollEvent) {
                if (verbose) std::cerr << "gles: SDL2/EGL backend unavailable: SDL2 symbol set incomplete\n";
                return false;
            }
        }
        if (force_mesa_provider_) {
            egl_ = dlopenCandidates(systemLibraryCandidates("libEGL.so.1"));
            if (!egl_) egl_ = dlopenCandidates(systemLibraryCandidates("libEGL.so"));
            gles_ = dlopenCandidates(systemLibraryCandidates("libGLESv1_CM.so.1"));
            if (!gles_) gles_ = dlopenCandidates(systemLibraryCandidates("libGLESv1_CM.so"));
        } else {
            egl_ = dlopenCandidates(libraryCandidates("libEGL.so.1"));
            if (!egl_) egl_ = dlopenCandidates(libraryCandidates("libEGL.so"));
            gles_ = dlopenCandidates(libraryCandidates("libGLESv1_CM.so.1"));
            if (!gles_) gles_ = dlopenCandidates(libraryCandidates("libGLESv1_CM.so"));
        }
        if (!egl_ || !gles_) {
            if (verbose) std::cerr << "gles: SDL2/EGL backend unavailable: could not load EGL/GLESv1 provider\n";
            available_ = false;
            return false;
        }
        loadEglSymbols();
        detectGlesProvider();
        available_ = true;
        if (using_gles1vk_) {
            std::cerr << ansi("32") << "gles: using gles1vk EGL/GLESv1 backend over Vulkan" << ansi("0")
                      << (egl_provider_path_.empty() ? "" : (std::string(" (EGL ") + egl_provider_path_ + ")"))
                      << (gles_provider_path_.empty() ? "" : (std::string(" (GLES ") + gles_provider_path_ + ")"))
                      << "\n";
        } else {
            std::cerr << ansi("32") << "gles: using host Mesa/system EGL/GLESv1 backend" << ansi("0")
                      << (egl_provider_path_.empty() ? "" : (std::string(" (EGL ") + egl_provider_path_ + ")"))
                      << (gles_provider_path_.empty() ? "" : (std::string(" (GLES ") + gles_provider_path_ + ")"))
                      << "\n";
        }
        if (verbose) std::cerr << "gles: using SDL2-created host GLESv1/EGL window backend\n";
        return true;
    }

    void configureWindowMode(const std::string &mode, bool verbose) {
        std::string m = lower(mode);
        force_headless_ = (m == "pbuffer" || m == "offscreen" || m == "headless");
        if (force_headless_ && verbose) std::cerr << "gles: --gles-window pbuffer requested; SDL2 backend needs a window, falling back to compatibility stubs if selected.\n";
        if (m == "fullscreen" || m == "full-screen" || m == "desktop-fullscreen") window_fullscreen_ = true;
        if (m != "auto" && m != "window" && m != "visible" && m != "sdl2" &&
            m != "fullscreen" && m != "full-screen" && m != "desktop-fullscreen" &&
            !m.empty() && !force_headless_ && verbose) {
            std::cerr << "gles: unknown --gles-window value '" << mode << "'; using SDL2 window.\n";
        }
    }

    void configureOptions(const RuntimeOptions &opt, bool verbose) {
        window_resizable_ = opt.window_resizable;
        window_fullscreen_ = opt.window_fullscreen;
        embedded_window_handle_ = opt.sdl_embed_window;
        embedded_window_width_ = opt.sdl_embed_width > 0 ? opt.sdl_embed_width : 320;
        embedded_window_height_ = opt.sdl_embed_height > 0 ? opt.sdl_embed_height : 240;
        bool scale_ok = false;
        scale_mode_ = parseScaleMode(opt.scale_mode, &scale_ok);
        if (!scale_ok && verbose) std::cerr << "gles: unknown --scale-mode value '" << opt.scale_mode << "'; using keep-aspect.\n";
        release_coord_scale_ = std::max(1, opt.pointer_coord_scale);
        if (verbose && release_coord_scale_ != 1)
            std::cerr << "input: scaling touch-release coordinates by " << release_coord_scale_
                      << "x (--pointer-scale " << release_coord_scale_ << ")\n";
        configureWindowMode(opt.gles_window, verbose);
    }

    bool ensureVideo() {
        if (video_ready_) return true;
        if (force_headless_) return false;
        if (SDL_SetHint) {
            SDL_SetHint("SDL_VIDEO_X11_FORCE_EGL", "1");
            SDL_SetHint("SDL_VIDEO_WAYLAND_PREFER_LIBDECOR", "1");
        }
        /* gles1vk cannot infer width/height from raw SDL2 X11/XCB/Wayland
         * native handles.  Tell its EGL shim the Caanoo window size before
         * SDL_GL_CreateContext() creates the EGL window surface.
         */
        setenv("G1VK_DEFAULT_WINDOW_WIDTH", "320", 0);
        setenv("G1VK_DEFAULT_WINDOW_HEIGHT", "240", 0);
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
            std::cerr << "gles: SDL_InitSubSystem(VIDEO) failed: " << error() << "\n";
            return false;
        }
        video_ready_ = true;
        return true;
    }

    bool sdlVulkanApiAvailable() const {
        return SDL_Vulkan_LoadLibrary && SDL_Vulkan_GetInstanceExtensions && SDL_Vulkan_CreateSurface;
    }

    bool prepareSdlVulkanProvider(bool verbose) {
        if (!using_gles1vk_ || !sdlVulkanApiAvailable()) return false;
        if (sdl_vulkan_ready_) return true;
        if (SDL_Vulkan_LoadLibrary(nullptr) != 0) {
            if (verbose) std::cerr << "gles: SDL Vulkan surface provider unavailable: " << error() << "\n";
            return false;
        }
        sdl_vulkan_ready_ = true;
        return true;
    }

    void populateSdlVulkanProvider() {
        vulkan_surface_provider_ = G1vkVulkanSurfaceProvider{};
        vulkan_surface_provider_.userdata = this;
        vulkan_surface_provider_.get_instance_extensions = &Sdl2Gles1::sdlVulkanGetInstanceExtensions;
        vulkan_surface_provider_.create_surface = &Sdl2Gles1::sdlVulkanCreateSurface;
    }

    static uint32_t sdlVulkanGetInstanceExtensions(void *userdata, uint32_t *count, const char **names) {
        auto *self = static_cast<Sdl2Gles1*>(userdata);
        if (!self || !count || !self->window_ || !self->SDL_Vulkan_GetInstanceExtensions) return 0u;
        unsigned int sdl_count = *count;
        if (!self->SDL_Vulkan_GetInstanceExtensions(self->window_, &sdl_count, names)) {
            std::cerr << "gles: SDL_Vulkan_GetInstanceExtensions failed: " << self->error() << "\n";
            return 0u;
        }
        *count = (uint32_t)sdl_count;
        return 1u;
    }

    static uint32_t sdlVulkanCreateSurface(void *userdata, void *vk_instance, uint64_t *vk_surface) {
        auto *self = static_cast<Sdl2Gles1*>(userdata);
        if (!self || !vk_instance || !vk_surface || !self->window_ || !self->SDL_Vulkan_CreateSurface) return 0u;
        uint64_t surface = 0u;
        if (!self->SDL_Vulkan_CreateSurface(self->window_, vk_instance, &surface)) {
            std::cerr << "gles: SDL_Vulkan_CreateSurface failed: " << self->error() << "\n";
            return 0u;
        }
        *vk_surface = surface;
        return surface != 0u ? 1u : 0u;
    }

    bool ensureWindow(bool opengl_window) {
        bool want_vulkan_window = false;
        if (!opengl_window && using_gles1vk_ && sdlVulkanApiAvailable()) {
            if (!ensureVideo()) return false;
            want_vulkan_window = prepareSdlVulkanProvider(true);
        }
        if (window_ && window_opengl_ == opengl_window && window_vulkan_ == want_vulkan_window) return true;
        if (window_) {
            if (SDL_DestroyWindow) SDL_DestroyWindow(window_);
            window_ = nullptr;
            window_embedded_ = false;
            window_vulkan_ = false;
        }
        window_failed_ = false;
        if (!ensureVideo()) return false;

        if (embedded_window_handle_) {
            if (!SDL_CreateWindowFrom) {
                window_failed_ = true;
                std::cerr << "gles: SDL_CreateWindowFrom unavailable; cannot embed into Qt/native window\n";
                return false;
            }
            if (SDL_SetHint) {
                SDL_SetHint("SDL_VIDEO_FOREIGN_WINDOW_OPENGL", opengl_window ? "1" : "0");
                SDL_SetHint("SDL_VIDEO_FOREIGN_WINDOW_VULKAN", want_vulkan_window ? "1" : "0");
            }
            window_ = SDL_CreateWindowFrom(reinterpret_cast<const void*>((uintptr_t)embedded_window_handle_));
            if (!window_ && want_vulkan_window) {
                std::cerr << "gles: SDL_CreateWindowFrom Vulkan wrapping failed: " << error()
                          << "; retrying raw native-window descriptor path\n";
                if (SDL_SetHint) SDL_SetHint("SDL_VIDEO_FOREIGN_WINDOW_VULKAN", "0");
                want_vulkan_window = false;
                window_ = SDL_CreateWindowFrom(reinterpret_cast<const void*>((uintptr_t)embedded_window_handle_));
            }
            if (!window_) {
                window_failed_ = true;
                std::cerr << "gles: SDL_CreateWindowFrom(0x" << std::hex << embedded_window_handle_ << std::dec
                          << ") failed: " << error() << "\n";
                return false;
            }
            window_embedded_ = true;
            window_opengl_ = opengl_window;
            window_vulkan_ = want_vulkan_window;
            updatePresentConfig();
            std::cerr << "video: scale mode = " << scaleModeName(scale_mode_) << " (F7 cycles keep-aspect/integer/stretch)\n";
            const char *driver = SDL_GetCurrentVideoDriver ? SDL_GetCurrentVideoDriver() : nullptr;
            std::cerr << "gles: embedded SDL2 renderer into native window 0x" << std::hex << embedded_window_handle_ << std::dec
                      << " size=" << embedded_window_width_ << "x" << embedded_window_height_
                      << (driver ? std::string(" via ") + driver : std::string())
                      << (opengl_window ? " using SDL_GL" : " using native EGL") << "\n";
            return true;
        }

        uint32_t flags = SDL_WINDOW_SHOWN;
        if (opengl_window) flags |= SDL_WINDOW_OPENGL;
        if (want_vulkan_window) flags |= SDL_WINDOW_VULKAN;
        if (window_resizable_) flags |= SDL_WINDOW_RESIZABLE;
        if (window_fullscreen_) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
        window_ = SDL_CreateWindow("Caanoo SDL2 GLESv1", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  320, 240, flags);
        if (!window_ && want_vulkan_window) {
            std::cerr << "gles: SDL_CreateWindow Vulkan path failed: " << error()
                      << "; retrying raw native-window descriptor path\n";
            want_vulkan_window = false;
            flags &= ~SDL_WINDOW_VULKAN;
            window_ = SDL_CreateWindow("Caanoo SDL2 GLESv1", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                      320, 240, flags);
        }
        if (!window_) {
            window_failed_ = true;
            std::cerr << "gles: SDL_CreateWindow failed: " << error() << "\n";
            return false;
        }
        window_embedded_ = false;
        window_opengl_ = opengl_window;
        window_vulkan_ = want_vulkan_window;
        if (SDL_SetWindowMinimumSize) SDL_SetWindowMinimumSize(window_, 320, 240);
        if (SDL_SetWindowResizable) SDL_SetWindowResizable(window_, window_resizable_ ? SDL_TRUE : SDL_FALSE);
        if (window_fullscreen_ && SDL_SetWindowFullscreen) SDL_SetWindowFullscreen(window_, SDL_WINDOW_FULLSCREEN_DESKTOP);
        updatePresentConfig();
        std::cerr << "video: scale mode = " << scaleModeName(scale_mode_) << " (F7 cycles keep-aspect/integer/stretch)\n";
        const char *driver = SDL_GetCurrentVideoDriver ? SDL_GetCurrentVideoDriver() : nullptr;
        std::cerr << "gles: created SDL2 host window 320x240" << (driver ? std::string(" via ") + driver : std::string())
                  << (opengl_window ? " using SDL_GL" : " using native EGL") << "\n";
        return true;
    }

    bool ensureContext() {
        if (manual_egl_active_ || context_) return true;
        if (using_gles1vk_) {
            /* gles1vk owns EGL/GLES/Vulkan directly from the native SDL2 window.
             * Do not request SDL_WINDOW_OPENGL here: that path couples the window
             * to SDL's GL/EGL setup and breaks Android/plain-native-window use.
             */
            if (ensureManualEglContext()) return true;
            std::cerr << "gles: direct gles1vk EGL context creation failed\n";
            return false;
        }

        /* Mesa/system GLES is different: SDL2 already knows the correct native
         * window/EGL/GLX details for X11 and Wayland.  Passing the gles1vk native
         * descriptor to Mesa's eglCreateWindowSurface is invalid and caused the
         * forced-Mesa black/no-output regression.  Use SDL_GL only for this
         * non-gles1vk provider path.
         */
        if (ensureSdlGlContext()) return true;
        std::cerr << "gles: host Mesa/system SDL_GL GLESv1 context creation failed\n";
        return false;
    }

    bool ensureSdlGlContext() {
        if (context_) return true;
        if (!SDL_GL_SetAttribute || !SDL_GL_CreateContext || !SDL_GL_MakeCurrent || !SDL_GL_SwapWindow || !SDL_GL_GetProcAddress) {
            std::cerr << "gles: SDL_GL fallback unavailable: SDL2 GL symbol set incomplete\n";
            return false;
        }

        const bool force_system_provider = force_mesa_provider_ && !using_gles1vk_;
        std::string old_gl_driver;
        std::string old_egl_driver;
        const char *old_gl_env = std::getenv("SDL_VIDEO_GL_DRIVER");
        const char *old_egl_env = std::getenv("SDL_VIDEO_EGL_DRIVER");
        if (old_gl_env) old_gl_driver = old_gl_env;
        if (old_egl_env) old_egl_driver = old_egl_env;
        auto restoreSdlGlDriverEnv = [&]() {
            if (!force_system_provider) return;
            if (old_gl_env) setenv("SDL_VIDEO_GL_DRIVER", old_gl_driver.c_str(), 1); else unsetenv("SDL_VIDEO_GL_DRIVER");
            if (old_egl_env) setenv("SDL_VIDEO_EGL_DRIVER", old_egl_driver.c_str(), 1); else unsetenv("SDL_VIDEO_EGL_DRIVER");
        };

        if (force_system_provider) {
            /* SDL_GL_LoadLibrary(nullptr) consults SDL's default SONAMEs.  On
             * glibc that search still includes the exec-time LD_LIBRARY_PATH,
             * so a Qt launch with third_party/build/lib first can silently load
             * bundled gles1vk even though --gles-backend mesa was selected.
             * Force SDL's EGL and GLES loaders to the already-selected absolute
             * system libraries before any GL-capable window/context is created.
             */
            if (isAbsolutePath(gles_provider_path_)) setenv("SDL_VIDEO_GL_DRIVER", gles_provider_path_.c_str(), 1);
            if (isAbsolutePath(egl_provider_path_)) setenv("SDL_VIDEO_EGL_DRIVER", egl_provider_path_.c_str(), 1);
        }

        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 1);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 5);
        SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 6);
        SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 5);
        SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);

        if (!ensureVideo()) { restoreSdlGlDriverEnv(); return false; }

        int load_rc = 0;
        if (SDL_GL_LoadLibrary) {
            const char *egl_path = (force_system_provider && isAbsolutePath(egl_provider_path_)) ? egl_provider_path_.c_str() : nullptr;
            load_rc = SDL_GL_LoadLibrary(egl_path);
        }
        if (load_rc != 0) {
            std::cerr << "gles: SDL_GL_LoadLibrary failed"
                      << ((force_system_provider && isAbsolutePath(egl_provider_path_)) ? (std::string(" for ") + egl_provider_path_) : std::string())
                      << ": " << error() << "\n";
            restoreSdlGlDriverEnv();
            return false;
        }

        if (!ensureWindow(true)) { restoreSdlGlDriverEnv(); return false; }
        context_ = SDL_GL_CreateContext(window_);
        if (!context_) {
            std::cerr << "gles: SDL_GL_CreateContext(GLESv1) failed: " << error() << "\n";
            restoreSdlGlDriverEnv();
            return false;
        }
        if (SDL_GL_MakeCurrent(window_, context_) != 0) {
            std::cerr << "gles: SDL_GL_MakeCurrent failed: " << error() << "\n";
            if (SDL_GL_DeleteContext) {
                SDL_GL_DeleteContext(context_);
                context_ = nullptr;
            }
            restoreSdlGlDriverEnv();
            return false;
        }
        if (SDL_GL_SetSwapInterval) SDL_GL_SetSwapInterval(1);
        gl_loaded_ = false;
        logged_gl_provider_ = false;
        loadGlSymbols();
        updatePresentConfig();
        restoreGuestViewport();

        restoreSdlGlDriverEnv();
        return true;
    }

    bool loadEglSymbols() {
        if (egl_loaded_) return egl_ready_;
        egl_loaded_ = true;
        if (!egl_) return false;
        eglGetDisplay = sym<decltype(eglGetDisplay)>(egl_, "eglGetDisplay");
        eglGetPlatformDisplayEXT = sym<decltype(eglGetPlatformDisplayEXT)>(egl_, "eglGetPlatformDisplayEXT");
        eglInitialize = sym<decltype(eglInitialize)>(egl_, "eglInitialize");
        eglBindAPI = sym<decltype(eglBindAPI)>(egl_, "eglBindAPI");
        eglChooseConfig = sym<decltype(eglChooseConfig)>(egl_, "eglChooseConfig");
        eglCreateWindowSurface = sym<decltype(eglCreateWindowSurface)>(egl_, "eglCreateWindowSurface");
        eglCreatePlatformWindowSurfaceEXT = sym<decltype(eglCreatePlatformWindowSurfaceEXT)>(egl_, "eglCreatePlatformWindowSurfaceEXT");
        eglCreateContext = sym<decltype(eglCreateContext)>(egl_, "eglCreateContext");
        eglMakeCurrent = sym<decltype(eglMakeCurrent)>(egl_, "eglMakeCurrent");
        eglSwapBuffers = sym<decltype(eglSwapBuffers)>(egl_, "eglSwapBuffers");
        eglSwapInterval = sym<decltype(eglSwapInterval)>(egl_, "eglSwapInterval");
        eglDestroyContext = sym<decltype(eglDestroyContext)>(egl_, "eglDestroyContext");
        eglDestroySurface = sym<decltype(eglDestroySurface)>(egl_, "eglDestroySurface");
        eglTerminate = sym<decltype(eglTerminate)>(egl_, "eglTerminate");
        eglGetProcAddress = sym<decltype(eglGetProcAddress)>(egl_, "eglGetProcAddress");
        egl_ready_ = eglGetDisplay && eglInitialize && eglChooseConfig && eglCreateWindowSurface &&
                     eglCreateContext && eglMakeCurrent && eglSwapBuffers;
        return egl_ready_;
    }

#if defined(CAANOO_HAVE_SDL2_HEADERS)
    bool queryNativeWindow(G1vkNativeWindowDescriptor &native, const char *&platform_name) {
        if (!window_) return false;
        if (using_gles1vk_ && window_vulkan_ && sdlVulkanApiAvailable()) {
            populateSdlVulkanProvider();
            native = G1vkNativeWindowDescriptor{};
            native.platform = G1VK_NATIVE_PLATFORM_VULKAN_SURFACE_PROVIDER_;
            native.display = &vulkan_surface_provider_;
            platform_name = "sdl-vulkan";
            return true;
        }
        if (!SDL_GetWindowWMInfo) return false;
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(window_, &info)) {
            std::cerr << "gles: SDL_GetWindowWMInfo failed: " << error() << "\n";
            return false;
        }
        native = G1vkNativeWindowDescriptor{};
        switch (info.subsystem) {
#if defined(SDL_VIDEO_DRIVER_X11)
            case SDL_SYSWM_X11:
                native.platform = G1VK_NATIVE_PLATFORM_XLIB_;
                native.display = (void*)info.info.x11.display;
                native.window = (uintptr_t)info.info.x11.window;
                platform_name = "x11";
                return native.display && native.window;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
            case SDL_SYSWM_WAYLAND:
                native.platform = G1VK_NATIVE_PLATFORM_WAYLAND_;
                native.display = (void*)info.info.wl.display;
                native.surface = (void*)info.info.wl.surface;
                platform_name = "wayland";
                return native.display && native.surface;
#endif
#if defined(SDL_VIDEO_DRIVER_ANDROID)
            case SDL_SYSWM_ANDROID:
                native.platform = G1VK_NATIVE_PLATFORM_ANDROID_;
                native.surface = (void*)info.info.android.window;
                platform_name = "android";
                return native.surface != nullptr;
#endif
            default:
                std::cerr << "gles: unsupported SDL native window subsystem " << (int)info.subsystem << " for direct gles1vk EGL\n";
                return false;
        }
    }
#endif

    bool ensureManualEglContext() {
#if defined(CAANOO_HAVE_SDL2_HEADERS)
        if (manual_egl_active_) return true;
        if (!loadEglSymbols()) return false;
        /* Keep SDL2 responsible only for portable window creation and input.
         * Do not request SDL_WINDOW_OPENGL here: that couples this path to
         * SDL's EGL/GL setup and regresses plain native windows, Wayland, and
         * Android/ANativeWindow-style use.  gles1vk consumes the native handle
         * via its explicit descriptor below and owns all EGL/GLES/Vulkan state.
         */
        if (!ensureWindow(false)) return false;
        pumpSdlEventsOnly();

        G1vkNativeWindowDescriptor native_desc;
        const char *platform_name = "unknown";
        if (!queryNativeWindow(native_desc, platform_name)) {
            return false;
        }
        if (native_desc.platform == G1VK_NATIVE_PLATFORM_WAYLAND_) setenv("G1VK_NATIVE_PLATFORM", "wayland", 1);
        else if (native_desc.platform == G1VK_NATIVE_PLATFORM_XLIB_) setenv("G1VK_NATIVE_PLATFORM", "x11", 1);
        else if (native_desc.platform == G1VK_NATIVE_PLATFORM_XCB_) setenv("G1VK_NATIVE_PLATFORM", "xcb", 1);
        else if (native_desc.platform == G1VK_NATIVE_PLATFORM_ANDROID_) setenv("G1VK_NATIVE_PLATFORM", "android", 1);
        setenv("G1VK_DEFAULT_WINDOW_WIDTH", "320", 0);
        setenv("G1VK_DEFAULT_WINDOW_HEIGHT", "240", 0);

        host_egl_display_ = eglGetDisplay(nullptr);
        if (!host_egl_display_) {
            std::cerr << "gles: eglGetDisplay/platform failed for " << platform_name << "\n";
            return false;
        }
        if (!eglInitialize(host_egl_display_, nullptr, nullptr)) {
            std::cerr << "gles: eglInitialize failed for direct EGL " << platform_name << "\n";
            host_egl_display_ = nullptr;
            return false;
        }
        if (eglBindAPI) eglBindAPI(EGL_OPENGL_ES_API_);
        const EGLint attrs[] = {
            EGL_SURFACE_TYPE_, EGL_WINDOW_BIT_,
            EGL_RENDERABLE_TYPE_, EGL_OPENGL_ES_BIT_,
            EGL_RED_SIZE_, 5,
            EGL_GREEN_SIZE_, 6,
            EGL_BLUE_SIZE_, 5,
            EGL_ALPHA_SIZE_, 8,
            EGL_DEPTH_SIZE_, 0,
            EGL_STENCIL_SIZE_, 0,
            EGL_NONE_
        };
        EGLint ncfg = 0;
        if (!eglChooseConfig(host_egl_display_, attrs, &host_egl_config_, 1, &ncfg) || ncfg <= 0 || !host_egl_config_) {
            std::cerr << "gles: eglChooseConfig failed for direct EGL " << platform_name << "\n";
            if (eglTerminate) eglTerminate(host_egl_display_);
            host_egl_display_ = nullptr;
            return false;
        }
        host_egl_surface_ = eglCreateWindowSurface(host_egl_display_, host_egl_config_, &native_desc, nullptr);
        if (!host_egl_surface_) {
            std::cerr << "gles: eglCreateWindowSurface failed for direct EGL " << platform_name << "\n";
            if (eglTerminate) eglTerminate(host_egl_display_);
            host_egl_display_ = nullptr;
            return false;
        }
        const EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION_, 1, EGL_NONE_ };
        host_egl_context_ = eglCreateContext(host_egl_display_, host_egl_config_, nullptr, ctx_attrs);
        if (!host_egl_context_) {
            std::cerr << "gles: eglCreateContext failed for direct EGL " << platform_name << "\n";
            if (eglDestroySurface) eglDestroySurface(host_egl_display_, host_egl_surface_);
            if (eglTerminate) eglTerminate(host_egl_display_);
            host_egl_surface_ = nullptr;
            host_egl_display_ = nullptr;
            return false;
        }
        if (!eglMakeCurrent(host_egl_display_, host_egl_surface_, host_egl_surface_, host_egl_context_)) {
            std::cerr << "gles: eglMakeCurrent failed for direct EGL " << platform_name << "\n";
            if (eglDestroyContext) eglDestroyContext(host_egl_display_, host_egl_context_);
            if (eglDestroySurface) eglDestroySurface(host_egl_display_, host_egl_surface_);
            if (eglTerminate) eglTerminate(host_egl_display_);
            host_egl_context_ = nullptr;
            host_egl_surface_ = nullptr;
            host_egl_display_ = nullptr;
            return false;
        }
        if (eglSwapInterval) eglSwapInterval(host_egl_display_, 1);
        manual_egl_active_ = true;
        std::cerr << "gles: direct EGL/GLESv1 context active via SDL2 " << platform_name << " native window\n";
        loadGlSymbols();
        return true;
#else
        return false;
#endif
    }

    uint32_t displayHandle(Runtime &r) { return r.allocHandle(reinterpret_cast<void*>(this), "EGLDisplay"); }
    uint32_t configHandle(Runtime &r) { return r.allocHandle(reinterpret_cast<void*>((uintptr_t)0xcccc0001u), "EGLConfig"); }
    uint32_t surfaceHandle(Runtime &r) {
        void *h = manual_egl_active_ ? host_egl_surface_ : static_cast<void*>(window_);
        return h ? r.allocHandle(h, "EGLSurface") : 0u;
    }
    uint32_t contextHandle(Runtime &r) {
        void *h = manual_egl_active_ ? host_egl_context_ : context_;
        return h ? r.allocHandle(h, "EGLContext") : 0u;
    }

    bool makeCurrent() {
        if (!ensureContext()) return false;
        if (manual_egl_active_) {
            return eglMakeCurrent && eglMakeCurrent(host_egl_display_, host_egl_surface_, host_egl_surface_, host_egl_context_);
        }
        return SDL_GL_MakeCurrent && SDL_GL_MakeCurrent(window_, context_) == 0;
    }

    void markOsWindowRequested() {
        os_window_requested_ = true;
    }

    bool usingLegacyOsWindow() const {
        return os_window_requested_;
    }

    void markGuestSwap() {
        guest_swap_seen_ = true;
        initial_window_commit_done_ = true;
    }

    void markGuestDraw() {
        guest_draw_seen_ = true;
    }

    bool legacyStartupTextureCandidate(GLsizei w, GLsizei h, GLenum format, GLenum type) const {
        constexpr GLenum GL_RGB_ = 0x1907;
        constexpr GLenum GL_RGBA_ = 0x1908;
        constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
        if (!os_window_requested_ || guest_swap_seen_ || guest_draw_seen_ || startup_texture_presented_) return false;
        if (type != GL_UNSIGNED_BYTE_ || (format != GL_RGB_ && format != GL_RGBA_)) return false;
        return (w == 320 && h == 240) || (w == 320 && h == 200);
    }

    void dumpStartupTextureIfRequested(GLsizei w, GLsizei h, GLenum format, GLenum type, const void *pixels, size_t bytes) {
        const char *path = std::getenv("CAANOO_DUMP_STARTUP_TEXTURE");
        if (!path || !*path || !pixels || w <= 0 || h <= 0 || bytes == 0) return;
        constexpr GLenum GL_RGB_ = 0x1907;
        constexpr GLenum GL_RGBA_ = 0x1908;
        constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
        if (type != GL_UNSIGNED_BYTE_ || (format != GL_RGB_ && format != GL_RGBA_)) return;
        const int comps = (format == GL_RGBA_) ? 4 : 3;
        if (bytes < (size_t)w * (size_t)h * (size_t)comps) return;
        std::ofstream out(path, std::ios::binary);
        if (!out) return;
        out << "P6\n" << w << " " << h << "\n255\n";
        const uint8_t *src = static_cast<const uint8_t*>(pixels);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const uint8_t *p = src + ((size_t)y * (size_t)w + (size_t)x) * (size_t)comps;
                out.put((char)p[0]);
                out.put((char)p[1]);
                out.put((char)p[2]);
            }
        }
        std::cerr << "gles: dumped startup texture " << w << "x" << h << " to " << path << "\n";
    }

    void presentStartupTextureIfUseful(Runtime &rt, GLsizei w, GLsizei h, GLenum format, GLenum type, const void *pixels, size_t bytes) {
        if (!legacyStartupTextureCandidate(w, h, format, type)) return;
        dumpStartupTextureIfRequested(w, h, format, type, pixels, bytes);
        if (!makeCurrent()) return;
        loadGlSymbols();
        if (!glEnable || !glMatrixMode || !glLoadIdentity || (!glOrthox && !glOrthof) ||
            !glEnableClientState || !glVertexPointer || !glTexCoordPointer || !glDrawArrays) return;

        constexpr GLenum GL_TEXTURE_2D_ = 0x0DE1;
        constexpr GLenum GL_PROJECTION_ = 0x1701;
        constexpr GLenum GL_MODELVIEW_ = 0x1700;
        constexpr GLenum GL_VERTEX_ARRAY_ = 0x8074;
        constexpr GLenum GL_TEXTURE_COORD_ARRAY_ = 0x8078;
        constexpr GLenum GL_COLOR_ARRAY_ = 0x8076;
        constexpr GLenum GL_NORMAL_ARRAY_ = 0x8075;
        constexpr GLenum GL_TRIANGLE_STRIP_ = 0x0005;
        constexpr GLenum GL_FLOAT_ = 0x1406;
        constexpr GLenum GL_TEXTURE_ENV_ = 0x2300;
        constexpr GLenum GL_TEXTURE_ENV_MODE_ = 0x2200;
        constexpr GLenum GL_REPLACE_ = 0x1E01;
        constexpr GLenum GL_MODULATE_ = 0x2100;
        constexpr GLenum GL_BLEND_ = 0x0BE2;
        constexpr GLenum GL_DEPTH_TEST_ = 0x0B71;
        constexpr GLenum GL_SCISSOR_TEST_ = 0x0C11;
        constexpr GLenum GL_CULL_FACE_ = 0x0B44;
        constexpr GLenum GL_ALPHA_TEST_ = 0x0BC0;

        constexpr GLenum GL_TEXTURE_MIN_FILTER_ = 0x2801;
        constexpr GLenum GL_TEXTURE_MAG_FILTER_ = 0x2800;
        constexpr GLenum GL_NEAREST_ = 0x2600;
        constexpr GLenum GL_TEXTURE_WRAP_S_ = 0x2802;
        constexpr GLenum GL_TEXTURE_WRAP_T_ = 0x2803;
        constexpr GLenum GL_CLAMP_TO_EDGE_ = 0x812F;
        constexpr GLenum GL_UNPACK_ALIGNMENT_ = 0x0CF5;
        if (!glGenTextures || !glBindTexture || !glTexImage2D || !glTexParameteri) return;
        if (!startup_tex_) {
            glGenTextures(1, &startup_tex_);
        }
        glBindTexture(GL_TEXTURE_2D_, startup_tex_);
        glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MIN_FILTER_, GL_NEAREST_);
        glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MAG_FILTER_, GL_NEAREST_);
        glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_S_, GL_CLAMP_TO_EDGE_);
        glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_T_, GL_CLAMP_TO_EDGE_);
        if (glPixelStorei) glPixelStorei(GL_UNPACK_ALIGNMENT_, 1);
        glTexImage2D(GL_TEXTURE_2D_, 0, (GLint)format, w, h, 0, format, type, pixels);
        startup_tex_w_ = w;
        startup_tex_h_ = h;

        const float y1 = (h == 200) ? 200.0f : 240.0f;
        const GLfloat verts[] = { 0.0f, 0.0f, 320.0f, 0.0f, 0.0f, y1, 320.0f, y1 };
        const GLfloat texc[]  = { 0.0f, 0.0f,   1.0f, 0.0f, 0.0f, 1.0f,  1.0f, 1.0f };

        if (glDisable) {
            glDisable(GL_BLEND_);
            glDisable(GL_DEPTH_TEST_);
            glDisable(GL_SCISSOR_TEST_);
            glDisable(GL_CULL_FACE_);
            glDisable(GL_ALPHA_TEST_);
        }
        if (glDisableClientState) {
            glDisableClientState(GL_COLOR_ARRAY_);
            glDisableClientState(GL_NORMAL_ARRAY_);
        }
        if (glColor4f) glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        if (glTexEnvi) glTexEnvi(GL_TEXTURE_ENV_, GL_TEXTURE_ENV_MODE_, GL_REPLACE_);
        else if (glTexEnvf) glTexEnvf(GL_TEXTURE_ENV_, GL_TEXTURE_ENV_MODE_, (GLfloat)GL_REPLACE_);
        applyLogicalViewportForBlit();
        glEnable(GL_TEXTURE_2D_);
        glMatrixMode(GL_PROJECTION_);
        if (glPushMatrix) glPushMatrix();
        glLoadIdentity();
        if (glOrthox) glOrthox(0, 320 << 16, 240 << 16, 0, -(1 << 16), 1 << 16);
        else if (glOrthof) glOrthof(0.0f, 320.0f, 240.0f, 0.0f, -1.0f, 1.0f);
        glMatrixMode(GL_MODELVIEW_);
        if (glPushMatrix) glPushMatrix();
        glLoadIdentity();
        glEnableClientState(GL_VERTEX_ARRAY_);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY_);
        glVertexPointer(2, GL_FLOAT_, 0, verts);
        glTexCoordPointer(2, GL_FLOAT_, 0, texc);
        glDrawArrays(GL_TRIANGLE_STRIP_, 0, 4);
        if (glDisableClientState) {
            glDisableClientState(GL_TEXTURE_COORD_ARRAY_);
            glDisableClientState(GL_VERTEX_ARRAY_);
        }
        if (glPopMatrix) glPopMatrix();
        glMatrixMode(GL_PROJECTION_);
        if (glPopMatrix) glPopMatrix();
        glMatrixMode(GL_MODELVIEW_);
        if (glTexEnvi) glTexEnvi(GL_TEXTURE_ENV_, GL_TEXTURE_ENV_MODE_, GL_MODULATE_);
        else if (glTexEnvf) glTexEnvf(GL_TEXTURE_ENV_, GL_TEXTURE_ENV_MODE_, (GLfloat)GL_MODULATE_);
        glBindTexture(GL_TEXTURE_2D_, current_texture_2d_);

        swap(rt);
        rt.presentFrame();
        startup_texture_presented_ = true;
        std::cerr << "gles: presented legacy OS_CreateWindow startup texture " << w << "x" << h << " before first guest swap\n";
    }

    void commitInitialOsWindowFrame(Runtime &rt, const char *reason) {
        /* Some Caanoo Qt4/libopengles_lite titles create the native EGL window
         * through OS_CreateWindow(), clear during startup, then spend a long time
         * in SDL/event/audio code before their first eglSwapBuffers().  On
         * Wayland in particular an unmapped EGL toplevel is not visible until a
         * buffer has been committed.  Commit one neutral frame for that legacy
         * OS_CreateWindow path only; normal EGL titles that swap themselves are
         * unaffected after their first guest swap.
         */
        if (!os_window_requested_ || guest_swap_seen_ || initial_window_commit_done_) return;
        if (!makeCurrent()) return;
        loadGlSymbols();
        if (!glClear || !glClearColor) return;
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(0x00004000u /* GL_COLOR_BUFFER_BIT */);
        swap(rt);
        rt.presentFrame();
        initial_window_commit_done_ = true;
        std::cerr << "gles: committed initial OS_CreateWindow EGL frame"
                  << (reason ? std::string(" after ") + reason : std::string()) << "\n";
    }


    void initFrameDumpConfig() {
        if (frame_dump_configured_) return;
        frame_dump_configured_ = true;
        const char *prefix = std::getenv("CAANOO_DUMP_FRAME_PREFIX");
        if (!prefix || !*prefix) return;
        frame_dump_prefix_ = prefix;
        const char *at = std::getenv("CAANOO_DUMP_FRAME_AT");
        if (!at || !*at) {
            frame_dump_targets_.push_back(1);
            return;
        }
        std::string spec = at;
        size_t start = 0;
        while (start <= spec.size()) {
            size_t pos = spec.find(',', start);
            std::string tok = spec.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
            if (!tok.empty()) {
                char *end = nullptr;
                unsigned long long v = std::strtoull(tok.c_str(), &end, 0);
                if (end && *end == 0 && v > 0) frame_dump_targets_.push_back((uint64_t)v);
            }
            if (pos == std::string::npos) break;
            start = pos + 1;
        }
        if (frame_dump_targets_.empty()) frame_dump_targets_.push_back(1);
    }

    void dumpFrameIfRequested(Runtime &rt) {
        initFrameDumpConfig();
        if (frame_dump_prefix_.empty()) return;
        const uint64_t next_frame = rt.framesPresented() + 1u;
        auto it = std::find(frame_dump_targets_.begin(), frame_dump_targets_.end(), next_frame);
        if (it == frame_dump_targets_.end()) return;
        frame_dump_targets_.erase(it);
        loadGlSymbols();
        std::vector<uint8_t> fb;
        constexpr GLenum GL_RGBA_ = 0x1908;
        constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
        if (!readLogicalFramebufferRgba(fb, GL_RGBA_, GL_UNSIGNED_BYTE_) || fb.size() < 320u * 240u * 4u) return;
        std::string path = frame_dump_prefix_ + "_" + std::to_string(next_frame) + ".ppm";
        std::ofstream out(path, std::ios::binary);
        if (!out) return;
        out << "P6\n320 240\n255\n";
        for (int y = 239; y >= 0; --y) {
            for (int x = 0; x < 320; ++x) {
                const size_t off = ((size_t)y * 320u + (size_t)x) * 4u;
                out.put((char)fb[off + 0u]);
                out.put((char)fb[off + 1u]);
                out.put((char)fb[off + 2u]);
            }
        }
        std::cerr << "gles: dumped logical frame " << next_frame << " to " << path << "\n";
    }

    void flushNativeWindowSystem() {
#if defined(CAANOO_HAVE_SDL2_HEADERS)
        if (!window_ || !SDL_GetWindowWMInfo) return;
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(window_, &info)) return;
        switch (info.subsystem) {
#if defined(SDL_VIDEO_DRIVER_X11)
            case SDL_SYSWM_X11: {
                using XFlushFn = int (*)(void*);
                static void *x11 = nullptr;
                static bool tried_x11 = false;
                static XFlushFn XFlush_p = nullptr;
                if (!tried_x11) {
                    tried_x11 = true;
                    XFlush_p = reinterpret_cast<XFlushFn>(dlsym(RTLD_DEFAULT, "XFlush"));
                    if (!XFlush_p) {
                        x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
                        if (!x11) x11 = dlopen("libX11.so", RTLD_LAZY | RTLD_LOCAL);
                        if (x11) XFlush_p = reinterpret_cast<XFlushFn>(dlsym(x11, "XFlush"));
                    }
                }
                if (XFlush_p && info.info.x11.display) XFlush_p((void*)info.info.x11.display);
                break;
            }
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
            case SDL_SYSWM_WAYLAND: {
                using WlDisplayFlushFn = int (*)(void*);
                static void *wl = nullptr;
                static bool tried_wl = false;
                static WlDisplayFlushFn wl_display_flush_p = nullptr;
                if (!tried_wl) {
                    tried_wl = true;
                    wl_display_flush_p = reinterpret_cast<WlDisplayFlushFn>(dlsym(RTLD_DEFAULT, "wl_display_flush"));
                    if (!wl_display_flush_p) {
                        wl = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
                        if (!wl) wl = dlopen("libwayland-client.so", RTLD_LAZY | RTLD_LOCAL);
                        if (wl) wl_display_flush_p = reinterpret_cast<WlDisplayFlushFn>(dlsym(wl, "wl_display_flush"));
                    }
                }
                if (wl_display_flush_p && info.info.wl.display) wl_display_flush_p((void*)info.info.wl.display);
                break;
            }
#endif
            default:
                break;
        }
#endif
    }

    void pumpPlatformEventsOnly() {
        if (SDL_PumpEvents_p) SDL_PumpEvents_p();
    }

    void swap(Runtime &rt) {
        pumpInput(rt);
        updatePresentConfig();
        restoreGuestViewport();
        drawMovieAtSwap(rt);
        restoreGuestViewport();
        dumpFrameIfRequested(rt);
        if (manual_egl_active_) {
            if (eglSwapBuffers) eglSwapBuffers(host_egl_display_, host_egl_surface_);
        } else if (window_ && SDL_GL_SwapWindow) {
            SDL_GL_SwapWindow(window_);
        }
        /* Direct native-window EGL/Vulkan presentation is outside SDL_GL, so
         * explicitly flush the underlying window-system connection after each
         * swap.  Some desktop stacks otherwise make the newly-presented buffer
         * visible only when a later input event happens to flush/dispatch the
         * same connection, which looks like Propis updates only while the
         * mouse button is held. */
        flushNativeWindowSystem();
        pumpPlatformEventsOnly();
        pumpInput(rt);
        // After draining real input for this frame, emit the held-contact position
        // so drag/hold/select see a continuous touchscreen-style position stream.
        emitHeldContactMotion(rt);
    }

    void drawMovieBackground(Runtime &rt) {
        const std::string &layer = rt.options().movieplayer_layer;
        if (layer != "underlay") return;
        MovieFrameCopy frame;
        if (!moviePlayerCopyFrame(rt, frame) || frame.rgb565.empty()) return;
        drawRgb565Texture(movie_tex_, movie_tex_w_, movie_tex_h_, frame.rgb565.data(), frame.width, frame.height);
        restoreGuestViewport();
    }

    void drawMovieAtSwap(Runtime &rt) {
        const std::string &layer = rt.options().movieplayer_layer;
        if (layer == "off" || layer == "underlay") return;
        MovieFrameCopy frame;
        if (!moviePlayerCopyFrame(rt, frame) || frame.rgb565.empty()) return;
        if (layer == "overlay") {
            drawRgb565Texture(movie_tex_, movie_tex_w_, movie_tex_h_, frame.rgb565.data(), frame.width, frame.height);
            return;
        }
        if (using_gles1vk_) {
            if (!logged_gles1vk_movie_composite_) {
                logged_gles1vk_movie_composite_ = true;
                std::cerr << "movie: gles1vk composite draws decoded movie quad through the GLES path\n";
            }
            drawRgb565Texture(movie_tex_, movie_tex_w_, movie_tex_h_, frame.rgb565.data(), frame.width, frame.height);
            return;
        }
        // Caanoo MoviePlayer uses a hardware video plane. Games render their
        // OpenGL UI/framebuffer on top of that plane, frequently with black or
        // transparent areas that were not intended to erase the movie. A single
        // desktop GLES backbuffer has no such underlay, so drawing the movie
        // immediately after glClear can be hidden by later black/alpha-zero UI
        // primitives.  At swap time, emulate the hardware plane by compositing
        // the decoded movie behind pixels that are transparent or effectively
        // black in the final framebuffer, while preserving colored UI/notes.
        if (!glReadPixels) {
            drawRgb565Texture(movie_tex_, movie_tex_w_, movie_tex_h_, frame.rgb565.data(), frame.width, frame.height);
            return;
        }
        constexpr GLenum GL_RGBA_ = 0x1908;
        constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
        std::vector<uint8_t> fb;
        if (!readLogicalFramebufferRgba(fb, GL_RGBA_, GL_UNSIGNED_BYTE_)) {
            drawRgb565Texture(movie_tex_, movie_tex_w_, movie_tex_h_, frame.rgb565.data(), frame.width, frame.height);
            return;
        }
        std::vector<uint8_t> out(320u * 240u * 2u);
        auto pack565 = [](uint8_t r, uint8_t g, uint8_t b) -> uint16_t {
            return (uint16_t)(((uint16_t)(r >> 3) << 11) | ((uint16_t)(g >> 2) << 5) | (uint16_t)(b >> 3));
        };
        for (int y = 0; y < 240; ++y) {
            for (int x = 0; x < 320; ++x) {
                const size_t dst = ((size_t)y * 320u + (size_t)x) * 2u;
                const size_t fbidx = (((size_t)(239 - y) * 320u + (size_t)x) * 4u);
                const uint8_t fr = fb[fbidx + 0], fg = fb[fbidx + 1], fbb = fb[fbidx + 2], fa = fb[fbidx + 3];
                const bool alpha_hole = fa < 16;
                const int maxc = std::max<int>(fr, std::max<int>(fg, fbb));
                const int minc = std::min<int>(fr, std::min<int>(fg, fbb));
                const int luma = ((int)fr * 77 + (int)fg * 150 + (int)fbb * 29) >> 8;
                const bool low_sat = (maxc - minc) <= 10;
                const std::string &key = rt.options().movieplayer_composite_key;
                const bool key_black = (key == "auto" || key == "both" || key == "black");
                const bool key_white = (key == "auto" || key == "both" || key == "white");
                const bool black_hole = key_black && low_sat && luma < 10;
                const bool white_hole = key_white && low_sat && luma > 238;
                if (alpha_hole || black_hole || white_hole) {
                    size_t src_pix = 0;
                    if (frame.width == 320 && frame.height == 240) src_pix = (size_t)y * 320u + (size_t)x;
                    else {
                        const int sx = std::min(frame.width - 1, std::max(0, x * frame.width / 320));
                        const int sy = std::min(frame.height - 1, std::max(0, y * frame.height / 240));
                        src_pix = (size_t)sy * (size_t)frame.width + (size_t)sx;
                    }
                    out[dst + 0] = frame.rgb565[src_pix * 2u + 0];
                    out[dst + 1] = frame.rgb565[src_pix * 2u + 1];
                } else {
                    const uint16_t p = pack565(fr, fg, fbb);
                    out[dst + 0] = (uint8_t)(p & 0xff);
                    out[dst + 1] = (uint8_t)(p >> 8);
                }
            }
        }
        drawRgb565Texture(composite_tex_, composite_tex_w_, composite_tex_h_, out.data(), 320, 240);
    }

    void drawRgb565Texture(GLuint &tex, int &tex_w, int &tex_h, const uint8_t *pixels, int width, int height) {
        loadGlSymbols();
        if (!pixels || width <= 0 || height <= 0) return;
        if (!glGenTextures || !glBindTexture || !glTexImage2D || !glTexParameteri ||
            !glEnable || !glMatrixMode || !glLoadIdentity || (!glOrthox && !glOrthof) ||
            !glEnableClientState || !glVertexPointer || !glTexCoordPointer || !glDrawArrays) return;

        constexpr GLenum GL_TEXTURE_2D_ = 0x0DE1;
        constexpr GLenum GL_PROJECTION_ = 0x1701;
        constexpr GLenum GL_MODELVIEW_ = 0x1700;
        constexpr GLenum GL_VERTEX_ARRAY_ = 0x8074;
        constexpr GLenum GL_TEXTURE_COORD_ARRAY_ = 0x8078;
        constexpr GLenum GL_COLOR_ARRAY_ = 0x8076;
        constexpr GLenum GL_NORMAL_ARRAY_ = 0x8075;
        constexpr GLenum GL_TRIANGLE_STRIP_ = 0x0005;
        constexpr GLenum GL_FLOAT_ = 0x1406;
        constexpr GLenum GL_RGBA_ = 0x1908;
        constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
        constexpr GLenum GL_TEXTURE0_ = 0x84C0;
        constexpr GLenum GL_TEXTURE_MIN_FILTER_ = 0x2801;
        constexpr GLenum GL_TEXTURE_MAG_FILTER_ = 0x2800;
        constexpr GLenum GL_TEXTURE_ENV_ = 0x2300;
        constexpr GLenum GL_TEXTURE_ENV_MODE_ = 0x2200;
        constexpr GLenum GL_REPLACE_ = 0x1E01;
        constexpr GLenum GL_MODULATE_ = 0x2100;
        constexpr GLenum GL_LINEAR_ = 0x2601;
        constexpr GLenum GL_BLEND_ = 0x0BE2;
        constexpr GLenum GL_DEPTH_TEST_ = 0x0B71;
        constexpr GLenum GL_SCISSOR_TEST_ = 0x0C11;
        constexpr GLenum GL_CULL_FACE_ = 0x0B44;
        constexpr GLenum GL_ALPHA_TEST_ = 0x0BC0;
        constexpr GLenum GL_UNPACK_ALIGNMENT_ = 0x0CF5;

        std::vector<uint8_t> rgba((size_t)width * (size_t)height * 4u);
        for (int i = 0; i < width * height; ++i) {
            uint16_t p = (uint16_t)pixels[(size_t)i * 2u] | ((uint16_t)pixels[(size_t)i * 2u + 1u] << 8);
            rgba[(size_t)i * 4u + 0u] = (uint8_t)(((p >> 11) & 0x1f) * 255 / 31);
            rgba[(size_t)i * 4u + 1u] = (uint8_t)(((p >> 5) & 0x3f) * 255 / 63);
            rgba[(size_t)i * 4u + 2u] = (uint8_t)((p & 0x1f) * 255 / 31);
            rgba[(size_t)i * 4u + 3u] = 255;
        }

        if (glActiveTexture) glActiveTexture(GL_TEXTURE0_);
        if (glClientActiveTexture) glClientActiveTexture(GL_TEXTURE0_);
        if (!tex) {
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D_, tex);
            glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MIN_FILTER_, GL_LINEAR_);
            glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MAG_FILTER_, GL_LINEAR_);
            if (glPixelStorei) glPixelStorei(GL_UNPACK_ALIGNMENT_, 1);
            glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA_, width, height, 0,
                         GL_RGBA_, GL_UNSIGNED_BYTE_, rgba.data());
            tex_w = width;
            tex_h = height;
        } else {
            glBindTexture(GL_TEXTURE_2D_, tex);
            if (glPixelStorei) glPixelStorei(GL_UNPACK_ALIGNMENT_, 1);
            if (tex_w != width || tex_h != height || !glTexSubImage2D) {
                glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA_, width, height, 0,
                             GL_RGBA_, GL_UNSIGNED_BYTE_, rgba.data());
                tex_w = width;
                tex_h = height;
            } else {
                glTexSubImage2D(GL_TEXTURE_2D_, 0, 0, 0, width, height,
                                GL_RGBA_, GL_UNSIGNED_BYTE_, rgba.data());
            }
        }

        static const GLfloat verts[] = { 0.0f, 0.0f, 320.0f, 0.0f, 0.0f, 240.0f, 320.0f, 240.0f };
        static const GLfloat texc[]  = { 0.0f, 0.0f,   1.0f, 0.0f, 0.0f,   1.0f,   1.0f, 1.0f };
        if (glDisable) {
            glDisable(GL_BLEND_);
            glDisable(GL_DEPTH_TEST_);
            glDisable(GL_SCISSOR_TEST_);
            glDisable(GL_CULL_FACE_);
            glDisable(GL_ALPHA_TEST_);
        }
        if (glDisableClientState) {
            glDisableClientState(GL_COLOR_ARRAY_);
            glDisableClientState(GL_NORMAL_ARRAY_);
        }
        if (glColor4f) glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        if (glTexEnvi) glTexEnvi(GL_TEXTURE_ENV_, GL_TEXTURE_ENV_MODE_, GL_REPLACE_);
        else if (glTexEnvf) glTexEnvf(GL_TEXTURE_ENV_, GL_TEXTURE_ENV_MODE_, (GLfloat)GL_REPLACE_);
        applyLogicalViewportForBlit();
        glEnable(GL_TEXTURE_2D_);
        glMatrixMode(GL_PROJECTION_);
        if (glPushMatrix) glPushMatrix();
        glLoadIdentity();
        if (glOrthox) glOrthox(0, 320 << 16, 240 << 16, 0, -(1 << 16), 1 << 16);
        else if (glOrthof) glOrthof(0.0f, 320.0f, 240.0f, 0.0f, -1.0f, 1.0f);
        glMatrixMode(GL_MODELVIEW_);
        if (glPushMatrix) glPushMatrix();
        glLoadIdentity();
        glEnableClientState(GL_VERTEX_ARRAY_);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY_);
        glVertexPointer(2, GL_FLOAT_, 0, verts);
        glTexCoordPointer(2, GL_FLOAT_, 0, texc);
        glDrawArrays(GL_TRIANGLE_STRIP_, 0, 4);
        if (glDisableClientState) {
            glDisableClientState(GL_TEXTURE_COORD_ARRAY_);
            glDisableClientState(GL_VERTEX_ARRAY_);
        }
        if (glPopMatrix) glPopMatrix();
        glMatrixMode(GL_PROJECTION_);
        if (glPopMatrix) glPopMatrix();
        glMatrixMode(GL_MODELVIEW_);
        if (glTexEnvi) glTexEnvi(GL_TEXTURE_ENV_, GL_TEXTURE_ENV_MODE_, GL_MODULATE_);
        else if (glTexEnvf) glTexEnvf(GL_TEXTURE_ENV_, GL_TEXTURE_ENV_MODE_, (GLfloat)GL_MODULATE_);
    }

    bool useScaledSdlGlPresentation() const {
        return context_ && !manual_egl_active_ && !using_gles1vk_;
    }

    static int scaleRound(int value, int numerator, int denominator) {
        if (denominator <= 0) return 0;
        const long long scaled = (long long)value * (long long)numerator;
        if (scaled >= 0) return (int)((scaled + denominator / 2) / denominator);
        return (int)((scaled - denominator / 2) / denominator);
    }

    static int clampPositive(int v) {
        return v > 0 ? v : 1;
    }

    void applyGuestViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
        guest_viewport_x_ = x;
        guest_viewport_y_ = y;
        guest_viewport_w_ = w;
        guest_viewport_h_ = h;
        restoreGuestViewport();
    }

    void restoreGuestViewport() {
        loadGlSymbols();
        if (!glViewport) return;
        if (!useScaledSdlGlPresentation() || guest_viewport_w_ <= 0 || guest_viewport_h_ <= 0) {
            glViewport(guest_viewport_x_, guest_viewport_y_, guest_viewport_w_, guest_viewport_h_);
            return;
        }

        updatePresentConfig();
        const int x0 = present_x_ + scaleRound(guest_viewport_x_, present_w_, 320);
        const int y0 = present_y_ + scaleRound(guest_viewport_y_, present_h_, 240);
        const int x1 = present_x_ + scaleRound(guest_viewport_x_ + guest_viewport_w_, present_w_, 320);
        const int y1 = present_y_ + scaleRound(guest_viewport_y_ + guest_viewport_h_, present_h_, 240);
        glViewport(x0, y0, (GLsizei)clampPositive(x1 - x0), (GLsizei)clampPositive(y1 - y0));
    }

    void applyLogicalViewportForBlit() {
        loadGlSymbols();
        if (!glViewport) return;
        if (useScaledSdlGlPresentation()) {
            updatePresentConfig();
            glViewport(present_x_, present_y_, (GLsizei)present_w_, (GLsizei)present_h_);
        } else {
            glViewport(0, 0, 320, 240);
        }
    }

    bool readLogicalFramebufferRgba(std::vector<uint8_t> &fb, GLenum format, GLenum type) {
        if (!glReadPixels) return false;
        fb.assign(320u * 240u * 4u, 0);
        if (!useScaledSdlGlPresentation()) {
            glReadPixels(0, 0, 320, 240, format, type, fb.data());
            return true;
        }

        updatePresentConfig();
        int rx = present_x_;
        int ry = present_y_;
        int rw = present_w_;
        int rh = present_h_;
        if (rx < 0) {
            rw += rx;
            rx = 0;
        }
        if (ry < 0) {
            rh += ry;
            ry = 0;
        }
        if (rx + rw > present_drawable_w_) rw = present_drawable_w_ - rx;
        if (ry + rh > present_drawable_h_) rh = present_drawable_h_ - ry;
        if (rw <= 0 || rh <= 0) return false;

        if (rx == 0 && ry == 0 && rw == 320 && rh == 240) {
            glReadPixels(0, 0, 320, 240, format, type, fb.data());
            return true;
        }

        std::vector<uint8_t> scaled((size_t)rw * (size_t)rh * 4u);
        glReadPixels(rx, ry, rw, rh, format, type, scaled.data());
        for (int y = 0; y < 240; ++y) {
            const int sy = std::min(rh - 1, y * rh / 240);
            for (int x = 0; x < 320; ++x) {
                const int sx = std::min(rw - 1, x * rw / 320);
                const size_t src = ((size_t)sy * (size_t)rw + (size_t)sx) * 4u;
                const size_t dst = ((size_t)y * 320u + (size_t)x) * 4u;
                fb[dst + 0u] = scaled[src + 0u];
                fb[dst + 1u] = scaled[src + 1u];
                fb[dst + 2u] = scaled[src + 2u];
                fb[dst + 3u] = scaled[src + 3u];
            }
        }
        return true;
    }

    static size_t pixelBytes(GLsizei w, GLsizei h, GLenum format, GLenum type) {
        if (w <= 0 || h <= 0) return 0;
        size_t comps = 0;
        constexpr GLenum GL_ALPHA_ = 0x1906;
        constexpr GLenum GL_RGB_ = 0x1907;
        constexpr GLenum GL_RGBA_ = 0x1908;
        constexpr GLenum GL_LUMINANCE_ = 0x1909;
        constexpr GLenum GL_LUMINANCE_ALPHA_ = 0x190A;
        constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
        constexpr GLenum GL_UNSIGNED_SHORT_5_6_5_ = 0x8363;
        constexpr GLenum GL_UNSIGNED_SHORT_4_4_4_4_ = 0x8033;
        constexpr GLenum GL_UNSIGNED_SHORT_5_5_5_1_ = 0x8034;
        if (type == GL_UNSIGNED_SHORT_5_6_5_ || type == GL_UNSIGNED_SHORT_4_4_4_4_ || type == GL_UNSIGNED_SHORT_5_5_5_1_) {
            return (size_t)w * (size_t)h * 2u;
        }
        if (type != GL_UNSIGNED_BYTE_) return 0;
        switch (format) {
            case GL_ALPHA_:
            case GL_LUMINANCE_:
                comps = 1u; break;
            case GL_LUMINANCE_ALPHA_:
                comps = 2u; break;
            case GL_RGB_:
                comps = 3u; break;
            case GL_RGBA_:
                comps = 4u; break;
            default:
                return 0;
        }
        return (size_t)w * (size_t)h * comps;
    }

    static bool convertTexImageToRgba(GLsizei w, GLsizei h, GLenum format, GLenum type,
                                      const void *pixels, std::vector<uint8_t> &rgba) {
        rgba.clear();
        if (w <= 0 || h <= 0 || !pixels) return false;
        constexpr GLenum GL_ALPHA_ = 0x1906;
        constexpr GLenum GL_RGB_ = 0x1907;
        constexpr GLenum GL_RGBA_ = 0x1908;
        constexpr GLenum GL_LUMINANCE_ = 0x1909;
        constexpr GLenum GL_LUMINANCE_ALPHA_ = 0x190A;
        constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
        constexpr GLenum GL_UNSIGNED_SHORT_5_6_5_ = 0x8363;
        constexpr GLenum GL_UNSIGNED_SHORT_4_4_4_4_ = 0x8033;
        constexpr GLenum GL_UNSIGNED_SHORT_5_5_5_1_ = 0x8034;
        const size_t count = (size_t)w * (size_t)h;
        rgba.assign(count * 4u, 0);
        const uint8_t *src8 = static_cast<const uint8_t*>(pixels);
        auto expand5 = [](uint16_t v) -> uint8_t { return (uint8_t)((v * 255u + 15u) / 31u); };
        auto expand6 = [](uint16_t v) -> uint8_t { return (uint8_t)((v * 255u + 31u) / 63u); };
        auto expand4 = [](uint16_t v) -> uint8_t { return (uint8_t)((v << 4) | v); };
        if (type == GL_UNSIGNED_BYTE_) {
            for (size_t i = 0; i < count; ++i) {
                uint8_t *d = rgba.data() + i * 4u;
                switch (format) {
                    case GL_ALPHA_: {
                        uint8_t a = src8[i];
                        d[0] = 255; d[1] = 255; d[2] = 255; d[3] = a;
                        break;
                    }
                    case GL_LUMINANCE_: {
                        uint8_t l = src8[i];
                        d[0] = l; d[1] = l; d[2] = l; d[3] = 255;
                        break;
                    }
                    case GL_LUMINANCE_ALPHA_: {
                        uint8_t l = src8[i * 2u + 0u], a = src8[i * 2u + 1u];
                        d[0] = l; d[1] = l; d[2] = l; d[3] = a;
                        break;
                    }
                    case GL_RGB_: {
                        d[0] = src8[i * 3u + 0u]; d[1] = src8[i * 3u + 1u]; d[2] = src8[i * 3u + 2u]; d[3] = 255;
                        break;
                    }
                    case GL_RGBA_: {
                        d[0] = src8[i * 4u + 0u]; d[1] = src8[i * 4u + 1u]; d[2] = src8[i * 4u + 2u]; d[3] = src8[i * 4u + 3u];
                        break;
                    }
                    default:
                        rgba.clear();
                        return false;
                }
            }
            return true;
        }
        const uint8_t *p8 = static_cast<const uint8_t*>(pixels);
        if (type == GL_UNSIGNED_SHORT_5_6_5_) {
            for (size_t i = 0; i < count; ++i) {
                uint16_t v = (uint16_t)p8[i * 2u + 0u] | ((uint16_t)p8[i * 2u + 1u] << 8);
                uint8_t *d = rgba.data() + i * 4u;
                d[0] = expand5((v >> 11) & 0x1f); d[1] = expand6((v >> 5) & 0x3f); d[2] = expand5(v & 0x1f); d[3] = 255;
            }
            return true;
        }
        if (type == GL_UNSIGNED_SHORT_4_4_4_4_) {
            // Detect text masks: Propis uploads glyph pixels as 0x0001 (black RGB
            // with alpha nibble 1).  Literal 4-bit expansion turns alpha 1 into
            // 17/255, leaving text almost transparent.  When the whole upload only
            // uses alpha levels 0 and 1, treat it as a binary alpha mask:
            // 0 -> transparent, nonzero -> opaque.  Multi-level RGBA4444 textures
            // still use standard 4-bit expansion.
            bool binary_alpha = true;
            for (size_t i = 0; i < count; ++i) {
                uint8_t a = (uint8_t)(((uint16_t)p8[i * 2u + 0u] | ((uint16_t)p8[i * 2u + 1u] << 8)) & 0x0f);
                if (a > 1) { binary_alpha = false; break; }
            }
            for (size_t i = 0; i < count; ++i) {
                uint16_t v = (uint16_t)p8[i * 2u + 0u] | ((uint16_t)p8[i * 2u + 1u] << 8);
                uint8_t *d = rgba.data() + i * 4u;
                uint8_t a4 = v & 0x0f;
                d[0] = expand4((v >> 12) & 0x0f); d[1] = expand4((v >> 8) & 0x0f); d[2] = expand4((v >> 4) & 0x0f);
                d[3] = binary_alpha ? (a4 ? 255 : 0) : expand4(a4);
            }
            return true;
        }
        if (type == GL_UNSIGNED_SHORT_5_5_5_1_) {
            for (size_t i = 0; i < count; ++i) {
                uint16_t v = (uint16_t)p8[i * 2u + 0u] | ((uint16_t)p8[i * 2u + 1u] << 8);
                uint8_t *d = rgba.data() + i * 4u;
                d[0] = expand5((v >> 11) & 0x1f); d[1] = expand5((v >> 6) & 0x1f); d[2] = expand5((v >> 1) & 0x1f); d[3] = (v & 1u) ? 255 : 0;
            }
            return true;
        }
        rgba.clear();
        return false;
    }

    static uint64_t fnv1a64(const void *data, size_t bytes) {
        const uint8_t *p = static_cast<const uint8_t*>(data);
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < bytes; ++i) {
            h ^= (uint64_t)p[i];
            h *= 1099511628211ull;
        }
        return h;
    }

    struct TexImageKey {
        GLsizei w = 0;
        GLsizei h = 0;
        GLint internal_format = 0;
        GLenum format = 0;
        GLenum type = 0;
        size_t bytes = 0;
        uint64_t hash = 0;
        bool operator==(const TexImageKey &o) const {
            return w == o.w && h == o.h && internal_format == o.internal_format &&
                   format == o.format && type == o.type && bytes == o.bytes && hash == o.hash;
        }
    };
    struct TexImageKeyHash {
        size_t operator()(const TexImageKey &k) const {
            uint64_t h = k.hash;
            h ^= ((uint64_t)(uint32_t)k.w << 32) ^ (uint32_t)k.h;
            h ^= ((uint64_t)(uint32_t)k.internal_format << 1) ^ ((uint64_t)k.format << 17) ^ ((uint64_t)k.type << 33);
            h ^= (uint64_t)k.bytes * 0x9e3779b185ebca87ull;
            return (size_t)(h ^ (h >> 32));
        }
    };

    bool shouldSkipRepeatedTexImage(GLenum target, GLint level, GLsizei w, GLsizei h,
                                    GLint internal_format, GLenum format, GLenum type,
                                    const void *pixels, size_t bytes) {
        constexpr GLenum GL_TEXTURE_2D_ = 0x0DE1;
        if (target != GL_TEXTURE_2D_ || level != 0 || !pixels || bytes == 0) return false;
        TexImageKey k;
        k.w = w;
        k.h = h;
        k.internal_format = internal_format;
        k.format = format;
        k.type = type;
        k.bytes = bytes;
        k.hash = fnv1a64(pixels, bytes);
        auto it = last_tex_image_.find(current_texture_2d_);
        if (it != last_tex_image_.end() && it->second == k) {
            return true;
        }
        last_tex_image_[current_texture_2d_] = k;
        return false;
    }

    void applyDefaultTextureParams() {
        constexpr GLenum GL_TEXTURE_2D_ = 0x0DE1;
        if (!glTexParameteri) return;
        glTexParameteri(GL_TEXTURE_2D_, 0x2801, default_tex_min_filter_);
        glTexParameteri(GL_TEXTURE_2D_, 0x2800, default_tex_mag_filter_);
        glTexParameteri(GL_TEXTURE_2D_, 0x2802, default_tex_wrap_s_);
        glTexParameteri(GL_TEXTURE_2D_, 0x2803, default_tex_wrap_t_);
    }


    void detectGlesProvider() {
        using_gles1vk_ = false;
        egl_provider_path_.clear();
        gles_provider_path_.clear();
        if (!egl_) return;
        if (dlsym(egl_, "g1vk_context_create") || dlsym(egl_, "g1vk_vk_create_window_surface")) {
            using_gles1vk_ = true;
        }
        egl_provider_path_ = loadedPathForSymbol(egl_, "eglGetDisplay");
        if (containsNoCase(egl_provider_path_, "gles1vk")) using_gles1vk_ = true;
        if (gles_) {
            gles_provider_path_ = loadedPathForSymbol(gles_, "glDrawArrays");
            if (containsNoCase(gles_provider_path_, "gles1vk")) using_gles1vk_ = true;
        }
        if (force_mesa_provider_ && using_gles1vk_) {
            std::cerr << "gles: warning: --gles-backend mesa requested, but a loaded provider still appears to be gles1vk ("
                      << (egl_provider_path_.empty() ? "unknown EGL" : egl_provider_path_)
                      << ", " << (gles_provider_path_.empty() ? "unknown GLES" : gles_provider_path_) << ")\n";
            using_gles1vk_ = false;
        }
    }

    void updatePresentConfig() {
        int ww = 320;
        int wh = 240;
        if (window_ && window_vulkan_ && SDL_Vulkan_GetDrawableSize) {
            SDL_Vulkan_GetDrawableSize(window_, &ww, &wh);
        } else if (window_ && window_opengl_ && SDL_GL_GetDrawableSize) {
            SDL_GL_GetDrawableSize(window_, &ww, &wh);
        } else if (window_ && SDL_GetWindowSize) {
            SDL_GetWindowSize(window_, &ww, &wh);
            if (ww <= 0) ww = 320;
            if (wh <= 0) wh = 240;
        } else if (window_embedded_) {
            ww = embedded_window_width_;
            wh = embedded_window_height_;
        }
        if (ww <= 0) ww = 320;
        if (wh <= 0) wh = 240;
        present_drawable_w_ = ww;
        present_drawable_h_ = wh;
        present_x_ = 0;
        present_y_ = 0;
        present_w_ = ww;
        present_h_ = wh;
        if (scale_mode_ == ScaleMode::KeepAspect) {
            if ((long long)ww * 240ll <= (long long)wh * 320ll) {
                present_w_ = ww;
                present_h_ = std::max(1, (int)((long long)ww * 240ll / 320ll));
            } else {
                present_h_ = wh;
                present_w_ = std::max(1, (int)((long long)wh * 320ll / 240ll));
            }
            present_x_ = (ww - present_w_) / 2;
            present_y_ = (wh - present_h_) / 2;
        } else if (scale_mode_ == ScaleMode::Integer) {
            const int s = std::max(1, std::min(ww / 320, wh / 240));
            present_w_ = 320 * s;
            present_h_ = 240 * s;
            present_x_ = (ww - present_w_) / 2;
            present_y_ = (wh - present_h_) / 2;
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%d", ww);
        setenv("G1VK_DEFAULT_WINDOW_WIDTH", buf, 1);
        std::snprintf(buf, sizeof(buf), "%d", wh);
        setenv("G1VK_DEFAULT_WINDOW_HEIGHT", buf, 1);
        setenv("G1VK_PRESENT_SCALE", scaleModeName(scale_mode_), 1);
    }

    void cycleScaleMode() {
        switch (scale_mode_) {
            case ScaleMode::KeepAspect: scale_mode_ = ScaleMode::Integer; break;
            case ScaleMode::Integer: scale_mode_ = ScaleMode::Stretch; break;
            case ScaleMode::Stretch: default: scale_mode_ = ScaleMode::KeepAspect; break;
        }
        updatePresentConfig();
        restoreGuestViewport();
        std::cerr << "video: scale mode = " << scaleModeName(scale_mode_) << "\n";
    }

    void toggleFullscreen() {
        if (!window_ || !SDL_SetWindowFullscreen) return;
        window_fullscreen_ = !window_fullscreen_;
        if (SDL_SetWindowFullscreen(window_, window_fullscreen_ ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
            std::cerr << "gles: SDL_SetWindowFullscreen failed: " << error() << "\n";
            window_fullscreen_ = !window_fullscreen_;
        } else {
            updatePresentConfig();
            restoreGuestViewport();
            std::cerr << "gles: " << (window_fullscreen_ ? "entered" : "left") << " fullscreen\n";
        }
    }

    void drainPendingSdlEvents() {
        if (!SDL_PollEvent) return;
        SDL_Event ev;
        for (int i = 0; i < 256 && SDL_PollEvent(&ev); ++i) {
            /* Drop stale window-close/quit/input events generated while tearing
             * down the previous SDL2 toplevel.  They belong to the old game
             * window and must not become a force-exit request for the next run. */
        }
    }

    void resetPerRunBookkeeping() {
        os_window_requested_ = false;
        guest_swap_seen_ = false;
        guest_draw_seen_ = false;
        initial_window_commit_done_ = false;
        startup_texture_presented_ = false;
        logged_gles1vk_movie_composite_ = false;

        /* Texture names are context-local.  A Qt relaunch can destroy the native
         * EGL/GL context while this wrapper object survives, so cached texture IDs
         * and upload hashes from the previous run are invalid even if the numeric
         * IDs are reused by Mesa/gles1vk.  Clear them before every new launch and
         * before/after every teardown; otherwise glTexImage2D may be skipped for a
         * brand-new context, producing black output or missing glyph/atlas textures
         * on the second and later runs. */
        current_texture_2d_ = 0;
        last_tex_image_.clear();
        default_tex_min_filter_ = 0x2600; /* GL_NEAREST */
        default_tex_mag_filter_ = 0x2600;
        default_tex_wrap_s_ = 0x812F;     /* GL_CLAMP_TO_EDGE */
        default_tex_wrap_t_ = 0x812F;
        movie_tex_ = 0;
        movie_tex_w_ = 0;
        movie_tex_h_ = 0;
        composite_tex_ = 0;
        composite_tex_w_ = 0;
        composite_tex_h_ = 0;
        startup_tex_ = 0;
        startup_tex_w_ = 0;
        startup_tex_h_ = 0;

        frame_dump_configured_ = false;
        frame_dump_prefix_.clear();
        frame_dump_targets_.clear();
        guest_event_queue_.clear();
        contact_buttons_ = 0;
        contact_host_x_ = 0;
        contact_host_y_ = 0;
        last_motion_gx_ = -1;
        last_motion_gy_ = -1;
    }

    // Reset per-run presentation and texture-tracking state.  The provider
    // selection and loaded SDL/EGL/GLES libraries remain process-lifetime state;
    // all context-local GL bookkeeping must be discarded on every relaunch.
    void softResetForNewRun() {
        resetPerRunBookkeeping();
        drainPendingSdlEvents();
    }

    // Tear down the per-run window/context.  By default the SDL video subsystem
    // and Vulkan loader are kept initialized (full=false): the Qt front end runs
    // games repeatedly in one process, and SDL_QuitSubSystem(VIDEO) followed by a
    // re-init within the same process leaves the recreated gles1vk/Vulkan window
    // unmapped on several drivers (no display on relaunch).  Recreating just the
    // window in a still-live subsystem is reliable.  Pass full=true only when the
    // provider itself is being swapped.
    void terminate(bool full = false) {
        resetPerRunBookkeeping();
        if (manual_egl_active_) {
            if (eglMakeCurrent && host_egl_display_) eglMakeCurrent(host_egl_display_, nullptr, nullptr, nullptr);
            if (eglDestroyContext && host_egl_display_ && host_egl_context_) eglDestroyContext(host_egl_display_, host_egl_context_);
            if (eglDestroySurface && host_egl_display_ && host_egl_surface_) eglDestroySurface(host_egl_display_, host_egl_surface_);
            if (eglTerminate && host_egl_display_) eglTerminate(host_egl_display_);
            host_egl_context_ = nullptr;
            host_egl_surface_ = nullptr;
            host_egl_display_ = nullptr;
            host_egl_config_ = nullptr;
            manual_egl_active_ = false;
        }
        if (context_ && SDL_GL_DeleteContext) {
            SDL_GL_DeleteContext(context_);
            context_ = nullptr;
        }
        if (window_ && SDL_DestroyWindow) {
            SDL_DestroyWindow(window_);
            window_ = nullptr;
        }
        drainPendingSdlEvents();
        window_opengl_ = false;
        window_vulkan_ = false;
        gl_loaded_ = false;
        logged_gl_provider_ = false;
        if (full && video_ready_ && SDL_QuitSubSystem) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            video_ready_ = false;
            sdl_vulkan_ready_ = false;
        }
    }

    bool pollGuestSdl12Event(Runtime &rt, uint32_t guest_event_addr) {
        pumpInput(rt);
        if (guest_event_queue_.empty()) return false;
        GuestSdl12Event ev = guest_event_queue_.front();
        guest_event_queue_.pop_front();
        if (guest_event_addr && rt.mem().isMapped(guest_event_addr, sizeof(ev.bytes))) {
            std::memcpy(rt.mem().ptr(guest_event_addr, sizeof(ev.bytes)), ev.bytes, sizeof(ev.bytes));
        }
#if defined(CAANOO_INPUT_DEBUG)
        {
            uint16_t ex = 0, ey = 0;
            std::memcpy(&ex, ev.bytes + 4, sizeof(ex));
            std::memcpy(&ey, ev.bytes + 6, sizeof(ey));
            std::cerr << "input-dbg: deliver SDL1.2 event type=" << (unsigned)ev.bytes[0]
                      << " b2=" << (unsigned)ev.bytes[2] << " b3=" << (unsigned)ev.bytes[3]
                      << " x=" << ex << " y=" << ey
                      << " (queue_left=" << guest_event_queue_.size() << ")\n";
        }
#endif
        return true;
    }

    void pushGuestQuitEvent() {
        GuestSdl12Event out;
        out.bytes[0] = 12; /* SDL_QUIT */
        guest_event_queue_.push_back(out);
    }

    std::pair<int,int> mapHostPointToGuest(int hx, int hy) {
        updatePresentConfig();
        int gx = hx;
        int gy = hy;
        if (present_w_ > 0) gx = (hx - present_x_) * 320 / present_w_;
        if (present_h_ > 0) gy = (hy - present_y_) * 240 / present_h_;
        gx = std::max(0, std::min(319, gx));
        gy = std::max(0, std::min(239, gy));
        return {gx, gy};
    }

    void pushGuestMouseButtonEvent(Runtime &rt, uint8_t type, uint8_t button, bool down, int hx, int hy) {
        GuestSdl12Event out;
        auto [gx, gy] = mapHostPointToGuest(hx, hy);
        const uint8_t guest_button = button ? button : 1;
        hostWindowMouseButton(rt, gx, gy, guest_button, down);
        const uint8_t mask = (guest_button >= 1 && guest_button <= 8) ? (uint8_t)(1u << (guest_button - 1)) : 1u;
        if (down) contact_buttons_ |= mask;
        else      contact_buttons_ &= (uint8_t)~mask;
        contact_host_x_ = hx;
        contact_host_y_ = hy;
        last_motion_gx_ = gx;
        last_motion_gy_ = gy;
        out.bytes[0] = type;          /* SDL_MOUSEBUTTONDOWN/UP */
        out.bytes[1] = 0;             /* which */
        out.bytes[2] = guest_button;
        out.bytes[3] = down ? 1 : 0;  /* SDL_PRESSED/RELEASED */
        /* The press position stays in the 320x240 SDL surface space so taps and
         * selection land where the user clicked.  The release coordinate may be
         * scaled up (release_coord_scale_) to compensate for titles that halve it
         * internally before computing a swipe delta (see member docs). */
        const int scale = down ? 1 : std::max(1, release_coord_scale_);
        const int ex = std::min(gx * scale, 320 * scale - 1);
        const int ey = std::min(gy * scale, 240 * scale - 1);
        uint16_t x = clampU16Coord(ex, 320 * scale - 1);
        uint16_t y = clampU16Coord(ey, 240 * scale - 1);
        std::memcpy(out.bytes + 4, &x, sizeof(x));
        std::memcpy(out.bytes + 6, &y, sizeof(y));
        guest_event_queue_.push_back(out);
#if defined(CAANOO_INPUT_DEBUG)
        std::cerr << "input-dbg: queue MOUSEBUTTON" << (down ? "DOWN" : "UP")
                  << " btn=" << (unsigned)guest_button << " gx=" << gx << " gy=" << gy
                  << " event_x=" << x << " event_y=" << y
                  << " contact_mask=0x" << std::hex << (unsigned)contact_buttons_ << std::dec << "\n";
#endif
    }

    void pushGuestMouseMotionEvent(Runtime &rt, int hx, int hy, uint8_t buttons) {
        GuestSdl12Event out;
        auto [gx, gy] = mapHostPointToGuest(hx, hy);
        hostWindowMouseMotion(rt, gx, gy, buttons);
        const int xrel = (last_motion_gx_ >= 0) ? (gx - last_motion_gx_) : 0;
        const int yrel = (last_motion_gy_ >= 0) ? (gy - last_motion_gy_) : 0;
        last_motion_gx_ = gx;
        last_motion_gy_ = gy;
        if (buttons) { contact_host_x_ = hx; contact_host_y_ = hy; }
        out.bytes[0] = 4; /* SDL_MOUSEMOTION */
        out.bytes[1] = 0; /* which */
        out.bytes[2] = buttons; /* SDL_BUTTON_*MASK state */
        uint16_t x = clampU16Coord(gx, 319);
        uint16_t y = clampU16Coord(gy, 239);
        std::memcpy(out.bytes + 4, &x, sizeof(x));
        std::memcpy(out.bytes + 6, &y, sizeof(y));
        int16_t rx = (int16_t)std::max(-32768, std::min(32767, xrel));
        int16_t ry = (int16_t)std::max(-32768, std::min(32767, yrel));
        std::memcpy(out.bytes + 8, &rx, sizeof(rx));   /* xrel */
        std::memcpy(out.bytes + 10, &ry, sizeof(ry));  /* yrel */
        guest_event_queue_.push_back(out);
#if defined(CAANOO_INPUT_DEBUG)
        std::cerr << "input-dbg: queue MOUSEMOTION gx=" << gx << " gy=" << gy
                  << " xrel=" << xrel << " yrel=" << yrel
                  << " state=0x" << std::hex << (unsigned)buttons << std::dec << "\n";
#endif
    }

    // Re-emit the held contact position once per presented frame so the guest sees
    // the continuous position stream a real resistive touchscreen would produce.
    // Without this, holding the pointer still (drag/hold/select) yields no motion
    // events on desktop SDL2 and the guest never updates the contact position.
    void emitHeldContactMotion(Runtime &rt) {
        if (!contact_buttons_) return;
        pushGuestMouseMotionEvent(rt, contact_host_x_, contact_host_y_, contact_buttons_);
    }

    void pushGuestKeyboardEvent(bool down) {
        GuestSdl12Event out;
        out.bytes[0] = down ? 2 : 3; /* SDL_KEYDOWN/UP */
        out.bytes[2] = down ? 1 : 0;
        guest_event_queue_.push_back(out);
    }

    void pumpSdlEventsOnly() {
        if (!SDL_PollEvent) return;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            /* During window bootstrap, only pump SDL so Wayland/X11 can create
             * and map the native toplevel. Input remapping is handled by
             * pumpInput() once the runtime is available.  Do not drop close
             * requests here: Qt launches the runtime in-process, and a close
             * event lost during bootstrap leaves the game running headless.
             */
            if (ev.type == SDL_QUIT) {
                std::cerr << "input: SDL quit requested during window bootstrap\n";
                requestRuntimeStop(0);
            }
#if defined(CAANOO_HAVE_SDL2_HEADERS)
            if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                std::cerr << "input: SDL window close requested during window bootstrap\n";
                requestRuntimeStop(0);
            }
#endif
        }
    }

    void pumpInput(Runtime &rt) {
        if (!SDL_PollEvent || !video_ready_) return;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
                const int sym = sdlEventKeySym(ev);
                const int mod = sdlEventKeyMod(ev);
                const bool down = ev.type == SDL_KEYDOWN;
                if (down && sym == SDLK_F7) {
                    cycleScaleMode();
                    continue;
                }
                if (down && (sym == SDLK_F11 || (sym == SDLK_RETURN && (mod & KMOD_ALT)))) {
                    toggleFullscreen();
                    continue;
                }
                if (down && sym == SDLK_ESCAPE && window_fullscreen_) {
                    toggleFullscreen();
                    continue;
                }
                if (down && (sym == 'c' || sym == 'C') && (mod & KMOD_CTRL)) {
                    std::cerr << "input: Ctrl+C requested force exit\n";
                    requestRuntimeStop(130);
                    continue;
                }
                hostWindowKeyEvent(rt, sdlToCommonKey(sym), down);
                pushGuestKeyboardEvent(down);
            } else if (ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP) {
#if defined(CAANOO_INPUT_DEBUG)
                std::cerr << "input-dbg: SDL2 MOUSEBUTTON" << (ev.type == SDL_MOUSEBUTTONDOWN ? "DOWN" : "UP")
                          << " btn=" << (unsigned)ev.button.button << " hx=" << ev.button.x
                          << " hy=" << ev.button.y << "\n";
#endif
                pushGuestMouseButtonEvent(rt, ev.type == SDL_MOUSEBUTTONDOWN ? 5 : 6,
                                          (uint8_t)ev.button.button, ev.type == SDL_MOUSEBUTTONDOWN,
                                          ev.button.x, ev.button.y);
            } else if (ev.type == SDL_MOUSEMOTION) {
                const uint8_t buttons = (uint8_t)(ev.motion.state & 0xff);
#if defined(CAANOO_INPUT_DEBUG)
                std::cerr << "input-dbg: SDL2 MOUSEMOTION hx=" << ev.motion.x << " hy=" << ev.motion.y
                          << " state=0x" << std::hex << (unsigned)buttons << std::dec
                          << (buttons ? "" : " (hover, dropped)") << "\n";
#endif
                /* The Caanoo/Wiz touchscreen is contact-only; it has no host
                 * cursor-hover equivalent.  SDL2 emits a zero-button motion
                 * when a desktop pointer merely enters the window.  Forwarding
                 * that as an SDL 1.2 mouse/touch event makes Propis take its
                 * shutdown path as soon as the pointer crosses the game area.
                 * Only expose motion while a button/contact is held. */
                if (buttons) pushGuestMouseMotionEvent(rt, ev.motion.x, ev.motion.y, buttons);
            } else if (ev.type == SDL_WINDOWEVENT) {
#if defined(CAANOO_HAVE_SDL2_HEADERS)
                if (ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                    pushGuestQuitEvent();
                    std::cerr << "input: SDL GLES window close requested runtime exit\n";
                    requestRuntimeStop(0);
                    continue;
                }
                if (ev.window.event == SDL_WINDOWEVENT_RESIZED || ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                    updatePresentConfig();
                    restoreGuestViewport();
                }
#endif
            } else if (ev.type == SDL_QUIT) {
                pushGuestQuitEvent();
                std::cerr << "input: SDL quit requested runtime exit\n";
                requestRuntimeStop(0);
            }
        }
    }

    void pumpInputFromMediaPoll(Runtime &rt) {
        if (!video_ready_) return;
        pumpInput(rt);
    }

    void *proc(const char *name) {
        if (using_gles1vk_ && gles_) {
            void *p = dlsym(gles_, name);
            if (p) return p;
        }
        if (eglGetProcAddress) {
            void *p = reinterpret_cast<void*>(eglGetProcAddress(name));
            if (p) return p;
        }
        if (gles_) {
            void *p = dlsym(gles_, name);
            if (p) return p;
        }
        if (SDL_GL_GetProcAddress) {
            void *p = SDL_GL_GetProcAddress(name);
            if (p) return p;
        }
        return nullptr;
    }

    void loadGlSymbols() {
        if (manual_egl_active_) {
            if (eglMakeCurrent && host_egl_display_ && host_egl_surface_ && host_egl_context_) {
                eglMakeCurrent(host_egl_display_, host_egl_surface_, host_egl_surface_, host_egl_context_);
            }
        } else if (context_ && window_ && SDL_GL_MakeCurrent) {
            SDL_GL_MakeCurrent(window_, context_);
        }
        if (gl_loaded_) return;
        gl_loaded_ = true;
        glAlphaFunc = reinterpret_cast<decltype(glAlphaFunc)>(proc("glAlphaFunc"));
        glBindTexture = reinterpret_cast<decltype(glBindTexture)>(proc("glBindTexture"));
        glBlendFunc = reinterpret_cast<decltype(glBlendFunc)>(proc("glBlendFunc"));
        glClear = reinterpret_cast<decltype(glClear)>(proc("glClear"));
        glClearColor = reinterpret_cast<decltype(glClearColor)>(proc("glClearColor"));
        glColor4f = reinterpret_cast<decltype(glColor4f)>(proc("glColor4f"));
        glOrthof = reinterpret_cast<decltype(glOrthof)>(proc("glOrthof"));
        glActiveTexture = reinterpret_cast<decltype(glActiveTexture)>(proc("glActiveTexture"));
        glClientActiveTexture = reinterpret_cast<decltype(glClientActiveTexture)>(proc("glClientActiveTexture"));
        glColorPointer = reinterpret_cast<decltype(glColorPointer)>(proc("glColorPointer"));
        glCompressedTexImage2D = reinterpret_cast<decltype(glCompressedTexImage2D)>(proc("glCompressedTexImage2D"));
        glDeleteTextures = reinterpret_cast<decltype(glDeleteTextures)>(proc("glDeleteTextures"));
        glDisable = reinterpret_cast<decltype(glDisable)>(proc("glDisable"));
        glDisableClientState = reinterpret_cast<decltype(glDisableClientState)>(proc("glDisableClientState"));
        glDrawArrays = reinterpret_cast<decltype(glDrawArrays)>(proc("glDrawArrays"));
        glEnable = reinterpret_cast<decltype(glEnable)>(proc("glEnable"));
        glEnableClientState = reinterpret_cast<decltype(glEnableClientState)>(proc("glEnableClientState"));
        glFrustumx = reinterpret_cast<decltype(glFrustumx)>(proc("glFrustumx"));
        glGenTextures = reinterpret_cast<decltype(glGenTextures)>(proc("glGenTextures"));
        glLoadIdentity = reinterpret_cast<decltype(glLoadIdentity)>(proc("glLoadIdentity"));
        glPushMatrix = reinterpret_cast<decltype(glPushMatrix)>(proc("glPushMatrix"));
        glPopMatrix = reinterpret_cast<decltype(glPopMatrix)>(proc("glPopMatrix"));
        glMatrixMode = reinterpret_cast<decltype(glMatrixMode)>(proc("glMatrixMode"));
        glOrthox = reinterpret_cast<decltype(glOrthox)>(proc("glOrthox"));
        glRotatef = reinterpret_cast<decltype(glRotatef)>(proc("glRotatef"));
        glScalef = reinterpret_cast<decltype(glScalef)>(proc("glScalef"));
        glShadeModel = reinterpret_cast<decltype(glShadeModel)>(proc("glShadeModel"));
        glTexCoordPointer = reinterpret_cast<decltype(glTexCoordPointer)>(proc("glTexCoordPointer"));
        glTexEnvf = reinterpret_cast<decltype(glTexEnvf)>(proc("glTexEnvf"));
        glTexEnvi = reinterpret_cast<decltype(glTexEnvi)>(proc("glTexEnvi"));
        glTexEnvfv = reinterpret_cast<decltype(glTexEnvfv)>(proc("glTexEnvfv"));
        glTexImage2D = reinterpret_cast<decltype(glTexImage2D)>(proc("glTexImage2D"));
        glTexSubImage2D = reinterpret_cast<decltype(glTexSubImage2D)>(proc("glTexSubImage2D"));
        glTexParameteri = reinterpret_cast<decltype(glTexParameteri)>(proc("glTexParameteri"));
        glReadPixels = reinterpret_cast<decltype(glReadPixels)>(proc("glReadPixels"));
        glPixelStorei = reinterpret_cast<decltype(glPixelStorei)>(proc("glPixelStorei"));
        glTranslatef = reinterpret_cast<decltype(glTranslatef)>(proc("glTranslatef"));
        glVertexPointer = reinterpret_cast<decltype(glVertexPointer)>(proc("glVertexPointer"));
        glViewport = reinterpret_cast<decltype(glViewport)>(proc("glViewport"));
        if (!logged_gl_provider_) {
            logged_gl_provider_ = true;
            const std::string path = loadedPathForAddress(reinterpret_cast<void*>(glDrawArrays));
            if (!path.empty()) {
                std::cerr << "gles: GLES entrypoints resolved from " << path << "\n";
                if (using_gles1vk_ && !gles_provider_path_.empty() && path != gles_provider_path_) {
                    std::cerr << "gles: warning: gles1vk EGL is active but glDrawArrays resolved from "
                              << path << " instead of " << gles_provider_path_ << "\n";
                }
            }
        }
        if (!glDrawArrays || !glTexImage2D || !glVertexPointer) {
            std::cerr << "gles: warning: GLESv1 symbol set incomplete; missing calls will be no-ops.\n";
        }
    }

    const char *error() const { return SDL_GetError ? SDL_GetError() : "unknown"; }

    static unsigned long sdlToCommonKey(int key) {
        switch (key) {
            case SDLK_BACKSPACE: return 0xff08;
            case SDLK_TAB: return 0xff09;
            case SDLK_RETURN: return 0xff0d;
            case SDLK_ESCAPE: return 0xff1b;
            case SDLK_LEFT: return 0xff51;
            case SDLK_UP: return 0xff52;
            case SDLK_RIGHT: return 0xff53;
            case SDLK_DOWN: return 0xff54;
            case SDLK_KP_ENTER: return 0xff8d;
            default: return (key >= 0 && key < 128) ? (unsigned long)key : 0ul;
        }
    }

    void *sdl2_ = nullptr;
    void *egl_ = nullptr;
    void *gles_ = nullptr;
    bool load_attempted_ = false;
    bool available_ = false;
    bool force_headless_ = false;
    bool video_ready_ = false;
    bool gl_loaded_ = false;
    bool egl_loaded_ = false;
    bool egl_ready_ = false;
    bool window_failed_ = false;
    bool window_opengl_ = false;
    bool window_vulkan_ = false;
    bool window_resizable_ = true;
    bool window_fullscreen_ = false;
    bool window_embedded_ = false;
    uint64_t embedded_window_handle_ = 0;
    int embedded_window_width_ = 320;
    int embedded_window_height_ = 240;
    int present_drawable_w_ = 320;
    int present_drawable_h_ = 240;
    int present_x_ = 0;
    int present_y_ = 0;
    int present_w_ = 320;
    int present_h_ = 240;
    GLint guest_viewport_x_ = 0;
    GLint guest_viewport_y_ = 0;
    GLsizei guest_viewport_w_ = 320;
    GLsizei guest_viewport_h_ = 240;
    bool manual_egl_active_ = false;
    bool force_mesa_provider_ = false;
    bool using_gles1vk_ = false;
    bool logged_gl_provider_ = false;
    bool sdl_vulkan_ready_ = false;
    ScaleMode scale_mode_ = ScaleMode::KeepAspect;
    std::string egl_provider_path_;
    std::string gles_provider_path_;
    G1vkVulkanSurfaceProvider vulkan_surface_provider_;
    SDL_Window *window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    EGLDisplay host_egl_display_ = nullptr;
    EGLConfig host_egl_config_ = nullptr;
    EGLSurface host_egl_surface_ = nullptr;
    EGLContext host_egl_context_ = nullptr;

    int (*SDL_InitSubSystem)(uint32_t) = nullptr;
    void (*SDL_QuitSubSystem)(uint32_t) = nullptr;
    int (*SDL_SetHint)(const char*, const char*) = nullptr;
    SDL_Window *(*SDL_CreateWindow)(const char*, int, int, int, int, uint32_t) = nullptr;
    SDL_Window *(*SDL_CreateWindowFrom)(const void*) = nullptr;
    void (*SDL_DestroyWindow)(SDL_Window*) = nullptr;
    int (*SDL_SetWindowFullscreen)(SDL_Window*, uint32_t) = nullptr;
    uint32_t (*SDL_GetWindowFlags)(SDL_Window*) = nullptr;
    void (*SDL_SetWindowMinimumSize)(SDL_Window*, int, int) = nullptr;
    void (*SDL_SetWindowResizable)(SDL_Window*, SDL_bool) = nullptr;
    void (*SDL_GetWindowSize)(SDL_Window*, int*, int*) = nullptr;
    int (*SDL_GL_SetAttribute)(int, int) = nullptr;
    int (*SDL_GL_LoadLibrary)(const char*) = nullptr;
    SDL_GLContext (*SDL_GL_CreateContext)(SDL_Window*) = nullptr;
    void (*SDL_GL_DeleteContext)(SDL_GLContext) = nullptr;
    int (*SDL_GL_MakeCurrent)(SDL_Window*, SDL_GLContext) = nullptr;
    void (*SDL_GL_SwapWindow)(SDL_Window*) = nullptr;
    int (*SDL_GL_SetSwapInterval)(int) = nullptr;
    void *(*SDL_GL_GetProcAddress)(const char*) = nullptr;
    void (*SDL_GL_GetDrawableSize)(SDL_Window*, int*, int*) = nullptr;
    int (*SDL_PollEvent)(SDL_Event*) = nullptr;
    void (*SDL_PumpEvents_p)() = nullptr;
    const char *(*SDL_GetError)() = nullptr;
    const char *(*SDL_GetCurrentVideoDriver)() = nullptr;
    int (*SDL_Vulkan_LoadLibrary)(const char*) = nullptr;
    SDL_bool (*SDL_Vulkan_GetInstanceExtensions)(SDL_Window*, unsigned int*, const char**) = nullptr;
    SDL_bool (*SDL_Vulkan_CreateSurface)(SDL_Window*, void*, uint64_t*) = nullptr;
    void (*SDL_Vulkan_GetDrawableSize)(SDL_Window*, int*, int*) = nullptr;
#if defined(CAANOO_HAVE_SDL2_HEADERS)
    SDL_bool (*SDL_GetWindowWMInfo)(SDL_Window*, SDL_SysWMinfo*) = nullptr;
#endif

    EGLDisplay (*eglGetDisplay)(void*) = nullptr;
    EGLDisplay (*eglGetPlatformDisplayEXT)(EGLint, void*, const EGLint*) = nullptr;
    EGLBoolean (*eglInitialize)(EGLDisplay, EGLint*, EGLint*) = nullptr;
    EGLBoolean (*eglBindAPI)(EGLenum) = nullptr;
    EGLBoolean (*eglChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*) = nullptr;
    EGLSurface (*eglCreateWindowSurface)(EGLDisplay, EGLConfig, void*, const EGLint*) = nullptr;
    EGLSurface (*eglCreatePlatformWindowSurfaceEXT)(EGLDisplay, EGLConfig, void*, const EGLint*) = nullptr;
    EGLContext (*eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*) = nullptr;
    EGLBoolean (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
    EGLBoolean (*eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*eglSwapInterval)(EGLDisplay, EGLint) = nullptr;
    EGLBoolean (*eglDestroyContext)(EGLDisplay, EGLContext) = nullptr;
    EGLBoolean (*eglDestroySurface)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*eglTerminate)(EGLDisplay) = nullptr;
    void *(*eglGetProcAddress)(const char*) = nullptr;

    void (*glAlphaFunc)(GLenum, GLclampf) = nullptr;
    void (*glBindTexture)(GLenum, GLuint) = nullptr;
    void (*glBlendFunc)(GLenum, GLenum) = nullptr;
    void (*glClear)(GLbitfield) = nullptr;
    void (*glClearColor)(GLclampf, GLclampf, GLclampf, GLclampf) = nullptr;
    void (*glColor4f)(GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
    void (*glOrthof)(GLfloat, GLfloat, GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
    void (*glActiveTexture)(GLenum) = nullptr;
    void (*glClientActiveTexture)(GLenum) = nullptr;
    void (*glColorPointer)(GLint, GLenum, GLsizei, const void*) = nullptr;
    void (*glCompressedTexImage2D)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*) = nullptr;
    void (*glDeleteTextures)(GLsizei, const GLuint*) = nullptr;
    void (*glDisable)(GLenum) = nullptr;
    void (*glDisableClientState)(GLenum) = nullptr;
    void (*glDrawArrays)(GLenum, GLint, GLsizei) = nullptr;
    void (*glEnable)(GLenum) = nullptr;
    void (*glEnableClientState)(GLenum) = nullptr;
    void (*glFrustumx)(GLfixed, GLfixed, GLfixed, GLfixed, GLfixed, GLfixed) = nullptr;
    void (*glGenTextures)(GLsizei, GLuint*) = nullptr;
    void (*glLoadIdentity)() = nullptr;
    void (*glPushMatrix)() = nullptr;
    void (*glPopMatrix)() = nullptr;
    void (*glMatrixMode)(GLenum) = nullptr;
    void (*glOrthox)(GLfixed, GLfixed, GLfixed, GLfixed, GLfixed, GLfixed) = nullptr;
    void (*glRotatef)(GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
    void (*glScalef)(GLfloat, GLfloat, GLfloat) = nullptr;
    void (*glShadeModel)(GLenum) = nullptr;
    void (*glTexCoordPointer)(GLint, GLenum, GLsizei, const void*) = nullptr;
    void (*glTexEnvf)(GLenum, GLenum, GLfloat) = nullptr;
    void (*glTexEnvi)(GLenum, GLenum, GLint) = nullptr;
    void (*glTexEnvfv)(GLenum, GLenum, const GLfloat*) = nullptr;
    void (*glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) = nullptr;
    void (*glTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*) = nullptr;
    GLuint current_texture_2d_ = 0;
    std::unordered_map<GLuint, TexImageKey> last_tex_image_;
    GLint default_tex_min_filter_ = 0x2600; /* GL_NEAREST */
    GLint default_tex_mag_filter_ = 0x2600;
    GLint default_tex_wrap_s_ = 0x812F;     /* GL_CLAMP_TO_EDGE */
    GLint default_tex_wrap_t_ = 0x812F;
    GLuint movie_tex_ = 0;
    int movie_tex_w_ = 0;
    int movie_tex_h_ = 0;
    GLuint composite_tex_ = 0;
    int composite_tex_w_ = 0;
    int composite_tex_h_ = 0;
    GLuint startup_tex_ = 0;
    int startup_tex_w_ = 0;
    int startup_tex_h_ = 0;
    bool logged_gles1vk_movie_composite_ = false;
    bool os_window_requested_ = false;
    bool guest_swap_seen_ = false;
    bool guest_draw_seen_ = false;
    bool initial_window_commit_done_ = false;
    bool startup_texture_presented_ = false;
    bool frame_dump_configured_ = false;
    std::string frame_dump_prefix_;
    std::vector<uint64_t> frame_dump_targets_;
    std::deque<GuestSdl12Event> guest_event_queue_;
    // Emulated resistive-touchscreen contact state.  A real Caanoo touchscreen
    // reports the contact position continuously while pressed; desktop SDL2 only
    // emits motion when the cursor actually moves.  We track the held contact and
    // re-emit the position every presented frame so games that read the drag
    // position from SDL_MOUSEMOTION (e.g. Propis drag/hold/select) keep working.
    uint8_t contact_buttons_ = 0;     // SDL button mask currently held
    int contact_host_x_ = 0;          // last host-window contact position
    int contact_host_y_ = 0;
    int last_motion_gx_ = -1;         // last guest motion position (for xrel/yrel)
    int last_motion_gy_ = -1;
    // Multiplier applied ONLY to mouse-button-up (touch-release) coordinates.
    // Propis' gesture detector halves the release coordinate (an internal >>1)
    // when computing swipe direction, expecting raw 640x480 digitizer values
    // while the press position stays in 320x240 surface space.  Sending the
    // release at 2x cancels that >>1 so swipes resolve correctly without moving
    // the press/selection position.  1 = unchanged (default, other titles).
    int release_coord_scale_ = 1;
    void (*glTexParameteri)(GLenum, GLenum, GLint) = nullptr;
    void (*glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) = nullptr;
    void (*glPixelStorei)(GLenum, GLint) = nullptr;
    void (*glTranslatef)(GLfloat, GLfloat, GLfloat) = nullptr;
    void (*glVertexPointer)(GLint, GLenum, GLsizei, const void*) = nullptr;
    void (*glViewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
};

static void registerSdl2Gles(Runtime &rt) {
    auto &g = Sdl2Gles1::instance();

    rt.registerHostcall("eglGetDisplay", [&g](Runtime&r){ return g.displayHandle(r); });
    rt.registerHostcall("eglInitialize", [](Runtime&r){ if(r.r(1)) r.mem().write32(r.r(1),1); if(r.r(2)) r.mem().write32(r.r(2),4); return 1u; });
    rt.registerHostcall("eglGetConfigs", [&g](Runtime&r){ if(r.r(1) && r.r(2)>0) r.mem().write32(r.r(1), g.configHandle(r)); if(r.r(3)) r.mem().write32(r.r(3),1); return 1u; });
    rt.registerHostcall("eglChooseConfig", [&g](Runtime&r){ if(r.r(2) && r.r(3)>0) r.mem().write32(r.r(2), g.configHandle(r)); if(r.stackArg(0)) r.mem().write32(r.stackArg(0),1); return 1u; });
    rt.registerHostcall("OS_CreateWindow", [&g](Runtime&r){
        g.markOsWindowRequested();
        return g.ensureWindow(false) ? 1u : 0u;
    });
    rt.registerHostcall("eglCreateWindowSurface", [&g](Runtime&r){ return g.ensureWindow(false) ? g.surfaceHandle(r) : 1u; });
    rt.registerHostcall("eglCreateContext", [&g](Runtime&r){ (void)r; return g.ensureContext() ? g.contextHandle(r) : 1u; });
    rt.registerHostcall("eglMakeCurrent", [&g](Runtime&r){
        bool ok = g.makeCurrent();
        if (ok) g.commitInitialOsWindowFrame(r, "eglMakeCurrent");
        return ok ? 1u : 1u;
    });
    rt.registerHostcall("eglDestroyContext", [&g](Runtime&r){ r.releaseHandle(r.r(1)); return 1u; });
    rt.registerHostcall("eglDestroySurface", [&g](Runtime&r){ r.releaseHandle(r.r(1)); return 1u; });
    rt.registerHostcall("eglTerminate", [&g](Runtime&r){ g.terminate(); r.releaseHandle(r.r(0)); return 1u; });
    rt.registerHostcall("eglSwapBuffers", [&g](Runtime&r){ g.markGuestSwap(); g.swap(r); r.presentFrame(); return 1u; });

    rt.registerHostcall("glAlphaFunc", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glAlphaFunc) g.glAlphaFunc((GLenum)r.r(0), rf(r.r(1))); return 0u; });
    rt.registerHostcall("glBindTexture", [&g](Runtime&r){
        g.loadGlSymbols();
        constexpr GLenum GL_TEXTURE_2D_ = 0x0DE1;
        GLenum target = (GLenum)r.r(0);
        GLuint tex = (GLuint)r.r(1);
        if (target == GL_TEXTURE_2D_) g.current_texture_2d_ = tex;
        if(g.glBindTexture) {
            g.glBindTexture(target, tex);
        }
        return 0u;
    });
    rt.registerHostcall("glBlendFunc", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glBlendFunc) g.glBlendFunc((GLenum)r.r(0), (GLenum)r.r(1)); return 0u; });
    rt.registerHostcall("glClear", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glClear) g.glClear((GLbitfield)r.r(0)); g.drawMovieBackground(r); return 0u; });
    rt.registerHostcall("glClearColor", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glClearColor) g.glClearColor(rf(r.r(0)), rf(r.r(1)), rf(r.r(2)), rf(r.r(3))); return 0u; });
    rt.registerHostcall("glColorPointer", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glColorPointer) g.glColorPointer((GLint)r.r(0), (GLenum)r.r(1), (GLsizei)r.r(2), armPtr(r,r.r(3))); return 0u; });
    rt.registerHostcall("glCompressedTexImage2D", [&g](Runtime&r){
        g.loadGlSymbols();
        if (g.glCompressedTexImage2D) {
            GLsizei image_size = (GLsizei)r.stackArg(2);
            g.glCompressedTexImage2D((GLenum)r.r(0), (GLint)r.r(1), (GLenum)r.r(2), (GLsizei)r.r(3), (GLsizei)r.stackArg(0), (GLint)r.stackArg(1), image_size, armPtr(r, r.stackArg(3), image_size));
        }
        return 0u;
    });
    rt.registerHostcall("glDeleteTextures", [&g](Runtime&r){
        g.loadGlSymbols();
        GLsizei n = (GLsizei)r.r(0);
        const GLuint *ids = (const GLuint*)armPtr(r, r.r(1), (size_t)std::max<GLsizei>(0,n)*4u);
        if (ids && n > 0) {
            for (GLsizei i = 0; i < n; ++i) g.last_tex_image_.erase(ids[i]);
        }
        if(g.glDeleteTextures) g.glDeleteTextures(n, ids);
        return 0u;
    });
    rt.registerHostcall("glDisable", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glDisable) g.glDisable((GLenum)r.r(0)); return 0u; });
    rt.registerHostcall("glDisableClientState", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glDisableClientState) g.glDisableClientState((GLenum)r.r(0)); return 0u; });
    rt.registerHostcall("glDrawArrays", [&g](Runtime&r){ g.loadGlSymbols(); g.markGuestDraw(); if(g.glDrawArrays) g.glDrawArrays((GLenum)r.r(0), (GLint)r.r(1), (GLsizei)r.r(2)); return 0u; });
    rt.registerHostcall("glEnable", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glEnable) g.glEnable((GLenum)r.r(0)); return 0u; });
    rt.registerHostcall("glEnableClientState", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glEnableClientState) g.glEnableClientState((GLenum)r.r(0)); return 0u; });
    rt.registerHostcall("glFrustumx", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glFrustumx) g.glFrustumx((GLfixed)r.r(0), (GLfixed)r.r(1), (GLfixed)r.r(2), (GLfixed)r.r(3), (GLfixed)r.stackArg(0), (GLfixed)r.stackArg(1)); return 0u; });
    rt.registerHostcall("glGenTextures", [&g](Runtime&r){
        g.loadGlSymbols();
        GLsizei n = (GLsizei)r.r(0);
        std::vector<GLuint> tmp(std::max<GLsizei>(0,n));
        if(g.glGenTextures && n > 0) g.glGenTextures(n, tmp.data()); else for(GLsizei i=0;i<n;i++) tmp[(size_t)i]=(GLuint)(i+1);
        for(GLsizei i=0;i<n;i++) r.mem().write32(r.r(1) + (uint32_t)i*4u, tmp[(size_t)i]);
        return 0u;
    });
    rt.registerHostcall("glLoadIdentity", [&g](Runtime&){ g.loadGlSymbols(); if(g.glLoadIdentity) g.glLoadIdentity(); return 0u; });
    rt.registerHostcall("glMatrixMode", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glMatrixMode) g.glMatrixMode((GLenum)r.r(0)); return 0u; });
    rt.registerHostcall("glOrthox", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glOrthox) g.glOrthox((GLfixed)r.r(0), (GLfixed)r.r(1), (GLfixed)r.r(2), (GLfixed)r.r(3), (GLfixed)r.stackArg(0), (GLfixed)r.stackArg(1)); return 0u; });
    rt.registerHostcall("glRotatef", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glRotatef) g.glRotatef(rf(r.r(0)), rf(r.r(1)), rf(r.r(2)), rf(r.r(3))); return 0u; });
    rt.registerHostcall("glScalef", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glScalef) g.glScalef(rf(r.r(0)), rf(r.r(1)), rf(r.r(2))); return 0u; });
    rt.registerHostcall("glShadeModel", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glShadeModel) g.glShadeModel((GLenum)r.r(0)); return 0u; });
    rt.registerHostcall("glTexCoordPointer", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glTexCoordPointer) g.glTexCoordPointer((GLint)r.r(0), (GLenum)r.r(1), (GLsizei)r.r(2), armPtr(r,r.r(3))); return 0u; });
    rt.registerHostcall("glTexEnvf", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glTexEnvf) g.glTexEnvf((GLenum)r.r(0), (GLenum)r.r(1), rf(r.r(2))); return 0u; });
    rt.registerHostcall("glTexEnvfv", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glTexEnvfv) g.glTexEnvfv((GLenum)r.r(0), (GLenum)r.r(1), (const GLfloat*)armPtr(r,r.r(2),4)); return 0u; });
    rt.registerHostcall("glTexImage2D", [&g](Runtime&r){
        g.loadGlSymbols();
        GLenum target = (GLenum)r.r(0);
        GLint level = (GLint)r.r(1);
        GLint internal_format = (GLint)r.r(2);
        GLsizei w = (GLsizei)r.r(3);
        GLsizei h = (GLsizei)r.stackArg(0);
        GLint border = (GLint)r.stackArg(1);
        GLenum format = (GLenum)r.stackArg(2);
        GLenum type = (GLenum)r.stackArg(3);
        size_t bytes = g.pixelBytes(w, h, format, type);
        const void *pixels = armPtr(r, r.stackArg(4), bytes ? bytes : 1);
        constexpr GLenum GL_RGBA_ = 0x1908;
        constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
        std::vector<uint8_t> rgba_upload;
        const void *upload_pixels = pixels;
        GLint upload_internal = internal_format;
        GLenum upload_format = format;
        GLenum upload_type = type;
        size_t upload_bytes = bytes;
        if (pixels && g.convertTexImageToRgba(w, h, format, type, pixels, rgba_upload)) {
            /* Normalize guest GLES 1.x texture formats to RGBA8 before handing
             * them to desktop/gles1vk providers.  Caanoo titles commonly use
             * GL_ALPHA/LUMINANCE or 16-bit texture uploads for dynamic glyph
             * atlases; some host providers accept the call but do not preserve
             * the ES 1.1 sampling semantics, which makes text quads vanish. */
            upload_pixels = rgba_upload.data();
            upload_internal = GL_RGBA_;
            upload_format = GL_RGBA_;
            upload_type = GL_UNSIGNED_BYTE_;
            upload_bytes = rgba_upload.size();
        }
        if(g.glTexImage2D) {
            if (!g.shouldSkipRepeatedTexImage(target, level, w, h, upload_internal, upload_format, upload_type, upload_pixels, upload_bytes)) {
                g.glTexImage2D(target, level, upload_internal, w, h, border, upload_format, upload_type, upload_pixels);
                g.presentStartupTextureIfUseful(r, w, h, upload_format, upload_type, upload_pixels, upload_bytes);
            }
        }
        return 0u;
    });
    rt.registerHostcall("glTextureDither", [](Runtime&){ return 0u; });
    rt.registerHostcall("glTexParameteri", [&g](Runtime&r){
        g.loadGlSymbols();
        constexpr GLenum GL_TEXTURE_2D_ = 0x0DE1;
        GLenum target = (GLenum)r.r(0);
        GLenum pname = (GLenum)r.r(1);
        GLint param = (GLint)r.r(2);
        if (target == GL_TEXTURE_2D_ && g.current_texture_2d_ == 0) {
            if (pname == 0x2801) g.default_tex_min_filter_ = param;
            else if (pname == 0x2800) g.default_tex_mag_filter_ = param;
            else if (pname == 0x2802) g.default_tex_wrap_s_ = param;
            else if (pname == 0x2803) g.default_tex_wrap_t_ = param;
        }
        if(g.glTexParameteri) g.glTexParameteri(target, pname, param);
        return 0u;
    });
    rt.registerHostcall("glTranslatef", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glTranslatef) g.glTranslatef(rf(r.r(0)), rf(r.r(1)), rf(r.r(2))); return 0u; });
    rt.registerHostcall("glVertexPointer", [&g](Runtime&r){ g.loadGlSymbols(); if(g.glVertexPointer) g.glVertexPointer((GLint)r.r(0), (GLenum)r.r(1), (GLsizei)r.r(2), armPtr(r,r.r(3))); return 0u; });
    rt.registerHostcall("glViewport", [&g](Runtime&r){ g.applyGuestViewport((GLint)r.r(0), (GLint)r.r(1), (GLsizei)r.r(2), (GLsizei)r.r(3)); return 0u; });
}

} // namespace

void hostPumpWindowInput(Runtime &rt) {
    Sdl2Gles1::instance().pumpInputFromMediaPoll(rt);
}

bool hostPollWindowSdl12Event(Runtime &rt, uint32_t guest_event_addr) {
    return Sdl2Gles1::instance().pollGuestSdl12Event(rt, guest_event_addr);
}

bool hostUsingLegacyOsWindowGles() {
    return Sdl2Gles1::instance().usingLegacyOsWindow();
}

void registerGlesHostcalls(Runtime &rt) {
    std::string backend = lower(rt.options().gles_backend);
    if (backend.empty()) backend = "stub";
    if (backend != "stub" && backend != "mesa" && backend != "auto" && backend != "sdl2") {
        std::cerr << "gles: unknown backend '" << rt.options().gles_backend << "'; using stub.\n";
        backend = "stub";
    }
    if (backend == "mesa" || backend == "auto" || backend == "sdl2") {
        bool required = backend == "mesa" || backend == "sdl2";
        if (Sdl2Gles1::instance().load(required || rt.options().trace_hostcalls, backend == "mesa")) {
            Sdl2Gles1::instance().configureOptions(rt.options(), required || rt.options().trace_hostcalls);
            registerSdl2Gles(rt);
            return;
        }
        if (required) {
            std::cerr << "gles: requested SDL2/Mesa GLES backend is unavailable; registering compatibility stubs so the game can still run.\n";
        }
    }
    GlesStub::registerAll(rt);
}

// Tear down the process-lifetime GLES backend (host SDL2 window, GL/EGL context,
// video subsystem).  Normally the guest drives this through eglTerminate, but a
// forced stop from the Qt frontend never reaches guest cleanup, so the host
// window would otherwise linger after the run loop exits.  terminate() guards on
// null handles, so calling it when nothing was initialized is a no-op.
void shutdownGlesBackend() {
    Sdl2Gles1::instance().terminate();
}

// Between in-process launches: keep the host window/context alive and only clear
// per-run presentation state, so the next game reuses the working gles1vk window.
void resetGlesBackendForNewRun() {
    Sdl2Gles1::instance().softResetForNewRun();
}

} // namespace caanoo
