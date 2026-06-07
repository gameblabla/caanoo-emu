#include "runtime.h"
#include "cpu.h"
#include "cpudefs.h"
#include "asmcode.h"
#include "mem.h"
#include "mmu.h"
#include "translate.h"
#include <iostream>
#include <iomanip>
#include <stdexcept>
#include <cstring>
#include <filesystem>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>
#include <csignal>
#include <atomic>


namespace caanoo {

static volatile std::sig_atomic_t g_force_exit_requested = 0;
static volatile std::sig_atomic_t g_force_exit_code = 130;
static std::atomic<Runtime*> g_active_runtime{nullptr};
static HostEventPumpFn g_host_event_pump = nullptr;
static void *g_host_event_pump_userdata = nullptr;

void requestForceExitFromSignal(int code) {
    g_force_exit_code = code;
    g_force_exit_requested = 1;
}

void requestRuntimeStop(int code) {
    requestForceExitFromSignal(code);
    if (Runtime *rt = g_active_runtime.load(std::memory_order_acquire)) {
        rt->stop(code);
    }
}

void setActiveRuntime(Runtime *rt) {
    g_active_runtime.store(rt, std::memory_order_release);
}

void setHostEventPump(HostEventPumpFn fn, void *userdata) {
    g_host_event_pump = fn;
    g_host_event_pump_userdata = userdata;
}

void pumpHostEvents() {
    if (g_host_event_pump) g_host_event_pump(g_host_event_pump_userdata);
}

bool hasHostEventPump() {
    return g_host_event_pump != nullptr;
}

void clearForceExitRequest() {
    g_force_exit_requested = 0;
    g_force_exit_code = 130;
}

void Runtime::updateInputMaps(const std::string &keyboard_map, const std::string &gamepad_map) {
    opt_.keyboard_map = keyboard_map;
    opt_.gamepad_map = gamepad_map;
    reloadHostInputMappings(*this);
}

bool updateActiveInputMaps(const std::string &keyboard_map, const std::string &gamepad_map) {
    if (Runtime *rt = g_active_runtime.load(std::memory_order_acquire)) {
        rt->updateInputMaps(keyboard_map, gamepad_map);
        return true;
    }
    return false;
}

bool forceExitRequested(int &code) {
    if (!g_force_exit_requested) return false;
    code = (int)g_force_exit_code;
    return true;
}

static void enterFirebirdTranslation(void *instruction_ptr) {
#if defined(CAANOO_FIREBIRD_JIT)
#  if TRANSLATION_ENTER_HAS_PTR
    translation_enter(instruction_ptr);
#  else
    (void)instruction_ptr;
    translation_enter();
#  endif
#else
    (void)instruction_ptr;
    throw std::runtime_error("Firebird JIT requested, but this binary was built without a native JIT backend");
#endif
}

Runtime::Runtime(RuntimeOptions opt) : opt_(std::move(opt)) {
    clock_start_ = std::chrono::steady_clock::now();
    if (opt_.target_fps <= 0.0) opt_.frame_pacing = false;
    if (opt_.use_jit) {
#if defined(CAANOO_FIREBIRD_JIT)
        caanoo_addr_cache_init();
        g_mem.syncJitAddrCache();
        if (!translate_init()) throw std::runtime_error("Firebird translator initialization failed");
        std::cerr << "Firebird " << CAANOO_FIREBIRD_JIT_BACKEND
                  << " JIT enabled; interpreter fallback remains active for unsupported blocks.\n";
#else
        throw std::runtime_error("--jit was requested, but this build has no Firebird native JIT backend for this host");
#endif
    }
}

uint32_t Runtime::resolveFunction(const std::string &name) {
    auto it = symbol_to_addr_.find(name);
    if (it != symbol_to_addr_.end()) return it->second;
    registerHostcall(name, [name](Runtime &rt)->uint32_t {
        std::cerr << "unimplemented hostcall: " << name << " r0=0x" << std::hex << rt.r(0) << " r1=0x" << rt.r(1) << std::dec << "\n";
        return 0;
    });
    return symbol_to_addr_.at(name);
}

uint32_t Runtime::resolveObject(const std::string &name, uint32_t size) {
    auto it = symbol_to_addr_.find(name);
    if (it != symbol_to_addr_.end()) return it->second;
    size_t n = size ? size : 64;
    uint32_t addr = next_obj_addr_;
    next_obj_addr_ += (uint32_t)((n + 15) & ~15u);
    if (!g_mem.isMapped(addr & ~0xfffu, 0x1000)) g_mem.map(addr & ~0xfffu, 0x1000, Memory::Read | Memory::Write, "extern objects");
    symbol_to_addr_[name] = addr;
    return addr;
}

void Runtime::registerHostcall(const std::string &name, HostFn fn) {
    auto it = symbol_to_addr_.find(name);
    if (it != symbol_to_addr_.end() && calls_.count(it->second)) {
        calls_[it->second] = {name, std::move(fn)};
        return;
    }
    uint32_t addr = next_call_addr_;
    next_call_addr_ += 4;
    symbol_to_addr_[name] = addr;
    calls_[addr] = {name, std::move(fn)};
}

void Runtime::registerDefaultHostcalls() {
    registerHostcall("__caanoo_exit", [](Runtime &rt){ rt.stopFromArmMainReturn((int)rt.r(0)); return rt.r(0); });
    exit_hostcall_ = symbol_to_addr_["__caanoo_exit"];
    registerAeabiHostcalls(*this);
    registerLibcHostcalls(*this);
    registerAbiHostcalls(*this);
    registerMediaHostcalls(*this);
    registerGlesHostcalls(*this);
}

uint32_t Runtime::r(unsigned i) const { return arm.reg[i]; }
void Runtime::setr(unsigned i, uint32_t v) { arm.reg[i] = v; }
uint32_t Runtime::stackArg(unsigned index) const { return g_mem.read32(sp() + index * 4); }
void Runtime::ret(uint32_t v) { setr(0, v); setpc(lr()); }
void Runtime::stop(int code) { exit_code_.store(code, std::memory_order_release); stopped_.store(true, std::memory_order_release); }

void Runtime::stopFromArmMainReturn(int code) {
    int out = code;
    if (opt_.normalize_main_return_after_frames && code != 0 && presented_frames_ > 0) {
        std::cerr << "ARM main returned " << code
                  << " after " << presented_frames_
                  << " presented frame(s); normalizing host exit status to 0"
                  << " (use --preserve-game-exit-code to keep the raw value).\n";
        out = 0;
    }
    stop(out);
}

void Runtime::presentFrame() {
    pumpHostEvents();
    int forced_code = 0;
    if (forceExitRequested(forced_code)) {
        std::cerr << "force exit requested; stopping runtime with code " << forced_code << "\n";
        stop(forced_code);
        return;
    }
    ++presented_frames_;
    if (opt_.frame_pacing && opt_.target_fps > 0.0) {
        using clock = std::chrono::steady_clock;
        using seconds_d = std::chrono::duration<double>;
        const seconds_d period(1.0 / opt_.target_fps);
        const auto now = clock::now();
        if (!pacing_started_) {
            pacing_started_ = true;
            next_frame_time_ = now + std::chrono::duration_cast<clock::duration>(period);
        } else {
            if (now + std::chrono::milliseconds(500) < next_frame_time_) {
                next_frame_time_ = now + std::chrono::duration_cast<clock::duration>(period);
            }
            if (now < next_frame_time_) {
                std::this_thread::sleep_until(next_frame_time_);
                pumpHostEvents();
            } else if (now - next_frame_time_ > std::chrono::milliseconds(500)) {
                next_frame_time_ = now;
            }
            next_frame_time_ += std::chrono::duration_cast<clock::duration>(period);
        }
    }
    if (opt_.max_frames && presented_frames_ >= opt_.max_frames) {
        std::cerr << "frame limit reached at frame=" << presented_frames_ << " pc=0x" << std::hex << pc() << std::dec << "\n";
        stop(0);
    }
}


void Runtime::delayMilliseconds(uint32_t ms) {
    pumpHostEvents();
    int forced_code = 0;
    if (forceExitRequested(forced_code)) { stop(forced_code); return; }
    if (!ms) return;
    if (hasHostEventPump()) {
        uint32_t remaining = ms;
        while (remaining > 0) {
            const uint32_t chunk = std::min<uint32_t>(remaining, 10);
            std::this_thread::sleep_for(std::chrono::milliseconds(chunk));
            pumpHostEvents();
            if (forceExitRequested(forced_code)) { stop(forced_code); return; }
            remaining -= chunk;
        }
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

uint32_t Runtime::millisecondsSinceStart() const {
    auto elapsed = std::chrono::steady_clock::now() - clock_start_;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    if (ms < 0) return 0;
    return static_cast<uint32_t>(static_cast<uint64_t>(ms) & 0xffffffffu);
}

bool Runtime::syntheticExitInputActive() const {
    if (!opt_.auto_exit_after_frames) return false;
    if (presented_frames_ < opt_.auto_exit_after_frames) return false;
    return opt_.auto_exit_hold_frames == 0 || presented_frames_ < opt_.auto_exit_after_frames + opt_.auto_exit_hold_frames;
}

uint32_t Runtime::allocHandle(void *ptr, const std::string &kind) {
    if (!ptr) return 0;
    uint32_t h = next_handle_;
    next_handle_ += 4;
    handles_[h] = {ptr, kind};
    return h;
}

void *Runtime::handle(uint32_t h, const std::string &kind) const {
    auto it = handles_.find(h);
    if (it == handles_.end()) return nullptr;
    if (!kind.empty() && it->second.second != kind) return nullptr;
    return it->second.first;
}

void Runtime::releaseHandle(uint32_t h) { handles_.erase(h); }

void Runtime::noteHostPathAccessed(const std::string &host_path) {
    std::string p = host_path;
    std::replace(p.begin(), p.end(), '\\', '/');
    std::string lower = p;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    if (lower.size() >= 6 && lower.rfind(".index") == lower.size() - 6 &&
        lower.find("/package/") != std::string::npos) {
        last_package_index_path_ = host_path;
        if (opt_.trace_hostcalls) std::cerr << "runtime: selected package index " << last_package_index_path_ << "\n";
    }
}

bool Runtime::isHostcall(uint32_t addr) const { return calls_.count(addr & ~1u) != 0; }

uint32_t Runtime::invokeHostcall(uint32_t addr) {
    auto it = calls_.find(addr & ~1u);
    if (it == calls_.end()) throw std::runtime_error("invalid hostcall address");
    if (opt_.trace_hostcalls) {
        std::cerr << "hostcall " << it->second.name << "(r0=0x" << std::hex << r(0) << ", r1=0x" << r(1) << ", r2=0x" << r(2) << ", r3=0x" << r(3) << ") pc=0x" << pc() << std::dec << "\n";
    }
    uint32_t before_pc = pc();
    uint32_t before_lr = lr();
    uint32_t out = 0;
    try {
        out = it->second.fn(*this);
    } catch (const std::exception &e) {
        throw std::runtime_error(std::string("hostcall ") + it->second.name + " failed: " + e.what());
    }
    if (!stopped_ && pc() == before_pc) {
        setr(0, out);
        setpc(before_lr);
    }
    return out;
}

static std::string lowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    return s;
}

static std::filesystem::path resolveCaseInsensitivePath(const std::filesystem::path &base, std::filesystem::path rel) {
    std::filesystem::path out = base;
    std::error_code ec;
    for (const auto &raw : rel) {
        std::string part = raw.string();
        if (part.empty() || part == ".") continue;
        if (part == "..") { out /= raw; continue; }

        std::filesystem::path exact = out / raw;
        if (std::filesystem::exists(exact, ec)) { out = exact; continue; }

        bool matched = false;
        if (std::filesystem::is_directory(out, ec)) {
            std::string want = lowerAscii(part);
            for (const auto &entry : std::filesystem::directory_iterator(out, ec)) {
                if (lowerAscii(entry.path().filename().string()) == want) {
                    out = entry.path();
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) out = exact;
    }
    return out;
}

static std::string resolveCaanooSystemPath(const RuntimeOptions &opt, const std::string &normalized) {
    // Commercial Caanoo titles commonly refer to firmware assets by absolute
    // paths.  On a desktop host those paths do not exist, but failing them can
    // abort boot before the game creates its real video/audio outputs.  Keep the
    // mapping general: first allow the game directory to provide an override,
    // then fall back to common host font locations without bundling a font file.
    static const std::string font_name = "HYUni_GPH_B_V1.01.ttf";
    const std::string lowered = lowerAscii(normalized);
    if (normalized == "/usr/gp2x/" + font_name || lowered == "/usr/gp2x/" + lowerAscii(font_name)) {
        std::vector<std::filesystem::path> candidates;
        if (!opt.game_dir.empty()) {
            std::filesystem::path gd = opt.game_dir;
            candidates.push_back(gd / font_name);
            candidates.push_back(gd / "fonts" / font_name);
            candidates.push_back(gd / "Fonts" / font_name);
            candidates.push_back(gd / "resource" / font_name);
            candidates.push_back(gd / "Resource" / font_name);
        }
        candidates.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
        candidates.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
        candidates.push_back("/usr/share/fonts/TTF/DejaVuSans-Bold.ttf");
        candidates.push_back("/usr/share/fonts/TTF/DejaVuSans.ttf");
        candidates.push_back("/usr/share/fonts/noto/NotoSansCJK-Bold.ttc");
        candidates.push_back("/usr/share/fonts/noto/NotoSansCJK-Regular.ttc");
        candidates.push_back("/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc");
        candidates.push_back("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc");
        std::error_code ec;
        for (const auto &candidate : candidates) {
            if (std::filesystem::exists(candidate, ec)) return candidate.string();
        }
    }
    return normalized;
}

std::string Runtime::hostPathFromArm(uint32_t arm_path) const {
    std::string s = g_mem.readCString(arm_path);
    if (s.empty()) return s;
    std::replace(s.begin(), s.end(), '\\', '/');
    while (s.rfind("./", 0) == 0) s.erase(0, 2);

    std::filesystem::path p(s);
    if (!opt_.game_dir.empty() && !p.is_absolute()) {
        std::filesystem::path direct = std::filesystem::path(opt_.game_dir) / p;
        std::error_code ec;
        if (std::filesystem::exists(direct, ec)) return direct.string();
        return resolveCaseInsensitivePath(opt_.game_dir, p).string();
    }
    return resolveCaanooSystemPath(opt_, p.string());
}

void Runtime::boot(ElfLoader &elf, const std::string &exe_path, const std::vector<std::string> &args) {
    std::memset(&arm, 0, sizeof(arm));
    arm.cpsr_low28 = MODE_USR;
    // Use a Caanoo-sized application heap and a reusable allocator.  Earlier
    // builds used a 64 MiB bump heap; long JIT sessions leaked through
    // malloc/delete/free no-ops and could exhaust it during menu/network loops.
    g_mem.setupHeap(0x20000000u, 128u * 1024u * 1024u);
    uint32_t stack_base = 0xbe000000u;
    uint32_t stack_size = 2u * 1024u * 1024u;
    if (!g_mem.isMapped(stack_base - stack_size, stack_size)) g_mem.map(stack_base - stack_size, stack_size, Memory::Read | Memory::Write, "stack");
    uint32_t spv = stack_base - 16;

    std::vector<std::string> argv = args;
    if (argv.empty()) argv.push_back(exe_path);
    std::vector<uint32_t> argv_ptrs;
    for (auto const &a : argv) argv_ptrs.push_back(g_mem.allocString(a));
    std::vector<std::string> env = {"HOME=.", "USER=caanoo", "SDL_VIDEODRIVER=x11", "LANG=C"};
    std::vector<uint32_t> env_ptrs;
    for (auto const &e : env) env_ptrs.push_back(g_mem.allocString(e));

    spv &= ~7u;
    for (int i = (int)env_ptrs.size(); i >= 0; --i) { spv -= 4; g_mem.write32(spv, i == (int)env_ptrs.size() ? 0 : env_ptrs[i]); }
    uint32_t envp = spv;
    for (int i = (int)argv_ptrs.size(); i >= 0; --i) { spv -= 4; g_mem.write32(spv, i == (int)argv_ptrs.size() ? 0 : argv_ptrs[i]); }
    uint32_t argvp = spv;
    spv -= 4; g_mem.write32(spv, (uint32_t)argv_ptrs.size());

    setr(13, spv);
    setr(14, exit_hostcall_);
    setr(0, (uint32_t)argv_ptrs.size());
    setr(1, argvp);
    setr(2, envp);

    if (!opt_.use_entry) {
        uint32_t main_addr = elf.findSymbolValue("main");
        if (!main_addr) {
            if (opt_.trace_hostcalls) {
                std::cerr << "main symbol not found; falling back to ELF entry 0x"
                          << std::hex << elf.entry() << std::dec << "\n";
            }
            setpc(elf.entry());
            return;
        }
        uint32_t csu_init = elf.findSymbolValue("__libc_csu_init");
        if (csu_init) {
            if (opt_.trace_hostcalls) std::cerr << "calling ARM __libc_csu_init at 0x" << std::hex << csu_init << std::dec << "\n";
            callArm(csu_init, (uint32_t)argv_ptrs.size(), argvp, envp, 0);
        } else {
            uint32_t init = elf.findSymbolValue("_init");
            if (init) callArm(init, (uint32_t)argv_ptrs.size(), argvp, envp, 0);
        }
        setr(0, (uint32_t)argv_ptrs.size());
        setr(1, argvp);
        setr(2, envp);
        setr(13, spv);
        setr(14, exit_hostcall_);
        setpc(main_addr);
    } else {
        setpc(elf.entry());
    }
}

int Runtime::callArm(uint32_t pcv, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    uint32_t saved[16]; std::memcpy(saved, arm.reg, sizeof(saved));
    const bool outer_stopped = stopped_.load(std::memory_order_acquire);
    setr(0,a0); setr(1,a1); setr(2,a2); setr(3,a3); setr(14, exit_hostcall_); setpc(pcv);
    int rc = run(pcv, exit_hostcall_);
    uint32_t retv = r(0);
    std::memcpy(arm.reg, saved, sizeof(saved));
    stopped_.store(outer_stopped, std::memory_order_release);
    setr(0, retv);
    return rc;
}

int Runtime::run(uint32_t, uint32_t until_pc) {
    stopped_.store(false, std::memory_order_release);
    uint64_t executed = 0;
    try {
        while (!stopped_.load(std::memory_order_acquire)) {
            int forced_code = 0;
            if (forceExitRequested(forced_code)) {
                std::cerr << "force exit requested; stopping runtime with code " << forced_code << "\n";
                stop(forced_code);
                break;
            }
            uint32_t pcv = pc() & ~1u;
            if (until_pc && pcv == until_pc) { stopped_.store(true, std::memory_order_release); break; }
            if (isHostcall(pcv)) { invokeHostcall(pcv); continue; }
            if (arm.cpsr_low28 & 0x20) {
                std::cerr << "Thumb state reached at pc=0x" << std::hex << pcv << std::dec << ". Thumb dispatch is not wired in this initial runner.\n";
                if (!until_pc) flushAudioCapture(*this);
                return 125;
            }
            if (opt_.use_jit) {
#if defined(CAANOO_FIREBIRD_JIT)
                uint32_t aligned_pc = pcv & ~3u;
                void *ip = read_instruction(aligned_pc);
                if (!ip) throw std::runtime_error("bad ARM PC for JIT dispatch");
                uint32_t &flags = RAM_FLAGS(ip);
                if ((flags & RF_CODE_EXECUTED) && !(flags & DONT_TRANSLATE)) {
                    uint32_t before = flags;
                    translate(aligned_pc, static_cast<uint32_t*>(ip));
                    if (!(before & RF_CODE_TRANSLATED) && (flags & RF_CODE_TRANSLATED)) ++jit_blocks_translated_;
                }
                if (flags & RF_CODE_TRANSLATED) {
                    arm.reg[15] = aligned_pc;
                    cycle_count_delta = -8192;
                    cpu_events = 0;
                    enterFirebirdTranslation(ip);
                    uint64_t used = 8192u + (uint64_t)cycle_count_delta;
                    executed += used;
                    jit_approx_instructions_ += used;
                    ++jit_entries_;
                    continue;
                }
                flags |= RF_CODE_EXECUTED;
                ++jit_fallback_instructions_;
#else
                throw std::runtime_error("JIT dispatch reached in a build without a Firebird native backend");
#endif
            }
            uint32_t raw = g_mem.read32(pcv & ~3u);
            Instruction ins; ins.raw = raw;
            arm.reg[15] = (pcv & ~3u) + 4;
            do_arm_instruction(ins);
            ++executed;
            if (opt_.max_instructions && executed >= opt_.max_instructions) {
                std::cerr << "instruction limit reached at pc=0x" << std::hex << pc() << std::dec << " frame=" << presented_frames_ << "\n";
                if (!until_pc) {
                    flushAudioCapture(*this);
                    if (opt_.use_jit) {
                        std::cerr << "jit: translated_blocks=" << jit_blocks_translated_
                                  << " entries=" << jit_entries_
                                  << " approx_translated_instructions=" << jit_approx_instructions_
                                  << " fallback_instructions=" << jit_fallback_instructions_ << "\n";
                    }
                }
                return 124;
            }
        }
    } catch (const std::exception &e) {
        std::cerr << "runtime fault: " << e.what() << " pc=0x" << std::hex << pc() << " lr=0x" << lr() << std::dec << "\n";
        if (!until_pc) {
            flushAudioCapture(*this);
            if (opt_.use_jit) {
                std::cerr << "jit: translated_blocks=" << jit_blocks_translated_
                          << " entries=" << jit_entries_
                          << " approx_translated_instructions=" << jit_approx_instructions_
                          << " fallback_instructions=" << jit_fallback_instructions_ << "\n";
            }
        }
        return 126;
    }
    if (!until_pc) {
        flushAudioCapture(*this);
        if (opt_.use_jit) {
            std::cerr << "jit: translated_blocks=" << jit_blocks_translated_
                      << " entries=" << jit_entries_
                      << " approx_translated_instructions=" << jit_approx_instructions_
                      << " fallback_instructions=" << jit_fallback_instructions_ << "\n";
        }
    }
    return exit_code_.load(std::memory_order_acquire);
}

} // namespace caanoo
