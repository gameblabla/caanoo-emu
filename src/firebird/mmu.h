#ifndef CAANOO_FB_MMU_H
#define CAANOO_FB_MMU_H
#include <stdint.h>
#include <stdbool.h>
#include "cpu.h"
#ifdef __cplusplus
extern "C" {
#endif

#define AC_NUM_ENTRIES (((1ull << 32) >> 10) * 2)
typedef uint8_t *ac_entry;
extern ac_entry *addr_cache __asm__("addr_cache");

#define AC_SET_ENTRY_PTR(entry, va, ptr) \
        entry = (uint8_t *)(ptr) - (uintptr_t)(va);
#define AC_NOT_PTR 0x1
#define AC_INVALID 0x2
#define AC_FLAGS 0x3
#define AC_SET_ENTRY_INVALID(entry, va) \
        entry = (ac_entry)(AC_INVALID | AC_NOT_PTR);

void *addr_cache_miss(uint32_t addr, bool writing, fault_proc *fault) __asm__("addr_cache_miss");
void addr_cache_flush(void);
void mmu_user_access(uint32_t addr, bool writing);
void caanoo_addr_cache_init(void);
void caanoo_addr_cache_map(uint32_t base, uint32_t size, uint8_t *host_ptr);
void caanoo_addr_cache_unmap_all(void);

#ifdef __cplusplus
}
#endif
#endif
