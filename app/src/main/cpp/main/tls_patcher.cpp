#include "tls_patcher.hpp"

#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <sys/mman.h>

#include <android/log.h>

namespace octopath0::loader {
namespace {

constexpr const char* kLogTag = "Octopath0TLS";
constexpr size_t kPageSize = 4096u;
constexpr size_t kGuestTlsBytes = 4096u;
constexpr size_t kTrampolineSlabBytes = 256u * 1024u; // cukup untuk ribuan stub TLS

// Mask & opcode instruksi MRS/MSR sistem AArch64
constexpr uint32_t kSysRegMask      = 0xFFFFFFE0u;
constexpr uint32_t kMrsTpidrEl0     = 0xD53BD040u; // mrs xN, tpidr_el0
constexpr uint32_t kMrsTpidrroEl0   = 0xD53BD060u; // mrs xN, tpidrro_el0
constexpr uint32_t kMsrTpidrEl0     = 0xD51BD040u; // msr tpidr_el0, xN
constexpr uint32_t kAarch64Ret      = 0xD65F03C0u; // ret (x30)

// Batas cabang relatif BL ±128 MiB (±2^25 instruksi)
constexpr int64_t kBlMaxDistance = (1LL << 27) - 4LL;

pthread_once_t g_tls_key_once = PTHREAD_ONCE_INIT;
pthread_key_t  g_guest_tls_key{};

void guest_tls_destructor(void* ptr) noexcept {
    std::free(ptr);
}

void init_guest_tls_key() noexcept {
    pthread_key_create(&g_guest_tls_key, guest_tls_destructor);
}

/**
 * Mengalokasikan slab trampoline executable di dekat code_base agar terjangkau
 * instruksi BL (±128 MiB).
 */
uint8_t* allocate_trampoline_slab(uintptr_t code_base, size_t code_size) noexcept {
    const uintptr_t after = ((code_base + code_size) + (kPageSize - 1u)) & ~(kPageSize - 1u);
    void* ptr = mmap(
        reinterpret_cast<void*>(after),
        kTrampolineSlabBytes,
        PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS,
        -1,
        0
    );
    if (ptr != MAP_FAILED) {
        const int64_t diff = static_cast<int64_t>(reinterpret_cast<uintptr_t>(ptr))
                           - static_cast<int64_t>(code_base);
        if (diff >= -kBlMaxDistance && diff <= kBlMaxDistance) {
            return static_cast<uint8_t*>(ptr);
        }
        munmap(ptr, kTrampolineSlabBytes);
    }

    // Fallback alokasi standar tanpa hint alamat
    ptr = mmap(nullptr, kTrampolineSlabBytes, PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return (ptr == MAP_FAILED) ? nullptr : static_cast<uint8_t*>(ptr);
}

inline uint32_t encode_bl(uintptr_t from_pc, uintptr_t target_pc, bool& out_ok) noexcept {
    const int64_t diff = static_cast<int64_t>(target_pc) - static_cast<int64_t>(from_pc);
    if ((diff & 3LL) != 0LL || diff < -kBlMaxDistance || diff > kBlMaxDistance) {
        out_ok = false;
        return 0u;
    }
    out_ok = true;
    const uint32_t imm26 = static_cast<uint32_t>((diff >> 2) & 0x03FFFFFFu);
    return 0x94000000u | imm26;
}

/**
 * Meng-emit stub trampoline AArch64 yang menyimpan seluruh register caller-saved
 * (x0..x17, x29, x30) beserta flags NZCV, memanggil get_guest_tls_block(),
 * menulis hasilnya ke register tujuan xN (rt), lalu RET kembali ke titik BL.
 *
 * Ukuran maksimum stub = 32 instruksi (128 byte).
 */
bool emit_tls_trampoline(
    uint8_t*  slab_cursor,
    uint32_t  target_reg,
    uintptr_t helper_fn_addr
) noexcept {
    auto* ins = reinterpret_cast<uint32_t*>(slab_cursor);
    size_t idx = 0u;

    // Simpan NZCV di x16 nanti? Simpan dulu x16, x17 & x29, x30.
    // Alokasi stack frame 160 byte (16-byte aligned):
    //   [sp+0..127]  : x0..x15
    //   [sp+128..143]: x16, x17
    //   [sp+144..159]: x29, x30
    // sub sp, sp, #176 (extra 16 byte untuk NZCV di [sp+160])
    ins[idx++] = 0xD102C3FFu;
    ins[idx++] = 0xA90007E0u; // stp x0,  x1,  [sp, #0]
    ins[idx++] = 0xA9010FE2u; // stp x2,  x3,  [sp, #16]
    ins[idx++] = 0xA90217E4u; // stp x4,  x5,  [sp, #32]
    ins[idx++] = 0xA9031FE6u; // stp x6,  x7,  [sp, #48]
    ins[idx++] = 0xA90427E8u; // stp x8,  x9,  [sp, #64]
    ins[idx++] = 0xA9052FEAu; // stp x10, x11, [sp, #80]
    ins[idx++] = 0xA90637ECu; // stp x12, x13, [sp, #96]
    ins[idx++] = 0xA9073FEEu; // stp x14, x15, [sp, #112]
    ins[idx++] = 0xA90847F0u; // stp x16, x17, [sp, #128]
    ins[idx++] = 0xA9097BFDu; // stp x29, x30, [sp, #144]
    ins[idx++] = 0xD53B4210u; // mrs x16, nzcv
    ins[idx++] = 0xF90053F0u; // str x16, [sp, #160]

    // movz/movk x16, #helper_fn_addr (alamat 64-bit)
    ins[idx++] = 0xD2800010u | (static_cast<uint32_t>((helper_fn_addr >> 0) & 0xFFFFu) << 5);
    ins[idx++] = 0xF2A00010u | (static_cast<uint32_t>((helper_fn_addr >> 16) & 0xFFFFu) << 5);
    ins[idx++] = 0xF2C00010u | (static_cast<uint32_t>((helper_fn_addr >> 32) & 0xFFFFu) << 5);
    ins[idx++] = 0xF2E00010u | (static_cast<uint32_t>((helper_fn_addr >> 48) & 0xFFFFu) << 5);

    // blr x16 -> pointer TLS guest dikembalikan di x0
    ins[idx++] = 0xD63F0200u;

    // Jika target_reg <= 17 atau 29/30, timpa slot stack-nya dengan x0 hasil TLS
    // str x0, [sp, #(offset)]
    if (target_reg <= 17u) {
        const uint32_t imm12 = target_reg; // offset = target_reg * 8 -> scaled imm12 = target_reg
        ins[idx++] = 0xF90003E0u | (imm12 << 10);
    } else if (target_reg == 29u) {
        ins[idx++] = 0xF9004BE0u; // str x0, [sp, #144]
    } else if (target_reg == 30u) {
        ins[idx++] = 0xF9004FE0u; // str x0, [sp, #152]
    } else if (target_reg < 31u) {
        // Callee-saved x18..x28 tidak disentuh helper; langsung salin mov x<rt>, x0
        ins[idx++] = 0xAA0003E0u | (target_reg & 0x1Fu);
    }

    // Pulihkan NZCV dan seluruh register caller-saved (dengan slot target sudah berisi TLS)
    ins[idx++] = 0xF94053F0u; // ldr x16, [sp, #160]
    ins[idx++] = 0xD51B4210u; // msr nzcv, x16
    ins[idx++] = 0xA9497BFDu; // ldp x29, x30, [sp, #144]
    ins[idx++] = 0xA94847F0u; // ldp x16, x17, [sp, #128]
    ins[idx++] = 0xA9473FEEu; // ldp x14, x15, [sp, #112]
    ins[idx++] = 0xA94637ECu; // ldp x12, x13, [sp, #96]
    ins[idx++] = 0xA9452FEAu; // ldp x10, x11, [sp, #80]
    ins[idx++] = 0xA94427E8u; // ldp x8,  x9,  [sp, #64]
    ins[idx++] = 0xA9431FE6u; // ldp x6,  x7,  [sp, #48]
    ins[idx++] = 0xA94217E4u; // ldp x4,  x5,  [sp, #32]
    ins[idx++] = 0xA9410FE2u; // ldp x2,  x3,  [sp, #16]
    ins[idx++] = 0xA94007E0u; // ldp x0,  x1,  [sp, #0]
    ins[idx++] = 0x9102C3FFu; // add sp, sp, #176
    ins[idx++] = kAarch64Ret; // ret

    return idx <= 36u;
}

} // namespace

void* get_guest_tls_block() noexcept {
    pthread_once(&g_tls_key_once, init_guest_tls_key);
    void* block = pthread_getspecific(g_guest_tls_key);
    if (block == nullptr) {
        block = std::calloc(1u, kGuestTlsBytes);
        if (block != nullptr) {
            pthread_setspecific(g_guest_tls_key, block);
        }
    }
    return block;
}

TlsPatchReport patch_tls_access_ex(uintptr_t code_base, size_t code_size) noexcept {
    TlsPatchReport report{};
    if (code_base == 0u || code_size < 4u) {
        return report;
    }

    // Pastikan halaman kode dapat ditulis sementara saat penambalan
    const uintptr_t page_start = code_base & ~(kPageSize - 1u);
    const size_t page_len = (((code_base + code_size) - page_start) + (kPageSize - 1u)) & ~(kPageSize - 1u);
    mprotect(reinterpret_cast<void*>(page_start), page_len, PROT_READ | PROT_WRITE | PROT_EXEC);

    uint8_t* slab = allocate_trampoline_slab(code_base, code_size);
    size_t slab_offset = 0u;
    constexpr size_t kStubStride = 160u; // 40 instruksi x 4 byte

    const uintptr_t helper_addr = reinterpret_cast<uintptr_t>(&get_guest_tls_block);
    auto* code = reinterpret_cast<uint32_t*>(code_base);
    const size_t word_count = code_size / 4u;

    for (size_t i = 0; i < word_count; ++i) {
        const uint32_t ins = code[i];
        const uint32_t masked = ins & kSysRegMask;

        if (masked == kMrsTpidrEl0 || masked == kMrsTpidrroEl0) {
            const uint32_t rt = ins & 0x1Fu;
            const uintptr_t site_pc = code_base + (i * 4u);

            // Utamakan trampoline khusus guest TLS bila slab masih tersedia dan dalam jangkauan BL
            bool patched_with_trampoline = false;
            if (slab != nullptr && (slab_offset + kStubStride) <= kTrampolineSlabBytes) {
                const uintptr_t stub_pc = reinterpret_cast<uintptr_t>(slab + slab_offset);
                bool bl_ok = false;
                const uint32_t bl_ins = encode_bl(site_pc, stub_pc, bl_ok);
                if (bl_ok && emit_tls_trampoline(slab + slab_offset, rt, helper_addr)) {
                    code[i] = bl_ins;
                    slab_offset += kStubStride;
                    ++report.trampolines_emitted;
                    patched_with_trampoline = true;
                }
            }

            if (!patched_with_trampoline) {
                // Fallback aman: alihkan pembacaan TPIDRRO_EL0 ke TPIDR_EL0 Android
                if (masked == kMrsTpidrroEl0) {
                    code[i] = kMrsTpidrEl0 | rt;
                } else {
                    ++report.out_of_range_skips;
                }
            }

            if (masked == kMrsTpidrEl0) {
                ++report.tpidr_el0_patched;
            } else {
                ++report.tpidrro_el0_patched;
            }
        } else if (masked == kMsrTpidrEl0) {
            ++report.msr_tpidr_detected;
        }
    }

    if (slab != nullptr && slab_offset > 0u) {
        __builtin___clear_cache(reinterpret_cast<char*>(slab),
                                reinterpret_cast<char*>(slab + slab_offset));
        mprotect(slab, kTrampolineSlabBytes, PROT_READ | PROT_EXEC);
    } else if (slab != nullptr) {
        munmap(slab, kTrampolineSlabBytes);
    }

    __builtin___clear_cache(reinterpret_cast<char*>(code_base),
                            reinterpret_cast<char*>(code_base + code_size));

    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "TLS patcher selesai: tpidr_el0=%zu, tpidrro_el0=%zu, trampolines=%zu, msr_detected=%zu, skipped=%zu",
        report.tpidr_el0_patched,
        report.tpidrro_el0_patched,
        report.trampolines_emitted,
        report.msr_tpidr_detected,
        report.out_of_range_skips
    );
    return report;
}

size_t patch_tls_access(uintptr_t code_base, size_t code_size) {
    const TlsPatchReport r = patch_tls_access_ex(code_base, code_size);
    return r.tpidr_el0_patched + r.tpidrro_el0_patched;
}

} // namespace octopath0::loader
