#define _GNU_SOURCE
#include <sys/mman.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "os.h"

FILE *fopen_utf8(const char *filename, const char *mode) { return fopen(filename, mode); }
void *os_reserve(size_t size) {
    void *p = mmap(0, size, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANON, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
void *os_alloc_executable(size_t size) {
    void *p = mmap(0, size, PROT_READ|PROT_WRITE|PROT_EXEC, MAP_PRIVATE|MAP_ANON, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
void os_free(void *ptr, size_t size) { if (ptr) munmap(ptr, size); }
void *os_map_cow(const char *filename, size_t size) { (void)filename; (void)size; return NULL; }
void os_unmap_cow(void *addr, size_t size) { if (addr) munmap(addr, size); }
void addr_cache_init(void) {}
void addr_cache_deinit(void) {}
