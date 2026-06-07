#include "elf_loader.h"
#include <elf.h>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <set>
#include <cstring>
#include <stdexcept>
#include <algorithm>

namespace caanoo {

static uint32_t rd32(const void *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }

template <class T>
static const T *at(const std::vector<uint8_t> &buf, size_t off, size_t n = 1) {
    if (off > buf.size() || n > (buf.size() - off) / sizeof(T)) throw std::runtime_error("ELF parse out of range");
    return reinterpret_cast<const T *>(buf.data() + off);
}

bool ElfLoader::loadExecutable(const std::string &path, Memory &mem) {
    path_ = path;
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open ELF: " + path);
    file_.assign(std::istreambuf_iterator<char>(f), {});
    if (file_.size() < sizeof(Elf32_Ehdr)) throw std::runtime_error("file too small");
    const auto *eh = at<Elf32_Ehdr>(file_, 0);
    if (std::memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS32 || eh->e_ident[EI_DATA] != ELFDATA2LSB || eh->e_machine != EM_ARM)
        throw std::runtime_error("not a little-endian ELF32 ARM file");
    if (eh->e_type != ET_EXEC) throw std::runtime_error("only ET_EXEC is implemented in this initial runner");
    entry_ = eh->e_entry;

    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        const auto *ph = at<Elf32_Phdr>(file_, eh->e_phoff + i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD) continue;
        uint32_t base = ph->p_vaddr & ~0xfffu;
        uint32_t pad = ph->p_vaddr - base;
        uint32_t size = (ph->p_memsz + pad + 0xfffu) & ~0xfffu;
        uint32_t prot = Memory::Read;
        if (ph->p_flags & PF_W) prot |= Memory::Write;
        if (ph->p_flags & PF_X) prot |= Memory::Exec;
        mem.map(base, size, prot, "ELF PT_LOAD " + path);
        if (ph->p_filesz) mem.writeBlock(ph->p_vaddr, file_.data() + ph->p_offset, ph->p_filesz);
        min_vaddr_ = std::min(min_vaddr_, base);
        max_vaddr_ = std::max(max_vaddr_, base + size);
    }
    if (min_vaddr_ == 0xffffffffu) throw std::runtime_error("ELF has no PT_LOAD segments");
    parseSections();
    return true;
}

void ElfLoader::parseSections() {
    const auto *eh = at<Elf32_Ehdr>(file_, 0);
    if (!eh->e_shoff || !eh->e_shnum) return;
    const auto *shstr = at<Elf32_Shdr>(file_, eh->e_shoff + eh->e_shstrndx * eh->e_shentsize);
    const char *shstrtab = reinterpret_cast<const char *>(at<uint8_t>(file_, shstr->sh_offset, shstr->sh_size));

    auto secName = [&](const Elf32_Shdr *sh)->std::string {
        if (sh->sh_name >= shstr->sh_size) return {};
        return std::string(shstrtab + sh->sh_name);
    };

    const Elf32_Shdr *dynsymSec = nullptr, *dynstrSec = nullptr, *symtabSec = nullptr, *strtabSec = nullptr;
    std::vector<const Elf32_Shdr*> relSecs;
    for (uint16_t i = 0; i < eh->e_shnum; ++i) {
        const auto *sh = at<Elf32_Shdr>(file_, eh->e_shoff + i * eh->e_shentsize);
        std::string n = secName(sh);
        if (n == ".dynsym") dynsymSec = sh;
        else if (n == ".dynstr") dynstrSec = sh;
        else if (n == ".symtab") symtabSec = sh;
        else if (n == ".strtab") strtabSec = sh;
        else if (sh->sh_type == SHT_REL) relSecs.push_back(sh);
    }

    auto readSymbols = [&](const Elf32_Shdr *symSec, const Elf32_Shdr *strSec, std::vector<ArmSymbol> &out) {
        if (!symSec || !strSec) return;
        const char *strs = reinterpret_cast<const char *>(at<uint8_t>(file_, strSec->sh_offset, strSec->sh_size));
        size_t count = symSec->sh_size / sizeof(Elf32_Sym);
        out.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const auto *s = at<Elf32_Sym>(file_, symSec->sh_offset + i * sizeof(Elf32_Sym));
            ArmSymbol as;
            if (s->st_name < strSec->sh_size) as.name = std::string(strs + s->st_name);
            as.value = s->st_value; as.size = s->st_size; as.shndx = s->st_shndx; as.info = s->st_info;
            out.push_back(std::move(as));
        }
    };
    readSymbols(dynsymSec, dynstrSec, dynsyms_);
    readSymbols(symtabSec, strtabSec, syms_);

    for (auto *sh : relSecs) {
        size_t count = sh->sh_size / sizeof(Elf32_Rel);
        std::string n = secName(sh);
        auto &dst = (n == ".rel.plt") ? pltrels_ : rels_;
        for (size_t i = 0; i < count; ++i) {
            const auto *r = at<Elf32_Rel>(file_, sh->sh_offset + i * sizeof(Elf32_Rel));
            dst.push_back({r->r_offset, r->r_info});
        }
    }

    std::set<std::string> seen;
    auto collect = [&](const std::vector<Rel> &rels) {
        for (auto &r : rels) {
            uint32_t type = ELF32_R_TYPE(r.info);
            uint32_t si = ELF32_R_SYM(r.info);
            if (si >= dynsyms_.size()) continue;
            const auto &s = dynsyms_[si];
            if (s.shndx == SHN_UNDEF && !s.name.empty() && seen.insert(s.name).second)
                imports_.push_back({s.name, r.offset, type});
        }
    };
    collect(rels_); collect(pltrels_);
}

const ArmSymbol &ElfLoader::dynsym(uint32_t idx) const {
    static ArmSymbol empty;
    if (idx >= dynsyms_.size()) return empty;
    return dynsyms_[idx];
}

uint32_t ElfLoader::findSymbolValue(const std::string &name) const {
    for (auto const &s : syms_) if (s.name == name && s.value) return s.value;
    for (auto const &s : dynsyms_) if (s.name == name && s.value && s.shndx != SHN_UNDEF) return s.value;
    return 0;
}

void ElfLoader::relocate(Memory &mem, HostResolver &resolver) {
    auto apply = [&](const std::vector<Rel> &rels) {
        for (auto &r : rels) {
            uint32_t type = ELF32_R_TYPE(r.info);
            uint32_t si = ELF32_R_SYM(r.info);
            const auto &s = dynsym(si);
            uint32_t A = 0;
            if (type != R_ARM_JUMP_SLOT && mem.isMapped(r.offset, 4)) A = mem.read32(r.offset);
            uint32_t S = 0;
            if (!s.name.empty()) {
                if (s.shndx != SHN_UNDEF && s.value) S = s.value;
                else if (type == R_ARM_COPY) S = resolver.resolveObject(s.name, s.size);
                else if (type == R_ARM_GLOB_DAT || type == R_ARM_ABS32) S = resolver.resolveObject(s.name, s.size);
                else S = resolver.resolveFunction(s.name);
            }
            switch (type) {
                case R_ARM_NONE: break;
                case R_ARM_ABS32: mem.write32(r.offset, S + A); break;
                case R_ARM_RELATIVE: mem.write32(r.offset, A); break; // ET_EXEC base is zero.
                case R_ARM_GLOB_DAT: mem.write32(r.offset, S); break;
                case R_ARM_JUMP_SLOT: mem.write32(r.offset, S); break;
                case R_ARM_COPY:
                    // COPY relocations require external DSO object bytes. For the initial runner,
                    // reserve/fill placeholders in resolver and leave the destination initialized.
                    (void)S;
                    break;
                default:
                    std::cerr << "warning: unsupported ARM relocation type " << type << " at 0x" << std::hex << r.offset << std::dec << " symbol " << s.name << "\n";
                    break;
            }
        }
    };
    apply(rels_); apply(pltrels_);
}

void ElfLoader::listImports() const {
    for (auto const &i : imports_) std::cout << i.name << "\n";
}

} // namespace caanoo
