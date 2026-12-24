#pragma once

#include <cstddef>
#include <cstdint>

#include "nnsdk_export.hpp"

namespace octopath0::nn::os {

using Result = uint32_t;

constexpr Result kResultSuccess       = 0x0;
constexpr Result kResultOutOfMemory   = 0xD801;
constexpr Result kResultInvalidArg    = 0xE001;

// Batas konservatif untuk perangkat Android 8 GB RAM agar FMallocBinned3 (UE 5.4.2)
// tidak gagal saat melakukan reservasi virtual address space besar.
constexpr size_t kMaxHeapSizeBytes           = 3ULL * 1024ULL * 1024ULL * 1024ULL; // 3 GiB heap fisik
constexpr size_t kMaxAddressRegionBytes      = 6ULL * 1024ULL * 1024ULL * 1024ULL; // 6 GiB total VA region
constexpr size_t kMaxSingleAllocationBytes   = 2ULL * 1024ULL * 1024ULL * 1024ULL; // 2 GiB per region

OCTOPATH0_NNSDK_API Result SetMemoryHeapSize(size_t size) noexcept;
OCTOPATH0_NNSDK_API Result AllocateAddressRegion(uintptr_t* out_address, size_t size) noexcept;
OCTOPATH0_NNSDK_API void   FreeAddressRegion(uintptr_t address, size_t size) noexcept;

OCTOPATH0_NNSDK_API size_t GetCurrentHeapSize() noexcept;
OCTOPATH0_NNSDK_API size_t GetReservedAddressSpace() noexcept;

} // namespace octopath0::nn::os
