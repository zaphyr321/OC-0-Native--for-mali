#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "../nnsdk_export.hpp"

namespace octopath0::nvn::bcn {

/**
 * Format kompresi BCn yang dipetakan ke format tekstur Mali di Vulkan.
 */
enum class BcnFormat : uint32_t {
    Unknown = 0,
    BC1_UNORM,
    BC1_SRGB,
    BC2_UNORM,
    BC2_SRGB,
    BC3_UNORM,
    BC3_SRGB,
    BC4_UNORM,
    BC4_SNORM,
    BC5_UNORM,
    BC5_SNORM,
    BC6H_UFLOAT,
    BC6H_SFLOAT,
    BC7_UNORM,
    BC7_SRGB,
};

/**
 * Codec penyimpanan pada disk cache internal Android.
 */
enum class CacheCodec : uint32_t {
    DecodedRaw = 0,
    Astc4x4    = 1,
    Astc6x6    = 2,
};

/**
 * Metadata satu subresource (kombinasi array layer + mip level) di dalam
 * staging buffer hasil decode_bcn_surface().
 */
struct DecodedSubresource {
    uint32_t array_layer = 0;
    uint32_t mip_level   = 0;
    uint32_t width       = 0;
    uint32_t height      = 0;
    uint32_t row_pitch   = 0; // Byte per baris valid
    size_t   src_offset  = 0; // Offset pada input BCn terkompresi
    size_t   src_size    = 0; // Ukuran input BCn subresource
    size_t   dst_offset  = 0; // Offset pada buffer staging hasil dekode
    size_t   dst_size    = 0; // Ukuran piksel valid pada buffer staging
};

/**
 * Deskripsi geometri permukaan tekstur BCn.
 */
struct BcnSurfaceDesc {
    BcnFormat format       = BcnFormat::Unknown;
    uint32_t  base_width   = 0;
    uint32_t  base_height  = 0;
    uint32_t  mip_levels   = 1;
    uint32_t  array_layers = 1;
    uint32_t  depth        = 1;
};

/**
 * Hasil dekode seluruh permukaan tekstur (semua array layer & mip level).
 */
struct DecodedSurface {
    bool                            ok            = false;
    BcnFormat                       source_format = BcnFormat::Unknown;
    VkFormat                        target_format = VK_FORMAT_UNDEFINED;
    uint32_t                        bytes_per_px  = 0;
    uint32_t                        base_width    = 0;
    uint32_t                        base_height   = 0;
    uint32_t                        mip_levels    = 0;
    uint32_t                        array_layers  = 0;
    std::vector<uint8_t>            pixels;       // Staging buffer rapat (hanya piksel valid)
    std::vector<DecodedSubresource> subresources; // Metadata untuk vkCmdCopyBufferToImage
    std::string                     error;
};

/**
 * Header biner entri disk cache tekstur internal Android.
 */
struct alignas(8) DiskCacheHeader {
    uint32_t magic            = 0x4342304Fu; // "O0BC"
    uint32_t version          = 2u;
    uint64_t content_hash     = 0;
    uint64_t payload_checksum = 0;           // FNV-1a 64-bit dari subresources + pixels
    uint32_t src_format       = 0;           // BcnFormat
    uint32_t vk_format        = 0;           // Target VkFormat Mali
    uint32_t codec            = 0;           // CacheCodec
    uint32_t bytes_per_px     = 0;
    uint32_t base_width       = 0;
    uint32_t base_height      = 0;
    uint32_t mip_levels       = 0;
    uint32_t array_layers     = 0;
    uint32_t subres_count     = 0;
    uint32_t reserved         = 0;
    uint64_t payload_size     = 0;
};

/**
 * Statistik operasional disk cache tekstur.
 */
struct TextureCacheStats {
    uint64_t hits         = 0;
    uint64_t misses       = 0;
    uint64_t evictions    = 0;
    uint64_t bytes_stored = 0;
};

// ---------------------------------------------------------------------------
// Pemetaan Format & Kalkulasi Geometri Blok 4x4
// ---------------------------------------------------------------------------

OCTOPATH0_NNSDK_API BcnFormat bcn_format_from_nvn(uint32_t nvn_format) noexcept;
OCTOPATH0_NNSDK_API BcnFormat bcn_format_from_vk(VkFormat vk_format) noexcept;

/**
 * Memetakan BC1–BC7 ke VkFormat target yang didukung Mali:
 *   - BC1/BC2/BC3/BC7 -> VK_FORMAT_R8G8B8A8_UNORM (atau _SRGB jika sRGB)
 *   - BC4             -> VK_FORMAT_R8_UNORM (atau _SNORM untuk varian signed)
 *   - BC5             -> VK_FORMAT_R8G8_UNORM (atau _SNORM untuk varian signed)
 *   - BC6H            -> VK_FORMAT_R16G16B16A16_SFLOAT
 */
OCTOPATH0_NNSDK_API VkFormat map_bcn_to_vk_format(BcnFormat format) noexcept;

OCTOPATH0_NNSDK_API VkFormat map_bcn_to_native_vk_format(BcnFormat format) noexcept;

OCTOPATH0_NNSDK_API uint32_t bcn_block_bytes(BcnFormat format) noexcept;
OCTOPATH0_NNSDK_API uint32_t bcn_decoded_pixel_bytes(BcnFormat format) noexcept;

/**
 * Menghitung jumlah blok 4x4 untuk satu dimensi: max(1, (dim + 3) / 4).
 * Identik dengan max(1, dim / 4) untuk kelipatan 4 serta mip 1x1/2x2/3x3,
 * sekaligus tetap akurat untuk dimensi bukan kelipatan 4 (mis. 5x5 -> 2 blok).
 */
OCTOPATH0_NNSDK_API uint32_t compute_block_count_1d(uint32_t dim) noexcept;
OCTOPATH0_NNSDK_API size_t   compute_mip_compressed_size(BcnFormat format, uint32_t width, uint32_t height) noexcept;
OCTOPATH0_NNSDK_API size_t   compute_surface_compressed_size(const BcnSurfaceDesc& desc) noexcept;
OCTOPATH0_NNSDK_API size_t   compute_surface_decoded_size(const BcnSurfaceDesc& desc) noexcept;

/**
 * Hash FNV-1a 64-bit murni untuk data mentah.
 */
OCTOPATH0_NNSDK_API uint64_t fnv1a_64(const void* data, size_t size, uint64_t seed = 14695981039346656037ULL) noexcept;

/**
 * Hash FNV-1a 64-bit deterministik untuk kunci disk cache tekstur BCn.
 */
OCTOPATH0_NNSDK_API uint64_t compute_texture_hash(
    const BcnSurfaceDesc& desc,
    const uint8_t*        src_data,
    size_t                src_size
) noexcept;

/**
 * Mendekode seluruh permukaan tekstur BCn per array layer dan per mipmap level.
 * Memakai bcdec.h ketika OCTOPATH0_HAS_BCDEC == 1, dan decoder perangkat lunak
 * internal sebagai fallback aman saat OCTOPATH0_HAS_BCDEC == 0.
 *
 * Mip kecil (2x2, 1x1) dan dimensi bukan kelipatan 4 didekode ke tile 4x4 di stack
 * lalu hanya piksel valid (copy_w x copy_h) yang disalin ke staging buffer.
 */
OCTOPATH0_NNSDK_API DecodedSurface decode_bcn_surface(
    const BcnSurfaceDesc& desc,
    const uint8_t*        src_data,
    size_t                src_size
);

/**
 * Mendekode satu subresource BCn (mis. hasil writeTexels / copyBufferToTexture
 * pada mip atau layer tertentu) ke staging buffer rapat.
 */
OCTOPATH0_NNSDK_API DecodedSurface decode_bcn_region(
    BcnFormat      format,
    uint32_t       width,
    uint32_t       height,
    uint32_t       mip_level,
    uint32_t       array_layer,
    const uint8_t* src_data,
    size_t         src_size
);

/**
 * Disk cache thread-safe berbasis hash FNV-1a di direktori cache internal Android
 * dengan verifikasi checksum payload dan pembersihan otomatis (oldest-first)
 * agar penggunaan memori/penyimpanan tetap aman pada perangkat 8 GB RAM.
 */
class OCTOPATH0_NNSDK_API TextureDiskCache {
public:
    explicit TextureDiskCache(
        std::string cache_dir,
        uint64_t    max_total_bytes = 512ULL * 1024ULL * 1024ULL
    );

    bool is_enabled() const noexcept { return !cache_dir_.empty(); }
    const std::string& directory() const noexcept { return cache_dir_; }

    bool load(uint64_t hash, const BcnSurfaceDesc& desc, DecodedSurface& out_surface);
    bool store(uint64_t hash, const DecodedSurface& surface, CacheCodec codec = CacheCodec::DecodedRaw);

    /**
     * Memangkas entri cache tertua hingga total ukuran direktori <= max_total_bytes.
     */
    uint64_t prune_if_needed();

    /**
     * Menghapus seluruh entri cache tekstur dari disk.
     */
    void clear();

    TextureCacheStats stats() const noexcept;

private:
    std::string build_entry_path(uint64_t hash, BcnFormat format) const;
    void        recompute_directory_size_locked();

    std::string           cache_dir_;
    uint64_t              max_total_bytes_;
    mutable std::mutex    mutex_;
    uint64_t              bytes_stored_ = 0;
    std::atomic<uint64_t> hits_{0};
    std::atomic<uint64_t> misses_{0};
    std::atomic<uint64_t> evictions_{0};
};

} // namespace octopath0::nvn::bcn
