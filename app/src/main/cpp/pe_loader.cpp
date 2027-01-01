#include "pe_loader.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace wince {
namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

uint16_t u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

struct SecInfo {
    uint32_t vaddr, vsize, roff, rsize;
};

size_t rva_to_off(const std::vector<SecInfo>& secs, uint32_t rva) {
    for (const auto& s : secs) {
        if (rva >= s.vaddr && rva < s.vaddr + std::max(s.vsize, s.rsize)) {
            return s.roff + (rva - s.vaddr);
        }
    }
    return static_cast<size_t>(-1);
}

std::string read_cstr(const uint8_t* data, size_t size, size_t off) {
    if (off >= size) return "";
    size_t end = off;
    while (end < size && data[end] != 0) ++end;
    return std::string(reinterpret_cast<const char*>(data + off), end - off);
}

}  // namespace

LoadedModule MultiModuleLoader::load_pe32(const std::string& name, const uint8_t* data, size_t size,
                                          uint32_t force_base, ArmCpu& cpu, const HleRuntime&) {
    LoadedModule mod;
    mod.name = to_lower(name);

    if (size < 0x40 || data[0] != 'M' || data[1] != 'Z') {
        mod.error = "MZ 헤더 없음";
        return mod;
    }
    const uint32_t pe_off = u32(data + 0x3C);
    if (static_cast<size_t>(pe_off) + 24 > size || std::memcmp(data + pe_off, "PE\0\0", 4) != 0) {
        mod.error = "PE 시그니처 없음";
        return mod;
    }

    const uint8_t* coff = data + pe_off + 4;
    mod.machine = u16(coff);
    const uint16_t num_sec = u16(coff + 2);
    const uint16_t opt_size = u16(coff + 16);
    const uint8_t* opt = coff + 20;
    if (u16(opt) != 0x010B) {
        mod.error = "PE32(0x010B) 아님";
        return mod;
    }

    mod.entry_rva = u32(opt + 16);
    mod.preferred_base = u32(opt + 28);
    mod.loaded_base = force_base ? force_base : mod.preferred_base;
    mod.size_of_image = u32(opt + 56);
    mod.subsystem = u16(opt + 68);

    cpu.map_region(mod.loaded_base, std::max<uint32_t>(mod.size_of_image, 0x10000));

    std::vector<SecInfo> secs;
    const uint8_t* sh = opt + opt_size;
    for (uint16_t i = 0; i < num_sec; ++i) {
        SecInfo s{u32(sh + i*40 + 12), u32(sh + i*40 + 8), u32(sh + i*40 + 20), u32(sh + i*40 + 16)};
        secs.push_back(s);
        if (s.roff < size && s.vaddr < mod.size_of_image) {
            const size_t n = std::min<size_t>({s.rsize, size - s.roff, mod.size_of_image - s.vaddr});
            cpu.write_bytes(mod.loaded_base + s.vaddr, data + s.roff, n);
        }
    }

    // Apply .reloc if relocated
    const int32_t delta = static_cast<int32_t>(mod.loaded_base) - static_cast<int32_t>(mod.preferred_base);
    const uint32_t reloc_rva = u32(opt + 96 + 5 * 8);
    const uint32_t reloc_size = u32(opt + 96 + 5 * 8 + 4);
    if (delta != 0 && reloc_rva != 0 && reloc_size != 0) {
        size_t roff = rva_to_off(secs, reloc_rva);
        size_t consumed = 0;
        while (roff != static_cast<size_t>(-1) && consumed + 8 <= reloc_size && roff + consumed + 8 <= size) {
            const uint32_t page_rva = u32(data + roff + consumed);
            const uint32_t block_size = u32(data + roff + consumed + 4);
            if (block_size < 8) break;
            const size_t count = (block_size - 8) / 2;
            for (size_t k = 0; k < count; ++k) {
                const uint16_t ent = u16(data + roff + consumed + 8 + k * 2);
                const uint16_t type = ent >> 12;
                const uint16_t off12 = ent & 0x0FFFu;
                if (type == 3) { // IMAGE_REL_BASED_HIGHLOW
                    const uint32_t patch_addr = mod.loaded_base + page_rva + off12;
                    cpu.write32(patch_addr, static_cast<uint32_t>(static_cast<int32_t>(cpu.read32(patch_addr)) + delta));
                    ++mod.relocations_applied;
                }
            }
            consumed += block_size;
        }
    }

    // Parse Export Table (dir 0)
    const uint32_t exp_rva = u32(opt + 96);
    if (exp_rva != 0) {
        const size_t eoff = rva_to_off(secs, exp_rva);
        if (eoff != static_cast<size_t>(-1) && eoff + 40 <= size) {
            const uint32_t base_ord = u32(data + eoff + 16);
            const uint32_t num_funcs = u32(data + eoff + 20);
            const uint32_t num_names = u32(data + eoff + 24);
            const size_t af_off = rva_to_off(secs, u32(data + eoff + 28));
            const size_t an_off = rva_to_off(secs, u32(data + eoff + 32));
            const size_t ao_off = rva_to_off(secs, u32(data + eoff + 36));
            for (uint32_t i = 0; i < num_funcs; ++i) {
                if (af_off + i * 4 + 4 > size) break;
                const uint32_t frva = u32(data + af_off + i * 4);
                if (frva != 0) {
                    mod.exports_by_ordinal[static_cast<uint16_t>(base_ord + i)] = mod.loaded_base + frva;
                }
            }
            for (uint32_t i = 0; i < num_names; ++i) {
                if (an_off + i * 4 + 4 > size || ao_off + i * 2 + 2 > size) break;
                const size_t n_off = rva_to_off(secs, u32(data + an_off + i * 4));
                const uint16_t oidx = u16(data + ao_off + i * 2);
                const uint32_t frva = u32(data + af_off + oidx * 4);
                if (n_off != static_cast<size_t>(-1) && frva != 0) {
                    mod.exports_by_name[read_cstr(data, size, n_off)] = mod.loaded_base + frva;
                }
            }
        }
    }

    mod.valid = true;
    modules_[mod.name] = mod;
    return mod;
}

bool MultiModuleLoader::bind_imports(LoadedModule& target, const uint8_t* data, size_t size,
                                     ArmCpu& cpu, const HleRuntime& hle) {
    const uint32_t pe_off = u32(data + 0x3C);
    const uint8_t* coff = data + pe_off + 4;
    const uint16_t num_sec = u16(coff + 2);
    const uint16_t opt_size = u16(coff + 16);
    const uint8_t* opt = coff + 20;

    std::vector<SecInfo> secs;
    const uint8_t* sh = opt + opt_size;
    for (uint16_t i = 0; i < num_sec; ++i) {
        secs.push_back({u32(sh + i*40 + 12), u32(sh + i*40 + 8), u32(sh + i*40 + 20), u32(sh + i*40 + 16)});
    }

    const uint32_t imp_rva = u32(opt + 96 + 8);
    if (imp_rva == 0) return true;
    const size_t imp_off = rva_to_off(secs, imp_rva);
    if (imp_off == static_cast<size_t>(-1)) return false;

    for (size_t idx = 0; imp_off + (idx + 1) * 20 <= size; ++idx) {
        const uint32_t oft = u32(data + imp_off + idx * 20);
        const uint32_t name_rva = u32(data + imp_off + idx * 20 + 12);
        const uint32_t ft = u32(data + imp_off + idx * 20 + 16);
        if (oft == 0 && name_rva == 0 && ft == 0) break;

        const std::string dll_name = to_lower(read_cstr(data, size, rva_to_off(secs, name_rva)));
        const auto it = modules_.find(dll_name);
        const size_t toff = rva_to_off(secs, oft ? oft : ft);
        if (toff == static_cast<size_t>(-1)) continue;

        for (size_t t = 0; toff + (t + 1) * 4 <= size; ++t) {
            const uint32_t ent = u32(data + toff + t * 4);
            if (ent == 0) break;
            const bool by_ord = (ent & 0x80000000u) != 0;
            const uint16_t ord = static_cast<uint16_t>(ent & 0xFFFFu);
            const std::string fn_name = by_ord ? "" : read_cstr(data, size, rva_to_off(secs, ent) + 2);

            uint32_t resolved = 0;
            if (it != modules_.end()) {
                if (by_ord) {
                    auto eit = it->second.exports_by_ordinal.find(ord);
                    if (eit != it->second.exports_by_ordinal.end()) resolved = eit->second;
                } else {
                    auto eit = it->second.exports_by_name.find(fn_name);
                    if (eit != it->second.exports_by_name.end()) resolved = eit->second;
                }
                if (resolved != 0) ++target.imports_bound_dll;
            }
            if (resolved == 0) {
                resolved = hle.lookup_trampoline(dll_name, by_ord, ord, fn_name);
                ++target.imports_bound_hle;
            }
            cpu.write32(target.loaded_base + ft + static_cast<uint32_t>(t) * 4, resolved);
        }
    }
    return true;
}

}  // namespace wince
