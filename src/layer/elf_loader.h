#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include "memory.h"

namespace caanoo {

struct ImportSymbol {
    std::string name;
    uint32_t reloc_addr = 0;
    uint32_t type = 0;
};

struct ArmSymbol {
    std::string name;
    uint32_t value = 0;
    uint32_t size = 0;
    uint16_t shndx = 0;
    uint8_t info = 0;
};

class HostResolver {
public:
    virtual ~HostResolver() = default;
    virtual uint32_t resolveFunction(const std::string &name) = 0;
    virtual uint32_t resolveObject(const std::string &name, uint32_t size) = 0;
};

class ElfLoader {
public:
    bool loadExecutable(const std::string &path, Memory &mem);
    void relocate(Memory &mem, HostResolver &resolver);
    void listImports() const;

    uint32_t entry() const { return entry_; }
    uint32_t minVaddr() const { return min_vaddr_; }
    uint32_t maxVaddr() const { return max_vaddr_; }
    uint32_t findSymbolValue(const std::string &name) const;
    const std::vector<ImportSymbol> &imports() const { return imports_; }

private:
    std::vector<uint8_t> file_;
    std::vector<ArmSymbol> dynsyms_;
    std::vector<ArmSymbol> syms_;
    struct Rel { uint32_t offset, info; };
    std::vector<Rel> rels_;
    std::vector<Rel> pltrels_;
    std::vector<ImportSymbol> imports_;
    uint32_t entry_ = 0;
    uint32_t min_vaddr_ = 0xffffffffu;
    uint32_t max_vaddr_ = 0;
    std::string path_;

    void parseSections();
    const ArmSymbol &dynsym(uint32_t idx) const;
};

} // namespace caanoo
