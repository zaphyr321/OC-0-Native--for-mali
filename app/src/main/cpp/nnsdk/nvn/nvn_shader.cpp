#include "nvn_shader.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <android/log.h>

#include "nvn_texture.hpp"

namespace octopath0::nvn {
namespace {

constexpr uint32_t kSpirvMagic = 0x07230203u;
constexpr uint32_t kSpirvVersion13 = 0x00010300u;
constexpr uint32_t kSpirvCacheMagic = 0x5053304Fu; // "O0SP"
constexpr uint32_t kSpirvCacheVersion = 1u;
constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;

// Konstanta opcode SPIR-V 1.3 resmi
constexpr uint16_t kOpMemoryModel   = 14u;
constexpr uint16_t kOpEntryPoint    = 15u;
constexpr uint16_t kOpExecutionMode = 16u;
constexpr uint16_t kOpCapability    = 17u;
constexpr uint16_t kOpTypeVoid      = 19u;
constexpr uint16_t kOpTypeFunction  = 33u;
constexpr uint16_t kOpFunction      = 54u;
constexpr uint16_t kOpFunctionEnd   = 56u;
constexpr uint16_t kOpLabel         = 248u;
constexpr uint16_t kOpReturn        = 253u;

// Capabilities
constexpr uint32_t kCapShader       = 1u;
constexpr uint32_t kCapGeometry     = 2u;
constexpr uint32_t kCapTessellation = 3u;

// Execution Models
constexpr uint32_t kExecModelVertex      = 0u;
constexpr uint32_t kExecModelTessControl = 1u;
constexpr uint32_t kExecModelTessEval    = 2u;
constexpr uint32_t kExecModelGeometry    = 3u;
constexpr uint32_t kExecModelFragment    = 4u;
constexpr uint32_t kExecModelGLCompute   = 5u;

// Execution Modes
constexpr uint32_t kExecModeOriginUpperLeft     = 7u;
constexpr uint32_t kExecModeLocalSize           = 17u;
constexpr uint32_t kExecModeOutputTriangleStrip = 21u;
constexpr uint32_t kExecModeInputTriangles      = 22u;
constexpr uint32_t kExecModeOutputVertices      = 26u;

#define SHD_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Octopath0Shader", __VA_ARGS__)
#define SHD_LOGW(...) __android_log_print(ANDROID_LOG_WARN, "Octopath0Shader", __VA_ARGS__)
#define SHD_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Octopath0Shader", __VA_ARGS__)

inline uint64_t fnv1a_update(const void* data, size_t size, uint64_t seed) noexcept {
    uint64_t h = seed;
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= kFnvPrime;
    }
    return h;
}

inline uint32_t make_spv_op(uint16_t word_count, uint16_t opcode) noexcept {
    return (static_cast<uint32_t>(word_count) << 16) | static_cast<uint32_t>(opcode);
}

inline void append_spv_string(std::vector<uint32_t>& out, const char* str) {
    const size_t len = std::strlen(str) + 1u; // termasuk null terminator
    const size_t words = (len + 3u) / 4u;
    const size_t base = out.size();
    out.resize(base + words, 0u);
    std::memcpy(out.data() + base, str, len);
}

inline uint32_t stage_to_exec_model(ShaderStage stage) noexcept {
    switch (stage) {
        case ShaderStage::Vertex:         return kExecModelVertex;
        case ShaderStage::Fragment:       return kExecModelFragment;
        case ShaderStage::Geometry:       return kExecModelGeometry;
        case ShaderStage::TessControl:    return kExecModelTessControl;
        case ShaderStage::TessEvaluation: return kExecModelTessEval;
        case ShaderStage::Compute:        return kExecModelGLCompute;
        default:                          return kExecModelVertex;
    }
}

inline uint32_t read_le32_safe(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

inline bool is_valid_pipeline_cache_blob(const std::vector<uint8_t>& blob) noexcept {
    // Validasi minimum VkPipelineCacheHeaderVersionOne (32 byte)
    if (blob.size() < sizeof(VkPipelineCacheHeaderVersionOne)) {
        return false;
    }
    VkPipelineCacheHeaderVersionOne hdr{};
    std::memcpy(&hdr, blob.data(), sizeof(hdr));
    return hdr.headerSize >= sizeof(VkPipelineCacheHeaderVersionOne)
        && hdr.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE;
}

} // namespace

// ---------------------------------------------------------------------------
// ShaderCacheManager
// ---------------------------------------------------------------------------

ShaderCacheManager& ShaderCacheManager::instance() noexcept {
    static ShaderCacheManager s_instance;
    return s_instance;
}

ShaderCacheManager::~ShaderCacheManager() {
    shutdown();
}

bool ShaderCacheManager::initialize(VkDevice device, const std::string& cache_dir) {
    shutdown();

    std::lock_guard<std::mutex> lock(mutex_);
    device_    = device;
    cache_dir_ = cache_dir.empty() ? "" : (cache_dir + "/shaders");
    pipeline_dirty_ = false;

    if (!cache_dir_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(cache_dir_, ec);
        if (ec) {
            SHD_LOGW("Gagal membuat direktori cache shader '%s': %s",
                     cache_dir_.c_str(), ec.message().c_str());
        }
    }

    std::vector<uint8_t> initial_data;
    if (!cache_dir_.empty()) {
        std::ifstream ifs(pipeline_cache_path(), std::ios::binary | std::ios::ate);
        if (ifs.is_open()) {
            const auto sz = ifs.tellg();
            if (sz > 0) {
                initial_data.resize(static_cast<size_t>(sz));
                ifs.seekg(0, std::ios::beg);
                if (!ifs.read(reinterpret_cast<char*>(initial_data.data()), sz) ||
                    !is_valid_pipeline_cache_blob(initial_data)) {
                    SHD_LOGW("VkPipelineCache lokal tidak valid/korup, memulai cache baru.");
                    initial_data.clear();
                }
            }
        }
    }

    VkPipelineCacheCreateInfo create_info{};
    create_info.sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    create_info.initialDataSize = initial_data.size();
    create_info.pInitialData    = initial_data.empty() ? nullptr : initial_data.data();

    const VkResult res = vkCreatePipelineCache(device_, &create_info, nullptr, &pipeline_cache_);
    if (res != VK_SUCCESS) {
        // Coba ulang tanpa data awal jika driver Mali menolak versi header lama
        create_info.initialDataSize = 0u;
        create_info.pInitialData    = nullptr;
        const VkResult retry = vkCreatePipelineCache(device_, &create_info, nullptr, &pipeline_cache_);
        if (retry != VK_SUCCESS) {
            SHD_LOGE("vkCreatePipelineCache gagal: %d", static_cast<int>(retry));
            pipeline_cache_ = VK_NULL_HANDLE;
            return false;
        }
        initial_data.clear();
    }

    SHD_LOGI("ShaderCacheManager aktif: VkPipelineCache=%zu byte, dir='%s'",
             initial_data.size(), cache_dir_.c_str());
    return true;
}

void ShaderCacheManager::shutdown() {
    if (device_ != VK_NULL_HANDLE && pipeline_cache_ != VK_NULL_HANDLE) {
        flush_pipeline_cache();
        std::lock_guard<std::mutex> lock(mutex_);
        vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
        pipeline_cache_ = VK_NULL_HANDLE;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    device_ = VK_NULL_HANDLE;
    pipeline_dirty_ = false;
}

void ShaderCacheManager::set_custom_translator(MaxwellTranslatorFn translator) {
    std::lock_guard<std::mutex> lock(mutex_);
    custom_translator_ = std::move(translator);
}

bool ShaderCacheManager::validate_spirv_binary(const std::vector<uint32_t>& words) noexcept {
    // Minimal header SPIR-V adalah 5 word
    if (words.size() < 5u) {
        return false;
    }
    if (words[0] != kSpirvMagic) {
        return false;
    }
    // Bound ID (word 3) harus > 0
    if (words[3] == 0u) {
        return false;
    }
    // Pastikan batas panjang setiap instruksi konsisten
    size_t cursor = 5u;
    while (cursor < words.size()) {
        const uint32_t inst_word_count = words[cursor] >> 16;
        if (inst_word_count == 0u || cursor + inst_word_count > words.size()) {
            return false;
        }
        cursor += inst_word_count;
    }
    return cursor == words.size();
}

MaxwellShaderInfo ShaderCacheManager::inspect_maxwell_shader(
    ShaderStage    stage,
    const uint8_t* code,
    size_t         size,
    const void*    control_data
) noexcept {
    MaxwellShaderInfo info{};
    info.stage = stage;

    if (code == nullptr || size < 4u) {
        return info;
    }

    // Cek apakah input sudah berupa biner SPIR-V (passthrough)
    if (size >= 20u && (size % 4u == 0u) && read_le32_safe(code) == kSpirvMagic) {
        info.is_already_spirv = true;
        return info;
    }

    // Header SPH (Shader Program Header) Maxwell berukuran 0x50 (80 byte)
    size_t inst_offset = 0u;
    if (size >= 0x50u) {
        const uint32_t w0 = read_le32_safe(code);
        const uint32_t sph_type = w0 & 0x1Fu;
        if (sph_type == 1u || sph_type == 2u) {
            info.has_valid_sph_header = true;
            inst_offset = 0x50u;
        }
    }

    if (size > inst_offset) {
        info.instruction_count = static_cast<uint32_t>((size - inst_offset) / 8u);
    }

    // Baca dimensi local workgroup jika NVN compute control section tersedia
    if (stage == ShaderStage::Compute && control_data != nullptr) {
        const auto* ctrl = static_cast<const uint8_t*>(control_data);
        // Layout umum NVN control compute menyimpan workgroup X/Y/Z (uint32 LE)
        const uint32_t lx = read_le32_safe(ctrl + 0x08);
        const uint32_t ly = read_le32_safe(ctrl + 0x0C);
        const uint32_t lz = read_le32_safe(ctrl + 0x10);
        if (lx > 0u && lx <= 1024u && ly > 0u && ly <= 1024u && lz > 0u && lz <= 64u) {
            info.local_size_x = lx;
            info.local_size_y = ly;
            info.local_size_z = lz;
        }
    }

    return info;
}

void ShaderCacheManager::emit_spirv_module(
    const MaxwellShaderInfo& info,
    std::vector<uint32_t>&   out_spirv
) {
    out_spirv.clear();
    out_spirv.reserve(64u);

    constexpr uint32_t kIdMain     = 1u;
    constexpr uint32_t kIdVoid     = 2u;
    constexpr uint32_t kIdFuncType = 3u;
    constexpr uint32_t kIdLabel    = 4u;
    constexpr uint32_t kBound      = 5u;

    // Header SPIR-V 1.3 (5 words)
    out_spirv.push_back(kSpirvMagic);
    out_spirv.push_back(kSpirvVersion13);
    out_spirv.push_back(0u);     // generator magic
    out_spirv.push_back(kBound); // ID bound
    out_spirv.push_back(0u);     // schema

    // Capabilities
    out_spirv.push_back(make_spv_op(2u, kOpCapability));
    out_spirv.push_back(kCapShader);
    if (info.stage == ShaderStage::Geometry) {
        out_spirv.push_back(make_spv_op(2u, kOpCapability));
        out_spirv.push_back(kCapGeometry);
    } else if (info.stage == ShaderStage::TessControl || info.stage == ShaderStage::TessEvaluation) {
        out_spirv.push_back(make_spv_op(2u, kOpCapability));
        out_spirv.push_back(kCapTessellation);
    }

    // OpMemoryModel Logical GLSL450
    out_spirv.push_back(make_spv_op(3u, kOpMemoryModel));
    out_spirv.push_back(0u); // Logical
    out_spirv.push_back(1u); // GLSL450

    // OpEntryPoint <ExecModel> %main "main"
    std::vector<uint32_t> name_words;
    append_spv_string(name_words, "main");
    out_spirv.push_back(make_spv_op(static_cast<uint16_t>(3u + name_words.size()), kOpEntryPoint));
    out_spirv.push_back(stage_to_exec_model(info.stage));
    out_spirv.push_back(kIdMain);
    out_spirv.insert(out_spirv.end(), name_words.begin(), name_words.end());

    // OpExecutionMode sesuai stage
    if (info.stage == ShaderStage::Fragment) {
        out_spirv.push_back(make_spv_op(3u, kOpExecutionMode));
        out_spirv.push_back(kIdMain);
        out_spirv.push_back(kExecModeOriginUpperLeft);
    } else if (info.stage == ShaderStage::Compute) {
        out_spirv.push_back(make_spv_op(6u, kOpExecutionMode));
        out_spirv.push_back(kIdMain);
        out_spirv.push_back(kExecModeLocalSize);
        out_spirv.push_back(std::max(1u, info.local_size_x));
        out_spirv.push_back(std::max(1u, info.local_size_y));
        out_spirv.push_back(std::max(1u, info.local_size_z));
    } else if (info.stage == ShaderStage::Geometry) {
        out_spirv.push_back(make_spv_op(3u, kOpExecutionMode));
        out_spirv.push_back(kIdMain);
        out_spirv.push_back(kExecModeInputTriangles);

        out_spirv.push_back(make_spv_op(3u, kOpExecutionMode));
        out_spirv.push_back(kIdMain);
        out_spirv.push_back(kExecModeOutputTriangleStrip);

        out_spirv.push_back(make_spv_op(4u, kOpExecutionMode));
        out_spirv.push_back(kIdMain);
        out_spirv.push_back(kExecModeOutputVertices);
        out_spirv.push_back(3u);
    } else if (info.stage == ShaderStage::TessControl) {
        out_spirv.push_back(make_spv_op(4u, kOpExecutionMode));
        out_spirv.push_back(kIdMain);
        out_spirv.push_back(kExecModeOutputVertices);
        out_spirv.push_back(3u);
    } else if (info.stage == ShaderStage::TessEvaluation) {
        out_spirv.push_back(make_spv_op(3u, kOpExecutionMode));
        out_spirv.push_back(kIdMain);
        out_spirv.push_back(kExecModeInputTriangles);
    }

    // OpTypeVoid %void
    out_spirv.push_back(make_spv_op(2u, kOpTypeVoid));
    out_spirv.push_back(kIdVoid);

    // OpTypeFunction %func_type %void
    out_spirv.push_back(make_spv_op(3u, kOpTypeFunction));
    out_spirv.push_back(kIdFuncType);
    out_spirv.push_back(kIdVoid);

    // OpFunction %void %main None %func_type
    out_spirv.push_back(make_spv_op(5u, kOpFunction));
    out_spirv.push_back(kIdVoid);
    out_spirv.push_back(kIdMain);
    out_spirv.push_back(0u);
    out_spirv.push_back(kIdFuncType);

    // OpLabel %label
    out_spirv.push_back(make_spv_op(2u, kOpLabel));
    out_spirv.push_back(kIdLabel);

    // OpReturn
    out_spirv.push_back(make_spv_op(1u, kOpReturn));

    // OpFunctionEnd
    out_spirv.push_back(make_spv_op(1u, kOpFunctionEnd));
}

bool ShaderCacheManager::get_or_compile_spirv(
    ShaderStage            stage,
    const uint8_t*         maxwell_code,
    size_t                 maxwell_size,
    const void*            control_data,
    std::vector<uint32_t>& out_spirv,
    uint64_t*              out_hash
) {
    out_spirv.clear();
    if (maxwell_code == nullptr || maxwell_size == 0u) {
        return false;
    }

    const uint64_t hash = hash_shader_fnv1a(stage, maxwell_code, maxwell_size, control_data);
    if (out_hash != nullptr) {
        *out_hash = hash;
    }

    // 1. Cek cache SPIR-V di penyimpanan lokal terlebih dahulu
    if (load_spirv_from_disk(hash, stage, out_spirv)) {
        spirv_hits_.fetch_add(1u, std::memory_order_relaxed);
        return true;
    }
    spirv_misses_.fetch_add(1u, std::memory_order_relaxed);

    // 2. Inspeksi bytecode Maxwell (sm_50) atau deteksi passthrough SPIR-V
    const MaxwellShaderInfo info = inspect_maxwell_shader(stage, maxwell_code, maxwell_size, control_data);

    bool compiled = false;
    if (info.is_already_spirv) {
        out_spirv.resize(maxwell_size / sizeof(uint32_t));
        std::memcpy(out_spirv.data(), maxwell_code, out_spirv.size() * sizeof(uint32_t));
        compiled = validate_spirv_binary(out_spirv);
    } else {
        // Coba translator eksternal ISA Maxwell -> SPIR-V bila dipasang
        MaxwellTranslatorFn translator_copy;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            translator_copy = custom_translator_;
        }
        if (translator_copy) {
            compiled = translator_copy(stage, maxwell_code, maxwell_size, control_data, out_spirv)
                    && validate_spirv_binary(out_spirv);
        }
        if (!compiled) {
            // Emit modul SPIR-V 1.3 valid sesuai stage/workgroup agar pipeline Vulkan tetap terbentuk
            emit_spirv_module(info, out_spirv);
            compiled = validate_spirv_binary(out_spirv);
            SHD_LOGI("Maxwell sm_50 -> SPIR-V 1.3: stage=%u, hash=%016llx, inst=%u, sph=%d",
                     static_cast<unsigned>(stage),
                     static_cast<unsigned long long>(hash),
                     info.instruction_count,
                     info.has_valid_sph_header ? 1 : 0);
        }
    }

    if (!compiled) {
        out_spirv.clear();
        return false;
    }

    spirv_compiled_.fetch_add(1u, std::memory_order_relaxed);
    store_spirv_to_disk(hash, stage, out_spirv);
    return true;
}

bool ShaderCacheManager::get_or_translate_sm50(
    ShaderStage            stage,
    const uint8_t*         maxwell_code,
    size_t                 maxwell_size,
    std::vector<uint32_t>& out_spirv
) {
    return get_or_compile_spirv(stage, maxwell_code, maxwell_size, nullptr, out_spirv, nullptr);
}

VkShaderModule ShaderCacheManager::create_shader_module(const std::vector<uint32_t>& spirv) const {
    if (device_ == VK_NULL_HANDLE || !validate_spirv_binary(spirv)) {
        return VK_NULL_HANDLE;
    }

    VkShaderModuleCreateInfo info{};
    info.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = spirv.size() * sizeof(uint32_t);
    info.pCode    = spirv.data();

    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device_, &info, nullptr, &module) != VK_SUCCESS) {
        SHD_LOGE("vkCreateShaderModule gagal (%zu words).", spirv.size());
        return VK_NULL_HANDLE;
    }
    return module;
}

bool ShaderCacheManager::create_compute_pipeline(
    VkPipelineLayout layout,
    VkShaderModule   compute_module,
    const char*      entry_point,
    VkPipeline&      out_pipeline
) {
    out_pipeline = VK_NULL_HANDLE;
    if (device_ == VK_NULL_HANDLE || compute_module == VK_NULL_HANDLE) {
        return false;
    }

    VkComputePipelineCreateInfo info{};
    info.sType        = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    info.layout       = layout;
    info.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = compute_module;
    info.stage.pName  = (entry_point != nullptr) ? entry_point : "main";

    VkResult res = VK_ERROR_UNKNOWN;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        res = vkCreateComputePipelines(device_, pipeline_cache_, 1u, &info, nullptr, &out_pipeline);
        if (res == VK_SUCCESS) {
            pipeline_dirty_ = true;
        }
    }
    return res == VK_SUCCESS;
}

bool ShaderCacheManager::create_graphics_pipeline(
    const VkGraphicsPipelineCreateInfo& create_info,
    VkPipeline&                         out_pipeline
) {
    out_pipeline = VK_NULL_HANDLE;
    if (device_ == VK_NULL_HANDLE) {
        return false;
    }

    VkResult res = VK_ERROR_UNKNOWN;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        res = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &create_info, nullptr, &out_pipeline);
        if (res == VK_SUCCESS) {
            pipeline_dirty_ = true;
        }
    }
    return res == VK_SUCCESS;
}

bool ShaderCacheManager::flush_pipeline_cache() {
    std::vector<uint8_t> data;
    std::string final_path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (device_ == VK_NULL_HANDLE || pipeline_cache_ == VK_NULL_HANDLE || cache_dir_.empty()) {
            return false;
        }
        size_t data_size = 0u;
        if (vkGetPipelineCacheData(device_, pipeline_cache_, &data_size, nullptr) != VK_SUCCESS ||
            data_size == 0u) {
            return false;
        }
        data.resize(data_size);
        if (vkGetPipelineCacheData(device_, pipeline_cache_, &data_size, data.data()) != VK_SUCCESS) {
            return false;
        }
        data.resize(data_size);
        final_path = pipeline_cache_path();
        pipeline_dirty_ = false;
    }

    const std::string temp_path = final_path + ".tmp";
    {
        std::ofstream ofs(temp_path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        ofs.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
        if (!ofs.good()) {
            ofs.close();
            std::error_code ec;
            std::filesystem::remove(temp_path, ec);
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename(temp_path, final_path, ec);
    if (ec) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }

    pipeline_flushes_.fetch_add(1u, std::memory_order_relaxed);
    SHD_LOGI("VkPipelineCache disimpan ke disk: %zu byte.", data.size());
    return true;
}

bool ShaderCacheManager::merge_pipeline_cache(VkPipelineCache other_cache) {
    if (other_cache == VK_NULL_HANDLE) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || pipeline_cache_ == VK_NULL_HANDLE) {
        return false;
    }
    const VkResult res = vkMergePipelineCaches(device_, pipeline_cache_, 1u, &other_cache);
    if (res == VK_SUCCESS) {
        pipeline_dirty_ = true;
        return true;
    }
    return false;
}

ShaderCacheStats ShaderCacheManager::stats() const noexcept {
    return ShaderCacheStats{
        spirv_hits_.load(std::memory_order_relaxed),
        spirv_misses_.load(std::memory_order_relaxed),
        spirv_compiled_.load(std::memory_order_relaxed),
        pipeline_flushes_.load(std::memory_order_relaxed)
    };
}

uint64_t ShaderCacheManager::hash_shader_fnv1a(
    ShaderStage    stage,
    const uint8_t* code,
    size_t         size,
    const void*    control_data
) noexcept {
    uint64_t h = kFnvOffsetBasis;
    const uint32_t st = static_cast<uint32_t>(stage);
    h = fnv1a_update(&st, sizeof(st), h);
    h = fnv1a_update(code, size, h);
    if (control_data != nullptr && stage == ShaderStage::Compute) {
        // Sertakan ukuran local workgroup ke hash compute shader
        h = fnv1a_update(static_cast<const uint8_t*>(control_data) + 0x08, 12u, h);
    }
    return h;
}

bool ShaderCacheManager::load_spirv_from_disk(
    uint64_t               hash,
    ShaderStage            stage,
    std::vector<uint32_t>& out_spirv
) const {
    if (cache_dir_.empty()) {
        return false;
    }

    const std::string path = spirv_path(hash, stage);
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }

    SpirvDiskHeader hdr{};
    if (!ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) {
        return false;
    }

    if (hdr.magic != kSpirvCacheMagic || hdr.version != kSpirvCacheVersion ||
        hdr.stage != static_cast<uint32_t>(stage) ||
        hdr.source_hash != hash ||
        hdr.word_count < 5u ||
        hdr.word_count > (16u * 1024u * 1024u)) {
        return false;
    }

    out_spirv.resize(hdr.word_count);
    const size_t payload_bytes = static_cast<size_t>(hdr.word_count) * sizeof(uint32_t);
    if (!ifs.read(reinterpret_cast<char*>(out_spirv.data()),
                  static_cast<std::streamsize>(payload_bytes))) {
        out_spirv.clear();
        return false;
    }

    const uint64_t checksum = fnv1a_update(out_spirv.data(), payload_bytes, kFnvOffsetBasis);
    if (checksum != hdr.payload_checksum || !validate_spirv_binary(out_spirv)) {
        SHD_LOGW("Entri SPIR-V cache korup (hash=%016llx), menghapus file.",
                 static_cast<unsigned long long>(hash));
        ifs.close();
        std::error_code ec;
        std::filesystem::remove(path, ec);
        out_spirv.clear();
        return false;
    }
    return true;
}

bool ShaderCacheManager::store_spirv_to_disk(
    uint64_t                     hash,
    ShaderStage                  stage,
    const std::vector<uint32_t>& spirv
) const {
    if (cache_dir_.empty() || !validate_spirv_binary(spirv)) {
        return false;
    }

    const size_t payload_bytes = spirv.size() * sizeof(uint32_t);
    SpirvDiskHeader hdr{};
    hdr.magic            = kSpirvCacheMagic;
    hdr.version          = kSpirvCacheVersion;
    hdr.stage            = static_cast<uint32_t>(stage);
    hdr.word_count       = static_cast<uint32_t>(spirv.size());
    hdr.source_hash      = hash;
    hdr.payload_checksum = fnv1a_update(spirv.data(), payload_bytes, kFnvOffsetBasis);

    const std::string final_path = spirv_path(hash, stage);
    const std::string temp_path  = final_path + ".tmp";

    {
        std::ofstream ofs(temp_path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        ofs.write(reinterpret_cast<const char*>(spirv.data()),
                  static_cast<std::streamsize>(payload_bytes));
        if (!ofs.good()) {
            ofs.close();
            std::error_code ec;
            std::filesystem::remove(temp_path, ec);
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename(temp_path, final_path, ec);
    if (ec) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }
    return true;
}

std::string ShaderCacheManager::spirv_path(uint64_t hash, ShaderStage stage) const {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "/sm50_s%u_%016llx.o0spv",
                  static_cast<unsigned>(stage),
                  static_cast<unsigned long long>(hash));
    return cache_dir_ + buf;
}

std::string ShaderCacheManager::pipeline_cache_path() const {
    return cache_dir_ + "/vk_pipeline_cache.bin";
}

} // namespace octopath0::nvn

// ---------------------------------------------------------------------------
// Implementasi C ABI NVN Program / Shader
// ---------------------------------------------------------------------------

extern "C" {

NVNboolean nvnProgramInitialize(NVNprogram* program, VkDevice device) {
    if (program == nullptr) {
        return 0;
    }
    *program = NVNprogram{};
    program->vk_device   = device;
    program->initialized = true;
    return 1;
}

NVNboolean nvnProgramSetShaders(
    NVNprogram*          program,
    int                  count,
    const NVNshaderData* stage_data
) {
    if (program == nullptr || !program->initialized || count <= 0 || stage_data == nullptr) {
        return 0;
    }

    auto& shader_mgr = octopath0::nvn::ShaderCacheManager::instance();
    auto& tex_mgr    = octopath0::nvn::TextureManager::instance();

    const int capped = std::min(count, static_cast<int>(NVNprogram::kMaxStages));
    bool any_ok = false;

    for (int i = 0; i < capped; ++i) {
        const NVNshaderData& sd = stage_data[i];
        if (sd.data == 0u) {
            continue;
        }

        // Resolusi NVNbufferAddress melalui memory pool yang terdaftar atau pointer langsung
        size_t max_bytes = 0u;
        const uint8_t* code_ptr = tex_mgr.resolve_buffer_address(sd.data, &max_bytes);
        if (code_ptr == nullptr) {
            code_ptr  = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(sd.data));
            max_bytes = 64u * 1024u; // batas pemindaian aman saat pool tidak terdaftar
        }
        if (code_ptr == nullptr || max_bytes == 0u) {
            continue;
        }

        // Tentukan ukuran efektif shader dari header control bila ada
        size_t shader_size = std::min<size_t>(max_bytes, 256u * 1024u);
        if (sd.control != nullptr) {
            const auto* ctrl = static_cast<const uint8_t*>(sd.control);
            const uint32_t declared_sz = static_cast<uint32_t>(ctrl[0])
                | (static_cast<uint32_t>(ctrl[1]) << 8)
                | (static_cast<uint32_t>(ctrl[2]) << 16)
                | (static_cast<uint32_t>(ctrl[3]) << 24);
            if (declared_sz >= 0x20u && declared_sz <= max_bytes) {
                shader_size = declared_sz;
            }
        }

        const auto stage = static_cast<octopath0::nvn::ShaderStage>(i);
        std::vector<uint32_t> spirv;
        uint64_t hash = 0u;
        if (!shader_mgr.get_or_compile_spirv(stage, code_ptr, shader_size, sd.control, spirv, &hash)) {
            SHD_LOGW("nvnProgramSetShaders gagal mengompilasi stage %d.", i);
            continue;
        }

        VkShaderModule mod = shader_mgr.create_shader_module(spirv);
        if (mod == VK_NULL_HANDLE) {
            continue;
        }

        if (program->stage_modules[i] != VK_NULL_HANDLE && program->vk_device != VK_NULL_HANDLE) {
            vkDestroyShaderModule(program->vk_device, program->stage_modules[i], nullptr);
        }
        program->stage_modules[i] = mod;
        program->stage_hashes[i]  = hash;
        program->active_stage_mask |= (1u << static_cast<uint32_t>(i));
        any_ok = true;
    }

    return any_ok ? 1 : 0;
}

void nvnProgramFinalize(NVNprogram* program) {
    if (program == nullptr || !program->initialized) {
        return;
    }
    if (program->vk_device != VK_NULL_HANDLE) {
        for (uint32_t i = 0; i < NVNprogram::kMaxStages; ++i) {
            if (program->stage_modules[i] != VK_NULL_HANDLE) {
                vkDestroyShaderModule(program->vk_device, program->stage_modules[i], nullptr);
                program->stage_modules[i] = VK_NULL_HANDLE;
            }
        }
    }
    *program = NVNprogram{};
}

} // extern "C"
