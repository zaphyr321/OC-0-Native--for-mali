#include "elf_relocator.hpp"

#include <cstring>
#include <dlfcn.h>

#include <android/log.h>

namespace octopath0::loader {
namespace {

constexpr const char* kLogTag = "Octopath0Reloc";
static uintptr_t g_logged_stubs[512]{};
static size_t g_logged_stub_cnt = 0;
extern "C" uint64_t octopath0_unresolved_stub() {
    uintptr_t lr = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    bool seen = false;
    for (size_t i = 0; i < g_logged_stub_cnt; ++i) if (g_logged_stubs[i] == lr) { seen = true; break; }
    if (!seen && g_logged_stub_cnt < 512) {
        g_logged_stubs[g_logged_stub_cnt++] = lr;
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "[stub] Panggilan simbol unresolved dari lr=0x%llx", (unsigned long long)lr);
    }
    return 0;
}

// Konstanta tag Elf64_Dyn
constexpr int64_t kDtNull        = 0;
constexpr int64_t kDtStrTab      = 5;
constexpr int64_t kDtSymTab      = 6;
constexpr int64_t kDtRela        = 7;
constexpr int64_t kDtRelaSz      = 8;
constexpr int64_t kDtRelaEnt     = 9;
constexpr int64_t kDtPltRelSz    = 2;
constexpr int64_t kDtJmpRel      = 23;
constexpr int64_t kDtInitArray   = 25;
constexpr int64_t kDtInitArraySz = 27;

// Konstanta relokasi AArch64
constexpr uint32_t kRAarch64Abs64    = 257u;
constexpr uint32_t kRAarch64Prel32   = 261u;
constexpr uint32_t kRAarch64GlobDat  = 1025u;
constexpr uint32_t kRAarch64JumpSlot = 1026u;
constexpr uint32_t kRAarch64Relative = 1027u;

struct Elf64Dyn {
    int64_t  d_tag;
    uint64_t d_val;
};

struct Elf64Rela {
    uint64_t r_offset;
    uint64_t r_info;
    int64_t  r_addend;
};

struct Elf64Sym {
    uint32_t st_name;
    uint8_t  st_info;
    uint8_t  st_other;
    uint16_t st_shndx;
    uint64_t st_value;
    uint64_t st_size;
};

struct Mod0Header {
    uint32_t magic;
    int32_t  dynamic_offset;
    int32_t  bss_start_offset;
    int32_t  bss_end_offset;
    int32_t  eh_frame_hdr_start_offset;
    int32_t  eh_frame_hdr_end_offset;
    int32_t  runtime_module_offset;
};

inline bool range_valid(uintptr_t base, size_t total, uintptr_t addr, size_t len) noexcept {
    return addr >= base && (addr - base) <= total && len <= (total - (addr - base));
}

uintptr_t find_mod0(uintptr_t module_base, size_t module_size) noexcept {
    if (module_size < 0x20u) {
        return 0u;
    }
    uint32_t off = 0u;
    std::memcpy(&off, reinterpret_cast<const void*>(module_base + 4u), sizeof(off));
    const uintptr_t addr = module_base + off;
    if (range_valid(module_base, module_size, addr, sizeof(Mod0Header))) {
        if (std::memcmp(reinterpret_cast<const void*>(addr), "MOD0", 4u) == 0) {
            return addr;
        }
    }
    return 0u;
}

struct DynamicInfo {
    const Elf64Sym*  symtab        = nullptr;
    const char*      strtab        = nullptr;
    const Elf64Rela* rela          = nullptr;
    size_t           rela_count    = 0u;
    const Elf64Rela* jmprel        = nullptr;
    size_t           jmprel_count  = 0u;
    uintptr_t        init_array    = 0u;
    size_t           init_array_sz = 0u;
    bool             ok            = false;
};

DynamicInfo parse_dynamic_table(uintptr_t module_base, size_t module_size, uintptr_t mod0_addr) noexcept {
    DynamicInfo info{};
    if (mod0_addr == 0u || !range_valid(module_base, module_size, mod0_addr, sizeof(Mod0Header))) {
        return info;
    }

    const auto* mod0 = reinterpret_cast<const Mod0Header*>(mod0_addr);
    const uintptr_t dyn_addr = mod0_addr + static_cast<intptr_t>(mod0->dynamic_offset);
    if (!range_valid(module_base, module_size, dyn_addr, sizeof(Elf64Dyn))) {
        return info;
    }

    uintptr_t symtab_off = 0u, strtab_off = 0u;
    uintptr_t rela_off = 0u, jmprel_off = 0u;
    size_t rela_sz = 0u, rela_ent = sizeof(Elf64Rela), jmprel_sz = 0u;

    const auto* dyn = reinterpret_cast<const Elf64Dyn*>(dyn_addr);
    for (size_t i = 0; i < 1024u; ++i) {
        if (!range_valid(module_base, module_size,
                         reinterpret_cast<uintptr_t>(dyn + i), sizeof(Elf64Dyn))) {
            break;
        }
        const int64_t tag = dyn[i].d_tag;
        if (tag == kDtNull) {
            break;
        }
        switch (tag) {
            case kDtSymTab:      symtab_off         = dyn[i].d_val; break;
            case kDtStrTab:      strtab_off         = dyn[i].d_val; break;
            case kDtRela:        rela_off           = dyn[i].d_val; break;
            case kDtRelaSz:      rela_sz            = dyn[i].d_val; break;
            case kDtRelaEnt:     rela_ent           = (dyn[i].d_val > 0u) ? dyn[i].d_val : sizeof(Elf64Rela); break;
            case kDtJmpRel:      jmprel_off         = dyn[i].d_val; break;
            case kDtPltRelSz:    jmprel_sz          = dyn[i].d_val; break;
            case kDtInitArray:   info.init_array    = module_base + dyn[i].d_val; break;
            case kDtInitArraySz: info.init_array_sz = dyn[i].d_val; break;
            default: break;
        }
    }

    if (symtab_off != 0u && range_valid(module_base, module_size, module_base + symtab_off, sizeof(Elf64Sym))) {
        info.symtab = reinterpret_cast<const Elf64Sym*>(module_base + symtab_off);
    }
    if (strtab_off != 0u && range_valid(module_base, module_size, module_base + strtab_off, 1u)) {
        info.strtab = reinterpret_cast<const char*>(module_base + strtab_off);
    }
    if (rela_off != 0u && rela_sz > 0u && rela_ent == sizeof(Elf64Rela) &&
        range_valid(module_base, module_size, module_base + rela_off, rela_sz)) {
        info.rela       = reinterpret_cast<const Elf64Rela*>(module_base + rela_off);
        info.rela_count = rela_sz / sizeof(Elf64Rela);
    }
    if (jmprel_off != 0u && jmprel_sz > 0u &&
        range_valid(module_base, module_size, module_base + jmprel_off, jmprel_sz)) {
        info.jmprel       = reinterpret_cast<const Elf64Rela*>(module_base + jmprel_off);
        info.jmprel_count = jmprel_sz / sizeof(Elf64Rela);
    }
    info.ok = true;
    return info;
}

uintptr_t resolve_symbol(
    const DynamicInfo&      dyn,
    uintptr_t               module_base,
    uint32_t                sym_idx,
    const SymbolResolverFn& resolver
) {
    if (sym_idx == 0u || dyn.symtab == nullptr || dyn.strtab == nullptr) {
        return 0u;
    }
    const Elf64Sym& sym = dyn.symtab[sym_idx];
    if (sym.st_shndx != 0u) {
        return module_base + sym.st_value;
    }

    const char* name = dyn.strtab + sym.st_name;
    if (name == nullptr || name[0] == '\0') {
        return 0u;
    }

    if (resolver) {
        const uintptr_t resolved = resolver(name);
        if (resolved != 0u) {
            return resolved;
        }
    }

    // Fallback lookup ke simbol yang diekspor libnnsdk.so / libc.so
    void* host_sym = dlsym(RTLD_DEFAULT, name); if (host_sym) return reinterpret_cast<uintptr_t>(host_sym); __android_log_print(ANDROID_LOG_WARN, kLogTag, "[unresolved] %s", name); return reinterpret_cast<uintptr_t>(&octopath0_unresolved_stub);
}

void process_rela_table(
    const Elf64Rela*        table,
    size_t                  count,
    const DynamicInfo&      dyn,
    uintptr_t               module_base,
    size_t                  module_size,
    const SymbolResolverFn& resolver,
    RelocationReport&       report
) {
    if (table == nullptr || count == 0u) {
        return;
    }

    for (size_t i = 0; i < count; ++i) {
        const Elf64Rela& rel = table[i];
        const uint32_t type = static_cast<uint32_t>(rel.r_info & 0xFFFFFFFFULL);
        const uint32_t sym_idx = static_cast<uint32_t>(rel.r_info >> 32);
        const uintptr_t target_addr = module_base + rel.r_offset;

        if (!range_valid(module_base, module_size, target_addr, sizeof(uint64_t))) {
            continue;
        }

        auto* slot64 = reinterpret_cast<uint64_t*>(target_addr);

        switch (type) {
            case kRAarch64Relative:
                *slot64 = static_cast<uint64_t>(static_cast<intptr_t>(module_base) + rel.r_addend);
                ++report.relative_applied;
                break;

            case kRAarch64Abs64: {
                const uintptr_t sym_val = resolve_symbol(dyn, module_base, sym_idx, resolver);
                if (sym_val != 0u) {
                    *slot64 = static_cast<uint64_t>(static_cast<intptr_t>(sym_val) + rel.r_addend);
                    ++report.abs64_applied;
                } else {
                    ++report.unresolved_syms;
                }
                break;
            }

            case kRAarch64GlobDat:
            case kRAarch64JumpSlot: {
                const uintptr_t sym_val = resolve_symbol(dyn, module_base, sym_idx, resolver);
                if (sym_val != 0u) {
                    *slot64 = static_cast<uint64_t>(static_cast<intptr_t>(sym_val) + rel.r_addend);
                    if (type == kRAarch64GlobDat) {
                        ++report.glob_dat_applied;
                    } else {
                        ++report.jump_slot_applied;
                    }
                } else {
                    ++report.unresolved_syms;
                }
                break;
            }

            case kRAarch64Prel32: {
                const uintptr_t sym_val = resolve_symbol(dyn, module_base, sym_idx, resolver);
                if (sym_val != 0u) {
                    const int64_t delta = static_cast<int64_t>(sym_val) + rel.r_addend
                                        - static_cast<int64_t>(target_addr);
                    *reinterpret_cast<int32_t*>(target_addr) = static_cast<int32_t>(delta);
                    ++report.prel32_applied;
                } else {
                    ++report.unresolved_syms;
                }
                break;
            }

            default:
                break;
        }
    }
}

} // namespace

RelocationReport apply_elf_relocations_ex(
    uintptr_t               module_base,
    size_t                  module_size,
    uintptr_t               mod0_address,
    const SymbolResolverFn& resolver
) {
    RelocationReport report{};
    if (module_base == 0u || module_size == 0u) {
        return report;
    }

    const uintptr_t mod0 = (mod0_address != 0u) ? mod0_address : find_mod0(module_base, module_size);
    if (mod0 == 0u) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "MOD0 header tidak ditemukan; melewati relokasi ELF.");
        return report;
    }

    const DynamicInfo dyn = parse_dynamic_table(module_base, module_size, mod0);
    if (!dyn.ok) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Gagal mem-parsing tabel .dynamic.");
        return report;
    }

    process_rela_table(dyn.rela, dyn.rela_count, dyn, module_base, module_size, resolver, report);
    process_rela_table(dyn.jmprel, dyn.jmprel_count, dyn, module_base, module_size, resolver, report);

    report.init_array_count = dyn.init_array_sz / sizeof(uint64_t);
    report.ok = true;

    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "Relokasi selesai: RELATIVE=%zu, ABS64=%zu, GLOB_DAT=%zu, JUMP_SLOT=%zu, PREL32=%zu, unresolved=%zu",
        report.relative_applied,
        report.abs64_applied,
        report.glob_dat_applied,
        report.jump_slot_applied,
        report.prel32_applied,
        report.unresolved_syms
    );
    return report;
}

bool apply_elf_relocations(uintptr_t module_base, size_t module_size) {
    return apply_elf_relocations_ex(module_base, module_size, 0u, {}).ok;
}

size_t run_module_init_array(uintptr_t module_base, size_t module_size, uintptr_t mod0_address) {
    if (module_base == 0u || module_size == 0u) {
        return 0u;
    }
    const uintptr_t mod0 = (mod0_address != 0u) ? mod0_address : find_mod0(module_base, module_size);
    const DynamicInfo dyn = parse_dynamic_table(module_base, module_size, mod0);
    if (!dyn.ok || dyn.init_array == 0u || dyn.init_array_sz == 0u) {
        return 0u;
    }

    const size_t count = dyn.init_array_sz / sizeof(uintptr_t);
    size_t executed = 0u;
    using InitFn = void (*)();

    for (size_t i = 0; i < count; ++i) {
        const uintptr_t slot_addr = dyn.init_array + (i * sizeof(uintptr_t));
        if (!range_valid(module_base, module_size, slot_addr, sizeof(uintptr_t))) {
            break;
        }
        const uintptr_t fn_addr = *reinterpret_cast<const uintptr_t*>(slot_addr);
        if (fn_addr == 0u || fn_addr == ~uintptr_t{0}) {
            continue;
        }
        reinterpret_cast<InitFn>(fn_addr)();
        ++executed;
    }

    __android_log_print(ANDROID_LOG_INFO, kLogTag, "DT_INIT_ARRAY dieksekusi: %zu konstruktor.", executed);
    return executed;
}

uintptr_t find_exported_symbol(uintptr_t module_base, size_t module_size, uintptr_t mod0_address, const char* sym_name) {
    if (!module_base || !module_size || !sym_name) return 0u;
    const uintptr_t mod0 = (mod0_address != 0u) ? mod0_address : find_mod0(module_base, module_size);
    const DynamicInfo dyn = parse_dynamic_table(module_base, module_size, mod0);
    if (!dyn.ok || !dyn.symtab || !dyn.strtab) return 0u;
    size_t max_syms = (dyn.strtab > reinterpret_cast<const char*>(dyn.symtab))
        ? (reinterpret_cast<uintptr_t>(dyn.strtab) - reinterpret_cast<uintptr_t>(dyn.symtab)) / sizeof(Elf64Sym)
        : 65536u;
    for (size_t i = 1; i < max_syms; ++i) {
        const Elf64Sym& s = dyn.symtab[i];
        if (s.st_shndx != 0u && s.st_value != 0u) {
            const char* n = dyn.strtab + s.st_name;
            if (n && std::strcmp(n, sym_name) == 0) return module_base + s.st_value;
        }
    }
    return 0u;
}
uintptr_t find_exported_symbol(uintptr_t module_base, size_t module_size, uintptr_t mod0_address, const char* sym_name) {
    if (!module_base || !module_size || !sym_name) return 0u;
    const uintptr_t mod0 = (mod0_address != 0u) ? mod0_address : find_mod0(module_base, module_size);
    const DynamicInfo dyn = parse_dynamic_table(module_base, module_size, mod0);
    if (!dyn.ok || !dyn.symtab || !dyn.strtab) return 0u;
    size_t max_syms = (dyn.strtab > reinterpret_cast<const char*>(dyn.symtab))
        ? (reinterpret_cast<uintptr_t>(dyn.strtab) - reinterpret_cast<uintptr_t>(dyn.symtab)) / sizeof(Elf64Sym)
        : 65536u;
    for (size_t i = 1; i < max_syms; ++i) {
        const Elf64Sym& s = dyn.symtab[i];
        if (s.st_shndx != 0u && s.st_value != 0u) {
            const char* n = dyn.strtab + s.st_name;
            if (n && std::strcmp(n, sym_name) == 0) return module_base + s.st_value;
        }
    }
    return 0u;
}
} // namespace octopath0::loader
