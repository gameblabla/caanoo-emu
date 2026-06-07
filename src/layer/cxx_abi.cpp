#include "runtime.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace caanoo {
namespace {

// Old libstdc++ (pre-C++11 ABI) std::string on 32-bit ARM stores one pointer
// in the string object.  That pointer addresses the character data; immediately
// before it lives _Rep { uint32_t length, capacity, refcount }.  The Caanoo
// binary imports the GCC 4-era _ZNSs symbols, so these thunks maintain exactly
// that ARM-memory shape while using host C++ only as implementation machinery.
constexpr uint32_t REP_SIZE = 12;

static uint32_t safeLen(uint32_t n) {
    return n == std::numeric_limits<uint32_t>::max() ? 0u : n;
}

static bool mapped(Runtime &rt, uint32_t addr, uint32_t size = 1) {
    return addr != 0 && rt.mem().isMapped(addr, size);
}

static uint32_t stringData(Runtime &rt, uint32_t obj) {
    if (!mapped(rt, obj, 4)) return 0;
    return rt.mem().read32(obj);
}

static uint32_t stringRep(uint32_t data) {
    return data >= REP_SIZE ? data - REP_SIZE : 0;
}

static uint32_t stringLength(Runtime &rt, uint32_t obj) {
    uint32_t data = stringData(rt, obj);
    uint32_t rep = stringRep(data);
    if (mapped(rt, rep, REP_SIZE)) return rt.mem().read32(rep + 0);
    if (mapped(rt, data, 1)) return (uint32_t)rt.mem().readCString(data).size();
    return 0;
}

static uint32_t stringCapacity(Runtime &rt, uint32_t obj) {
    uint32_t data = stringData(rt, obj);
    uint32_t rep = stringRep(data);
    if (mapped(rt, rep, REP_SIZE)) return rt.mem().read32(rep + 4);
    return stringLength(rt, obj);
}

static std::string readBytes(Runtime &rt, uint32_t ptr, uint32_t len) {
    if (!ptr || len == 0) return {};
    std::string out;
    out.resize(len);
    rt.mem().readBlock(ptr, out.data(), len);
    return out;
}

static std::string readArmString(Runtime &rt, uint32_t obj) {
    uint32_t data = stringData(rt, obj);
    uint32_t len = stringLength(rt, obj);
    return readBytes(rt, data, len);
}

static uint32_t allocStringData(Runtime &rt, const std::string &value, uint32_t min_capacity = 0) {
    uint32_t len = (uint32_t)value.size();
    uint32_t cap = std::max(len, min_capacity);
    uint32_t rep = rt.mem().alloc(REP_SIZE + cap + 1, 4, "libstdc++ std::string::_Rep");
    rt.mem().write32(rep + 0, len);
    rt.mem().write32(rep + 4, cap);
    rt.mem().write32(rep + 8, 0);  // GCC's sharable refcount convention.
    if (len) rt.mem().writeBlock(rep + REP_SIZE, value.data(), len);
    rt.mem().write8(rep + REP_SIZE + len, 0);
    return rep + REP_SIZE;
}

static void writeArmString(Runtime &rt, uint32_t obj, const std::string &value, uint32_t min_capacity = 0) {
    if (!obj) return;
    uint32_t data = allocStringData(rt, value, min_capacity);
    rt.mem().write32(obj, data);
}

static std::string readCStringN(Runtime &rt, uint32_t ptr, uint32_t len) {
    if (!ptr) return {};
    return readBytes(rt, ptr, len);
}

static uint32_t cxxStringCtorCString(Runtime &rt) {
    uint32_t self = rt.r(0);
    uint32_t src = rt.r(1);
    std::string s = src ? rt.mem().readCString(src) : std::string();
    writeArmString(rt, self, s);
    return self;
}

static uint32_t cxxStringCtorCopy(Runtime &rt) {
    uint32_t self = rt.r(0);
    uint32_t other = rt.r(1);
    writeArmString(rt, self, readArmString(rt, other));
    return self;
}

static uint32_t cxxStringDtor(Runtime &) {
    // The layer allocator is currently monotonic.  Destructors intentionally do
    // not release memory, but they are semantically safe because every string is
    // deep-copied and never shares a mutable _Rep.
    return 0;
}

static uint32_t cxxStringAssignCStringLen(Runtime &rt) {
    uint32_t self = rt.r(0);
    std::string s = readCStringN(rt, rt.r(1), safeLen(rt.r(2)));
    writeArmString(rt, self, s);
    return self;
}

static uint32_t cxxStringAssignString(Runtime &rt) {
    uint32_t self = rt.r(0);
    writeArmString(rt, self, readArmString(rt, rt.r(1)));
    return self;
}

static uint32_t cxxStringAppendCStringLen(Runtime &rt) {
    uint32_t self = rt.r(0);
    std::string s = readArmString(rt, self);
    s += readCStringN(rt, rt.r(1), safeLen(rt.r(2)));
    writeArmString(rt, self, s);
    return self;
}

static uint32_t cxxStringAppendString(Runtime &rt) {
    uint32_t self = rt.r(0);
    std::string s = readArmString(rt, self);
    s += readArmString(rt, rt.r(1));
    writeArmString(rt, self, s);
    return self;
}

static uint32_t cxxStringReserve(Runtime &rt) {
    uint32_t self = rt.r(0);
    uint32_t requested = rt.r(1);
    std::string s = readArmString(rt, self);
    if (requested > stringCapacity(rt, self)) writeArmString(rt, self, s, requested);
    return 0;
}

static uint32_t cxxStringMutate(Runtime &rt) {
    uint32_t self = rt.r(0);
    uint32_t pos = rt.r(1);
    uint32_t len1 = rt.r(2);
    uint32_t len2 = rt.r(3);
    std::string s = readArmString(rt, self);
    if (pos > s.size()) pos = (uint32_t)s.size();
    uint32_t max_del = (uint32_t)s.size() - pos;
    len1 = std::min(len1, max_del);
    std::string out;
    out.reserve(s.size() - len1 + len2);
    out.append(s.data(), pos);
    out.append(len2, '\0');
    out.append(s.data() + pos + len1, s.size() - pos - len1);
    writeArmString(rt, self, out);
    return 0;
}

static uint32_t cxxStringLeakHard(Runtime &) {
    return 0;
}

static uint32_t cxxStringRepDestroy(Runtime &) {
    return 0;
}

static uint32_t cxxStringCompareCString(Runtime &rt) {
    std::string a = readArmString(rt, rt.r(0));
    std::string b = rt.r(1) ? rt.mem().readCString(rt.r(1)) : std::string();
    int c = a.compare(b);
    if (c < 0) return (uint32_t)-1;
    if (c > 0) return 1;
    return 0;
}

static uint32_t cxxExchangeAndAdd(Runtime &rt) {
    uint32_t p = rt.r(0);
    uint32_t delta = rt.r(1);
    uint32_t old = rt.mem().read32(p);
    rt.mem().write32(p, old + delta);
    return old;
}

static uint32_t cxxAtomicAdd(Runtime &rt) {
    uint32_t p = rt.r(0);
    uint32_t delta = rt.r(1);
    rt.mem().write32(p, rt.mem().read32(p) + delta);
    return 0;
}

static uint32_t listHook(Runtime &rt) {
    uint32_t self = rt.r(0);
    uint32_t pos = rt.r(1);
    if (!self || !pos || !mapped(rt, self, 8) || !mapped(rt, pos, 8)) return 0;
    uint32_t prev = rt.mem().read32(pos + 4);
    if (!prev || !mapped(rt, prev, 8)) prev = pos;
    rt.mem().write32(self + 0, pos);
    rt.mem().write32(self + 4, prev);
    rt.mem().write32(prev + 0, self);
    rt.mem().write32(pos + 4, self);
    return 0;
}

static uint32_t listUnhook(Runtime &rt) {
    uint32_t self = rt.r(0);
    if (!self || !mapped(rt, self, 8)) return 0;
    uint32_t next = rt.mem().read32(self + 0);
    uint32_t prev = rt.mem().read32(self + 4);
    if (next && prev && mapped(rt, next, 8) && mapped(rt, prev, 8)) {
        rt.mem().write32(next + 4, prev);
        rt.mem().write32(prev + 0, next);
    }
    rt.mem().write32(self + 0, self);
    rt.mem().write32(self + 4, self);
    return 0;
}

static uint32_t vectorInsertAux(Runtime &rt, uint32_t elem_size) {
    uint32_t self = rt.r(0);
    uint32_t pos = rt.r(1);
    uint32_t value = rt.r(2);
    if (!self || !mapped(rt, self, 12) || elem_size == 0) return 0;

    uint32_t start = rt.mem().read32(self + 0);
    uint32_t finish = rt.mem().read32(self + 4);
    uint32_t end = rt.mem().read32(self + 8);

    if (!start || !finish || !end || finish < start || end < finish) {
        start = finish = end = 0;
    }
    if (start && (pos < start || pos > finish)) pos = finish;
    if (!start) pos = 0;

    std::vector<uint8_t> val(elem_size, 0);
    if (value) rt.mem().readBlock(value, val.data(), elem_size);

    if (start && finish + elem_size <= end) {
        if (pos < finish) {
            std::memmove(rt.mem().ptr(pos + elem_size, finish - pos),
                         rt.mem().ptr(pos, finish - pos),
                         finish - pos);
        }
        rt.mem().writeBlock(pos, val.data(), elem_size);
        rt.mem().write32(self + 4, finish + elem_size);
        return 0;
    }

    uint32_t old_bytes = start ? finish - start : 0;
    uint32_t old_count = old_bytes / elem_size;
    uint32_t pos_bytes = start ? pos - start : 0;
    if (pos_bytes > old_bytes) pos_bytes = old_bytes;
    uint32_t new_count = std::max<uint32_t>(1, old_count ? old_count * 2 : 1);
    if (new_count < old_count + 1) new_count = old_count + 1;
    uint32_t new_bytes = new_count * elem_size;
    uint32_t ns = rt.mem().alloc(new_bytes, 8, "libstdc++ std::vector storage");
    if (old_bytes && pos_bytes) rt.mem().writeBlock(ns, rt.mem().ptr(start, pos_bytes), pos_bytes);
    rt.mem().writeBlock(ns + pos_bytes, val.data(), elem_size);
    if (old_bytes > pos_bytes) {
        rt.mem().writeBlock(ns + pos_bytes + elem_size,
                            rt.mem().ptr(start + pos_bytes, old_bytes - pos_bytes),
                            old_bytes - pos_bytes);
    }
    rt.mem().write32(self + 0, ns);
    rt.mem().write32(self + 4, ns + old_bytes + elem_size);
    rt.mem().write32(self + 8, ns + new_bytes);
    return 0;
}

struct SjLjState {
    uint32_t head = 0;
};

static SjLjState g_sjlj;

static bool plausibleCodePointer(Runtime &rt, uint32_t v) {
    uint32_t a = v & ~1u;
    if (a < 0x8000u || a >= 0x10000000u) return false;
    return rt.mem().isMapped(a, 4);
}

static bool plausibleStackPointer(Runtime &rt, uint32_t v) {
    if ((v & 3u) != 0) return false;
    if (v < 0xbc000000u || v >= 0xbf000000u) return false;
    return rt.mem().isMapped(v, 4);
}

static uint32_t readMapped32(Runtime &rt, uint32_t addr) {
    if (!addr || !rt.mem().isMapped(addr, 4)) return 0;
    return rt.mem().read32(addr);
}

static uint32_t sjljPrev(Runtime &rt, uint32_t ctx) {
    return readMapped32(rt, ctx + 0);
}

static void sjljSetPrev(Runtime &rt, uint32_t ctx, uint32_t prev) {
    if (ctx && rt.mem().isMapped(ctx, 4)) rt.mem().write32(ctx + 0, prev);
}

static void sjljRegister(Runtime &rt, uint32_t ctx) {
    if (!ctx || !rt.mem().isMapped(ctx, 32)) return;
    sjljSetPrev(rt, ctx, g_sjlj.head);
    g_sjlj.head = ctx;
    if (rt.options().trace_hostcalls) {
        std::cerr << "unwind: SJLJ register ctx=0x" << std::hex << ctx
                  << " prev=0x" << sjljPrev(rt, ctx) << std::dec << "\n";
    }
}

static void sjljUnregister(Runtime &rt, uint32_t ctx) {
    if (!ctx) return;
    if (g_sjlj.head == ctx) {
        g_sjlj.head = sjljPrev(rt, ctx);
    } else {
        uint32_t cur = g_sjlj.head;
        for (unsigned guard = 0; cur && guard < 4096; ++guard) {
            uint32_t next = sjljPrev(rt, cur);
            if (next == ctx) {
                sjljSetPrev(rt, cur, sjljPrev(rt, ctx));
                break;
            }
            cur = next;
        }
    }
    if (rt.options().trace_hostcalls) {
        std::cerr << "unwind: SJLJ unregister ctx=0x" << std::hex << ctx
                  << " new_head=0x" << g_sjlj.head << std::dec << "\n";
    }
}

struct SjLjJumpTarget {
    uint32_t pc = 0;
    uint32_t sp = 0;
    uint32_t lr = 0;
    uint32_t fp = 0;
    uint32_t pc_off = 0;
};

static SjLjJumpTarget findSjLjTarget(Runtime &rt, uint32_t ctx) {
    SjLjJumpTarget best{};
    if (!ctx || !rt.mem().isMapped(ctx, 64)) return best;

    // GCC SJLJ contexts store the function context header first:
    //   prev, call_site, data[4], personality, lsda, jmp buffer...
    // On old ARM EABI toolchains the jmp buffer is either the GCC builtin
    // buffer or a libc-style setjmp buffer.  Instead of hard-coding one libc
    // vendor layout, scan a small window and prefer plausible stack/code pairs.
    constexpr uint32_t kScanStart = 32;
    constexpr uint32_t kScanWords = 48;
    for (uint32_t i = 0; i < kScanWords; ++i) {
        uint32_t off = kScanStart + i * 4;
        if (!rt.mem().isMapped(ctx + off, 4)) break;
        uint32_t v = rt.mem().read32(ctx + off);
        if (!plausibleCodePointer(rt, v)) continue;

        uint32_t sp = 0, lr = 0, fp = 0;
        // Look nearby for saved SP/LR/FP words.  ARM setjmp variants commonly
        // place SP and LR in the same short buffer as the resume PC.
        uint32_t lo = (i > 8 ? i - 8 : 0);
        uint32_t hi = std::min<uint32_t>(kScanWords, i + 9);
        for (uint32_t j = lo; j < hi; ++j) {
            uint32_t woff = kScanStart + j * 4;
            if (!rt.mem().isMapped(ctx + woff, 4)) break;
            uint32_t w = rt.mem().read32(ctx + woff);
            if (!sp && plausibleStackPointer(rt, w)) sp = w;
            else if (!fp && plausibleStackPointer(rt, w)) fp = w;
            if (!lr && j != i && plausibleCodePointer(rt, w)) lr = w;
        }
        if (!sp) continue;
        best.pc = v & ~1u;
        best.sp = sp;
        best.lr = lr ? (lr & ~1u) : rt.lr();
        best.fp = fp;
        best.pc_off = off;
        return best;
    }
    return best;
}

static uint32_t sjljContextFromException(Runtime &rt, uint32_t exc) {
    if (!exc || !rt.mem().isMapped(exc, 20)) return 0;
    uint32_t p = rt.mem().read32(exc + 16); // _Unwind_Exception.private_2 on 32-bit EABI.
    if (p && rt.mem().isMapped(p, 32)) return p;
    p = rt.mem().read32(exc + 12);          // Some libgcc paths keep context/private data here.
    if (p && rt.mem().isMapped(p, 32)) return p;
    return 0;
}

static uint32_t chooseSjLjContext(Runtime &rt, bool resume) {
    uint32_t ctx = g_sjlj.head;
    uint32_t from_exc = sjljContextFromException(rt, rt.r(0));
    if (from_exc) ctx = from_exc;
    if (resume && ctx) {
        // _Unwind_Resume is normally called from a cleanup landing pad.  Continue
        // at the caller's registered context when it is available, otherwise fall
        // back to the current frame for best-effort recovery.
        uint32_t prev = sjljPrev(rt, ctx);
        if (prev && rt.mem().isMapped(prev, 32)) ctx = prev;
    }
    return ctx;
}

static uint32_t sjljJump(Runtime &rt, bool resume) {
    const std::string &mode = rt.options().unwind_mode;
    if (mode == "noop") return 0;
    if (mode == "abort") { rt.stop(127); return 0; }

    uint32_t exc = rt.r(0);
    uint32_t ctx = chooseSjLjContext(rt, resume);
    if (!ctx) {
        if (rt.options().trace_hostcalls) std::cerr << "unwind: no SJLJ context; treating as end-of-stack\n";
        return 5u; // _URC_END_OF_STACK for RaiseException-style calls.
    }

    SjLjJumpTarget target = findSjLjTarget(rt, ctx);
    if (!target.pc || !target.sp) {
        if (rt.options().trace_hostcalls) {
            std::cerr << "unwind: unable to identify jmpbuf for ctx=0x" << std::hex << ctx << std::dec << "\n";
        }
        return 5u;
    }

    // Populate the common SJLJ data words.  Compiler-generated landing pads
    // read these through the registered function context after the longjmp.
    if (rt.mem().isMapped(ctx + 8, 16)) {
        rt.mem().write32(ctx + 8, exc);
        rt.mem().write32(ctx + 12, 0);
    }
    // Keep the chain coherent by making the target frame the active frame.
    g_sjlj.head = ctx;

    rt.setr(0, 1);              // non-zero __builtin_setjmp return value
    rt.setr(13, target.sp);
    if (target.fp) rt.setr(11, target.fp);
    if (target.lr) rt.setr(14, target.lr);
    rt.setpc(target.pc);

    if (rt.options().trace_hostcalls) {
        std::cerr << "unwind: SJLJ " << (resume ? "resume" : "raise")
                  << " ctx=0x" << std::hex << ctx
                  << " pc=0x" << target.pc
                  << " sp=0x" << target.sp
                  << " lr=0x" << target.lr
                  << " jmpoff=0x" << target.pc_off << std::dec << "\n";
    }
    return 0;
}

static uint32_t unwindResume(Runtime &rt) { return sjljJump(rt, true); }
static uint32_t unwindRaise(Runtime &rt) { return sjljJump(rt, false); }

static uint32_t unwindNoopOrEnd(Runtime &rt) {
    if (rt.options().unwind_mode == "abort") rt.stop(127);
    return 0;
}

static uint32_t cxaAllocateException(Runtime &rt) {
    uint32_t n = rt.r(0) ? rt.r(0) : 1;
    return rt.mem().alloc(n, 8, "__cxa_allocate_exception");
}

static uint32_t cxaFreeException(Runtime &rt) {
    rt.mem().freeBlock(rt.r(0));
    return 0;
}

static uint32_t cxaThrow(Runtime &rt) {
    // This is deliberately lightweight: old Caanoo games generally use SJLJ
    // exceptions for cleanup/error paths, and the compiler-generated dispatch
    // reads the active SjLj_Function_Context after the longjmp.  The object
    // pointer remains in r0 and is also copied into context data[0].
    return unwindRaise(rt);
}

} // namespace

void registerCxxAbiHostcalls(Runtime &rt) {
    // ProPolice/SJLJ-enabled ARM binaries register unwind frames even when the
    // compatibility layer never throws.  Track the frame chain and provide a
    // best-effort SJLJ resume/raise path; --unwind-mode=noop restores the old
    // permissive no-op behavior and --unwind-mode=abort is useful for debugging.
    rt.registerHostcall("_Unwind_SjLj_Register", [](Runtime&r){ sjljRegister(r, r.r(0)); return 0u; });
    rt.registerHostcall("_Unwind_SjLj_Unregister", [](Runtime&r){ sjljUnregister(r, r.r(0)); return 0u; });
    rt.registerHostcall("_Unwind_Resume", unwindResume);
    rt.registerHostcall("_Unwind_SjLj_Resume", unwindResume);
    rt.registerHostcall("_Unwind_RaiseException", unwindRaise);
    rt.registerHostcall("_Unwind_SjLj_RaiseException", unwindRaise);
    rt.registerHostcall("_Unwind_DeleteException", unwindNoopOrEnd);
    rt.registerHostcall("__cxa_allocate_exception", cxaAllocateException);
    rt.registerHostcall("__cxa_free_exception", cxaFreeException);
    rt.registerHostcall("__cxa_throw", cxaThrow);
    rt.registerHostcall("__cxa_rethrow", unwindRaise);
    rt.registerHostcall("__cxa_end_cleanup", unwindResume);
    rt.registerHostcall("_ZN9__gnu_cxx18__exchange_and_addEPVii", cxxExchangeAndAdd);
    rt.registerHostcall("_ZN9__gnu_cxx12__atomic_addEPVii", cxxAtomicAdd);

    rt.registerHostcall("_ZNSsC1EPKcRKSaIcE", cxxStringCtorCString);
    rt.registerHostcall("_ZNSsC2EPKcRKSaIcE", cxxStringCtorCString);
    rt.registerHostcall("_ZNSsC1ERKSs", cxxStringCtorCopy);
    rt.registerHostcall("_ZNSsC2ERKSs", cxxStringCtorCopy);
    rt.registerHostcall("_ZNSsD1Ev", cxxStringDtor);
    rt.registerHostcall("_ZNSsD2Ev", cxxStringDtor);
    rt.registerHostcall("_ZNSs6assignEPKcj", cxxStringAssignCStringLen);
    rt.registerHostcall("_ZNSs6assignERKSs", cxxStringAssignString);
    rt.registerHostcall("_ZNSs6appendEPKcj", cxxStringAppendCStringLen);
    rt.registerHostcall("_ZNSs6appendERKSs", cxxStringAppendString);
    rt.registerHostcall("_ZNSs7reserveEj", cxxStringReserve);
    rt.registerHostcall("_ZNSs9_M_mutateEjjj", cxxStringMutate);
    rt.registerHostcall("_ZNSs12_M_leak_hardEv", cxxStringLeakHard);
    rt.registerHostcall("_ZNSs4_Rep10_M_destroyERKSaIcE", cxxStringRepDestroy);
    rt.registerHostcall("_ZNKSs7compareEPKc", cxxStringCompareCString);

    rt.registerHostcall("_ZNSt15_List_node_base4hookEPS_", listHook);
    rt.registerHostcall("_ZNSt15_List_node_base6unhookEv", listUnhook);
    rt.registerHostcall("_ZNSt6vectorIfSaIfEE13_M_insert_auxEN9__gnu_cxx17__normal_iteratorIPfS1_EERKf",
                        [](Runtime &r){ return vectorInsertAux(r, 4); });
    rt.registerHostcall("_ZNSt6vectorIhSaIhEE13_M_insert_auxEN9__gnu_cxx17__normal_iteratorIPhS1_EERKh",
                        [](Runtime &r){ return vectorInsertAux(r, 1); });
}

} // namespace caanoo
