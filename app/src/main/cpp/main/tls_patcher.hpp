#pragma once

#include <cstddef>
#include <cstdint>

namespace octopath0::loader {

struct TlsPatchReport {
    size_t tpidr_el0_patched   = 0;
    size_t tpidrro_el0_patched = 0;
    size_t msr_tpidr_detected  = 0;
    size_t trampolines_emitted = 0;
    size_t out_of_range_skips  = 0;
};

/**
 * Mengembalikan pointer halaman TLS guest (4 KiB) unik per thread Android.
 */
void* get_guest_tls_block() noexcept;

/**
 * Memindai dan menambal instruksi akses TLS AArch64 Switch:
 *   - MRS xN, TPIDRRO_EL0 (0xD53BD060 | rt)
 *   - MRS xN, TPIDR_EL0   (0xD53BD040 | rt)
 * melalui stub trampoline executable atau pengalihan aman ke register Android.
 */
TlsPatchReport patch_tls_access_ex(uintptr_t code_base, size_t code_size) noexcept;

/**
 * Antarmuka kompatibilitas yang mengembalikan jumlah total instruksi TLS tertambal.
 */
size_t patch_tls_access(uintptr_t code_base, size_t code_size);

} // namespace octopath0::loader
