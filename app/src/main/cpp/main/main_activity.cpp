#define VK_USE_PLATFORM_ANDROID_KHR 1
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <android/input.h>
#include <android/log.h>
#include <android/native_window.h>
#include <vulkan/vulkan.h>

#if __has_include(<android_native_app_glue.h>)
#include <android_native_app_glue.h>
#define OCTOPATH0_USE_APP_GLUE 1
#else
#include <android/native_activity.h>
#define OCTOPATH0_USE_APP_GLUE 0
#endif

#include "elf_relocator.hpp"
#include "nso_loader.hpp"
#include "tls_patcher.hpp"

#include "nn_os.hpp"
#include <cstdio>
#include <pthread.h>
static void log_boot(const char* s){ __android_log_print(ANDROID_LOG_INFO,"Octopath0Main","%s",s); FILE* f=fopen("/sdcard/Octopath0/octopath0_log.txt","a"); if(f){fprintf(f,"[main] %s\n",s);fclose(f);} }
static void* run_nso_entry(void* arg){ auto entry=reinterpret_cast<void(*)()>(arg); log_boot("Menjalankan entry point NSO game..."); if(entry) entry(); log_boot("Entry point NSO selesai."); return nullptr; }

#include "nvn/nvn_shader.hpp"
#include "nvn/nvn_texture.hpp"

// Deklarasi simbol yang diekspor libnnsdk.so (nn_fs.cpp, nn_hid.cpp, nn_audio.cpp)
namespace octopath0::nn::fs {
using Result = uint32_t;
OCTOPATH0_NNSDK_API Result      MountFromRutasFile(const char* rutas_txt_path);
OCTOPATH0_NNSDK_API std::string GetMountPath(const char* mount_name);
} // namespace octopath0::nn::fs

namespace octopath0::nn::hid {
OCTOPATH0_NNSDK_API void InitializeNpad() noexcept;
OCTOPATH0_NNSDK_API void InitializeTouchScreen() noexcept;
OCTOPATH0_NNSDK_API void UpdateTouchPoint(int32_t finger_id, bool active, int32_t x, int32_t y, int32_t diameter) noexcept;
OCTOPATH0_NNSDK_API void ClearAllTouchPoints() noexcept;
} // namespace octopath0::nn::hid

namespace octopath0::nn::audio {
OCTOPATH0_NNSDK_API bool     InitializeAudioRenderer(uint32_t sample_rate, uint32_t channels);
OCTOPATH0_NNSDK_API uint32_t StartAudioOut() noexcept;
OCTOPATH0_NNSDK_API void     CloseAudioOut() noexcept;
} // namespace octopath0::nn::audio

namespace {

constexpr const char* kLogTag = "Octopath0Main";

struct RuntimeContext {
    VkInstance                   vk_instance      = VK_NULL_HANDLE;
    VkSurfaceKHR                 vk_surface       = VK_NULL_HANDLE;
    VkPhysicalDevice             vk_phys_device   = VK_NULL_HANDLE;
    VkDevice                     vk_device        = VK_NULL_HANDLE;
    VkQueue                      vk_queue         = VK_NULL_HANDLE;
    uint32_t                     queue_family_idx = 0u;
    std::string                  internal_dir;
    std::string                  cache_dir;
    octopath0::loader::LoadedModule main_module{};
    bool                         vulkan_ready     = false;
    bool                         game_loaded      = false;
};

RuntimeContext g_ctx;

bool init_vulkan_for_window(ANativeWindow* window) {
    if (window == nullptr || g_ctx.vulkan_ready) {
        return g_ctx.vulkan_ready;
    }

    VkApplicationInfo app_info{};
    app_info.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName   = "Octopath Traveler 0";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName        = "Unreal Engine 5.4.2";
    app_info.engineVersion      = VK_MAKE_VERSION(5, 4, 2);
    app_info.apiVersion         = VK_API_VERSION_1_1;

    const char* inst_exts[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
    };

    VkInstanceCreateInfo inst_info{};
    inst_info.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    inst_info.pApplicationInfo        = &app_info;
    inst_info.enabledExtensionCount   = 2u;
    inst_info.ppEnabledExtensionNames = inst_exts;

    if (vkCreateInstance(&inst_info, nullptr, &g_ctx.vk_instance) != VK_SUCCESS) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "vkCreateInstance gagal.");
        return false;
    }

    VkAndroidSurfaceCreateInfoKHR surf_info{};
    surf_info.sType  = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    surf_info.window = window;

    if (vkCreateAndroidSurfaceKHR(g_ctx.vk_instance, &surf_info, nullptr, &g_ctx.vk_surface) != VK_SUCCESS) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "vkCreateAndroidSurfaceKHR gagal.");
        return false;
    }

    uint32_t gpu_count = 0u;
    vkEnumeratePhysicalDevices(g_ctx.vk_instance, &gpu_count, nullptr);
    if (gpu_count == 0u) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Tidak ada GPU Vulkan yang tersedia.");
        return false;
    }
    std::vector<VkPhysicalDevice> gpus(gpu_count);
    vkEnumeratePhysicalDevices(g_ctx.vk_instance, &gpu_count, gpus.data());
    g_ctx.vk_phys_device = gpus[0];

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(g_ctx.vk_phys_device, &props);
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "GPU Vulkan aktif: %s", props.deviceName);

    uint32_t qf_count = 0u;
    vkGetPhysicalDeviceQueueFamilyProperties(g_ctx.vk_phys_device, &qf_count, nullptr);
    std::vector<VkQueueFamilyProperties> qfs(qf_count);
    vkGetPhysicalDeviceQueueFamilyProperties(g_ctx.vk_phys_device, &qf_count, qfs.data());
    for (uint32_t i = 0; i < qf_count; ++i) {
        if ((qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0u) {
            g_ctx.queue_family_idx = i;
            break;
        }
    }

    const float q_prio = 1.0f;
    VkDeviceQueueCreateInfo q_info{};
    q_info.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    q_info.queueFamilyIndex = g_ctx.queue_family_idx;
    q_info.queueCount       = 1u;
    q_info.pQueuePriorities = &q_prio;

    const char* dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dev_info{};
    dev_info.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dev_info.queueCreateInfoCount    = 1u;
    dev_info.pQueueCreateInfos       = &q_info;
    dev_info.enabledExtensionCount   = 1u;
    dev_info.ppEnabledExtensionNames = dev_exts;

    if (vkCreateDevice(g_ctx.vk_phys_device, &dev_info, nullptr, &g_ctx.vk_device) != VK_SUCCESS) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "vkCreateDevice gagal.");
        return false;
    }

    vkGetDeviceQueue(g_ctx.vk_device, g_ctx.queue_family_idx, 0u, &g_ctx.vk_queue);

    // Inisialisasi TextureManager (cek textureCompressionBC untuk Mali) & ShaderCacheManager
    octopath0::nvn::TextureManager::instance().initialize(
        g_ctx.vk_phys_device,
        g_ctx.vk_device,
        g_ctx.vk_queue,
        g_ctx.queue_family_idx,
        g_ctx.cache_dir
    );
    octopath0::nvn::ShaderCacheManager::instance().initialize(g_ctx.vk_device, g_ctx.cache_dir);

    g_ctx.vulkan_ready = true;
    return true;
}

void shutdown_vulkan() {
    if (g_ctx.vk_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(g_ctx.vk_device);
    }
    octopath0::nvn::ShaderCacheManager::instance().shutdown();
    octopath0::nvn::TextureManager::instance().shutdown();

    if (g_ctx.vk_device != VK_NULL_HANDLE) {
        vkDestroyDevice(g_ctx.vk_device, nullptr);
        g_ctx.vk_device = VK_NULL_HANDLE;
    }
    if (g_ctx.vk_surface != VK_NULL_HANDLE && g_ctx.vk_instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(g_ctx.vk_instance, g_ctx.vk_surface, nullptr);
        g_ctx.vk_surface = VK_NULL_HANDLE;
    }
    if (g_ctx.vk_instance != VK_NULL_HANDLE) {
        vkDestroyInstance(g_ctx.vk_instance, nullptr);
        g_ctx.vk_instance = VK_NULL_HANDLE;
    }
    g_ctx.vulkan_ready = false;
}

void bootstrap_game_runtime() {
    if (g_ctx.game_loaded) {
        return;
    }

    // Batasi heap awal untuk RAM 8 GB (FMallocBinned3 UE 5.4.2)
    octopath0::nn::os::SetMemoryHeapSize(octopath0::nn::os::kMaxHeapSizeBytes);

    // Mount romfs & exefs dari rutas.txt yang ditulis SetupActivity
    const std::string rutas_path = g_ctx.internal_dir + "/rutas.txt";
    if (octopath0::nn::fs::MountFromRutasFile(rutas_path.c_str()) != 0u) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "Gagal mount dari '%s'.", rutas_path.c_str());
        return;
    }

    const std::string exefs_dir = octopath0::nn::fs::GetMountPath("exefs");
    if (exefs_dir.empty()) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Path exefs kosong setelah mount.");
        return;
    }

    // 1. Muat binary exefs/main (NSO0 AArch64)
    const std::string main_nso = exefs_dir + "/main";
    if (!octopath0::loader::load_nso_or_nro(main_nso, g_ctx.main_module)) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Gagal memuat NSO0: %s", main_nso.c_str());
        return;
    }

    // 2. Relokasi ELF (MOD0 / DT_RELA / DT_JMPREL)
    const auto reloc = octopath0::loader::apply_elf_relocations_ex(
        g_ctx.main_module.base_address,
        g_ctx.main_module.mapped_size,
        g_ctx.main_module.mod0_address
    );
    if (!reloc.ok) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "Relokasi ELF melewati langkah penuh.");
    }

    // 3. Patch akses TLS AArch64 (mrs xN, tpidr_el0 / tpidrro_el0)
    octopath0::loader::patch_tls_access_ex(
        g_ctx.main_module.text.vaddr,
        g_ctx.main_module.text.mem_size
    );

    // 4. Kunci proteksi memori segmen (.text=RX, .rodata=R) + flush icache
    octopath0::loader::finalize_module_permissions(g_ctx.main_module);

    // 5. Inisialisasi HID & AAudio
    octopath0::nn::hid::InitializeNpad();
    octopath0::nn::hid::InitializeTouchScreen();
    octopath0::nn::audio::InitializeAudioRenderer(48000u, 2u);
    octopath0::nn::audio::StartAudioOut();

    g_ctx.game_loaded = true; log_boot("Bootstrap NSO OK, memulai thread CPU game..."); pthread_t gt{}; pthread_create(&gt, nullptr, run_nso_entry, reinterpret_cast<void*>(g_ctx.main_module.base_address)); pthread_detach(gt);
    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "Bootstrap selesai untuk Octopath Traveler 0 (Title ID: %s, UE %s).",
        OCTOPATH0_TITLE_ID,
        OCTOPATH0_UE_VERSION
    );
}

int32_t handle_motion_input(AInputEvent* event) {
    const int32_t action = AMotionEvent_getAction(event);
    const int32_t masked = action & AMOTION_EVENT_ACTION_MASK;
    const size_t count = AMotionEvent_getPointerCount(event);

    if (masked == AMOTION_EVENT_ACTION_CANCEL) {
        octopath0::nn::hid::ClearAllTouchPoints();
        return 1;
    }

    const int32_t action_idx =
        (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;

    for (size_t i = 0; i < count; ++i) {
        const int32_t pid = AMotionEvent_getPointerId(event, i);
        const int32_t x   = static_cast<int32_t>(AMotionEvent_getX(event, i));
        const int32_t y   = static_cast<int32_t>(AMotionEvent_getY(event, i));
        const bool is_up  = (masked == AMOTION_EVENT_ACTION_UP)
                         || (masked == AMOTION_EVENT_ACTION_POINTER_UP && static_cast<int32_t>(i) == action_idx);
        octopath0::nn::hid::UpdateTouchPoint(pid, !is_up, x, y, 24);
    }
    return 1;
}

} // namespace

#if OCTOPATH0_USE_APP_GLUE

static void on_app_cmd(struct android_app* app, int32_t cmd) {
    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            if (app->window != nullptr) {
                init_vulkan_for_window(app->window);
                bootstrap_game_runtime();
            }
            break;

        case APP_CMD_TERM_WINDOW:
            octopath0::nvn::ShaderCacheManager::instance().flush_pipeline_cache();
            break;

        case APP_CMD_STOP:
            octopath0::nvn::ShaderCacheManager::instance().flush_pipeline_cache();
            break;

        case APP_CMD_DESTROY:
            octopath0::nn::audio::CloseAudioOut();
            shutdown_vulkan();
            octopath0::loader::unload_module(g_ctx.main_module);
            g_ctx.game_loaded = false;
            break;

        default:
            break;
    }
}

static int32_t on_input_event(struct android_app* /*app*/, AInputEvent* event) {
    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION) {
        return handle_motion_input(event);
    }
    return 0;
}

extern "C" __attribute__((visibility("default"))) void android_main(struct android_app* app) {
    if (app == nullptr) {
        return;
    }

    app->onAppCmd     = on_app_cmd;
    app->onInputEvent = on_input_event;

    if (app->activity != nullptr) {
        if (app->activity->internalDataPath != nullptr) {
            g_ctx.internal_dir = app->activity->internalDataPath;
            g_ctx.cache_dir    = g_ctx.internal_dir + "/cache";
        }
    }

    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "android_main dimulai (Octopath Traveler 0, Title ID: %s, UE %s).",
        OCTOPATH0_TITLE_ID,
        OCTOPATH0_UE_VERSION
    );

    while (true) {
        int events = 0;
        struct android_poll_source* source = nullptr;
        while (ALooper_pollOnce(g_ctx.vulkan_ready ? 0 : -1, nullptr, &events,
                                reinterpret_cast<void**>(&source)) >= 0) {
            if (source != nullptr) {
                source->process(app, source);
            }
            if (app->destroyRequested != 0) {
                octopath0::nn::audio::CloseAudioOut();
                shutdown_vulkan();
                octopath0::loader::unload_module(g_ctx.main_module);
                return;
            }
        }
    }
}

#else

static void on_destroy_fallback(ANativeActivity* /*activity*/) {
    octopath0::nn::audio::CloseAudioOut();
    shutdown_vulkan();
    octopath0::loader::unload_module(g_ctx.main_module);
}

static void on_window_created_fallback(ANativeActivity* /*activity*/, ANativeWindow* window) {
    init_vulkan_for_window(window);
    bootstrap_game_runtime();
}

extern "C" __attribute__((visibility("default")))
void ANativeActivity_onCreate(
    ANativeActivity* activity,
    void*            /*saved_state*/,
    size_t           /*saved_state_size*/
) {
    if (activity == nullptr) {
        return;
    }
    if (activity->internalDataPath != nullptr) {
        g_ctx.internal_dir = activity->internalDataPath;
        g_ctx.cache_dir    = g_ctx.internal_dir + "/cache";
    }
    activity->callbacks->onDestroy             = on_destroy_fallback;
    activity->callbacks->onNativeWindowCreated = on_window_created_fallback;
}

#endif // OCTOPATH0_USE_APP_GLUE
