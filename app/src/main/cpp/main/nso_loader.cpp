#include "nso_loader.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <sys/mman.h>
#include <vector>

#include <android/log.h>

namespace octopath0::loader {
namespace {

constexpr const char* kLogTag = "Octopath0Loader";
constexpr size_t kPageSize = 4096u;
constexpr uint32_t kNsoFlagTextComp   = 1u << 0;
constexpr uint32_t kNsoFlagRodataComp = 1u << 1;
constexpr uint32_t kNsoFlagDataComp   = 1u << 2;

inline size_t align_up(size_t value, size_t alignment) noexcept {
    return (value + (alignment - 1u)) & ~(alignment - 1u);
}

inline uint32_t read_le32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

struct NsoSegmentHeader {
    uint32_t file_offset;
    uint32_t memory_offset;
    uint32_t size;
};

struct NsoHeader {
    uint32_t         magic;
    uint32_t         version;
    uint32_t         reserved;
    uint32_t         flags;
    NsoSegmentHeader text;
    uint32_t         module_name_offset;
    NsoSegmentHeader rodata;
    uint32_t         module_name_size;
    NsoSegmentHeader data;
    uint32_t         bss_size;
    uint8_t          module_id[0x20];
    uint32_t         text_file_size;
    uint32_t         rodata_file_size;
    uint32_t         data_file_size;
};

static_assert(sizeof(NsoSegmentHeader) == 12u, "NsoSegmentHeader layout mismatch");

bool load_segment_data(
    const uint8_t* file_buf,
    size_t         file_size,
    uint32_t       file_off,
    uint32_t       comp_size,
    uint32_t       decompressed_size,
    bool           compressed,
    uint8_t*       dst_ptr
) noexcept {
    const size_t src_bytes = compressed ? comp_size : decompressed_size;
    if (static_cast<size_t>(file_off) + src_bytes > file_size) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "Segmen NSO keluar batas file (off=0x%x, sz=0x%zx, total=0x%zx)",
                            file_off, src_bytes, file_size);
        return false;
    }

    const uint8_t* src_ptr = file_buf + file_off;
    if (!compressed) {
        std::memcpy(dst_ptr, src_ptr, decompressed_size);
        return true;
    }

    size_t written = 0u;
    if (!lz4_decompress_block(src_ptr, comp_size, dst_ptr, decompressed_size, written)) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "Dekompresi LZ4 segmen gagal (comp=0x%x, dst=0x%x)",
                            comp_size, decompressed_size);
        return false;
    }
    return written == decompressed_size;
}

uintptr_t locate_mod0_header(uintptr_t text_base, size_t mapped_size) noexcept {
    if (text_base == 0u || mapped_size < 0x10u) {
        return 0u;
    }
    // Format Switch: offset +0x04 pada .text berisi offset relatif ke MOD0
    const uint32_t mod_offset = read_le32(reinterpret_cast<const uint8_t*>(text_base + 4u));
    if (mod_offset == 0u || static_cast<size_t>(mod_offset) + 0x1Cu > mapped_size) {
        return 0u;
    }
    const uintptr_t mod_addr = text_base + mod_offset;
    if (std::memcmp(reinterpret_cast<const void*>(mod_addr), "MOD0", 4u) == 0) {
        return mod_addr;
    }
    return 0u;
}

} // namespace

bool lz4_decompress_block(
    const uint8_t* src,
    size_t         src_size,
    uint8_t*       dst,
    size_t         dst_capacity,
    size_t&        out_written
) noexcept {
    out_written = 0u;
    if (src == nullptr || dst == nullptr) {
        return false;
    }

    size_t sp = 0u;
    size_t dp = 0u;

    while (sp < src_size) {
        const uint8_t token = src[sp++];
        size_t literal_len = token >> 4;
        if (literal_len == 15u) {
            uint8_t s = 0u;
            do {
                if (sp >= src_size) return false;
                s = src[sp++];
                literal_len += s;
            } while (s == 255u);
        }

        if (sp + literal_len > src_size || dp + literal_len > dst_capacity) {
            return false;
        }
        if (literal_len > 0u) {
            std::memcpy(dst + dp, src + sp, literal_len);
            sp += literal_len;
            dp += literal_len;
        }

        if (sp >= src_size) {
            break;
        }

        if (sp + 2u > src_size) {
            return false;
        }
        const uint32_t match_offset = static_cast<uint32_t>(src[sp])
                                    | (static_cast<uint32_t>(src[sp + 1u]) << 8);
        sp += 2u;
        if (match_offset == 0u || match_offset > dp) {
            return false;
        }

        size_t match_len = (token & 0x0Fu) + 4u;
        if ((token & 0x0Fu) == 15u) {
            uint8_t s = 0u;
            do {
                if (sp >= src_size) return false;
                s = src[sp++];
                match_len += s;
            } while (s == 255u);
        }

        if (dp + match_len > dst_capacity) {
            return false;
        }

        // Salin byte per byte agar match offset overlapping tertangani akurat
        for (size_t i = 0; i < match_len; ++i) {
            dst[dp + i] = dst[dp - match_offset + i];
        }
        dp += match_len;
    }

    out_written = dp;
    return true;
}

bool load_nso_or_nro(const std::string& path, LoadedModule& out_module) {
    out_module = LoadedModule{};

    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Gagal membuka binary: %s", path.c_str());
        return false;
    }

    const auto file_len = ifs.tellg();
    if (file_len < 0x100) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Ukuran binary terlalu kecil: %s", path.c_str());
        return false;
    }

    std::vector<uint8_t> file_buf(static_cast<size_t>(file_len));
    ifs.seekg(0, std::ios::beg);
    if (!ifs.read(reinterpret_cast<char*>(file_buf.data()), file_len)) {
        return false;
    }

    if (std::memcmp(file_buf.data(), "NSO0", 4u) == 0) {
        if (file_buf.size() < 0x100u) {
            return false;
        }

        NsoHeader hdr{};
        std::memcpy(&hdr.magic, file_buf.data() + 0x00, 4u);
        std::memcpy(&hdr.version, file_buf.data() + 0x04, 4u);
        std::memcpy(&hdr.reserved, file_buf.data() + 0x08, 4u);
        std::memcpy(&hdr.flags, file_buf.data() + 0x0C, 4u);
        std::memcpy(&hdr.text, file_buf.data() + 0x10, 12u);
        std::memcpy(&hdr.module_name_offset, file_buf.data() + 0x1C, 4u);
        std::memcpy(&hdr.rodata, file_buf.data() + 0x20, 12u);
        std::memcpy(&hdr.module_name_size, file_buf.data() + 0x2C, 4u);
        std::memcpy(&hdr.data, file_buf.data() + 0x30, 12u);
        std::memcpy(&hdr.bss_size, file_buf.data() + 0x3C, 4u);
        std::memcpy(hdr.module_id, file_buf.data() + 0x40, 0x20u);
        std::memcpy(&hdr.text_file_size, file_buf.data() + 0x60, 4u);
        std::memcpy(&hdr.rodata_file_size, file_buf.data() + 0x64, 4u);
        std::memcpy(&hdr.data_file_size, file_buf.data() + 0x68, 4u);

        const size_t data_end = static_cast<size_t>(hdr.data.memory_offset) + hdr.data.size + hdr.bss_size;
        const size_t ro_end   = static_cast<size_t>(hdr.rodata.memory_offset) + hdr.rodata.size;
        const size_t text_end = static_cast<size_t>(hdr.text.memory_offset) + hdr.text.size;
        const size_t total_sz = align_up(std::max({text_end, ro_end, data_end}), kPageSize);

        void* mapping = mmap(
            nullptr,
            total_sz,
            PROT_READ | PROT_WRITE,
            MAP_PRIVATE | MAP_ANONYMOUS,
            -1,
            0
        );
        if (mapping == MAP_FAILED) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "mmap NSO0 gagal (size=%llu MiB, errno=%d)",
                                static_cast<unsigned long long>(total_sz / (1024ULL * 1024ULL)), errno);
            return false;
        }

        const uintptr_t base = reinterpret_cast<uintptr_t>(mapping);
        std::memset(mapping, 0, total_sz);

        const bool text_comp   = (hdr.flags & kNsoFlagTextComp) != 0u;
        const bool rodata_comp = (hdr.flags & kNsoFlagRodataComp) != 0u;
        const bool data_comp   = (hdr.flags & kNsoFlagDataComp) != 0u;

        const bool ok_text = load_segment_data(
            file_buf.data(), file_buf.size(),
            hdr.text.file_offset, hdr.text_file_size, hdr.text.size, text_comp,
            reinterpret_cast<uint8_t*>(base + hdr.text.memory_offset)
        );
        const bool ok_ro = ok_text && load_segment_data(
            file_buf.data(), file_buf.size(),
            hdr.rodata.file_offset, hdr.rodata_file_size, hdr.rodata.size, rodata_comp,
            reinterpret_cast<uint8_t*>(base + hdr.rodata.memory_offset)
        );
        const bool ok_data = ok_ro && load_segment_data(
            file_buf.data(), file_buf.size(),
            hdr.data.file_offset, hdr.data_file_size, hdr.data.size, data_comp,
            reinterpret_cast<uint8_t*>(base + hdr.data.memory_offset)
        );

        if (!ok_data) {
            munmap(mapping, total_sz);
            return false;
        }

        out_module.name         = path;
        out_module.base_address = base;
        out_module.mapped_size  = total_sz;
        out_module.text         = {base + hdr.text.memory_offset, hdr.text.size, hdr.text.file_offset, hdr.text_file_size, text_comp};
        out_module.rodata       = {base + hdr.rodata.memory_offset, hdr.rodata.size, hdr.rodata.file_offset, hdr.rodata_file_size, rodata_comp};
        out_module.data         = {base + hdr.data.memory_offset, hdr.data.size, hdr.data.file_offset, hdr.data_file_size, data_comp};
        out_module.bss_size     = hdr.bss_size;
        out_module.mod0_address = locate_mod0_header(out_module.text.vaddr, total_sz);
        std::memcpy(out_module.module_id, hdr.module_id, sizeof(hdr.module_id));
        out_module.is_nro       = false;
        out_module.valid        = true;

        __android_log_print(
            ANDROID_LOG_INFO,
            kLogTag,
            "NSO0 dimuat: base=0x%llx, size=%.2f MiB, text=0x%zx, ro=0x%zx, data=0x%zx, bss=0x%zx, mod0=0x%llx",
            static_cast<unsigned long long>(base),
            total_sz / (1024.0 * 1024.0),
            out_module.text.mem_size,
            out_module.rodata.mem_size,
            out_module.data.mem_size,
            out_module.bss_size,
            static_cast<unsigned long long>(out_module.mod0_address)
        );
        return true;
    }

    if (file_buf.size() >= 0x80u && std::memcmp(file_buf.data() + 0x10u, "NRO0", 4u) == 0) {
        const uint32_t text_off   = read_le32(file_buf.data() + 0x20);
        const uint32_t text_sz    = read_le32(file_buf.data() + 0x24);
        const uint32_t ro_off     = read_le32(file_buf.data() + 0x28);
        const uint32_t ro_sz      = read_le32(file_buf.data() + 0x2C);
        const uint32_t data_off   = read_le32(file_buf.data() + 0x30);
        const uint32_t data_sz    = read_le32(file_buf.data() + 0x34);
        const uint32_t bss_sz     = read_le32(file_buf.data() + 0x38);
        const uint32_t nro_size   = read_le32(file_buf.data() + 0x18);

        if (nro_size > file_buf.size()) {
            return false;
        }
        const size_t total_sz = align_up(static_cast<size_t>(nro_size) + bss_sz, kPageSize);
        void* mapping = mmap(nullptr, total_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapping == MAP_FAILED) {
            return false;
        }

        const uintptr_t base = reinterpret_cast<uintptr_t>(mapping);
        std::memset(mapping, 0, total_sz);
        std::memcpy(mapping, file_buf.data(), nro_size);

        out_module.name         = path;
        out_module.base_address = base;
        out_module.mapped_size  = total_sz;
        out_module.text         = {base + text_off, text_sz, text_off, text_sz, false};
        out_module.rodata       = {base + ro_off, ro_sz, ro_off, ro_sz, false};
        out_module.data         = {base + data_off, data_sz, data_off, data_sz, false};
        out_module.bss_size     = bss_sz;
        out_module.mod0_address = locate_mod0_header(out_module.text.vaddr, total_sz);
        out_module.is_nro       = true;
        out_module.valid        = true;
        return true;
    }

    __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Magic NSO0/NRO0 tidak valid di %s", path.c_str());
    return false;
}

bool finalize_module_permissions(const LoadedModule& module) noexcept {
    if (!module.valid || module.base_address == 0u) {
        return false;
    }

    // Flush instruction cache untuk segmen .text setelah relokasi & TLS patching
    if (module.text.vaddr != 0u && module.text.mem_size > 0u) {
        char* text_start = reinterpret_cast<char*>(module.text.vaddr);
        char* text_end   = text_start + module.text.mem_size;
        __builtin___clear_cache(text_start, text_end);

        const uintptr_t page_start = module.text.vaddr & ~(kPageSize - 1u);
        const size_t page_len = align_up((module.text.vaddr + module.text.mem_size) - page_start, kPageSize);
        if (mprotect(reinterpret_cast<void*>(page_start), page_len, PROT_READ | PROT_EXEC) != 0) {
            __android_log_print(ANDROID_LOG_WARN, kLogTag, "mprotect RX gagal pada .text (errno=%d)", errno);
            return false;
        }
    }

    if (module.rodata.vaddr != 0u && module.rodata.mem_size > 0u) {
        const uintptr_t page_start = module.rodata.vaddr & ~(kPageSize - 1u);
        const size_t page_len = align_up((module.rodata.vaddr + module.rodata.mem_size) - page_start, kPageSize);
        mprotect(reinterpret_cast<void*>(page_start), page_len, PROT_READ);
    }

    return true;
}

void unload_module(LoadedModule& module) noexcept {
    if (module.base_address != 0u && module.mapped_size > 0u) {
        munmap(reinterpret_cast<void*>(module.base_address), module.mapped_size);
    }
    module = LoadedModule{};
}

} // namespace octopath0::loader
