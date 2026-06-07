#include "elf_loader.h"
#include "runtime.h"
#include "movie_decoder.h"
#include <iostream>
#include <vector>

#ifndef CAANOO_LAYER_COMPAT_BUILD_ID
#define CAANOO_LAYER_COMPAT_BUILD_ID qt6-gallery-icon-priority-v9
#endif
#ifndef CAANOO_STRINGIFY2
#define CAANOO_STRINGIFY2(x) #x
#define CAANOO_STRINGIFY(x) CAANOO_STRINGIFY2(x)
#endif
#include <string>
#include <filesystem>
#include <cctype>
#include <stdexcept>
#include <cstdint>
#include <cstdlib>
#include <csignal>
#include <unistd.h>

using namespace caanoo;

static std::string normalizeNetworkMode(std::string v) {
    for (char &c : v) c = (char)std::tolower((unsigned char)c);
    if (v == "host" || v == "on" || v == "native" || v == "bridge") return "host";
    if (v == "offline" || v == "off" || v == "none" || v == "disabled" || v == "disable" || v == "legacy" || v == "stub") return "offline";
    throw std::runtime_error("invalid --network mode '" + v + "' (use offline/off or host)");
}

static uint32_t armBranch(uint32_t from, uint32_t to) {
    int32_t delta = (int32_t)(to - from - 8);
    if ((delta & 3) != 0 || delta < -(32 * 1024 * 1024) || delta >= (32 * 1024 * 1024))
        throw std::runtime_error("ARM branch target out of range for compatibility patch");
    return 0xea000000u | (((uint32_t)(delta >> 2)) & 0x00ffffffu);
}

static void writeArmWords(Memory &mem, uint32_t addr, const std::vector<uint32_t> &words) {
    for (size_t i = 0; i < words.size(); ++i) mem.write32(addr + (uint32_t)i * 4u, words[i]);
}

static uint32_t allocCompatTrampoline(Memory &mem, uint32_t &cursor, uint32_t target) {
    uint32_t addr = cursor;
    cursor += 8;
    if (!mem.isMapped(addr & ~0xfffu, 0x1000)) {
        mem.map(addr & ~0xfffu, 0x1000, Memory::Read | Memory::Write | Memory::Exec, "compat trampolines");
    }
    mem.write32(addr, 0xe51ff004u); // ldr pc, [pc, #-4]
    mem.write32(addr + 4, target);
    return addr;
}

static bool patchArmFunctionToHostcall(const ElfLoader &elf, Memory &mem, uint32_t &cursor,
                                       const std::string &symbol, uint32_t hostcall) {
    uint32_t addr = elf.findSymbolValue(symbol);
    if (!addr || !mem.isMapped(addr, 4)) return false;
    uint32_t tramp = allocCompatTrampoline(mem, cursor, hostcall);
    mem.write32(addr, armBranch(addr, tramp));
    std::cerr << "compat: patched " << symbol << " at 0x" << std::hex << addr
              << " -> hostcall 0x" << hostcall << " via 0x" << tramp << std::dec << "\n";
    return true;
}

struct MovieCompatState {
    bool initialized = false;
    bool playing = false;
    bool paused = false;
    uint32_t start_ms = 0;
    uint32_t paused_ms = 0;
    std::string current;
};

static MovieCompatState g_movie_compat;

static void writeMovieGlobals(const ElfLoader &elf, Runtime &rt, int state, int count, int cont) {
    auto writeSym = [&](const char *name, uint32_t value) {
        uint32_t a = elf.findSymbolValue(name);
        if (a && rt.mem().isMapped(a, 4)) rt.mem().write32(a, value);
    };
    writeSym("_ZN11MoviePlayer7m_StateE", (uint32_t)state);
    writeSym("_ZN11MoviePlayer8m_nCountE", (uint32_t)count);
    writeSym("_ZN11MoviePlayer7m_bContE", (uint32_t)cont);
    writeSym("_ZN11MoviePlayer12m_slow_videoE", 0);
    writeSym("_ZN11MoviePlayer5fb_fdE", 32);
}

static void registerMoviePlayerHostDecoder(Runtime &rt, const ElfLoader &elf) {
    rt.registerHostcall("__caanoo_movieplayer_init", [&elf](Runtime &r) -> uint32_t { moviePlayerInitHostDecoder(r, elf); return 0; });
    rt.registerHostcall("__caanoo_movieplayer_play", [&elf](Runtime &r) -> uint32_t { return moviePlayerPlayHostDecoder(r, elf); });
    rt.registerHostcall("__caanoo_movieplayer_stop", [&elf](Runtime &r) -> uint32_t { return moviePlayerStopHostDecoder(r, elf); });
    rt.registerHostcall("__caanoo_movieplayer_close", [&elf](Runtime &r) -> uint32_t { return moviePlayerCloseHostDecoder(r, elf); });
    rt.registerHostcall("__caanoo_movieplayer_pause", [&elf](Runtime &r) -> uint32_t { return moviePlayerPauseHostDecoder(r, elf); });
    rt.registerHostcall("__caanoo_movieplayer_toggle", [](Runtime &r) -> uint32_t { return moviePlayerToggleHostDecoder(r); });
    rt.registerHostcall("__caanoo_movieplayer_set_alpha", [&elf](Runtime &r) -> uint32_t { return moviePlayerSetAlphaHostDecoder(r, elf); });
}

static void registerMoviePlayerHostStub(Runtime &rt, const ElfLoader &elf) {
    rt.registerHostcall("__caanoo_movieplayer_init", [&elf](Runtime &r) -> uint32_t {
        g_movie_compat = {};
        g_movie_compat.initialized = true;
        writeMovieGlobals(elf, r, 3, 0, 0);
        if (r.options().trace_hostcalls) std::cerr << "movieplayer: Init host stub\n";
        return 0;
    });
    rt.registerHostcall("__caanoo_movieplayer_play", [&elf](Runtime &r) -> uint32_t {
        g_movie_compat.initialized = true;
        g_movie_compat.playing = true;
        g_movie_compat.paused = false;
        g_movie_compat.start_ms = r.millisecondsSinceStart();
        g_movie_compat.paused_ms = 0;
        g_movie_compat.current = r.r(0) ? r.mem().readCString(r.r(0)) : std::string();
        // Native MoviePlayer::Play leaves m_State=0 and m_nCount=1.
        writeMovieGlobals(elf, r, 0, 1, 1);
        std::cerr << "movieplayer: host stub Play(\"" << g_movie_compat.current << "\") state=0 count=1 -> 0\n";
        return 0;
    });
    rt.registerHostcall("__caanoo_movieplayer_stop", [&elf](Runtime &r) -> uint32_t {
        g_movie_compat.playing = false;
        g_movie_compat.paused = false;
        writeMovieGlobals(elf, r, 2, 0, 0);
        if (r.options().trace_hostcalls) std::cerr << "movieplayer: Stop host stub\n";
        return 0;
    });
    rt.registerHostcall("__caanoo_movieplayer_close", [&elf](Runtime &r) -> uint32_t {
        g_movie_compat = {};
        writeMovieGlobals(elf, r, 3, 0, 0);
        if (r.options().trace_hostcalls) std::cerr << "movieplayer: Close host stub\n";
        return 0;
    });
    rt.registerHostcall("__caanoo_movieplayer_pause", [&elf](Runtime &r) -> uint32_t {
        if (g_movie_compat.playing) {
            g_movie_compat.paused = !g_movie_compat.paused;
            if (g_movie_compat.paused) g_movie_compat.paused_ms = r.millisecondsSinceStart();
            else {
                uint32_t now = r.millisecondsSinceStart();
                g_movie_compat.start_ms += now - g_movie_compat.paused_ms;
                g_movie_compat.paused_ms = 0;
            }
        }
        writeMovieGlobals(elf, r, g_movie_compat.paused ? 1 : 0, g_movie_compat.playing ? 1 : 0, g_movie_compat.playing ? 1 : 0);
        std::cerr << "movieplayer: host stub Pause toggle -> state=" << (g_movie_compat.paused ? 1 : 0) << "\n";
        return 0;
    });
    rt.registerHostcall("__caanoo_movieplayer_toggle", [](Runtime &) -> uint32_t { return 0; });
    rt.registerHostcall("__caanoo_movieplayer_set_alpha", [](Runtime &) -> uint32_t { return 0; });
}

static void applyCompatibilityPatches(const ElfLoader &elf, Runtime &rt, const RuntimeOptions &opt) {
    std::cerr << "compat: applying patches mode=" << opt.movieplayer_mode << "\n";
    Memory &mem = rt.mem();
    constexpr uint32_t patchBase = 0x01f00000u;
    uint32_t patchCursor = patchBase;

    if (opt.movieplayer_mode == "hoststub" || opt.movieplayer_mode == "ffmpeg" || opt.movieplayer_mode == "decoder") {
        if (opt.movieplayer_mode == "hoststub") registerMoviePlayerHostStub(rt, elf);
        else registerMoviePlayerHostDecoder(rt, elf);
        patchArmFunctionToHostcall(elf, mem, patchCursor, "_ZN11MoviePlayer4InitEv", rt.resolveFunction("__caanoo_movieplayer_init"));
        patchArmFunctionToHostcall(elf, mem, patchCursor, "_ZN11MoviePlayer4PlayEPc", rt.resolveFunction("__caanoo_movieplayer_play"));
        patchArmFunctionToHostcall(elf, mem, patchCursor, "_ZN11MoviePlayer4StopEv", rt.resolveFunction("__caanoo_movieplayer_stop"));
        patchArmFunctionToHostcall(elf, mem, patchCursor, "_ZN11MoviePlayer5CloseEv", rt.resolveFunction("__caanoo_movieplayer_close"));
        patchArmFunctionToHostcall(elf, mem, patchCursor, "_ZN11MoviePlayer5PauseEv", rt.resolveFunction("__caanoo_movieplayer_pause"));
        patchArmFunctionToHostcall(elf, mem, patchCursor, "_ZN11MoviePlayer6ToggleEii", rt.resolveFunction("__caanoo_movieplayer_toggle"));
        patchArmFunctionToHostcall(elf, mem, patchCursor, "_ZN11MoviePlayer12SetAlphaRateEj", rt.resolveFunction("__caanoo_movieplayer_set_alpha"));
    }

    if (!opt.movieplayer_stream_guard) { mem.syncJitAddrCache(); return; }

    uint32_t streamText = elf.findSymbolValue("StreamText");
    if (!streamText || !mem.isMapped(streamText, 4)) { mem.syncJitAddrCache(); return; }

    // The embedded TCPMP/MoviePlayer code is used by several Caanoo games for
    // MMSP2 video overlays. On desktop hosts we can stub the hardware devices,
    // but the player sometimes still leaves its log/output stream as a small
    // integer sentinel, then calls StreamText(stream=0x12,...). Native Caanoo
    // firmware tolerated that path; our memory model correctly faults on the
    // resulting [stream+0x20] virtual dispatch. Guard StreamText itself so
    // invalid low pointers become no-op log writes while valid streams continue
    // through the original ARM implementation.
    uint32_t t = patchCursor;
    if (!mem.isMapped(t & ~0xfffu, 0x1000)) mem.map(t & ~0xfffu, 0x1000, Memory::Read | Memory::Write | Memory::Exec, "compat movieplayer trampolines");
    patchCursor += 64;
    std::vector<uint32_t> tramp = {
        0xe3500a01u, // cmp   r0, #0x1000       ; invalid/sentinel stream pointer?
        0x33a00000u, // movlo r0, #0
        0x312fff1eu, // bxlo  lr
        0xe3510a01u, // cmp   r1, #0x1000       ; invalid text pointer?
        0x33a00000u, // movlo r0, #0
        0x312fff1eu, // bxlo  lr
        0xe92d41f0u, // push  {r4,r5,r6,r7,r8,lr}  ; original StreamText prologue
        0xe1a08000u, // mov   r8, r0
        0xe1a00001u, // mov   r0, r1
        0xe1a06001u, // mov   r6, r1
        0xe1a07002u, // mov   r7, r2
        0xe51ff004u, // ldr   pc, [pc, #-4]
        streamText + 0x14u
    };
    writeArmWords(mem, t, tramp);
    mem.write32(streamText, armBranch(streamText, t));
    mem.syncJitAddrCache();
    std::cerr << "compat: guarded MoviePlayer StreamText at 0x" << std::hex << streamText
              << " via trampoline 0x" << t << std::dec << "\n";
}

static bool ansiEnabled() {
    return isatty(STDERR_FILENO) && std::getenv("NO_COLOR") == nullptr;
}

static std::string ansi(const char *code) {
    return ansiEnabled() ? std::string("\033[") + code + "m" : std::string();
}

static void usage(const char *argv0) {
    const std::string b = ansi("1");
    const std::string g = ansi("32");
    const std::string c = ansi("36");
    const std::string y = ansi("33");
    const std::string r = ansi("0");
    std::ostream &o = std::cerr;
    o << b << "Caanoo Linux virtualizer" << r << "\n\n";
    o << b << "Usage" << r << "\n";
    o << "  " << c << argv0 << r << " " << g << "game.gpe" << r << " [game arguments...]\n";
    o << "  " << c << argv0 << r << " [options] " << g << "game.gpe" << r << " [game arguments...]\n\n";
    o << b << "Default runtime" << r << "\n";
    o << "  movieplayer=ffmpeg, movieplayer-layer=composite, composite-key=auto,\n";
    o << "  movieplayer-startup-pause=ignore-startup, gles-backend=sdl2,\n";
    o << "  gles-window=window, target-fps=60, audio-output=auto, network=off,\n";
    o << "  jit=on when this binary was built with a native Firebird backend.\n";
    o << "  If --game-dir is omitted, it is set to the directory containing game.gpe.\n\n";
    o << b << "Common options" << r << "\n";
    o << "  " << y << "--jit" << r << "                         Enable native Firebird JIT when compiled in.\n";
    o << "  " << y << "--no-jit" << r << "                      Force interpreter execution.\n";
    o << "  " << y << "--fullscreen" << r << "                  Start the SDL2 window in desktop fullscreen.\n";
    o << "  " << y << "--windowed" << r << "                    Force windowed mode.\n";
    o << "  " << y << "--no-resizable" << r << "                Disable SDL2 window resizing.\n";
    o << "  " << y << "--scale-mode keep-aspect|integer|stretch" << r << " Initial window scaling mode.\n";
    o << "  " << y << "--sdl-embed-window HANDLE" << r << "    Wrap an existing native window with SDL2.\n";
    o << "  " << y << "--sdl-embed-size WxH" << r << "       Logical size of embedded native window.\n";
    o << "  " << y << "--game-dir DIR" << r << "                Override the executable directory.\n";
    o << "  " << y << "--network off|host" << r << "             Disable or bridge sockets.\n";
    o << "  " << y << "--drm-init-success auto|zero|one" << r << " DRM init return policy; auto uses ELF imports.\n";
    o << "  " << y << "--audio-output auto|sdl|none" << r << "   Audio output mode.\n";
    o << "  " << y << "--video-output auto|gles|software" << r << " Select GLES or SDL software presenter.\n";
    o << "                               auto derives this from ELF imports.\n";
    o << "  " << y << "--gles-backend sdl2|mesa|auto|stub" << r << " GLES/EGL backend.\n";
    o << "                               sdl2/auto use bundled gles1vk when detected; mesa forces SDL_GL/system GLES.\n";
    o << "  " << y << "--gles-window window|pbuffer" << r << "   Visible SDL2 window or validation pbuffer.\n";
    o << "  " << y << "--target-fps N" << r << "                 Frame pacing rate.\n";
    o << "  " << y << "--max-frames N" << r << "                 Stop after N presented frames.\n";
    o << "  " << y << "--game-log auto|FILE|off|console" << r << " Redirect guest stdout/stderr. Default: auto.\n";
    o << "                               auto writes <game-dir>/caanoo-layer-game.log.\n";
    o << "  " << y << "--game-console" << r << "                 Show guest stdout/stderr in the terminal.\n";
    o << "  " << y << "--no-game-log" << r << "                   Discard guest stdout/stderr.\n\n";
    o << b << "Movie options" << r << "\n";
    o << "  --movieplayer ffmpeg|hoststub|native\n";
    o << "  --movieplayer-layer composite|underlay|overlay|off\n";
    o << "  --movieplayer-composite-key auto|both|black|white|none\n";
    o << "  --movieplayer-startup-pause ignore-startup|auto-resume|native\n";
    o << "  --movieplayer-transform none|h|v|hv|rotate180\n\n";
    o << b << "Debug/input options" << r << "\n";
    o << "  --list-imports, --entry, --trace-hostcalls, --max-instructions N,\n";
    o << "  --unwind-mode sjlj|noop|abort,\n";
    o << "  --preserve-game-exit-code, --no-frame-pacing, --input-trace,\n";
    o << "  --no-host-input, --keyboard-map KEY=TARGET[,..],\n";
    o << "  --gamepad-map HOST=CAANOO[,..],\n";
    o << "  --script-button FRAME|pPOLL:BUTTON[:HOLD],\n";
    o << "  --script-axis FRAME|pPOLL:AXIS:VALUE[:HOLD],\n";
    o << "  --script-touch FRAME|pPOLL:X:Y[:HOLD],\n";
    o << "  --audio-capture FILE, --audio-capture-seconds N,\n";
    o << "  --network-trace, --network-connect-timeout-ms N,\n";
    o << "  --network-redirect FROM[:PORT]=TO[:PORT].\n\n";
    o << b << "Window shortcuts" << r << "\n";
    o << "  F7 cycles scale mode: keep-aspect (default), integer, stretch.\n";
    o << "  F11 or Alt+Enter toggles fullscreen. Ctrl+C from the terminal or\n";
    o << "  Ctrl+C in the SDL2 window requests immediate runtime exit.\n";
}

static void installSignalHandlers() {
    std::signal(SIGINT, [](int){ caanoo::requestRuntimeStop(130); });
    std::signal(SIGTERM, [](int){ caanoo::requestRuntimeStop(143); });
}

static void cleanupLayerRunState() {
    /* The Qt frontend launches games repeatedly inside one process.  The ARM
     * memory map, active-runtime pointer and host media/window state therefore
     * must be treated as per-launch state.  A forced SDL/Qt window close skips
     * guest-side munmap/eglTerminate paths; reset the host-owned state here so
     * the next Run cannot collide with stale ELF PT_LOAD mappings. */
    caanoo::setActiveRuntime(nullptr);
    caanoo::moviePlayerShutdownDecoder();
    caanoo::shutdownHostMedia();
    caanoo::shutdownGlesBackend();
    caanoo::resetHostInputState();
    caanoo::g_mem.reset();
    caanoo::clearForceExitRequest();
}

struct LayerRunCleanupGuard {
    ~LayerRunCleanupGuard() { cleanupLayerRunState(); }
};

void caanoo_layer_request_stop(int code) {
    caanoo::requestRuntimeStop(code);
}

void caanoo_layer_set_event_pump(void (*fn)(void *), void *userdata) {
    caanoo::setHostEventPump(fn, userdata);
}

bool caanoo_layer_update_input_maps(const char *keyboard_map, const char *gamepad_map) {
    return caanoo::updateActiveInputMaps(keyboard_map ? keyboard_map : "",
                                         gamepad_map ? gamepad_map : "");
}

static bool elfImports(const ElfLoader &elf, const char *name) {
    for (const auto &imp : elf.imports()) {
        if (imp.name == name) return true;
    }
    return false;
}

static bool elfImportsAnyPrefix(const ElfLoader &elf, const char *prefix) {
    const std::string p(prefix ? prefix : "");
    if (p.empty()) return false;
    for (const auto &imp : elf.imports()) {
        if (imp.name.rfind(p, 0) == 0) return true;
    }
    return false;
}

static bool elfImportsAnyGlesApi(const ElfLoader &elf) {
    return elfImportsAnyPrefix(elf, "egl") ||
           elfImportsAnyPrefix(elf, "gl") ||
           elfImports(elf, "OS_CreateWindow");
}

static bool elfImportsAnySdlSoftwareVideoApi(const ElfLoader &elf) {
    return elfImports(elf, "SDL_SetVideoMode") ||
           elfImports(elf, "SDL_Flip") ||
           elfImports(elf, "SDL_UpdateRect") ||
           elfImports(elf, "SDL_UpdateRects");
}

static bool resolveVideoOutputPolicy(RuntimeOptions &opt, const ElfLoader &elf) {
    for (char &c : opt.video_output) c = (char)std::tolower((unsigned char)c);
    if (opt.video_output == "sw" || opt.video_output == "sdl" || opt.video_output == "sdl-software" ||
        opt.video_output == "software-sdl" || opt.video_output == "framebuffer") {
        opt.video_output = "software";
    }
    if (opt.video_output == "opengl" || opt.video_output == "egl") opt.video_output = "gles";
    if (opt.video_output == "auto") {
        if (elfImportsAnyGlesApi(elf)) opt.video_output = "gles";
        else if (elfImportsAnySdlSoftwareVideoApi(elf)) opt.video_output = "software";
        else opt.video_output = "gles";
    }
    if (opt.video_output != "gles" && opt.video_output != "software") return false;
    if (opt.video_output == "software") {
        if (opt.gles_backend != "stub") {
            std::cerr << "video: SDL software title selected; suppressing eager GLES backend '"
                      << opt.gles_backend << "' so SDL_SetVideoMode/SDL_Flip owns presentation\n";
        }
        opt.gles_backend = "stub";
    }
    return true;
}

static bool elfImportsExternalNedFileIoApi(const ElfLoader &elf) {
    return elfImports(elf, "NED_fopen")  || elfImports(elf, "NED_fclose") ||
           elfImports(elf, "NED_fread")  || elfImports(elf, "NED_fwrite") ||
           elfImports(elf, "NED_fseek")  || elfImports(elf, "NED_ftell")  ||
           elfImports(elf, "NED_rewind") || elfImports(elf, "NED_feof")   ||
           elfImports(elf, "NED_fgetc")  || elfImports(elf, "NED_fgets")  ||
           elfImports(elf, "NED_getc")   || elfImports(elf, "NED_fputs");
}

static bool elfImportsOnlyNedInitShim(const ElfLoader &elf) {
    return elfImports(elf, "NED_Initialize") && !elfImportsExternalNedFileIoApi(elf);
}

static bool resolveDrmInitSuccessPolicy(RuntimeOptions &opt, const ElfLoader &elf) {
    for (char &c : opt.drm_init_success) c = (char)std::tolower((unsigned char)c);
    if (opt.drm_init_success == "0" || opt.drm_init_success == "false") opt.drm_init_success = "zero";
    if (opt.drm_init_success == "1" || opt.drm_init_success == "true") opt.drm_init_success = "one";
    if (opt.drm_init_success == "auto") {
        // Firmware DRM libraries are inconsistent in practice.  Titles that
        // import external NED file-I/O entry points use the NED init return as
        // an enabled-token for that host-provided encrypted-file API.  Titles
        // that link the NED file code internally and import only NED_Initialize
        // still follow ordinary C firmware semantics where zero is success.
        // This is keyed only from the unresolved ELF API surface; it is not a
        // game filename/resource-name heuristic.
        const bool external_ned_file_io = elfImportsExternalNedFileIoApi(elf);
        const bool init_only_ned_shim = elfImportsOnlyNedInitShim(elf);
        opt.drm_init_success = external_ned_file_io ? "one" : "zero";
        std::cerr << "drm: auto init policy selected " << opt.drm_init_success
                  << (external_ned_file_io ? " (external NED file-I/O imports)" :
                      (init_only_ned_shim ? " (NED init-only shim, zero-is-success)" :
                                           " (zero-return firmware default)"))
                  << "\n";
        return true;
    }
    return opt.drm_init_success == "zero" || opt.drm_init_success == "one";
}

int caanoo_layer_main(int argc, char **argv) {
    cleanupLayerRunState();
    LayerRunCleanupGuard cleanup_guard;
    RuntimeOptions opt;
    bool list_imports = false;
    std::string exe;
    std::vector<std::string> game_args;
    std::string game_log_arg = "auto";
    for (int i=1;i<argc;i++) {
        std::string a = argv[i];
        if (a == "--list-imports") list_imports = true;
        else if (a == "--entry") opt.use_entry = true;
        else if (a == "--trace-hostcalls") opt.trace_hostcalls = true;
        else if (a == "--game-dir" && i+1<argc) opt.game_dir = argv[++i];
        else if (a == "--max-instructions" && i+1<argc) opt.max_instructions = std::stoull(argv[++i]);
        else if (a == "--max-frames" && i+1<argc) opt.max_frames = std::stoull(argv[++i]);
        else if (a == "--auto-exit-after-frames" && i+1<argc) opt.auto_exit_after_frames = std::stoull(argv[++i]);
        else if (a == "--auto-exit-hold-frames" && i+1<argc) opt.auto_exit_hold_frames = std::stoull(argv[++i]);
        else if (a == "--preserve-game-exit-code") opt.normalize_main_return_after_frames = false;
        else if (a == "--jit") opt.use_jit = true;
        else if (a == "--no-jit") opt.use_jit = false;
        else if (a == "--fullscreen" || a == "-f") opt.window_fullscreen = true;
        else if (a == "--windowed") opt.window_fullscreen = false;
        else if (a == "--resizable") opt.window_resizable = true;
        else if (a == "--no-resizable") opt.window_resizable = false;
        else if (a == "--scale-mode" && i+1<argc) opt.scale_mode = argv[++i];
        else if (a == "--sdl-embed-window" && i+1<argc) {
            std::string v = argv[++i];
            size_t pos = 0;
            opt.sdl_embed_window = std::stoull(v, &pos, 0);
            if (pos != v.size()) { std::cerr << "caanoo-layer: invalid --sdl-embed-window value '" << v << "'\n"; return 2; }
        }
        else if (a == "--sdl-embed-size" && i+1<argc) {
            std::string v = argv[++i];
            size_t x = v.find('x');
            if (x == std::string::npos) x = v.find('X');
            if (x == std::string::npos) { std::cerr << "caanoo-layer: invalid --sdl-embed-size '" << v << "' (use WxH)\n"; return 2; }
            opt.sdl_embed_width = std::max(1, std::stoi(v.substr(0, x)));
            opt.sdl_embed_height = std::max(1, std::stoi(v.substr(x + 1)));
        }
        else if (a == "--video-output" && i+1<argc) opt.video_output = argv[++i];
        else if (a == "--software-video" || a == "--sdl-software-video") opt.video_output = "software";
        else if (a == "--gles-video") opt.video_output = "gles";
        else if (a == "--gles-backend" && i+1<argc) opt.gles_backend = argv[++i];
        else if (a == "--gles-window" && i+1<argc) opt.gles_window = argv[++i];
        else if (a == "--audio-output" && i+1<argc) opt.audio_output = argv[++i];
        else if (a == "--game-log" && i+1<argc) game_log_arg = argv[++i];
        else if (a == "--game-console") game_log_arg = "console";
        else if (a == "--no-game-log" || a == "--quiet-game") game_log_arg = "off";
        else if ((a == "--unwind-mode" || a == "--unwind") && i+1<argc) opt.unwind_mode = argv[++i];
        else if (a == "--drm-init-success" && i+1<argc) opt.drm_init_success = argv[++i];
        else if (a == "--network" && i+1<argc) {
            try { opt.network_mode = normalizeNetworkMode(argv[++i]); }
            catch (const std::exception &e) { std::cerr << "caanoo-layer: " << e.what() << "\n"; usage(argv[0]); return 2; }
        }
        else if (a == "--no-network") opt.network_mode = "offline";
        else if (a == "--network-trace") opt.network_trace = true;
        else if (a == "--movieplayer" && i+1<argc) opt.movieplayer_mode = argv[++i];
        else if ((a == "--movieplayer-transform" || a == "--movieplayer-flip") && i+1<argc) opt.movieplayer_transform = argv[++i];
        else if (a == "--movieplayer-startup-pause" && i+1<argc) opt.movieplayer_startup_pause = argv[++i];
        else if (a == "--movieplayer-layer" && i+1<argc) opt.movieplayer_layer = argv[++i];
        else if (a == "--movieplayer-composite-key" && i+1<argc) opt.movieplayer_composite_key = argv[++i];
        else if (a == "--movieplayer-no-flip") opt.movieplayer_transform = "none";
        else if (a == "--no-movieplayer-stream-guard") opt.movieplayer_stream_guard = false;
        else if (a == "--network-connect-timeout-ms" && i+1<argc) opt.network_connect_timeout_ms = (uint32_t)std::stoul(argv[++i]);
        else if (a == "--network-redirect" && i+1<argc) opt.network_redirects.push_back(argv[++i]);
        else if (a == "--audio-capture" && i+1<argc) opt.audio_capture_path = argv[++i];
        else if (a == "--audio-capture-seconds" && i+1<argc) opt.audio_capture_seconds = std::stod(argv[++i]);
        else if (a == "--target-fps" && i+1<argc) opt.target_fps = std::stod(argv[++i]);
        else if (a == "--no-frame-pacing") opt.frame_pacing = false;
        else if (a == "--script-button" && i+1<argc) opt.script_buttons.push_back(argv[++i]);
        else if (a == "--script-axis" && i+1<argc) opt.script_axes.push_back(argv[++i]);
        else if (a == "--script-touch" && i+1<argc) opt.script_touches.push_back(argv[++i]);
        else if (a == "--keyboard-map" && i+1<argc) opt.keyboard_map = argv[++i];
        else if (a == "--gamepad-map" && i+1<argc) opt.gamepad_map = argv[++i];
        else if (a == "--input-trace") opt.input_trace = true;
        else if (a == "--no-host-input") opt.host_input = false;
        else if (a == "--help" || a == "-h" || a == "help") { usage(argv[0]); return 0; }
        else if (exe.empty()) exe = a;
        else game_args.push_back(a);
    }
    try { opt.network_mode = normalizeNetworkMode(opt.network_mode); }
    catch (const std::exception &e) { std::cerr << "caanoo-layer: " << e.what() << "\n"; usage(argv[0]); return 2; }
    for (char &c : opt.unwind_mode) c = (char)std::tolower((unsigned char)c);
    if (opt.unwind_mode == "emulate" || opt.unwind_mode == "sjlj-emulate" || opt.unwind_mode == "longjmp") opt.unwind_mode = "sjlj";
    if (opt.unwind_mode == "no-op" || opt.unwind_mode == "no_op" || opt.unwind_mode == "ignore") opt.unwind_mode = "noop";
    if (opt.unwind_mode == "fail" || opt.unwind_mode == "stop") opt.unwind_mode = "abort";
    if (opt.unwind_mode != "sjlj" && opt.unwind_mode != "noop" && opt.unwind_mode != "abort") {
        std::cerr << "caanoo-layer: invalid --unwind-mode '" << opt.unwind_mode << "' (use sjlj, noop, or abort)\n";
        return 2;
    }
    if (exe.empty()) { usage(argv[0]); return 2; }
    {
        std::error_code ec;
        if (!std::filesystem::exists(exe, ec)) {
            std::cerr << "caanoo-layer: game executable does not exist: " << exe << "\n";
            return 2;
        }
        if (!std::filesystem::is_regular_file(exe, ec)) {
            std::cerr << "caanoo-layer: game executable is not a regular file: " << exe << "\n";
            return 2;
        }
    }
    if (opt.game_dir.empty()) {
        std::filesystem::path parent = std::filesystem::path(exe).parent_path();
        opt.game_dir = parent.empty() ? std::string(".") : parent.string();
    }

    std::string game_log_mode = game_log_arg;
    for (char &c : game_log_mode) c = (char)std::tolower((unsigned char)c);
    if (game_log_mode == "console" || game_log_mode == "stdout" || game_log_mode == "stderr" || game_log_mode == "-") {
        opt.guest_log_console = true;
        opt.guest_log_path.clear();
    } else if (game_log_mode == "off" || game_log_mode == "none" || game_log_mode == "discard" || game_log_mode == "quiet") {
        opt.guest_log_console = false;
        opt.guest_log_path.clear();
    } else if (game_log_mode == "auto" || game_log_mode.empty()) {
        opt.guest_log_console = false;
        opt.guest_log_path = (std::filesystem::path(opt.game_dir) / "caanoo-layer-game.log").string();
    } else {
        opt.guest_log_console = false;
        opt.guest_log_path = game_log_arg;
    }

    std::cerr << "compat: caanoo-layer build " << CAANOO_STRINGIFY(CAANOO_LAYER_COMPAT_BUILD_ID) << "\n";

    try {
        ElfLoader elf;
        /* Some firmware-era Caanoo code assumes that low address reads used by
         * optional font/glyph metrics resolve to zero rather than aborting at
         * the host boundary.  Map a zero-filled compatibility page before ELF
         * loading so both interpreter and JIT memory paths see the same result. */
        if (!g_mem.isMapped(0, 0x1000)) {
            g_mem.map(0, 0x1000, Memory::Read | Memory::Write, "low zero compatibility page");
        }
        elf.loadExecutable(exe, g_mem);
        if (list_imports) { elf.listImports(); return 0; }
        if (!resolveVideoOutputPolicy(opt, elf)) {
            std::cerr << "caanoo-layer: invalid --video-output '" << opt.video_output
                      << "' (use auto, gles, or software)\n";
            return 2;
        }
        if (!resolveDrmInitSuccessPolicy(opt, elf)) {
            std::cerr << "caanoo-layer: invalid --drm-init-success '" << opt.drm_init_success
                      << "' (use auto, zero, or one)\n";
            return 2;
        }
        resetGlesBackendForNewRun();
        Runtime rt(opt);
        caanoo::setActiveRuntime(&rt);
        rt.registerDefaultHostcalls();
        elf.relocate(g_mem, rt);
        if (opt.movieplayer_mode == "decoder") opt.movieplayer_mode = "ffmpeg";
        if (opt.movieplayer_mode != "ffmpeg" && opt.movieplayer_mode != "hoststub" && opt.movieplayer_mode != "native") {
            std::cerr << "caanoo-layer: invalid --movieplayer mode '" << opt.movieplayer_mode << "' (use ffmpeg, hoststub, or native)\n";
            return 2;
        }
        if (opt.movieplayer_transform == "both" || opt.movieplayer_transform == "180") opt.movieplayer_transform = "rotate180";
        if (opt.movieplayer_transform == "horizontal") opt.movieplayer_transform = "h";
        if (opt.movieplayer_transform == "vertical") opt.movieplayer_transform = "v";
        if (opt.movieplayer_transform == "vh") opt.movieplayer_transform = "hv";
        if (opt.movieplayer_transform != "none" && opt.movieplayer_transform != "h" && opt.movieplayer_transform != "v" &&
            opt.movieplayer_transform != "hv" && opt.movieplayer_transform != "rotate180") {
            std::cerr << "caanoo-layer: invalid --movieplayer-transform '" << opt.movieplayer_transform << "' (use none, h, v, hv, or rotate180)\n";
            return 2;
        }
        for (char &c : opt.movieplayer_startup_pause) c = (char)std::tolower((unsigned char)c);
        if (opt.movieplayer_startup_pause == "ignore" || opt.movieplayer_startup_pause == "no-op" || opt.movieplayer_startup_pause == "noop") opt.movieplayer_startup_pause = "ignore-startup";
        if (opt.movieplayer_startup_pause == "auto" || opt.movieplayer_startup_pause == "resume") opt.movieplayer_startup_pause = "auto-resume";
        if (opt.movieplayer_startup_pause != "ignore-startup" && opt.movieplayer_startup_pause != "auto-resume" && opt.movieplayer_startup_pause != "native") {
            std::cerr << "caanoo-layer: invalid --movieplayer-startup-pause '" << opt.movieplayer_startup_pause << "' (use ignore-startup, auto-resume, or native)\n";
            return 2;
        }
        for (char &c : opt.movieplayer_layer) c = (char)std::tolower((unsigned char)c);
        if (opt.movieplayer_layer == "background") opt.movieplayer_layer = "underlay";
        if (opt.movieplayer_layer == "video") opt.movieplayer_layer = "composite";
        if (opt.movieplayer_layer == "none") opt.movieplayer_layer = "off";
        if (opt.movieplayer_layer != "composite" && opt.movieplayer_layer != "underlay" &&
            opt.movieplayer_layer != "overlay" && opt.movieplayer_layer != "off") {
            std::cerr << "caanoo-layer: invalid --movieplayer-layer '" << opt.movieplayer_layer << "' (use composite, underlay, overlay, or off)\n";
            return 2;
        }
        applyCompatibilityPatches(elf, rt, opt);
        std::vector<std::string> args;
        args.push_back(exe);
        args.insert(args.end(), game_args.begin(), game_args.end());
        rt.boot(elf, exe, args);
        int rc = rt.run(rt.pc());
        flushAudioCapture(rt);
        return rc;
    } catch (const std::exception &e) {
        std::cerr << "caanoo-layer: " << e.what() << "\n";
        return 1;
    }
}

#ifndef CAANOO_LAYER_NO_MAIN
int main(int argc, char **argv) {
    installSignalHandlers();
    return caanoo_layer_main(argc, argv);
}
#endif
