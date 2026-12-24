#include "nvn_texture.hpp"

#include <algorithm>
#include <cstring>

#include <android/log.h>

namespace octopath0::nvn {
namespace {

#define TEX_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Octopath0NvnTex", __VA_ARGS__)
#define TEX_LOGW(...) __android_log_print(ANDROID_LOG_WARN, "Octopath0NvnTex", __VA_ARGS__)
#define TEX_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Octopath0NvnTex", __VA_ARGS__)

inline VkImageType nvn_target_to_vk_image_type(uint32_t target) noexcept {
    switch (target) {
        case NVN_TEXTURE_TARGET_1D:
        case NVN_TEXTURE_TARGET_1D_ARRAY:
            return VK_IMAGE_TYPE_1D;
        case NVN_TEXTURE_TARGET_3D:
            return VK_IMAGE_TYPE_3D;
        default:
            return VK_IMAGE_TYPE_2D;
    }
}

inline VkImageViewType nvn_target_to_vk_view_type(uint32_t target) noexcept {
    switch (target) {
        case NVN_TEXTURE_TARGET_1D:            return VK_IMAGE_VIEW_TYPE_1D;
        case NVN_TEXTURE_TARGET_1D_ARRAY:      return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
        case NVN_TEXTURE_TARGET_2D_ARRAY:      return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        case NVN_TEXTURE_TARGET_3D:            return VK_IMAGE_VIEW_TYPE_3D;
        case NVN_TEXTURE_TARGET_CUBEMAP:       return VK_IMAGE_VIEW_TYPE_CUBE;
        case NVN_TEXTURE_TARGET_CUBEMAP_ARRAY: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
        default:                               return VK_IMAGE_VIEW_TYPE_2D;
    }
}

inline bool is_depth_format(VkFormat format) noexcept {
    return format == VK_FORMAT_D32_SFLOAT
        || format == VK_FORMAT_D16_UNORM
        || format == VK_FORMAT_D24_UNORM_S8_UINT
        || format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

inline VkImageAspectFlags format_to_aspect_mask(VkFormat format) noexcept {
    if (format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    if (is_depth_format(format)) {
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    }
    return VK_IMAGE_ASPECT_COLOR_BIT;
}

inline VkPipelineStageFlags layout_to_stage(VkImageLayout layout) noexcept {
    switch (layout) {
        case VK_IMAGE_LAYOUT_UNDEFINED:
            return VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            return VK_PIPELINE_STAGE_TRANSFER_BIT;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            return VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            return VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
            return VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        default:
            return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }
}

inline VkAccessFlags layout_to_access(VkImageLayout layout) noexcept {
    switch (layout) {
        case VK_IMAGE_LAYOUT_UNDEFINED:
            return 0;
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            return VK_ACCESS_TRANSFER_WRITE_BIT;
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            return VK_ACCESS_TRANSFER_READ_BIT;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            return VK_ACCESS_SHADER_READ_BIT;
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            return VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
            return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                 | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        default:
            return VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    }
}

inline VkFormat map_uncompressed_nvn_to_vk(uint32_t nvn_format) noexcept {
    switch (nvn_format) {
        case 0x01: return VK_FORMAT_R8_UNORM;           // R8
        case 0x02: return VK_FORMAT_R8_SNORM;           // R8SN
        case 0x09: return VK_FORMAT_R16_SFLOAT;         // R16F
        case 0x0A: return VK_FORMAT_R32_SFLOAT;         // R32F
        case 0x0D: return VK_FORMAT_R8G8_UNORM;         // RG8
        case 0x0E: return VK_FORMAT_R8G8_SNORM;         // RG8SN
        case 0x15: return VK_FORMAT_R16G16_SFLOAT;      // RG16F
        case 0x18: return VK_FORMAT_R32G32_SFLOAT;      // RG32F
        case 0x25: return VK_FORMAT_R8G8B8A8_UNORM;     // RGBA8
        case 0x26: return VK_FORMAT_R8G8B8A8_SNORM;     // RGBA8SN
        case 0x2D: return VK_FORMAT_R16G16B16A16_SFLOAT;// RGBA16F
        case 0x30: return VK_FORMAT_R32G32B32A32_SFLOAT;// RGBA32F
        case 0x33: return VK_FORMAT_D24_UNORM_S8_UINT;  // DEPTH24_STENCIL8
        case 0x34: return VK_FORMAT_D32_SFLOAT;         // DEPTH32F
        case 0x38: return VK_FORMAT_R8G8B8A8_SRGB;      // RGBA8_SRGB
        case 0x3A: return VK_FORMAT_B8G8R8A8_UNORM;     // BGRA8
        case 0x3B: return VK_FORMAT_B8G8R8A8_SRGB;      // BGRA8_SRGB
        case 0x3C: return VK_FORMAT_A2B10G10R10_UNORM_PACK32; // RGB10A2
        case 0x3D: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;  // R11G11B10F
        case 0x3E: return VK_FORMAT_D16_UNORM;          // DEPTH16
        default:   return VK_FORMAT_UNDEFINED;
    }
}

inline void resolve_view_range(
    const NVNtexture*     texture,
    const NVNtextureView* view,
    uint32_t&             out_base_mip,
    uint32_t&             out_mip_count,
    uint32_t&             out_base_layer,
    uint32_t&             out_layer_count
) noexcept {
    out_base_mip    = 0u;
    out_mip_count   = texture->levels;
    out_base_layer  = 0u;
    out_layer_count = texture->array_layers;

    if (view != nullptr) {
        if (view->has_levels) {
            out_base_mip  = std::min(view->min_level, texture->levels - 1u);
            out_mip_count = std::min(std::max(1u, view->num_levels), texture->levels - out_base_mip);
        }
        if (view->has_layers) {
            out_base_layer  = std::min(view->min_layer, texture->array_layers - 1u);
            out_layer_count = std::min(std::max(1u, view->num_layers), texture->array_layers - out_base_layer);
        }
    }
}

inline void resolve_copy_region(
    const NVNtexture*    texture,
    uint32_t             mip_level,
    const NVNcopyRegion* region,
    NVNcopyRegion&       out_region
) noexcept {
    const uint32_t mip_w = std::max(1u, texture->width >> mip_level);
    const uint32_t mip_h = std::max(1u, texture->height >> mip_level);
    const uint32_t mip_d = std::max(1u, texture->depth >> mip_level);

    if (region == nullptr) {
        out_region = {0, 0, 0, mip_w, mip_h, mip_d};
        return;
    }
    out_region.xoffset = std::max(0, region->xoffset);
    out_region.yoffset = std::max(0, region->yoffset);
    out_region.zoffset = std::max(0, region->zoffset);
    out_region.width   = (region->width > 0u)  ? region->width  : mip_w;
    out_region.height  = (region->height > 0u) ? region->height : mip_h;
    out_region.depth   = (region->depth > 0u)  ? region->depth  : 1u;
}

} // namespace

// ---------------------------------------------------------------------------
// TextureManager
// ---------------------------------------------------------------------------

TextureManager& TextureManager::instance() noexcept {
    static TextureManager s_instance;
    return s_instance;
}

void TextureManager::initialize(
    VkPhysicalDevice   physical_device,
    VkDevice           device,
    VkQueue            transfer_queue,
    uint32_t           transfer_queue_family,
    const std::string& cache_dir
) {
    shutdown();

    physical_device_       = physical_device;
    device_                = device;
    transfer_queue_        = transfer_queue;
    transfer_queue_family_ = transfer_queue_family;

    VkPhysicalDeviceFeatures features{};
    vkGetPhysicalDeviceFeatures(physical_device_, &features);
    supports_hardware_bcn_ = (features.textureCompressionBC == VK_TRUE);

    vkGetPhysicalDeviceMemoryProperties(physical_device_, &mem_props_);

    if (device_ != VK_NULL_HANDLE && transfer_queue_ != VK_NULL_HANDLE) {
        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT
                                   | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool_info.queueFamilyIndex = transfer_queue_family_;
        if (vkCreateCommandPool(device_, &pool_info, nullptr, &upload_cmd_pool_) != VK_SUCCESS) {
            TEX_LOGW("Gagal membuat upload command pool.");
            upload_cmd_pool_ = VK_NULL_HANDLE;
        }
    }

    const std::string tex_cache_dir = cache_dir.empty() ? "" : (cache_dir + "/textures");
    disk_cache_ = std::make_unique<bcn::TextureDiskCache>(tex_cache_dir);
    initialized_ = true;

    TEX_LOGI("TextureManager aktif: textureCompressionBC=%s (%s), cache='%s'",
             supports_hardware_bcn_ ? "VK_TRUE" : "VK_FALSE",
             supports_hardware_bcn_ ? "Hardware BCn" : "Software decode Mali via bcn_converter",
             tex_cache_dir.c_str());
}

void TextureManager::shutdown() {
    if (device_ != VK_NULL_HANDLE && upload_cmd_pool_ != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device_, upload_cmd_pool_, nullptr);
        upload_cmd_pool_ = VK_NULL_HANDLE;
    }
    disk_cache_.reset();
    registered_pools_.clear();
    physical_device_       = VK_NULL_HANDLE;
    device_                = VK_NULL_HANDLE;
    transfer_queue_        = VK_NULL_HANDLE;
    supports_hardware_bcn_ = false;
    initialized_           = false;
}

VkFormat TextureManager::resolve_effective_format(uint32_t nvn_format, bool* out_is_bcn) const noexcept {
    const bcn::BcnFormat bcn_fmt = bcn::bcn_format_from_nvn(nvn_format);
    if (bcn_fmt != bcn::BcnFormat::Unknown) {
        if (out_is_bcn != nullptr) {
            *out_is_bcn = true;
        }
        return supports_hardware_bcn_
            ? bcn::map_bcn_to_native_vk_format(bcn_fmt)
            : bcn::map_bcn_to_vk_format(bcn_fmt);
    }
    if (out_is_bcn != nullptr) {
        *out_is_bcn = false;
    }
    return map_uncompressed_nvn_to_vk(nvn_format);
}

uint32_t TextureManager::uncompressed_pixel_bytes(uint32_t nvn_format) noexcept {
    switch (nvn_format) {
        case 0x01:
        case 0x02:
            return 1u;
        case 0x09:
        case 0x0D:
        case 0x0E:
        case 0x3E:
            return 2u;
        case 0x0A:
        case 0x15:
        case 0x25:
        case 0x26:
        case 0x33:
        case 0x34:
        case 0x38:
        case 0x3A:
        case 0x3B:
        case 0x3C:
        case 0x3D:
            return 4u;
        case 0x18:
        case 0x2D:
            return 8u;
        case 0x30:
            return 16u;
        default:
            return 4u;
    }
}

uint32_t TextureManager::find_memory_type(
    uint32_t              type_filter,
    VkMemoryPropertyFlags properties
) const noexcept {
    for (uint32_t i = 0; i < mem_props_.memoryTypeCount; ++i) {
        if ((type_filter & (1u << i)) != 0u &&
            (mem_props_.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    return UINT32_MAX;
}

bool TextureManager::create_staging_buffer(
    size_t          byte_size,
    const void*     data,
    VkBuffer&       out_buffer,
    VkDeviceMemory& out_memory
) const {
    out_buffer = VK_NULL_HANDLE;
    out_memory = VK_NULL_HANDLE;

    if (device_ == VK_NULL_HANDLE || byte_size == 0u || data == nullptr) {
        return false;
    }

    VkBufferCreateInfo buf_info{};
    buf_info.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buf_info.size        = static_cast<VkDeviceSize>(byte_size);
    buf_info.usage       = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    buf_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateBuffer(device_, &buf_info, nullptr, &out_buffer) != VK_SUCCESS) {
        return false;
    }

    VkMemoryRequirements mem_req{};
    vkGetBufferMemoryRequirements(device_, out_buffer, &mem_req);

    const uint32_t mem_type = find_memory_type(
        mem_req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    if (mem_type == UINT32_MAX) {
        vkDestroyBuffer(device_, out_buffer, nullptr);
        out_buffer = VK_NULL_HANDLE;
        return false;
    }

    VkMemoryAllocateInfo alloc_info{};
    alloc_info.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc_info.allocationSize  = mem_req.size;
    alloc_info.memoryTypeIndex = mem_type;

    if (vkAllocateMemory(device_, &alloc_info, nullptr, &out_memory) != VK_SUCCESS) {
        vkDestroyBuffer(device_, out_buffer, nullptr);
        out_buffer = VK_NULL_HANDLE;
        return false;
    }

    if (vkBindBufferMemory(device_, out_buffer, out_memory, 0) != VK_SUCCESS) {
        destroy_staging_buffer(out_buffer, out_memory);
        out_buffer = VK_NULL_HANDLE;
        out_memory = VK_NULL_HANDLE;
        return false;
    }

    void* mapped = nullptr;
    if (vkMapMemory(device_, out_memory, 0, static_cast<VkDeviceSize>(byte_size), 0, &mapped) != VK_SUCCESS) {
        destroy_staging_buffer(out_buffer, out_memory);
        out_buffer = VK_NULL_HANDLE;
        out_memory = VK_NULL_HANDLE;
        return false;
    }
    std::memcpy(mapped, data, byte_size);
    vkUnmapMemory(device_, out_memory);
    return true;
}

void TextureManager::destroy_staging_buffer(VkBuffer buffer, VkDeviceMemory memory) const noexcept {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    if (buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device_, buffer, nullptr);
    }
    if (memory != VK_NULL_HANDLE) {
        vkFreeMemory(device_, memory, nullptr);
    }
}

void TextureManager::transition_image_layout(
    VkCommandBuffer    cmd,
    VkImage            image,
    VkImageAspectFlags aspect,
    VkImageLayout      old_layout,
    VkImageLayout      new_layout,
    uint32_t           base_mip,
    uint32_t           mip_count,
    uint32_t           base_layer,
    uint32_t           layer_count
) noexcept {
    if (cmd == VK_NULL_HANDLE || image == VK_NULL_HANDLE || old_layout == new_layout) {
        return;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout                       = old_layout;
    barrier.newLayout                       = new_layout;
    barrier.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    barrier.image                           = image;
    barrier.subresourceRange.aspectMask     = aspect;
    barrier.subresourceRange.baseMipLevel   = base_mip;
    barrier.subresourceRange.levelCount     = mip_count;
    barrier.subresourceRange.baseArrayLayer = base_layer;
    barrier.subresourceRange.layerCount     = layer_count;
    barrier.srcAccessMask                   = layout_to_access(old_layout);
    barrier.dstAccessMask                   = layout_to_access(new_layout);

    vkCmdPipelineBarrier(
        cmd,
        layout_to_stage(old_layout),
        layout_to_stage(new_layout),
        0,
        0, nullptr,
        0, nullptr,
        1, &barrier
    );
}

bool TextureManager::prepare_bcn_upload(
    uint32_t                        nvn_format,
    uint32_t                        width,
    uint32_t                        height,
    uint32_t                        mip_levels,
    uint32_t                        array_layers,
    const uint8_t*                  compressed_data,
    size_t                          compressed_size,
    bcn::DecodedSurface&            out_surface,
    std::vector<VkBufferImageCopy>& out_copy_regions
) {
    out_copy_regions.clear();
    const bcn::BcnFormat fmt = bcn::bcn_format_from_nvn(nvn_format);
    if (fmt == bcn::BcnFormat::Unknown || compressed_data == nullptr || compressed_size == 0u) {
        return false;
    }

    bcn::BcnSurfaceDesc desc{};
    desc.format       = fmt;
    desc.base_width   = width;
    desc.base_height  = height;
    desc.mip_levels   = std::max(1u, mip_levels);
    desc.array_layers = std::max(1u, array_layers);
    desc.depth        = 1u;

    const uint64_t hash = bcn::compute_texture_hash(desc, compressed_data, compressed_size);

    if (disk_cache_ && disk_cache_->load(hash, desc, out_surface)) {
        TEX_LOGI("Disk cache hit BCn: hash=%016llx (%ux%u)",
                 static_cast<unsigned long long>(hash), width, height);
    } else {
        out_surface = bcn::decode_bcn_surface(desc, compressed_data, compressed_size);
        if (!out_surface.ok) {
            TEX_LOGE("decode_bcn_surface gagal: %s", out_surface.error.c_str());
            return false;
        }
        if (disk_cache_) {
            disk_cache_->store(hash, out_surface, bcn::CacheCodec::DecodedRaw);
        }
    }

    out_copy_regions.reserve(out_surface.subresources.size());
    for (const auto& sub : out_surface.subresources) {
        VkBufferImageCopy region{};
        region.bufferOffset                    = static_cast<VkDeviceSize>(sub.dst_offset);
        region.bufferRowLength                 = sub.width;
        region.bufferImageHeight               = sub.height;
        region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel       = sub.mip_level;
        region.imageSubresource.baseArrayLayer = sub.array_layer;
        region.imageSubresource.layerCount     = 1u;
        region.imageOffset                     = {0, 0, 0};
        region.imageExtent                     = {sub.width, sub.height, 1u};
        out_copy_regions.push_back(region);
    }
    return true;
}

void TextureManager::register_memory_pool(const NVNmemoryPool* pool) {
    if (pool == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(pool_mutex_);
    registered_pools_.push_back(pool);
}

void TextureManager::unregister_memory_pool(const NVNmemoryPool* pool) {
    if (pool == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(pool_mutex_);
    registered_pools_.erase(
        std::remove(registered_pools_.begin(), registered_pools_.end(), pool),
        registered_pools_.end()
    );
}

const uint8_t* TextureManager::resolve_buffer_address(
    NVNbufferAddress address,
    size_t*          out_remaining
) const noexcept {
    if (address == 0u) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(pool_mutex_);
    for (const NVNmemoryPool* pool : registered_pools_) {
        if (pool == nullptr || pool->cpu_ptr == nullptr) {
            continue;
        }
        const uint64_t end = pool->gpu_base + pool->size_bytes;
        if (address >= pool->gpu_base && address < end) {
            const uint64_t offset = address - pool->gpu_base;
            if (out_remaining != nullptr) {
                *out_remaining = static_cast<size_t>(end - address);
            }
            return pool->cpu_ptr + offset;
        }
    }
    return nullptr;
}

bool TextureManager::submit_one_shot_copy(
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
) {
    if (device_ == VK_NULL_HANDLE || upload_cmd_pool_ == VK_NULL_HANDLE ||
        transfer_queue_ == VK_NULL_HANDLE || dst_image == VK_NULL_HANDLE ||
        regions.empty()) {
        return false;
    }

    VkBuffer staging_buf = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    if (!create_staging_buffer(staging_size, staging_data, staging_buf, staging_mem)) {
        TEX_LOGE("Gagal mengalokasikan staging buffer %zu byte.", staging_size);
        return false;
    }

    std::lock_guard<std::mutex> lock(upload_mutex_);

    VkCommandBufferAllocateInfo alloc_info{};
    alloc_info.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc_info.commandPool        = upload_cmd_pool_;
    alloc_info.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc_info.commandBufferCount = 1u;

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device_, &alloc_info, &cmd) != VK_SUCCESS) {
        destroy_staging_buffer(staging_buf, staging_mem);
        return false;
    }

    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin_info);

    transition_image_layout(
        cmd, dst_image, aspect,
        current_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        base_mip, mip_count, base_layer, layer_count
    );

    vkCmdCopyBufferToImage(
        cmd,
        staging_buf,
        dst_image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        static_cast<uint32_t>(regions.size()),
        regions.data()
    );

    transition_image_layout(
        cmd, dst_image, aspect,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        base_mip, mip_count, base_layer, layer_count
    );

    vkEndCommandBuffer(cmd);

    VkSubmitInfo submit_info{};
    submit_info.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.commandBufferCount = 1u;
    submit_info.pCommandBuffers    = &cmd;

    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    vkCreateFence(device_, &fence_info, nullptr, &fence);

    const VkResult res = vkQueueSubmit(transfer_queue_, 1u, &submit_info, fence);
    if (res == VK_SUCCESS && fence != VK_NULL_HANDLE) {
        vkWaitForFences(device_, 1u, &fence, VK_TRUE, UINT64_MAX);
    }

    if (fence != VK_NULL_HANDLE) {
        vkDestroyFence(device_, fence, nullptr);
    }
    vkFreeCommandBuffers(device_, upload_cmd_pool_, 1u, &cmd);
    destroy_staging_buffer(staging_buf, staging_mem);
    return res == VK_SUCCESS;
}

} // namespace octopath0::nvn

// ---------------------------------------------------------------------------
// Implementasi C ABI NVN Texture
// ---------------------------------------------------------------------------

extern "C" {

NVNboolean nvnTextureInitialize(NVNtexture* texture, const NVNtextureBuilder* builder) {
    if (texture == nullptr || builder == nullptr) {
        return 0;
    }

    *texture = NVNtexture{};

    auto& mgr = octopath0::nvn::TextureManager::instance();
    const VkDevice device = (builder->vk_device != VK_NULL_HANDLE) ? builder->vk_device : mgr.device();
    if (device == VK_NULL_HANDLE) {
        TEX_LOGE("nvnTextureInitialize gagal: VkDevice belum diinisialisasi.");
        return 0;
    }

    bool is_bcn = false;
    const VkFormat vk_format = mgr.resolve_effective_format(builder->format, &is_bcn);
    if (vk_format == VK_FORMAT_UNDEFINED) {
        TEX_LOGE("nvnTextureInitialize: NVNformat 0x%x tidak dikenali.", builder->format);
        return 0;
    }

    const uint32_t width  = std::max(1u, builder->width);
    const uint32_t height = std::max(1u, builder->height);
    const uint32_t levels = std::max(1u, builder->levels);

    uint32_t depth = 1u;
    uint32_t array_layers = 1u;
    VkImageCreateFlags create_flags = 0u;

    switch (builder->target) {
        case NVN_TEXTURE_TARGET_3D:
            depth = std::max(1u, builder->depth);
            array_layers = 1u;
            break;
        case NVN_TEXTURE_TARGET_1D_ARRAY:
        case NVN_TEXTURE_TARGET_2D_ARRAY:
            depth = 1u;
            array_layers = std::max(1u, builder->depth);
            break;
        case NVN_TEXTURE_TARGET_CUBEMAP:
            depth = 1u;
            array_layers = 6u;
            create_flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
            break;
        case NVN_TEXTURE_TARGET_CUBEMAP_ARRAY:
            depth = 1u;
            array_layers = std::max(6u, builder->depth);
            create_flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
            break;
        default:
            depth = 1u;
            array_layers = 1u;
            break;
    }

    const VkImageAspectFlags aspect = octopath0::nvn::format_to_aspect_mask(vk_format);
    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT
                            | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                            | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (octopath0::nvn::is_depth_format(vk_format)) {
        usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    } else if (!is_bcn || !mgr.supports_hardware_bcn()) {
        // Hasil dekode software BCn dapat juga dipakai sebagai storage/color bila dibutuhkan
        if ((builder->flags & NVN_TEXTURE_FLAGS_IMAGE) != 0u) {
            usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        }
        if ((builder->flags & NVN_TEXTURE_FLAGS_DISPLAY) != 0u) {
            usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        }
    }

    VkImageCreateInfo img_info{};
    img_info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_info.flags         = create_flags;
    img_info.imageType     = octopath0::nvn::nvn_target_to_vk_image_type(builder->target);
    img_info.format        = vk_format;
    img_info.extent        = {width, height, depth};
    img_info.mipLevels     = levels;
    img_info.arrayLayers   = array_layers;
    img_info.samples       = VK_SAMPLE_COUNT_1_BIT;
    img_info.tiling        = VK_IMAGE_TILING_OPTIMAL;
    img_info.usage         = usage;
    img_info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    img_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImage vk_image = VK_NULL_HANDLE;
    if (vkCreateImage(device, &img_info, nullptr, &vk_image) != VK_SUCCESS) {
        TEX_LOGE("vkCreateImage gagal (%ux%u, fmt=%d).", width, height, static_cast<int>(vk_format));
        return 0;
    }

    VkMemoryRequirements mem_req{};
    vkGetImageMemoryRequirements(device, vk_image, &mem_req);

    uint32_t mem_type = mgr.find_memory_type(
        mem_req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
    );
    if (mem_type == UINT32_MAX) {
        mem_type = mgr.find_memory_type(mem_req.memoryTypeBits, 0u);
    }
    if (mem_type == UINT32_MAX) {
        vkDestroyImage(device, vk_image, nullptr);
        TEX_LOGE("Tidak menemukan memory type Vulkan yang cocok untuk tekstur.");
        return 0;
    }

    VkMemoryAllocateInfo alloc_info{};
    alloc_info.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc_info.allocationSize  = mem_req.size;
    alloc_info.memoryTypeIndex = mem_type;

    VkDeviceMemory vk_memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(device, &alloc_info, nullptr, &vk_memory) != VK_SUCCESS) {
        vkDestroyImage(device, vk_image, nullptr);
        TEX_LOGE("vkAllocateMemory gagal untuk tekstur %ux%u (%llu byte).",
                 width, height, static_cast<unsigned long long>(mem_req.size));
        return 0;
    }

    if (vkBindImageMemory(device, vk_image, vk_memory, 0) != VK_SUCCESS) {
        vkDestroyImage(device, vk_image, nullptr);
        vkFreeMemory(device, vk_memory, nullptr);
        return 0;
    }

    VkImageViewCreateInfo view_info{};
    view_info.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image                           = vk_image;
    view_info.viewType                        = octopath0::nvn::nvn_target_to_vk_view_type(builder->target);
    view_info.format                          = vk_format;
    view_info.subresourceRange.aspectMask     = aspect;
    view_info.subresourceRange.baseMipLevel   = 0u;
    view_info.subresourceRange.levelCount     = levels;
    view_info.subresourceRange.baseArrayLayer = 0u;
    view_info.subresourceRange.layerCount     = array_layers;

    VkImageView vk_view = VK_NULL_HANDLE;
    if (vkCreateImageView(device, &view_info, nullptr, &vk_view) != VK_SUCCESS) {
        TEX_LOGW("vkCreateImageView gagal untuk tekstur %ux%u.", width, height);
    }

    texture->vk_device        = device;
    texture->vk_image         = vk_image;
    texture->vk_view          = vk_view;
    texture->vk_memory        = vk_memory;
    texture->vk_format        = vk_format;
    texture->vk_layout        = VK_IMAGE_LAYOUT_UNDEFINED;
    texture->vk_aspect        = aspect;
    texture->nvn_format       = builder->format;
    texture->target           = builder->target;
    texture->width            = width;
    texture->height           = height;
    texture->depth            = depth;
    texture->levels           = levels;
    texture->array_layers     = array_layers;
    texture->is_bcn_source    = is_bcn;
    texture->software_decoded = is_bcn && !mgr.supports_hardware_bcn();
    texture->initialized      = true;

    // Jika builder menunjuk NVNmemoryPool dengan data awal CPU, upload otomatis
    if (builder->memory_pool != nullptr && builder->memory_pool->cpu_ptr != nullptr &&
        is_bcn && builder->memory_offset >= 0 &&
        static_cast<size_t>(builder->memory_offset) < builder->memory_pool->size_bytes) {
        const size_t avail = builder->memory_pool->size_bytes - static_cast<size_t>(builder->memory_offset);
        const uint8_t* src_ptr = builder->memory_pool->cpu_ptr + builder->memory_offset;
        const auto fmt = octopath0::nvn::bcn::bcn_format_from_nvn(builder->format);
        octopath0::nvn::bcn::BcnSurfaceDesc desc{fmt, width, height, levels, array_layers, depth};
        const size_t expected = octopath0::nvn::bcn::compute_surface_compressed_size(desc);

        if (expected > 0u && avail >= expected) {
            if (texture->software_decoded) {
                octopath0::nvn::bcn::DecodedSurface decoded;
                std::vector<VkBufferImageCopy> regions;
                if (mgr.prepare_bcn_upload(
                        builder->format, width, height, levels, array_layers,
                        src_ptr, expected, decoded, regions
                    )) {
                    if (mgr.submit_one_shot_copy(
                            vk_image, aspect, texture->vk_layout,
                            decoded.pixels.data(), decoded.pixels.size(),
                            regions, 0u, levels, 0u, array_layers
                        )) {
                        texture->vk_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    }
                }
            } else {
                std::vector<VkBufferImageCopy> regions;
                size_t cursor = 0u;
                for (uint32_t layer = 0; layer < array_layers; ++layer) {
                    for (uint32_t mip = 0; mip < levels; ++mip) {
                        const uint32_t mw = std::max(1u, width >> mip);
                        const uint32_t mh = std::max(1u, height >> mip);
                        VkBufferImageCopy r{};
                        r.bufferOffset                    = cursor;
                        r.imageSubresource.aspectMask     = aspect;
                        r.imageSubresource.mipLevel       = mip;
                        r.imageSubresource.baseArrayLayer = layer;
                        r.imageSubresource.layerCount     = 1u;
                        r.imageExtent                     = {mw, mh, 1u};
                        regions.push_back(r);
                        cursor += octopath0::nvn::bcn::compute_mip_compressed_size(fmt, mw, mh);
                    }
                }
                if (mgr.submit_one_shot_copy(
                        vk_image, aspect, texture->vk_layout,
                        src_ptr, expected, regions, 0u, levels, 0u, array_layers
                    )) {
                    texture->vk_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
            }
        }
    }

    return 1;
}

void nvnTextureFinalize(NVNtexture* texture) {
    if (texture == nullptr || !texture->initialized) {
        return;
    }
    if (texture->vk_device != VK_NULL_HANDLE) {
        if (texture->vk_view != VK_NULL_HANDLE) {
            vkDestroyImageView(texture->vk_device, texture->vk_view, nullptr);
        }
        if (texture->vk_image != VK_NULL_HANDLE) {
            vkDestroyImage(texture->vk_device, texture->vk_image, nullptr);
        }
        if (texture->vk_memory != VK_NULL_HANDLE) {
            vkFreeMemory(texture->vk_device, texture->vk_memory, nullptr);
        }
    }
    *texture = NVNtexture{};
}

void nvnTextureWriteTexels(
    const NVNtexture*     texture,
    const NVNtextureView* view,
    const NVNcopyRegion*  region,
    const void*           data
) {
    if (texture == nullptr || !texture->initialized || data == nullptr) {
        return;
    }

    auto& mgr = octopath0::nvn::TextureManager::instance();
    uint32_t base_mip = 0u, mip_count = 1u, base_layer = 0u, layer_count = 1u;
    octopath0::nvn::resolve_view_range(
        texture, view, base_mip, mip_count, base_layer, layer_count
    );

    NVNcopyRegion copy_reg{};
    octopath0::nvn::resolve_copy_region(texture, base_mip, region, copy_reg);

    const auto* src_bytes = static_cast<const uint8_t*>(data);

    if (texture->is_bcn_source) {
        const auto bcn_fmt = octopath0::nvn::bcn::bcn_format_from_nvn(texture->nvn_format);
        if (texture->software_decoded) {
            // Jalur Mali: textureCompressionBC == VK_FALSE -> decode_bcn_surface() + disk cache
            if (region == nullptr && base_mip == 0u && base_layer == 0u &&
                mip_count == texture->levels && layer_count == texture->array_layers) {
                octopath0::nvn::bcn::BcnSurfaceDesc desc{
                    bcn_fmt, texture->width, texture->height,
                    texture->levels, texture->array_layers, texture->depth
                };
                const size_t src_sz = octopath0::nvn::bcn::compute_surface_compressed_size(desc);
                octopath0::nvn::bcn::DecodedSurface decoded;
                std::vector<VkBufferImageCopy> regions;
                if (mgr.prepare_bcn_upload(
                        texture->nvn_format, texture->width, texture->height,
                        texture->levels, texture->array_layers,
                        src_bytes, src_sz, decoded, regions
                    )) {
                    mgr.submit_one_shot_copy(
                        texture->vk_image, texture->vk_aspect, texture->vk_layout,
                        decoded.pixels.data(), decoded.pixels.size(),
                        regions, 0u, texture->levels, 0u, texture->array_layers
                    );
                    const_cast<NVNtexture*>(texture)->vk_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
            } else {
                const size_t src_sz = octopath0::nvn::bcn::compute_mip_compressed_size(
                    bcn_fmt, copy_reg.width, copy_reg.height
                );
                auto decoded = octopath0::nvn::bcn::decode_bcn_region(
                    bcn_fmt, copy_reg.width, copy_reg.height,
                    base_mip, base_layer, src_bytes, src_sz
                );
                if (decoded.ok) {
                    VkBufferImageCopy r{};
                    r.bufferOffset                    = 0u;
                    r.bufferRowLength                 = copy_reg.width;
                    r.bufferImageHeight               = copy_reg.height;
                    r.imageSubresource.aspectMask     = texture->vk_aspect;
                    r.imageSubresource.mipLevel       = base_mip;
                    r.imageSubresource.baseArrayLayer = base_layer;
                    r.imageSubresource.layerCount     = 1u;
                    r.imageOffset                     = {copy_reg.xoffset, copy_reg.yoffset, copy_reg.zoffset};
                    r.imageExtent                     = {copy_reg.width, copy_reg.height, copy_reg.depth};

                    std::vector<VkBufferImageCopy> regions{r};
                    mgr.submit_one_shot_copy(
                        texture->vk_image, texture->vk_aspect, texture->vk_layout,
                        decoded.pixels.data(), decoded.pixels.size(),
                        regions, base_mip, 1u, base_layer, 1u
                    );
                    const_cast<NVNtexture*>(texture)->vk_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
            }
            return;
        }

        // Hardware BCn tersedia -> salin langsung blok terkompresi
        const size_t src_sz = octopath0::nvn::bcn::compute_mip_compressed_size(
            bcn_fmt, copy_reg.width, copy_reg.height
        );
        VkBufferImageCopy r{};
        r.bufferOffset                    = 0u;
        r.imageSubresource.aspectMask     = texture->vk_aspect;
        r.imageSubresource.mipLevel       = base_mip;
        r.imageSubresource.baseArrayLayer = base_layer;
        r.imageSubresource.layerCount     = 1u;
        r.imageOffset                     = {copy_reg.xoffset, copy_reg.yoffset, copy_reg.zoffset};
        r.imageExtent                     = {copy_reg.width, copy_reg.height, copy_reg.depth};
        std::vector<VkBufferImageCopy> regions{r};
        mgr.submit_one_shot_copy(
            texture->vk_image, texture->vk_aspect, texture->vk_layout,
            src_bytes, src_sz, regions, base_mip, 1u, base_layer, 1u
        );
        const_cast<NVNtexture*>(texture)->vk_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return;
    }

    // Format tak terkompresi
    const uint32_t bpp = octopath0::nvn::TextureManager::uncompressed_pixel_bytes(texture->nvn_format);
    const size_t byte_size = static_cast<size_t>(copy_reg.width) * copy_reg.height * copy_reg.depth * bpp;

    VkBufferImageCopy r{};
    r.bufferOffset                    = 0u;
    r.bufferRowLength                 = copy_reg.width;
    r.bufferImageHeight               = copy_reg.height;
    r.imageSubresource.aspectMask     = texture->vk_aspect;
    r.imageSubresource.mipLevel       = base_mip;
    r.imageSubresource.baseArrayLayer = base_layer;
    r.imageSubresource.layerCount     = 1u;
    r.imageOffset                     = {copy_reg.xoffset, copy_reg.yoffset, copy_reg.zoffset};
    r.imageExtent                     = {copy_reg.width, copy_reg.height, copy_reg.depth};

    std::vector<VkBufferImageCopy> regions{r};
    mgr.submit_one_shot_copy(
        texture->vk_image, texture->vk_aspect, texture->vk_layout,
        src_bytes, byte_size, regions, base_mip, 1u, base_layer, 1u
    );
    const_cast<NVNtexture*>(texture)->vk_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void nvnCommandBufferCopyBufferToTexture(
    NVNcommandBuffer*     cmd_buf,
    NVNbufferAddress      src,
    const NVNtexture*     dst_texture,
    const NVNtextureView* dst_view,
    const NVNcopyRegion*  dst_region,
    int                   /*flags*/
) {
    if (cmd_buf == nullptr || cmd_buf->vk_cmd == VK_NULL_HANDLE ||
        dst_texture == nullptr || !dst_texture->initialized || src == 0u) {
        return;
    }

    auto& mgr = octopath0::nvn::TextureManager::instance();
    size_t remaining = 0u;
    const uint8_t* cpu_src = mgr.resolve_buffer_address(src, &remaining);
    if (cpu_src == nullptr) {
        TEX_LOGW("nvnCommandBufferCopyBufferToTexture: NVNbufferAddress 0x%llx tidak terpetakan ke pool.",
                 static_cast<unsigned long long>(src));
        return;
    }

    uint32_t base_mip = 0u, mip_count = 1u, base_layer = 0u, layer_count = 1u;
    octopath0::nvn::resolve_view_range(
        dst_texture, dst_view, base_mip, mip_count, base_layer, layer_count
    );

    NVNcopyRegion copy_reg{};
    octopath0::nvn::resolve_copy_region(dst_texture, base_mip, dst_region, copy_reg);

    std::vector<VkBufferImageCopy> regions;
    const void* staging_payload = nullptr;
    size_t staging_bytes = 0u;
    octopath0::nvn::bcn::DecodedSurface decoded;

    if (dst_texture->is_bcn_source && dst_texture->software_decoded) {
        const auto bcn_fmt = octopath0::nvn::bcn::bcn_format_from_nvn(dst_texture->nvn_format);
        if (dst_region == nullptr && mip_count > 1u) {
            const uint32_t view_w = std::max(1u, dst_texture->width >> base_mip);
            const uint32_t view_h = std::max(1u, dst_texture->height >> base_mip);
            octopath0::nvn::bcn::BcnSurfaceDesc desc{
                bcn_fmt, view_w, view_h,
                mip_count, layer_count, 1u
            };
            const size_t src_needed = octopath0::nvn::bcn::compute_surface_compressed_size(desc);
            if (remaining < src_needed) {
                TEX_LOGE("Sumber BCn di pool terlalu kecil: avail=%zu < need=%zu", remaining, src_needed);
                return;
            }
            if (!mgr.prepare_bcn_upload(
                    dst_texture->nvn_format, view_w, view_h,
                    mip_count, layer_count, cpu_src, src_needed, decoded, regions
                )) {
                return;
            }
            for (auto& r : regions) {
                r.imageSubresource.mipLevel       += base_mip;
                r.imageSubresource.baseArrayLayer += base_layer;
            }
        } else {
            const size_t src_needed = octopath0::nvn::bcn::compute_mip_compressed_size(
                bcn_fmt, copy_reg.width, copy_reg.height
            );
            if (remaining < src_needed) {
                TEX_LOGE("Sumber region BCn di pool terlalu kecil: avail=%zu < need=%zu",
                         remaining, src_needed);
                return;
            }
            decoded = octopath0::nvn::bcn::decode_bcn_region(
                bcn_fmt, copy_reg.width, copy_reg.height,
                base_mip, base_layer, cpu_src, src_needed
            );
            if (!decoded.ok) {
                TEX_LOGE("decode_bcn_region gagal: %s", decoded.error.c_str());
                return;
            }
            VkBufferImageCopy r{};
            r.bufferOffset                    = 0u;
            r.bufferRowLength                 = copy_reg.width;
            r.bufferImageHeight               = copy_reg.height;
            r.imageSubresource.aspectMask     = dst_texture->vk_aspect;
            r.imageSubresource.mipLevel       = base_mip;
            r.imageSubresource.baseArrayLayer = base_layer;
            r.imageSubresource.layerCount     = 1u;
            r.imageOffset                     = {copy_reg.xoffset, copy_reg.yoffset, copy_reg.zoffset};
            r.imageExtent                     = {copy_reg.width, copy_reg.height, copy_reg.depth};
            regions.push_back(r);
        }
        staging_payload = decoded.pixels.data();
        staging_bytes   = decoded.pixels.size();
    } else if (dst_texture->is_bcn_source) {
        const auto bcn_fmt = octopath0::nvn::bcn::bcn_format_from_nvn(dst_texture->nvn_format);
        const size_t src_needed = octopath0::nvn::bcn::compute_mip_compressed_size(
            bcn_fmt, copy_reg.width, copy_reg.height
        );
        if (remaining < src_needed) {
            return;
        }
        VkBufferImageCopy r{};
        r.bufferOffset                    = 0u;
        r.imageSubresource.aspectMask     = dst_texture->vk_aspect;
        r.imageSubresource.mipLevel       = base_mip;
        r.imageSubresource.baseArrayLayer = base_layer;
        r.imageSubresource.layerCount     = 1u;
        r.imageOffset                     = {copy_reg.xoffset, copy_reg.yoffset, copy_reg.zoffset};
        r.imageExtent                     = {copy_reg.width, copy_reg.height, copy_reg.depth};
        regions.push_back(r);
        staging_payload = cpu_src;
        staging_bytes   = src_needed;
    } else {
        const uint32_t bpp = octopath0::nvn::TextureManager::uncompressed_pixel_bytes(dst_texture->nvn_format);
        const size_t src_needed =
            static_cast<size_t>(copy_reg.width) * copy_reg.height * copy_reg.depth * bpp;
        if (remaining < src_needed) {
            return;
        }
        VkBufferImageCopy r{};
        r.bufferOffset                    = 0u;
        r.bufferRowLength                 = copy_reg.width;
        r.bufferImageHeight               = copy_reg.height;
        r.imageSubresource.aspectMask     = dst_texture->vk_aspect;
        r.imageSubresource.mipLevel       = base_mip;
        r.imageSubresource.baseArrayLayer = base_layer;
        r.imageSubresource.layerCount     = 1u;
        r.imageOffset                     = {copy_reg.xoffset, copy_reg.yoffset, copy_reg.zoffset};
        r.imageExtent                     = {copy_reg.width, copy_reg.height, copy_reg.depth};
        regions.push_back(r);
        staging_payload = cpu_src;
        staging_bytes   = src_needed;
    }

    VkBuffer staging_buf = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    if (!mgr.create_staging_buffer(staging_bytes, staging_payload, staging_buf, staging_mem)) {
        TEX_LOGE("Gagal membuat staging buffer untuk copyBufferToTexture (%zu byte).", staging_bytes);
        return;
    }

    octopath0::nvn::TextureManager::transition_image_layout(
        cmd_buf->vk_cmd,
        dst_texture->vk_image,
        dst_texture->vk_aspect,
        dst_texture->vk_layout,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        base_mip, mip_count, base_layer, layer_count
    );

    vkCmdCopyBufferToImage(
        cmd_buf->vk_cmd,
        staging_buf,
        dst_texture->vk_image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        static_cast<uint32_t>(regions.size()),
        regions.data()
    );

    octopath0::nvn::TextureManager::transition_image_layout(
        cmd_buf->vk_cmd,
        dst_texture->vk_image,
        dst_texture->vk_aspect,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        base_mip, mip_count, base_layer, layer_count
    );

    const_cast<NVNtexture*>(dst_texture)->vk_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    cmd_buf->transient_staging.push_back({staging_buf, staging_mem, staging_bytes});
}

} // extern "C"
