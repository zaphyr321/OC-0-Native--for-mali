#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "../nnsdk_export.hpp"

// ---------------------------------------------------------------------------
// Definisi Tipe NVN Minimal (C ABI kompatibel untuk nvnProgram*)
// ---------------------------------------------------------------------------

using NVNboolean       = uint8_t;
using NVNbufferAddress = uint64_t;

enum NVNshaderStage : uint32_t {
    NVN_SHADER_STAGE_VERTEX          = 0,
    NVN_SHADER_STAGE_FRAGMENT        = 1,
    NVN_SHADER_STAGE_GEOMETRY        = 2,
    NVN_SHADER_STAGE_TESS_CONTROL    = 3,
    NVN_SHADER_STAGE_TESS_EVALUATION = 4,
    NVN_SHADER_STAGE_COMPUTE         = 5,
};

struct NVNshaderData {
    NVNbufferAddress data    = 0;
    const void*      control = nullptr;
};

struct NVNprogram {
    static constexpr uint32_t kMaxStages = 6u;
    VkDevice       vk_device = VK_NULL_HANDLE;
    VkShaderModule stage_modules[kMaxStages]{};
    uint64_t       stage_hashes[kMaxStages]{};
    uint32_t       active_stage_mask = 0u;
    bool           initialized       = false;
};

namespace octopath0::nvn {

enum class ShaderStage : uint32_t {
    Vertex          = 0,
    Fragment        = 1,
    Geometry        = 2,
    TessControl     = 3,
    TessEvaluation  = 4,
    Compute         = 5,
};

/**
 * Metadata hasil inspeksi header/bytecode Maxwell (sm_50).
 */
struct MaxwellShaderInfo {
    ShaderStage stage                = ShaderStage::Vertex;
    uint32_t    instruction_count    = 0;
    uint32_t    local_size_x         = 1;
    uint32_t    local_size_y         = 1;
    uint32_t    local_size_z         = 1;
    bool        is_already_spirv     = false;
    bool        has_valid_sph_header = false;
};

/**
 * Header biner file cache SPIR-V di penyimpanan lokal Android.
 */
struct alignas(8) SpirvDiskHeader {
    uint32_t magic            = 0x5053304Fu; // "O0SP"
    uint32_t version          = 1u;
    uint32_t stage            = 0u;
    uint32_t word_count       = 0u;
    uint64_t source_hash      = 0u;
    uint64_t payload_checksum = 0u; // FNV-1a 64-bit dari words SPIR-V
};

struct ShaderCacheStats {
    uint64_t spirv_hits      = 0;
    uint64_t spirv_misses    = 0;
    uint64_t spirv_compiled  = 0;
    uint64_t pipeline_flushes = 0;
};

/**
 * Callback opsional untuk memasang translator ISA Maxwell (sm_50) -> SPIR-V
 * penuh dari luar tanpa mengubah layer cache & pipeline Vulkan.
 */
using MaxwellTranslatorFn = std::function<bool(
    ShaderStage            stage,
    const uint8_t*         maxwell_code,
    size_t                 maxwell_size,
    const void*            control_data,
    std::vector<uint32_t>& out_spirv
)>;

/**
 * Pengelola kompilasi shader NVN (Maxwell sm_50 / SPIR-V passthrough) ke SPIR-V
 * dengan disk cache biner SPIR-V (hash FNV-1a 64-bit) serta persistensi
 * VkPipelineCache di penyimpanan lokal Android untuk mencegah shader stutter
 * pada Octopath Traveler 0 (Unreal Engine 5.4.2).
 */
class OCTOPATH0_NNSDK_API ShaderCacheManager {
public:
    static ShaderCacheManager& instance() noexcept;

    ShaderCacheManager() = default;
    ~ShaderCacheManager();

    bool initialize(VkDevice device, const std::string& cache_dir);
    void shutdown();

    bool is_initialized() const noexcept { return device_ != VK_NULL_HANDLE; }
    VkPipelineCache pipeline_cache() const noexcept { return pipeline_cache_; }

    /**
     * Memasang translator eksternal Maxwell sm_50 -> SPIR-V (opsional).
     */
    void set_custom_translator(MaxwellTranslatorFn translator);

    /**
     * Memvalidasi header dan magic number SPIR-V (0x07230203).
     */
    static bool validate_spirv_binary(const std::vector<uint32_t>& words) noexcept;

    /**
     * Menganalisis shader Maxwell (sm_50) / control section NVN.
     */
    static MaxwellShaderInfo inspect_maxwell_shader(
        ShaderStage    stage,
        const uint8_t* code,
        size_t         size,
        const void*    control_data
    ) noexcept;

    /**
     * Mengambil biner SPIR-V dari cache lokal atau mengompilasi/mentranslasi
     * bytecode Maxwell sm_50 menjadi modul SPIR-V 1.3 valid lalu menyimpannya
     * secara atomik ke disk cache.
     */
    bool get_or_compile_spirv(
        ShaderStage            stage,
        const uint8_t*         maxwell_code,
        size_t                 maxwell_size,
        const void*            control_data,
        std::vector<uint32_t>& out_spirv,
        uint64_t*              out_hash = nullptr
    );

    /**
     * Alias kompatibilitas untuk memanggil get_or_compile_spirv tanpa control data.
     */
    bool get_or_translate_sm50(
        ShaderStage            stage,
        const uint8_t*         maxwell_code,
        size_t                 maxwell_size,
        std::vector<uint32_t>& out_spirv
    );

    /**
     * Membuat VkShaderModule dari biner SPIR-V hasil cache/translasi.
     */
    VkShaderModule create_shader_module(const std::vector<uint32_t>& spirv) const;

    /**
     * Membuat compute/graphics pipeline memakai VkPipelineCache persisten.
     */
    bool create_compute_pipeline(
        VkPipelineLayout       layout,
        VkShaderModule         compute_module,
        const char*            entry_point,
        VkPipeline&            out_pipeline
    );

    bool create_graphics_pipeline(
        const VkGraphicsPipelineCreateInfo& create_info,
        VkPipeline&                         out_pipeline
    );

    /**
     * Menyimpan VkPipelineCache ke penyimpanan lokal secara atomik (.tmp -> rename).
     */
    bool flush_pipeline_cache();

    /**
     * Menggabungkan pipeline cache lain (mis. cache worker thread) ke cache utama.
     */
    bool merge_pipeline_cache(VkPipelineCache other_cache);

    ShaderCacheStats stats() const noexcept;

private:
    static uint64_t hash_shader_fnv1a(
        ShaderStage    stage,
        const uint8_t* code,
        size_t         size,
        const void*    control_data
    ) noexcept;

    bool load_spirv_from_disk(uint64_t hash, ShaderStage stage, std::vector<uint32_t>& out_spirv) const;
    bool store_spirv_to_disk(uint64_t hash, ShaderStage stage, const std::vector<uint32_t>& spirv) const;
    static void emit_spirv_module(const MaxwellShaderInfo& info, std::vector<uint32_t>& out_spirv);

    std::string spirv_path(uint64_t hash, ShaderStage stage) const;
    std::string pipeline_cache_path() const;

    VkDevice              device_          = VK_NULL_HANDLE;
    VkPipelineCache       pipeline_cache_  = VK_NULL_HANDLE;
    std::string           cache_dir_;
    MaxwellTranslatorFn   custom_translator_;
    mutable std::mutex    mutex_;
    bool                  pipeline_dirty_  = false;
    std::atomic<uint64_t> spirv_hits_{0};
    std::atomic<uint64_t> spirv_misses_{0};
    std::atomic<uint64_t> spirv_compiled_{0};
    std::atomic<uint64_t> pipeline_flushes_{0};
};

} // namespace octopath0::nvn

// ---------------------------------------------------------------------------
// Entry Point C ABI NVN Program / Shader
// ---------------------------------------------------------------------------
extern "C" {

OCTOPATH0_NNSDK_API NVNboolean nvnProgramInitialize(NVNprogram* program, VkDevice device);

OCTOPATH0_NNSDK_API NVNboolean nvnProgramSetShaders(
    NVNprogram*          program,
    int                  count,
    const NVNshaderData* stage_data
);

OCTOPATH0_NNSDK_API void nvnProgramFinalize(NVNprogram* program);

} // extern "C"
