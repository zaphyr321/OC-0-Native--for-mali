#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace octopath0::loader {

struct RelocationReport {
    bool   ok                = false;
    size_t relative_applied  = 0;
    size_t abs64_applied     = 0;
    size_t glob_dat_applied  = 0;
    size_t jump_slot_applied = 0;
    size_t prel32_applied    = 0;
    size_t unresolved_syms   = 0;
    size_t init_array_count  = 0;
};

using SymbolResolverFn = std::function<uintptr_t(const char* symbol_name)>;

/**
 * Memproses relokasi ELF AArch64 (MOD0 -> PT_DYNAMIC / Elf64_Dyn) untuk modul NSO/NRO.
 */
RelocationReport apply_elf_relocations_ex(
    uintptr_t               module_base,
    size_t                  module_size,
    uintptr_t               mod0_address,
    const SymbolResolverFn& resolver = {}
);

/**
 * Antarmuka sederhana untuk relokasi modul dengan auto-deteksi MOD0.
 */
bool apply_elf_relocations(uintptr_t module_base, size_t module_size);

/**
 * Memanggil seluruh konstruktor di dalam DT_INIT_ARRAY setelah TLS patcher selesai.
 */
size_t run_module_init_array(uintptr_t module_base, size_t module_size, uintptr_t mod0_address); uintptr_t find_exported_symbol(uintptr_t module_base, size_t module_size, uintptr_t mod0_address, const char* sym_name); uintptr_t find_exported_symbol(uintptr_t module_base, size_t module_size, uintptr_t mod0_address, const char* sym_name);

} // namespace octopath0::loader
