#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace octopath0::loader {

struct SegmentInfo {
    uintptr_t vaddr    = 0;
    size_t    mem_size = 0;
    uint32_t  file_off = 0;
    uint32_t  comp_sz  = 0;
    bool      compressed = false;
};

struct LoadedModule {
    std::string name;
    uintptr_t   base_address   = 0;
    size_t      mapped_size    = 0;
    SegmentInfo text{};
    SegmentInfo rodata{};
    SegmentInfo data{};
    size_t      bss_size       = 0;
    uintptr_t   mod0_address   = 0;
    uint8_t     module_id[0x20]{};
    bool        is_nro         = false;
    bool        valid          = false;
};

/**
 * Memuat binary Switch NSO0 (mis. exefs/main) atau NRO0 ke ruang alamat proses
 * menggunakan mmap, mendekompression LZ4 segmen yang terkompresi, dan
 * mengekstrak header MOD0 untuk relokasi ELF.
 */
bool load_nso_or_nro(const std::string& path, LoadedModule& out_module);

/**
 * Mengaktifkan izin akhir segmen (text=RX, rodata=R, data+bss=RW) dan flush icache
 * setelah ELF relocator dan TLS patcher selesai bekerja.
 */
bool finalize_module_permissions(const LoadedModule& module) noexcept;

/**
 * Membebaskan mapping mmap modul.
 */
void unload_module(LoadedModule& module) noexcept;

/**
 * Dekompresor blok LZ4 murni untuk segmen NSO0 Switch.
 */
bool lz4_decompress_block(
    const uint8_t* src,
    size_t         src_size,
    uint8_t*       dst,
    size_t         dst_capacity,
    size_t&        out_written
) noexcept;

} // namespace octopath0::loader
