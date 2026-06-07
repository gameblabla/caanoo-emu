#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <unordered_map>
#include <stdexcept>

namespace caanoo {

struct MemoryRegion {
    uint32_t base = 0;
    uint32_t size = 0;
    uint32_t prot = 0;
    std::string name;
    uint8_t *bytes = nullptr;
    size_t allocation_size = 0;

    MemoryRegion() = default;
    MemoryRegion(const MemoryRegion&) = delete;
    MemoryRegion& operator=(const MemoryRegion&) = delete;
    MemoryRegion(MemoryRegion&& other) noexcept;
    MemoryRegion& operator=(MemoryRegion&& other) noexcept;
    ~MemoryRegion();
};

class Memory {
public:
    enum Prot : uint32_t { Read = 1, Write = 2, Exec = 4 };

    void map(uint32_t base, uint32_t size, uint32_t prot, std::string name);
    // Release every mapped region and reset the heap allocator to its initial
    // state.  Used between in-process game launches (the Qt front end runs the
    // emulator repeatedly in one process) so a relaunch starts from a clean map
    // instead of colliding with the previous run's still-mapped ELF segments.
    void reset();
    bool isMapped(uint32_t addr, uint32_t size = 1) const;
    uint8_t *ptr(uint32_t addr, uint32_t size = 1);
    const uint8_t *ptr(uint32_t addr, uint32_t size = 1) const;
    void syncJitAddrCache() const;

    uint8_t read8(uint32_t addr) const;
    uint16_t read16(uint32_t addr) const;
    uint32_t read32(uint32_t addr) const;
    void write8(uint32_t addr, uint8_t v);
    void write16(uint32_t addr, uint16_t v);
    void write32(uint32_t addr, uint32_t v);
    void writeBlock(uint32_t addr, const void *src, size_t n);
    void readBlock(uint32_t addr, void *dst, size_t n) const;
    uint32_t writeCString(const std::string &s);
    std::string readCString(uint32_t addr, size_t limit = 1 << 20) const;

    uint32_t alloc(size_t size, size_t align = 8, const std::string &tag = "heap");
    void freeBlock(uint32_t addr);
    uint32_t reallocBlock(uint32_t old_addr, size_t size, size_t align = 8, const std::string &tag = "realloc");
    size_t allocationSize(uint32_t addr) const;
    uint32_t allocString(const std::string &s);
    uint32_t heapBase() const { return heap_base_; }
    uint32_t heapTop() const { return heap_top_; }
    void setupHeap(uint32_t base, uint32_t size);

    uint32_t addrFromPtr(const void *host_ptr) const;
    void dumpMap() const;

private:
    MemoryRegion *find(uint32_t addr, uint32_t size);
    const MemoryRegion *find(uint32_t addr, uint32_t size) const;
    std::vector<MemoryRegion> regions_;
    uint32_t heap_base_ = 0x20000000u;
    uint32_t heap_size_ = 64u * 1024u * 1024u;
    uint32_t heap_top_ = 0;
    std::vector<std::pair<uint32_t,uint32_t>> free_blocks_;
    std::unordered_map<uint32_t,uint32_t> allocations_;
};

extern Memory g_mem;

} // namespace caanoo
