#include "memory.h"
#include "mem.h"
#include "mmu.h"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <iomanip>
#include <sys/mman.h>
#include <unistd.h>

namespace caanoo {
Memory g_mem;

static uint32_t alignUp(uint32_t v, uint32_t a) { return (v + a - 1u) & ~(a - 1u); }
static size_t alignUpSize(size_t v, size_t a) { return (v + a - 1u) & ~(a - 1u); }

MemoryRegion::MemoryRegion(MemoryRegion&& other) noexcept {
    *this = std::move(other);
}

MemoryRegion& MemoryRegion::operator=(MemoryRegion&& other) noexcept {
    if (this == &other) return *this;
    if (bytes && allocation_size) munmap(bytes, allocation_size);
    base = other.base;
    size = other.size;
    prot = other.prot;
    name = std::move(other.name);
    bytes = other.bytes;
    allocation_size = other.allocation_size;
    other.bytes = nullptr;
    other.allocation_size = 0;
    other.base = other.size = other.prot = 0;
    return *this;
}

MemoryRegion::~MemoryRegion() {
    if (bytes && allocation_size) munmap(bytes, allocation_size);
}

MemoryRegion *Memory::find(uint32_t addr, uint32_t size) {
    for (auto &r : regions_) {
        uint32_t off = addr - r.base;
        if (off < r.size && size <= r.size - off) return &r;
    }
    return nullptr;
}

const MemoryRegion *Memory::find(uint32_t addr, uint32_t size) const {
    for (auto const &r : regions_) {
        uint32_t off = addr - r.base;
        if (off < r.size && size <= r.size - off) return &r;
    }
    return nullptr;
}

void Memory::map(uint32_t base, uint32_t size, uint32_t prot, std::string name) {
    size = alignUp(size, 0x1000);
    for (const auto &r : regions_) {
        uint32_t a0 = base, a1 = base + size;
        uint32_t b0 = r.base, b1 = r.base + r.size;
        if (a0 < b1 && b0 < a1) throw std::runtime_error("overlapping map: " + name + " over " + r.name);
    }

    MemoryRegion r;
    r.base = base;
    r.size = size;
    r.prot = prot;
    r.name = std::move(name);

    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    r.allocation_size = alignUpSize((size_t)MEM_MAXSIZE + size + 4096, page);
    r.bytes = (uint8_t*)mmap(nullptr, r.allocation_size, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS
#ifdef MAP_NORESERVE
                             | MAP_NORESERVE
#endif
                             , -1, 0);
    if (r.bytes == MAP_FAILED) {
        r.bytes = nullptr;
        throw std::runtime_error("mmap failed for ARM memory region: " + r.name);
    }

    regions_.push_back(std::move(r));
    std::sort(regions_.begin(), regions_.end(), [](auto const &a, auto const &b){ return a.base < b.base; });
    caanoo_addr_cache_map(base, size, find(base, 1)->bytes);
}

void Memory::reset() {
    // Destroying the regions munmaps each backing allocation (MemoryRegion dtor).
    regions_.clear();
    free_blocks_.clear();
    allocations_.clear();
    heap_base_ = 0x20000000u;
    heap_size_ = 64u * 1024u * 1024u;
    heap_top_ = 0;
    // The JIT address cache still holds pointers into the freed regions; invalidate
    // every entry so the next run repopulates it from fresh mappings.
    caanoo_addr_cache_unmap_all();
}

bool Memory::isMapped(uint32_t addr, uint32_t size) const { return find(addr, size) != nullptr; }

uint8_t *Memory::ptr(uint32_t addr, uint32_t size) {
    auto *r = find(addr, size);
    if (!r) throw std::runtime_error("unmapped ARM memory write/read at 0x" + std::to_string(addr));
    return r->bytes + (addr - r->base);
}

const uint8_t *Memory::ptr(uint32_t addr, uint32_t size) const {
    auto *r = find(addr, size);
    if (!r) throw std::runtime_error("unmapped ARM memory read at 0x" + std::to_string(addr));
    return r->bytes + (addr - r->base);
}

void Memory::syncJitAddrCache() const {
    for (const auto &r : regions_) caanoo_addr_cache_map(r.base, r.size, r.bytes);
}

uint8_t Memory::read8(uint32_t addr) const { return *ptr(addr, 1); }
uint16_t Memory::read16(uint32_t addr) const { const auto *p = ptr(addr & ~1u, 2); return uint16_t(p[0] | (p[1] << 8)); }
uint32_t Memory::read32(uint32_t addr) const { const auto *p = ptr(addr & ~3u, 4); return uint32_t(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24)); }
void Memory::write8(uint32_t addr, uint8_t v) { *ptr(addr, 1) = v; }
void Memory::write16(uint32_t addr, uint16_t v) { auto *p = ptr(addr & ~1u, 2); p[0] = v & 0xff; p[1] = v >> 8; }
void Memory::write32(uint32_t addr, uint32_t v) { auto *p = ptr(addr & ~3u, 4); p[0]=v&0xff; p[1]=(v>>8)&0xff; p[2]=(v>>16)&0xff; p[3]=(v>>24)&0xff; }
void Memory::writeBlock(uint32_t addr, const void *src, size_t n) { std::memcpy(ptr(addr, (uint32_t)n), src, n); }
void Memory::readBlock(uint32_t addr, void *dst, size_t n) const { std::memcpy(dst, ptr(addr, (uint32_t)n), n); }

std::string Memory::readCString(uint32_t addr, size_t limit) const {
    std::string out;
    for (size_t i = 0; i < limit; ++i) {
        char c = (char)read8(addr + (uint32_t)i);
        if (!c) return out;
        out.push_back(c);
    }
    throw std::runtime_error("unterminated ARM C string");
}

uint32_t Memory::writeCString(const std::string &s) {
    uint32_t p = alloc(s.size() + 1, 1, "cstring");
    writeBlock(p, s.data(), s.size());
    write8(p + (uint32_t)s.size(), 0);
    return p;
}

void Memory::setupHeap(uint32_t base, uint32_t size) {
    heap_base_ = base; heap_size_ = size; heap_top_ = base;
    free_blocks_.clear();
    allocations_.clear();
    if (!isMapped(base, size)) map(base, size, Read | Write, "heap");
}

static void coalesceFreeList(std::vector<std::pair<uint32_t,uint32_t>> &blocks) {
    std::sort(blocks.begin(), blocks.end(), [](auto const &a, auto const &b){ return a.first < b.first; });
    std::vector<std::pair<uint32_t,uint32_t>> out;
    for (auto b : blocks) {
        if (!b.second) continue;
        if (!out.empty() && out.back().first + out.back().second >= b.first) {
            uint32_t end = std::max(out.back().first + out.back().second, b.first + b.second);
            out.back().second = end - out.back().first;
        } else {
            out.push_back(b);
        }
    }
    blocks.swap(out);
}

uint32_t Memory::alloc(size_t size, size_t align, const std::string &tag) {
    (void)tag;
    if (!heap_top_) setupHeap(heap_base_, heap_size_);
    if (!size) size = 1;
    if (size > 0x7fffffffu) throw std::runtime_error("ARM heap allocation too large");
    uint32_t a = (uint32_t)std::max<size_t>(align ? align : 1, 8);
    uint32_t n = alignUp((uint32_t)size, 8);

    // Prefer fresh top-of-heap space while it is available.  Several Caanoo
    // games have benign use-after-free patterns that were hidden by the real
    // allocator's reuse timing and by this layer's former bump allocator.  We
    // still record frees, but only recycle those blocks once the top heap would
    // otherwise be exhausted.  That preserves the old compatibility behavior
    // during startup while preventing unbounded growth in long sessions.
    uint32_t p = alignUp(heap_top_, a);
    if (p >= heap_top_ && n <= heap_base_ + heap_size_ - p) {
        heap_top_ = p + n;
        allocations_[p] = n;
        return p;
    }

    for (size_t i = 0; i < free_blocks_.size(); ++i) {
        uint32_t start = free_blocks_[i].first;
        uint32_t block_size = free_blocks_[i].second;
        p = alignUp(start, a);
        uint32_t pad = p - start;
        if (pad <= block_size && n <= block_size - pad) {
            uint32_t end = start + block_size;
            uint32_t used_end = p + n;
            free_blocks_.erase(free_blocks_.begin() + (long)i);
            if (pad) free_blocks_.push_back({start, pad});
            if (used_end < end) free_blocks_.push_back({used_end, end - used_end});
            coalesceFreeList(free_blocks_);
            allocations_[p] = n;
            return p;
        }
    }

    throw std::runtime_error("ARM heap exhausted");
}

void Memory::freeBlock(uint32_t addr) {
    if (!addr) return;
    auto it = allocations_.find(addr);
    if (it == allocations_.end()) return;
    uint32_t n = it->second;
    allocations_.erase(it);
    if (!n) return;
    free_blocks_.push_back({addr, n});
    coalesceFreeList(free_blocks_);
}

size_t Memory::allocationSize(uint32_t addr) const {
    auto it = allocations_.find(addr);
    return it == allocations_.end() ? 0 : it->second;
}

uint32_t Memory::reallocBlock(uint32_t old_addr, size_t size, size_t align, const std::string &tag) {
    if (!old_addr) return alloc(size ? size : 1, align, tag);
    if (!size) { freeBlock(old_addr); return 0; }
    size_t old_size = allocationSize(old_addr);
    if (old_size >= size) return old_addr;
    uint32_t p = alloc(size, align, tag);
    if (old_size) std::memcpy(ptr(p, (uint32_t)std::min(old_size, size)), ptr(old_addr, (uint32_t)old_size), std::min(old_size, size));
    else std::memcpy(ptr(p, (uint32_t)std::min<size_t>(size, 1024 * 1024)), ptr(old_addr, 1), std::min<size_t>(size, 1024 * 1024));
    freeBlock(old_addr);
    return p;
}

uint32_t Memory::allocString(const std::string &s) { return writeCString(s); }

uint32_t Memory::addrFromPtr(const void *host_ptr) const {
    auto p = static_cast<const uint8_t*>(host_ptr);
    for (auto const &r : regions_) {
        if (p >= r.bytes && p < r.bytes + r.size) return r.base + (uint32_t)(p - r.bytes);
    }
    throw std::runtime_error("host pointer is not inside mapped ARM memory");
}

void Memory::dumpMap() const {
    for (auto const &r : regions_) {
        std::cerr << std::hex << std::setfill('0') << "0x" << std::setw(8) << r.base
                  << "-0x" << std::setw(8) << (r.base + r.size)
                  << " " << r.name << " host=" << (void*)r.bytes << std::dec << "\n";
    }
}

} // namespace caanoo
