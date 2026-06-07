#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <atomic>
#include "elf_loader.h"
#include "memory.h"

namespace caanoo {

struct RuntimeOptions {
    std::string game_dir;
    bool trace_hostcalls = false;
    bool use_entry = false;
    // Guest stdout/stderr are redirected away from the host terminal by default
    // so retail games that print large debug logs do not flood the launcher.
    // main.cpp resolves the default auto path to <game-dir>/caanoo-layer-game.log.
    std::string guest_log_path;
    bool guest_log_console = false;
    // Guest C++/libgcc unwind behavior.  "sjlj" is a best-effort ARM SJLJ
    // longjmp emulation for games that use exceptions/cleanup paths.  "noop"
    // keeps the old permissive behavior and treats unwind calls as successful
    // no-ops.  "abort" preserves the earlier fail-fast behavior for debugging.
    std::string unwind_mode = "sjlj";
    // 0 disables the debug instruction cap; games normally run their main loop indefinitely.
    uint64_t max_instructions = 0;
    // 0 means disabled. When enabled, joystick buttons 8+9 are held after this many presented frames.
    uint64_t auto_exit_after_frames = 0;
    // 0 means hold until the game exits.
    uint64_t auto_exit_hold_frames = 0;
    // 0 means disabled. This is a hard host-side validation stop and does not run game cleanup.
    uint64_t max_frames = 0;
    // Caanoo games sometimes return 1 from main() after a user-requested shutdown.
    // Keep startup failures visible, but normalize post-frame main returns to host success by default.
    bool normalize_main_return_after_frames = true;
    // Use Firebird's native translator/JIT where this host build provides one. Interpreter remains the fallback.
#if defined(CAANOO_FIREBIRD_JIT)
    bool use_jit = true;
#else
    bool use_jit = false;
#endif
    // Optional host-side WAV capture path. SDL_mixer calls are decoded/mixed into this file.
    std::string audio_capture_path;
    double audio_capture_seconds = 15.0;
    // Real-time host audio output. "auto" tries SDL 1.2 and otherwise stays muted;
    // "sdl" requires SDL 1.2 runtime audio; "none" disables host playback.
    std::string audio_output = "auto";

    // Caanoo frame/timer pacing. JIT makes the ARM code fast enough to outrun
    // the original device unless swaps/delays are throttled. Enabled by default.
    bool frame_pacing = true;
    double target_fps = 60.0;

    // Overall guest video policy. "auto" classifies the ELF imports: GLES/EGL
    // titles use the configured GLES backend, while SDL 1.2 software-framebuffer
    // titles keep the GLES backend suppressed and present SDL_SetVideoMode/SDL_Flip
    // through the SDL2 software presenter. "gles" and "software" are explicit
    // overrides for ambiguous titles.
    std::string video_output = "auto";

    // GLES/EGL backend. "sdl2" is the default SDL2 window + EGL/GLESv1 path.
    // With bundled gles1vk libraries in third_party/build/lib this uses gles1vk;
    // without them it uses the host Mesa/system EGL/GLESv1 implementation.
    // "stub" keeps the old compatibility no-op path.
    std::string gles_backend = "sdl2";
    // SDL2 surface mode. "window" creates a visible host window.
    // "pbuffer" keeps the old offscreen behavior for headless validation.
    std::string gles_window = "window";
    bool window_resizable = true;
    bool window_fullscreen = false;
    // Initial presentation scaling mode. Runtime F7 still cycles this.
    // Values: keep-aspect, integer, stretch.
    std::string scale_mode = "keep-aspect";
    // Multiplier applied only to emulated touch-release (mouse-button-up)
    // coordinates.  Press/motion stay in 320x240 surface space so taps and
    // selection land correctly.  Some Caanoo/Wiz titles (e.g. Propis) halve the
    // release coordinate internally before computing a swipe delta, expecting raw
    // 640x480 digitizer values there; --pointer-scale 2 cancels that >>1.  1 =
    // unchanged (default).
    int pointer_coord_scale = 1;
    // Optional native host window supplied by an embedding frontend.  When nonzero,
    // the SDL2 backend wraps this existing native window with SDL_CreateWindowFrom
    // instead of creating a top-level SDL window.  The value is passed as an integer
    // because Qt exposes QWidget::winId() as WId/quintptr.
    uint64_t sdl_embed_window = 0;
    int sdl_embed_width = 320;
    int sdl_embed_height = 240;

    // Network bridge. "offline" is the compatibility default and preserves the
    // former fail-fast behavior. Use "host" to forward ARM sockets to native
    // Linux sockets. CLI aliases such as off/none/disabled are normalized to
    // offline by main.cpp.
    std::string network_mode = "offline";
    bool network_trace = false;

    // Caanoo libdrmcode/libinkadrm compatibility. Values: auto, zero, one.
    // auto uses the conservative firmware convention: zero is success and
    // non-zero is failure.  Use the explicit override for titles that prove to
    // need a one-is-success stub.
    std::string drm_init_success = "auto";


    // Guard embedded TCPMP/MoviePlayer text streams against unsupported Caanoo
    // hardware-output objects returning small integer sentinels as stream pointers.
    // Enabled by default; --no-movieplayer-stream-guard disables it for debugging.
    bool movieplayer_stream_guard = true;
    // "ffmpeg" bypasses the embedded TCPMP/MMSP player and decodes packed AVI
    // movies on the host with an ffmpeg pipe, rendering them as a GLES
    // background. "hoststub" keeps only the previous sync stub. "native"
    // leaves the original ARM MoviePlayer code active except for the optional
    // StreamText guard.
    std::string movieplayer_mode = "ffmpeg";
    // Movie frames from Rhythmos/TCPMP appear rotated by 180 degrees when
    // decoded directly as host raw RGB565.  Keep that correction enabled by
    // default, but expose overrides for other games. Values: none, h, v, hv,
    // rotate180.
    std::string movieplayer_transform = "rotate180";
    // Startup pause compatibility.  Rhythmos calls MoviePlayer::Pause()
    // immediately after Play() as part of its TCPMP/MMSP startup sequence.
    // With a host decoder there is no hardware player thread to deliver the
    // corresponding ready/continue transition, so the native paused state can
    // leave gameplay gated forever.  "ignore-startup" treats that first pause
    // as a successful no-op and keeps the movie/game clock running; "native"
    // preserves strict Pause() toggle behavior; "auto-resume" pauses briefly
    // then resumes after the first decoded frame/timeout.
    std::string movieplayer_startup_pause = "ignore-startup";

    // How decoded MoviePlayer frames are composited into the GLES output.
    // "composite" emulates a Caanoo-style video underlay by composing video
    // through transparent/color-keyed framebuffer pixels at swap time.
    // "underlay" draws immediately after glClear, "overlay" draws over the
    // final frame, and "off" only keeps MoviePlayer timing/state without
    // rendering.
    std::string movieplayer_layer = "composite";
    // Color-key used by composite mode. Rhythmos' Caanoo hardware video plane
    // can be covered by both black and white/near-white GLES clears/quads on
    // desktop, so the compatibility default treats both as holes.
    // Values: auto, both, black, white, none.
    std::string movieplayer_composite_key = "auto";
    uint32_t network_connect_timeout_ms = 5000;
    std::vector<std::string> network_redirects; // from_ip[:port]=to_host[:port]

    // Host input bridge.  The game sees a Caanoo-style SDL joystick: axes 0/1
    // and raw buttons 0..10.  Keyboard and Linux /dev/input/js* devices are
    // translated into that virtual Caanoo device.
    bool host_input = true;
    bool input_trace = false;
    uint64_t keyboard_hold_frames = 6;
    std::string keyboard_map;                // key=target[,..], exact: prefix replaces defaults
    std::string gamepad_map;                 // host_button=caanoo_button[,..], exact: prefix replaces defaults
    std::vector<std::string> script_buttons; // frame:button[:hold], repeatable
    std::vector<std::string> script_axes;    // frame:axis:value[:hold], repeatable
    std::vector<std::string> script_touches; // frame:x:y[:hold], repeatable; pPOLL uses SDL_PollEvent ticks
};

class Runtime;
using HostFn = std::function<uint32_t(Runtime&)>;

struct HostCall {
    std::string name;
    HostFn fn;
};

class Runtime : public HostResolver {
public:
    explicit Runtime(RuntimeOptions opt);
    uint32_t resolveFunction(const std::string &name) override;
    uint32_t resolveObject(const std::string &name, uint32_t size) override;

    void registerHostcall(const std::string &name, HostFn fn);
    void registerDefaultHostcalls();
    void boot(ElfLoader &elf, const std::string &exe_path, const std::vector<std::string> &args);
    int run(uint32_t pc, uint32_t until_pc = 0);
    int callArm(uint32_t pc, uint32_t a0=0, uint32_t a1=0, uint32_t a2=0, uint32_t a3=0);
    void stop(int code);
    void stopFromArmMainReturn(int code);
    void presentFrame();
    void delayMilliseconds(uint32_t ms);
    uint32_t millisecondsSinceStart() const;
    uint64_t framesPresented() const { return presented_frames_; }
    bool syntheticExitInputActive() const;

    uint32_t r(unsigned i) const;
    void setr(unsigned i, uint32_t v);
    uint32_t sp() const { return r(13); }
    uint32_t lr() const { return r(14); }
    uint32_t pc() const { return r(15); }
    void setpc(uint32_t v) { setr(15, v); }
    uint32_t stackArg(unsigned index) const;
    void ret(uint32_t v);

    uint32_t allocHandle(void *ptr, const std::string &kind);
    void *handle(uint32_t h, const std::string &kind = "") const;
    void releaseHandle(uint32_t h);

    Memory &mem() { return g_mem; }
    const RuntimeOptions &options() const { return opt_; }
    void updateInputMaps(const std::string &keyboard_map, const std::string &gamepad_map);
    std::string hostPathFromArm(uint32_t arm_path) const;

    uint32_t exitHostcall() const { return exit_hostcall_; }
    void noteHostPathAccessed(const std::string &host_path);
    const std::string &lastPackageIndexPath() const { return last_package_index_path_; }
    bool isHostcall(uint32_t addr) const;
    uint32_t invokeHostcall(uint32_t addr);

private:
    RuntimeOptions opt_;
    std::unordered_map<std::string,uint32_t> symbol_to_addr_;
    std::unordered_map<uint32_t,HostCall> calls_;
    std::unordered_map<uint32_t,std::pair<void*,std::string>> handles_;
    uint32_t next_call_addr_ = 0xffff0000u;
    uint32_t next_obj_addr_ = 0x2f000000u;
    uint32_t next_handle_ = 0xf1000000u;
    uint32_t exit_hostcall_ = 0;
    std::atomic_bool stopped_{false};
    std::atomic_int exit_code_{0};
    uint64_t presented_frames_ = 0;
    std::chrono::steady_clock::time_point clock_start_{};
    std::chrono::steady_clock::time_point next_frame_time_{};
    bool pacing_started_ = false;
    uint64_t jit_blocks_translated_ = 0;
    uint64_t jit_entries_ = 0;
    uint64_t jit_fallback_instructions_ = 0;
    uint64_t jit_approx_instructions_ = 0;
    std::string last_package_index_path_;
};

void registerAbiHostcalls(Runtime &rt);
void registerLibcHostcalls(Runtime &rt);
void registerMediaHostcalls(Runtime &rt);

// Host window input hook used by SDL-backed GLES backends.  `keysym` is an
// X11-compatible KeySym value for special keys, or an ASCII code for printable
// keys.  The function is a no-op if the input bridge has not been initialized.
void hostWindowKeyEvent(Runtime &rt, unsigned long keysym, bool pressed);
// Update the SDL 1.2 touchscreen/mouse state seen by guest software.  x/y are
// already in the guest 320x240 logical coordinate space; button_mask uses
// SDL 1.2 SDL_BUTTON_*MASK bits.
void hostWindowMouseMotion(Runtime &rt, int x, int y, uint8_t button_mask);
void hostWindowMouseButton(Runtime &rt, int x, int y, uint8_t button, bool pressed);
uint8_t hostWindowMouseState(Runtime &rt, int *x, int *y);
// Pump SDL2/SDL1 window input without depending on X11-specific APIs.  Media
// hostcalls invoke this before reporting virtual joystick state, so controls
// work even when the game polls SDL events between GL buffer swaps.
void hostPumpWindowInput(Runtime &rt);
bool hostPollWindowSdl12Event(Runtime &rt, uint32_t guest_event_addr);
bool hostUsingLegacyOsWindowGles();
void resetHostInputState();
void reloadHostInputMappings(Runtime &rt);
bool updateActiveInputMaps(const std::string &keyboard_map, const std::string &gamepad_map);
void requestForceExitFromSignal(int code);
void requestRuntimeStop(int code);
void setActiveRuntime(Runtime *rt);
void clearForceExitRequest();
bool forceExitRequested(int &code);
using HostEventPumpFn = void (*)(void *);
void setHostEventPump(HostEventPumpFn fn, void *userdata);
void pumpHostEvents();
bool hasHostEventPump();

void registerGlesHostcalls(Runtime &rt);
void shutdownGlesBackend();
void resetGlesBackendForNewRun();
void registerAeabiHostcalls(Runtime &rt);
void registerCxxAbiHostcalls(Runtime &rt);
void flushAudioCapture(Runtime &rt);
void hostAudioPlayMovie(Runtime &rt, const std::string &name, uint32_t rate, uint16_t channels, const std::vector<int16_t> &samples, int volume);
void hostAudioStopMovie();
void hostAudioPauseMovie(bool paused);
struct MovieFrameCopy;
bool moviePlayerCopyFrame(Runtime &rt, MovieFrameCopy &out);
void moviePlayerShutdownDecoder();
void shutdownHostMedia();

} // namespace caanoo
