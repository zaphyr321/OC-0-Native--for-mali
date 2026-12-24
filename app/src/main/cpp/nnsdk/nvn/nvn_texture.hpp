#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "../nnsdk_export.hpp"
#include "bcn_converter.hpp"

// ---------------------------------------------------------------------------
// Definisi Tipe NVN Minimal (C ABI kompatibel untuk nvnTexture*)
// ---------------------------------------------------------------------------

using NVNboolean       = uint8_t;
using NVNbufferAddress = uint64_t;

enum NVNtextureTarget : uint32_t {
    NVN_TEXTURE_TARGET_1D           = 0,
    NVN_TEXTURE_TARGET_2D           = 1,
    NVN_TEXTURE_TARGET_3D           = 2,
    NVN_TEXTURE_TARGET_1D_ARRAY     = 3,
    NVN_TEXTURE_TARGET_2D_ARRAY     = 4,
    NVN_TEXTURE_TARGET_CUBEMAP      = 6,
    NVN_TEXTURE_TARGET_CUBEMAP_ARRAY = 9,
};

enum NVNtextureFlags : uint32_t {
    NVN_TEXTURE_FLAGS_NONE       = 0x00,
    NVN_TEXTURE_FLAGS_DISPLAY    = 0x01,
    NVN_TEXTURE_FLAGS_COMPRESSIBLE = 0x04,
    NVN_TEXTURE_FLAGS_IMAGE      = 0x10,
};

struct NVNcopyRegion {
    int32_t  xoffset = 0;
    int32_t  yoffset = 0;
    int32_t  zoffset = 0;
    uint32_t width   = 0;
    uint32_t height  = 0;
    uint32_t depth   = 1;
};

struct NVNtextureView {
    uint8_t  has_levels  = 0;
    uint8_t  has_layers  = 0;
    uint32_t min_level   = 0;
    uint32_t num_levels  = 1;
    uint32_t min_layer   = 0;
    uint32_t num_layers  = 1;
    uint32_t format      = 0;
    uint32_t target      = NVN_TEXTURE_TARGET_2D;
};

struct NVNmemoryPool {
    VkBuffer       vk_buffer  = VK_NULL_HANDLE;
    VkDeviceMemory vk_memory  = VK_NULL_HANDLE;
    uint8_t*       cpu_ptr    = nullptr;
    uint64_t       gpu_base   = 0;
    size_t         size_bytes = 0;
};

struct NVNtextureBuilder {
    VkDevice         vk_device          = VK_NULL_HANDLE;
    VkPhysicalDevice vk_physical_device = VK_NULL_HANDLE;
    NVNmemoryPool*   memory_pool        = nullptr;
    ptrdiff_t        memory_offset      = 0;
    uint32_t         flags              = NVN_TEXTURE_FLAGS_NONE;
    uint32_t         target             = NVN_TEXTURE_TARGET_2D;
    uint32_t         width              = 0;
    uint32_t         height             = 1;
    uint32_t         depth              = 1;
    uint32_t         levels             = 1;
    uint32_t         format             = 0; // NVNformat
    uint32_t         samples            = 1;
};

struct NVNtexture {
    VkDevice         vk_device         = VK_NULL_HANDLE;
    VkImage          vk_image          = VK_NULL_HANDLE;
    VkImageView      vk_view           = VK_NULL_HANDLE;
    VkDeviceMemory   vk_memory         = VK_NULL_HANDLE;
    VkFormat         vk_format         = VK_FORMAT_UNDEFINED;
    VkImageLayout    vk_layout         = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageAspectFlags vk_aspect       = VK_IMAGE_ASPECT_COLOR_BIT;
    uint32_t         nvn_format        = 0;
    uint32_t         target            = NVN_TEXTURE_TARGET_2D;
    uint32_t         width             = 0;
    uint32_t         height            = 1;
    uint32_t         depth             = 1;
    uint32_t         levels            = 1;
    uint32_t         array_layers      = 1;
    bool             is_bcn_source     = false;
    bool             software_decoded  = false;
    bool             initialized       = false;
};

struct NVNcommandBuffer {
    VkCommandBuffer vk_cmd            = VK_NULL_HANDLE;
    VkDevice        vk_device         = VK_NULL_HANDLE;
    VkQueue         vk_graphics_queue = VK_NULL_HANDLE;
    // Pool staging sementara yang dijaga hidup sampai submit selesai
    struct StagingAlloc {
        VkBuffer       buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        size_t         size   = 0;
    };
    std::vector<StagingAlloc> transient_staging;
};

namespace octopath0::nvn {

/**
 * Pengelola tekstur NVN-to-Vulkan untuk GPU Mali (seperti Mali-G615 MC2).
 * Mengelola deteksi textureCompressionBC, alokasi memory heap, staging upload,
 * layout barrier, dan disk cache BCn.
 */
class OCTOPATH0_NNSDK_API TextureManager {
public:
    static TextureManager& instance() noexcept;

    void initialize(
        VkPhysicalDevice physical_device,
        VkDevice         device,
        VkQueue          transfer_queue,
        uint32_t         transfer_queue_family,
        const std::string& cache_dir
    );

    void shutdown();

    bool is_initialized() const noexcept { return initialized_; }
    bool supports_hardware_bcn() const noexcept { return supports_hardware_bcn_; }

    VkPhysicalDevice physical_device() const noexcept { return physical_device_; }
    VkDevice         device() const noexcept { return device_; }

    /**
     * Memetakan NVNformat (termasuk BC1–BC7 maupun format tak terkompresi) ke VkFormat efektif.
     */
    VkFormat resolve_effective_format(uint32_t nvn_format, bool* out_is_bcn = nullptr) const noexcept;

    /**
     * Ukuran piksel (byte) untuk format tak terkompresi.
     */
    static uint32_t uncompressed_pixel_bytes(uint32_t nvn_format) noexcept;

    /**
     * Mencari indeks memory type Vulkan sesuai filter & property flags.
     */
    uint32_t find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags properties) const noexcept;

    /**
     * Membuat staging buffer host-visible dan menyalin payload ke dalamnya.
     */
    bool create_staging_buffer(
        size_t          byte_size,
        const void*     data,
        VkBuffer&       out_buffer,
        VkDeviceMemory& out_memory
    ) const;

    void destroy_staging_buffer(VkBuffer buffer, VkDeviceMemory memory) const noexcept;

    /**
     * Mengubah image layout menggunakan VkImageMemoryBarrier.
     */
    static void transition_image_layout(
        VkCommandBuffer    cmd,
        VkImage            image,
        VkImageAspectFlags aspect,
        VkImageLayout      old_layout,
        VkImageLayout      new_layout,
        uint32_t           base_mip,
        uint32_t           mip_count,
        uint32_t           base_layer,
        uint32_t           layer_count
    ) noexcept;

    /**
     * Menyiapkan staging bytes & daftar VkBufferImageCopy dari data BCn terkompresi
     * (cek FNV-1a disk cache terlebih dahulu sebelum memanggil decode_bcn_surface).
     */
    bool prepare_bcn_upload(
        uint32_t                        nvn_format,
        uint32_t                        width,
        uint32_t                        height,
        uint32_t                        mip_levels,
        uint32_t                        array_layers,
        const uint8_t*                  compressed_data,
        size_t                          compressed_size,
        bcn::DecodedSurface&            out_surface,
        std::vector<VkBufferImageCopy>& out_copy_regions
    );

    /**
     * Mendaftarkan memory pool sehingga nvnCommandBufferCopyBufferToTexture dapat
     * menerjemahkan NVNbufferAddress (GPU VA) -> pointer CPU host.
     */
    void register_memory_pool(const NVNmemoryPool* pool);
    void unregister_memory_pool(const NVNmemoryPool* pool);
    const uint8_t* resolve_buffer_address(NVNbufferAddress address, size_t* out_remaining) const noexcept;

    /**
     * Eksekusi sinkron satu kali untuk upload langsung dari CPU (nvnTextureWriteTexels).
     */
    bool submit_one_shot_copy(
        VkImage                               dst_image,
        VkImageAspectFlags                    aspect,
        VkImageLayout                         current_layout,
        const void*                           staging_data,
        size_t                                staging_size,
        const std::vector<VkBufferImageCopy>& regions,
        uint32_t                              base_mip,
        uint32_t                              mip_count,
        uint32_t                              base_layer,
        uint32_t                              layer_count
    );

    bcn::TextureDiskCache* disk_cache() const noexcept { return disk_cache_.get(); }

private:
    TextureManager() = default;

    bool                                   initialized_           = false;
    bool                                   supports_hardware_bcn_ = false;
    VkPhysicalDevice                       physical_device_       = VK_NULL_HANDLE;
    VkDevice                               device_                = VK_NULL_HANDLE;
    VkQueue                                transfer_queue_        = VK_NULL_HANDLE;
    uint32_t                               transfer_queue_family_ = 0u;
    VkCommandPool                          upload_cmd_pool_       = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties       mem_props_{};
    std::unique_ptr<bcn::TextureDiskCache> disk_cache_;
    mutable std::mutex                     pool_mutex_;
    mutable std::mutex                     upload_mutex_;
    std::vector<const NVNmemoryPool*>      registered_pools_;
};

} // namespace octopath0::nvn

// ---------------------------------------------------------------------------
// Entry Point C ABI NVN Texture
// ---------------------------------------------------------------------------
extern "C" {

OCTOPATH0_NNSDK_API NVNboolean nvnTextureInitialize(
    NVNtexture*              texture,
    const NVNtextureBuilder* builder
);

OCTOPATH0_NNSDK_API void nvnTextureFinalize(NVNtexture* texture);

OCTOPATH0_NNSDK_API void nvnTextureWriteTexels(
    const NVNtexture*     texture,
    const NVNtextureView* view,
    const NVNcopyRegion*  region,
    const void*           data
);

OCTOPATH0_NNSDK_API void nvnCommandBufferCopyBufferToTexture(
    NVNcommandBuffer*     cmd_buf,
    NVNbufferAddress      src,
    const NVNtexture*     dst_texture,
    const NVNtextureView* dst_view,
    const NVNcopyRegion*  dst_region,
    int                   flags
);

} // extern "C"
