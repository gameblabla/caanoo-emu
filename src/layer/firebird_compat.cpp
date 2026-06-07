#include "memory.h"
#include "cpu.h"
#include "cpudefs.h"
#include "debug.h"
#include "mem.h"
#include "mmu.h"
#include "translate.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <iostream>
#include <sys/mman.h>

using namespace caanoo;

extern "C" {
struct arm_state arm;
int cycle_count_delta = 0;
uint32_t cpu_events = 0;
bool exiting = false;
bool gdb_connected = false;
ac_entry *addr_cache = nullptr;
static uint32_t dummy_flags = 0;
uint32_t *caanoo_dummy_flags(void) { return &dummy_flags; }
uint32_t phys_mem_addr(void *ptr) { return g_mem.addrFromPtr(ptr); }

uint32_t FASTCALL read_byte(uint32_t addr);
uint32_t FASTCALL read_half(uint32_t addr);
uint32_t FASTCALL read_word(uint32_t addr);
void FASTCALL write_byte(uint32_t addr, uint32_t value);
void FASTCALL write_half(uint32_t addr, uint32_t value);
void FASTCALL write_word(uint32_t addr, uint32_t value);

void warn(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); std::fputs("warning: ", stderr); std::vfprintf(stderr, fmt, ap); std::fputc('\n', stderr); va_end(ap);
}
void emuprintf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); std::vfprintf(stderr, fmt, ap); va_end(ap); }
void logprintf(int, const char *fmt, ...) { va_list ap; va_start(ap, fmt); std::vfprintf(stderr, fmt, ap); va_end(ap); }
void gui_debug_printf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); std::vfprintf(stderr, fmt, ap); va_end(ap); }
[[noreturn]] void error(const char *fmt, ...) {
    char buf[1024]; va_list ap; va_start(ap, fmt); std::vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); throw std::runtime_error(buf);
}
[[noreturn]] void return_to_loop(void) { throw std::runtime_error("ARM exception returned to loop"); }
void debugger(enum DBG_REASON, uint32_t) {}
void read_action(void*) {}
void write_action(void*) {
#if defined(CAANOO_FIREBIRD_JIT)
    flush_translations();
#endif
}

void caanoo_addr_cache_init(void) {
    if (addr_cache) return;
    size_t bytes = (size_t)AC_NUM_ENTRIES * sizeof(ac_entry);
    void *p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) throw std::runtime_error("failed to allocate Firebird addr_cache");
    addr_cache = (ac_entry*)p;
    for (uint64_t i = 0; i < AC_NUM_ENTRIES; ++i) {
        AC_SET_ENTRY_INVALID(addr_cache[i], (uint32_t)((i >> 1) << 10));
    }
}

void caanoo_addr_cache_unmap_all(void) {
    if (!addr_cache) return;
    for (uint64_t i = 0; i < AC_NUM_ENTRIES; ++i) {
        AC_SET_ENTRY_INVALID(addr_cache[i], (uint32_t)((i >> 1) << 10));
    }
}

void caanoo_addr_cache_map(uint32_t base, uint32_t size, uint8_t *host_ptr) {
    if (!addr_cache || !host_ptr || !size) return;
    uint32_t start = base & ~0x3ffu;
    uint32_t end = (base + size + 0x3ffu) & ~0x3ffu;
    for (uint32_t va = start; va != end; va += 0x400u) {
        uint64_t idx = ((uint64_t)va >> 10) << 1;
        uint8_t *page_ptr = host_ptr + (va - base);
        AC_SET_ENTRY_PTR(addr_cache[idx], va, page_ptr);
        AC_SET_ENTRY_PTR(addr_cache[idx + 1], va, page_ptr);
    }
}

void addr_cache_flush(void) { caanoo_addr_cache_unmap_all(); g_mem.syncJitAddrCache(); }

void *addr_cache_miss(uint32_t addr, bool writing, fault_proc *fault) {
    try {
        uint32_t page = addr & ~0x3ffu;
        uint8_t *ptr = g_mem.ptr(page, 1);
        caanoo_addr_cache_map(page, 0x400, ptr);
        return g_mem.ptr(addr, 1);
    } catch (const std::exception &) {
        if (fault) fault(addr, 0);
        throw;
    }
}

uint32_t FASTCALL mmio_read_byte(uint32_t addr) { return read_byte(addr); }
uint32_t FASTCALL mmio_read_half(uint32_t addr) { return read_half(addr); }
uint32_t FASTCALL mmio_read_word(uint32_t addr) { return read_word(addr); }
void FASTCALL mmio_write_byte(uint32_t addr, uint32_t value) { write_byte(addr, value); }
void FASTCALL mmio_write_half(uint32_t addr, uint32_t value) { write_half(addr, value); }
void FASTCALL mmio_write_word(uint32_t addr, uint32_t value) { write_word(addr, value); }

uint8_t bad_read_byte(uint32_t addr) { return (uint8_t)read_byte(addr); }
uint16_t bad_read_half(uint32_t addr) { return (uint16_t)read_half(addr); }
uint32_t bad_read_word(uint32_t addr) { return read_word(addr); }
void bad_write_byte(uint32_t addr, uint8_t value) { write_byte(addr, value); }
void bad_write_half(uint32_t addr, uint16_t value) { write_half(addr, value); }
void bad_write_word(uint32_t addr, uint32_t value) { write_word(addr, value); }

uint32_t FASTCALL read_byte(uint32_t addr) { return g_mem.read8(addr); }
uint32_t FASTCALL read_half(uint32_t addr) { return g_mem.read16(addr); }
uint32_t FASTCALL read_word(uint32_t addr) { return g_mem.read32(addr); }
void FASTCALL write_byte(uint32_t addr, uint32_t value) { g_mem.write8(addr, (uint8_t)value); }
void FASTCALL write_half(uint32_t addr, uint32_t value) { g_mem.write16(addr, (uint16_t)value); }
void FASTCALL write_word(uint32_t addr, uint32_t value) { g_mem.write32(addr, value); }
void * FASTCALL read_instruction(uint32_t addr) { return g_mem.isMapped(addr, 4) ? g_mem.ptr(addr, 4) : nullptr; }
void *try_ptr(uint32_t addr) { return g_mem.isMapped(addr, 1) ? g_mem.ptr(addr, 1) : nullptr; }

void cpu_int_check(void) {}
void cpu_reset(void) { std::memset(&arm, 0, sizeof(arm)); arm.cpsr_low28 = MODE_USR; }
bool cpu_resume(const emu_snapshot*) { return false; }
bool cpu_suspend(emu_snapshot*) { return false; }
void cpu_arm_loop(void) {}
void cpu_thumb_loop(void) {}
void fix_pc_for_fault(void) { arm.reg[15] -= (arm.cpsr_low28 & 0x20) ? 2 : 4; }
void prefetch_abort(uint32_t mva, uint8_t status) { throw std::runtime_error("prefetch abort"); }
void data_abort(uint32_t mva, uint8_t status) { throw std::runtime_error("data abort"); }
void undefined_instruction(void) { throw std::runtime_error("undefined ARM instruction"); }

uint32_t get_cpsr_flags(void) { return arm.cpsr_n << 31 | arm.cpsr_z << 30 | arm.cpsr_c << 29 | arm.cpsr_v << 28; }
void set_cpsr_flags(uint32_t flags) { arm.cpsr_n=(flags>>31)&1; arm.cpsr_z=(flags>>30)&1; arm.cpsr_c=(flags>>29)&1; arm.cpsr_v=(flags>>28)&1; }
uint32_t FASTCALL get_cpsr(void) { return get_cpsr_flags() | arm.cpsr_low28; }

static void save_banked(uint8_t mode) {
    if (mode == MODE_FIQ) std::copy(arm.reg + 8, arm.reg + 13, arm.r8_fiq);
    else std::copy(arm.reg + 8, arm.reg + 13, arm.r8_usr);
    switch (mode) {
        case MODE_USR: case MODE_SYS: std::copy(arm.reg + 13, arm.reg + 15, arm.r13_usr); break;
        case MODE_FIQ: std::copy(arm.reg + 13, arm.reg + 15, arm.r13_fiq); break;
        case MODE_IRQ: std::copy(arm.reg + 13, arm.reg + 15, arm.r13_irq); break;
        case MODE_SVC: std::copy(arm.reg + 13, arm.reg + 15, arm.r13_svc); break;
        case MODE_ABT: std::copy(arm.reg + 13, arm.reg + 15, arm.r13_abt); break;
        case MODE_UND: std::copy(arm.reg + 13, arm.reg + 15, arm.r13_und); break;
    }
}
static void load_banked(uint8_t mode) {
    if (mode == MODE_FIQ) std::copy(arm.r8_fiq, arm.r8_fiq + 5, arm.reg + 8);
    else std::copy(arm.r8_usr, arm.r8_usr + 5, arm.reg + 8);
    switch (mode) {
        case MODE_USR: case MODE_SYS: std::copy(arm.r13_usr, arm.r13_usr + 2, arm.reg + 13); break;
        case MODE_FIQ: std::copy(arm.r13_fiq, arm.r13_fiq + 2, arm.reg + 13); break;
        case MODE_IRQ: std::copy(arm.r13_irq, arm.r13_irq + 2, arm.reg + 13); break;
        case MODE_SVC: std::copy(arm.r13_svc, arm.r13_svc + 2, arm.reg + 13); break;
        case MODE_ABT: std::copy(arm.r13_abt, arm.r13_abt + 2, arm.reg + 13); break;
        case MODE_UND: std::copy(arm.r13_und, arm.r13_und + 2, arm.reg + 13); break;
    }
}
void set_cpsr_full(uint32_t cpsr) {
    uint8_t oldm = arm.cpsr_low28 & 0x1f, newm = cpsr & 0x1f;
    if (oldm != newm) { save_banked(oldm); load_banked(newm); }
    set_cpsr_flags(cpsr);
    arm.cpsr_low28 = cpsr & 0x090000ff;
}
void FASTCALL set_cpsr(uint32_t cpsr, uint32_t mask) {
    if (!(arm.cpsr_low28 & 0x0f)) mask &= ~0x010000ffu;
    set_cpsr_full((cpsr & mask) | (get_cpsr() & ~mask));
}
uint32_t *ptr_spsr(void) {
    switch (arm.cpsr_low28 & 0x1f) {
        case MODE_FIQ: return &arm.spsr_fiq;
        case MODE_IRQ: return &arm.spsr_irq;
        case MODE_SVC: return &arm.spsr_svc;
        case MODE_ABT: return &arm.spsr_abt;
        case MODE_UND: return &arm.spsr_und;
        default: throw std::runtime_error("SPSR unavailable in user/system mode");
    }
}
uint32_t FASTCALL get_spsr(void) { return *ptr_spsr(); }
void FASTCALL set_spsr(uint32_t cpsr, uint32_t mask) { *ptr_spsr() ^= (*ptr_spsr() ^ cpsr) & mask; }
void cpu_exception(int type) { throw std::runtime_error("ARM exception " + std::to_string(type)); }

uint32_t reg(uint8_t i) { if (i == 15) throw std::runtime_error("PC invalid in reg()"); return arm.reg[i]; }
uint32_t reg_pc(uint8_t i) { return i == 15 ? arm.reg[15] + 4 : arm.reg[i]; }
uint32_t reg_pc_mem(uint8_t i) { return i == 15 ? arm.reg[15] + 8 : arm.reg[i]; }
void set_reg(uint8_t i, uint32_t value) { if (i == 15) throw std::runtime_error("PC invalid in set_reg()"); arm.reg[i]=value; }
void set_reg_pc(uint8_t i, uint32_t value) { arm.reg[i]=value; }
void set_reg_bx(uint8_t i, uint32_t value) { arm.reg[i]=value; if (i == 15 && (value & 1)) { arm.cpsr_low28 |= 0x20; arm.reg[15] = value - 1; } else if (i == 15) arm.cpsr_low28 &= ~0x20u; }
void mmu_user_access(uint32_t, bool) {}
}

void do_cp15_instruction(Instruction) { throw std::runtime_error("CP15 instruction in user-mode game"); }
