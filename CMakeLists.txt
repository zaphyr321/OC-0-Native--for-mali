cmake_minimum_required(VERSION 3.22.1)

project(octopath0_mali
    VERSION 0.1.0
    DESCRIPTION "Android ARM64-v8a native port skeleton for Octopath Traveler 0 (01005270232F2000, UE 5.4.2)"
    LANGUAGES C CXX
)

# ---------------------------------------------------------------------------
# Global Toolchain & Target Settings (C++20, ARM64-v8a, NDK r28, Min SDK 30)
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(TARGET_TITLE_ID "01005270232F2000" CACHE STRING "Nintendo Switch Title ID")

if(NOT ANDROID)
    message(WARNING "Project is configured for Android NDK r28 (arm64-v8a, API 30+).")
endif()

if(ANDROID_ABI AND NOT ANDROID_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "Unsupported ABI '${ANDROID_ABI}'. Only arm64-v8a is supported.")
endif()

set(SRC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/app/src/main/cpp")
set(THIRD_PARTY_DIR "${SRC_ROOT}/third_party")
set(MAIN_DIR "${SRC_ROOT}/main")
set(NNSDK_DIR "${SRC_ROOT}/nnsdk")
set(NVN_DIR "${NNSDK_DIR}/nvn")

# Check optional bcdec.h presence (single-header BCn decoder)
set(HAS_BCDEC OFF)
if(EXISTS "${THIRD_PARTY_DIR}/bcdec.h")
    set(HAS_BCDEC ON)
    message(STATUS "[octopath0] Found bcdec.h at ${THIRD_PARTY_DIR}/bcdec.h")
else()
    message(STATUS "[octopath0] bcdec.h not found in ${THIRD_PARTY_DIR}; building with OCTOPATH0_HAS_BCDEC=0 stub mode until header is placed.")
endif()

# Check NDK native_app_glue
set(NATIVE_APP_GLUE_DIR "${ANDROID_NDK}/sources/android/native_app_glue")
if(EXISTS "${NATIVE_APP_GLUE_DIR}/android_native_app_glue.c")
    add_library(native_app_glue STATIC
        "${NATIVE_APP_GLUE_DIR}/android_native_app_glue.c"
    )
    target_include_directories(native_app_glue PUBLIC "${NATIVE_APP_GLUE_DIR}")
    set(HAS_NATIVE_APP_GLUE ON)
else()
    set(HAS_NATIVE_APP_GLUE OFF)
    message(WARNING "[octopath0] android_native_app_glue.c not found under ANDROID_NDK='${ANDROID_NDK}'.")
endif()

# Find required NDK system libraries
find_library(LOG_LIB log REQUIRED)
find_library(ANDROID_LIB android REQUIRED)
find_library(VULKAN_LIB vulkan REQUIRED)
find_library(DL_LIB dl REQUIRED)
find_library(Z_LIB z REQUIRED)
find_library(AAUDIO_LIB aaudio REQUIRED)

# Common compiler & architecture flags for Mali ARM64-v8a devices
set(OCTOPATH0_COMMON_DEFS
    VK_USE_PLATFORM_ANDROID_KHR=1
    OCTOPATH0_TITLE_ID="${TARGET_TITLE_ID}"
    OCTOPATH0_UE_VERSION="5.4.2"
    OCTOPATH0_ARM64_NEON=1
)

set(OCTOPATH0_COMMON_FLAGS
    -march=armv8.2-a+simd+fp16
    -ffunction-sections
    -fdata-sections
    -fvisibility=hidden
    -Wall
    -Wextra
    -Wno-unused-parameter
)

set(OCTOPATH0_COMMON_LINK_FLAGS
    -Wl,--gc-sections
    -Wl,-z,max-page-size=16384
)

# ---------------------------------------------------------------------------
# Target 1: libnnsdk.so
# Reimplementation of nn::os, nn::fs, nn::hid, nn::audio, and NVN/Vulkan wrapper
# including Mali BCn->RGBA8/R8/RG8/RGBA16F software decoder & shader cache.
# ---------------------------------------------------------------------------
add_library(nnsdk SHARED
    "${NNSDK_DIR}/nn_os.cpp"
    "${NNSDK_DIR}/runtime_logger.cpp"
    "${NNSDK_DIR}/nn_fs.cpp"
    "${NNSDK_DIR}/nn_hid.cpp"
    "${NNSDK_DIR}/nn_audio.cpp"
    "${NVN_DIR}/bcn_converter.cpp"
    "${NVN_DIR}/nvn_texture.cpp"
    "${NVN_DIR}/nvn_shader.cpp"
)

target_include_directories(nnsdk
    PUBLIC
        "${NNSDK_DIR}"
        "${NVN_DIR}"
    PRIVATE
        "${THIRD_PARTY_DIR}"
)

target_compile_definitions(nnsdk
    PRIVATE
        ${OCTOPATH0_COMMON_DEFS}
        OCTOPATH0_BUILDING_NNSDK=1
        $<$<BOOL:${HAS_BCDEC}>:OCTOPATH0_HAS_BCDEC=1>
        $<$<NOT:$<BOOL:${HAS_BCDEC}>>:OCTOPATH0_HAS_BCDEC=0>
        # Enable ARM NEON hints for bcdec & pixel copy helpers
        BCDEC_STATIC=1
)

target_compile_options(nnsdk
    PRIVATE
        ${OCTOPATH0_COMMON_FLAGS}
        -O3
)

target_link_options(nnsdk
    PRIVATE
        ${OCTOPATH0_COMMON_LINK_FLAGS}
)

target_link_libraries(nnsdk
    PUBLIC
        ${VULKAN_LIB}
    PRIVATE
        ${LOG_LIB}
        ${ANDROID_LIB}
        ${DL_LIB}
        ${Z_LIB}
        ${AAUDIO_LIB}
)

# ---------------------------------------------------------------------------
# Target 2: libmain.so
# ANativeActivity_onCreate entry point, NSO/NRO loader, ELF relocator,
# and TLS (tpidr_el0) patcher for AArch64 Switch binaries.
# ---------------------------------------------------------------------------
add_library(main SHARED
    "${MAIN_DIR}/main_activity.cpp"
    "${MAIN_DIR}/nso_loader.cpp"
    "${MAIN_DIR}/elf_relocator.cpp"
    "${MAIN_DIR}/tls_patcher.cpp"
)

target_include_directories(main
    PRIVATE
        "${MAIN_DIR}"
        "${NNSDK_DIR}"
        "${NVN_DIR}"
)

target_compile_definitions(main
    PRIVATE
        ${OCTOPATH0_COMMON_DEFS}
        OCTOPATH0_BUILDING_MAIN=1
)

target_compile_options(main
    PRIVATE
        ${OCTOPATH0_COMMON_FLAGS}
        -O3
)

target_link_options(main
    PRIVATE
        ${OCTOPATH0_COMMON_LINK_FLAGS}
        # Ensure ANativeActivity_onCreate is always exported
        -u ANativeActivity_onCreate
)

target_link_libraries(main
    PRIVATE
        nnsdk
        $<$<BOOL:${HAS_NATIVE_APP_GLUE}>:native_app_glue>
        ${LOG_LIB}
        ${ANDROID_LIB}
        ${DL_LIB}
        ${Z_LIB}
)

# Keep SONAME clean as libnnsdk.so and libmain.so
set_target_properties(nnsdk PROPERTIES OUTPUT_NAME "nnsdk")
set_target_properties(main PROPERTIES OUTPUT_NAME "main")

target_link_options(main PRIVATE "-Wl,--export-dynamic" "-Wl,-u,ANativeActivity_onCreate")
