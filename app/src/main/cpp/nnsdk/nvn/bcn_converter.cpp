#include "bcn_converter.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include <android/log.h>

#if defined(__ARM_NEON) || defined(OCTOPATH0_ARM64_NEON)
#include <arm_neon.h>
#define OCTOPATH0_USE_NEON 1
#else
#define OCTOPATH0_USE_NEON 0
#endif

// Konfigurasi integrasi bcdec.h (iOrange/bcdec)
#if !defined(OCTOPATH0_HAS_BCDEC)
#define OCTOPATH0_HAS_BCDEC 0
#endif

#if OCTOPATH0_HAS_BCDEC
#define BCDEC_IMPLEMENTATION
#include "bcdec.h"
#endif

namespace octopath0::nvn::bcn {
namespace {

constexpr const char* kLogTag = "Octopath0BCn";
constexpr uint32_t kCacheMagic = 0x4342304Fu; // "O0BC"
constexpr uint32_t kCacheVersion = 2u;
constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;
constexpr uint16_t kHalfOne = 0x3C00u;  // 1.0 in IEEE-754 binary16

#define BC_LOGI(...) __android_log_print(ANDROID_LOG_INFO, kLogTag, __VA_ARGS__)
#define BC_LOGW(...) __android_log_print(ANDROID_LOG_WARN, kLogTag, __VA_ARGS__)
#define BC_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, kLogTag, __VA_ARGS__)

#if !OCTOPATH0_HAS_BCDEC
inline uint16_t read_le16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_le32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t read_le64(const uint8_t* p) noexcept {
    return static_cast<uint64_t>(read_le32(p))
         | (static_cast<uint64_t>(read_le32(p + 4)) << 32);
}

/**
 * Mengonversi float32 ke IEEE-754 binary16 (half-float) tanpa library eksternal.
 */
inline uint16_t float_to_half(float value) noexcept {
    uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = (bits >> 16) & 0x8000u;
    int32_t exp = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = bits & 0x7FFFFFu;

    if (exp <= 0) {
        if (exp < -10) {
            return static_cast<uint16_t>(sign);
        }
        mant = (mant | 0x800000u) >> static_cast<uint32_t>(1 - exp);
        return static_cast<uint16_t>(sign | ((mant + 0x1000u) >> 13));
    }
    if (exp >= 31) {
        return static_cast<uint16_t>(sign | 0x7C00u);
    }
    return static_cast<uint16_t>(
        sign | (static_cast<uint32_t>(exp) << 10) | ((mant + 0x1000u) >> 13)
    );
}
#endif // !OCTOPATH0_HAS_BCDEC

/**
 * Ekspansi tile 4x4 RGB16F (hasil bcdec_bc6h_half) menjadi RGBA16F (alpha=1.0h)
 * menggunakan ARM NEON bila tersedia.
 */
inline void expand_rgb16f_to_rgba16f_4x4(
    const uint16_t* src_rgb,
    uint16_t*       dst_rgba
) noexcept {
#if OCTOPATH0_USE_NEON
    const uint16x8_t alpha = vdupq_n_u16(kHalfOne);
    for (int batch = 0; batch < 2; ++batch) {
        const uint16x8x3_t rgb = vld3q_u16(src_rgb + (batch * 8 * 3));
        uint16x8x4_t rgba;
        rgba.val[0] = rgb.val[0];
        rgba.val[1] = rgb.val[1];
        rgba.val[2] = rgb.val[2];
        rgba.val[3] = alpha;
        vst4q_u16(dst_rgba + (batch * 8 * 4), rgba);
    }
#else
    for (int i = 0; i < 16; ++i) {
        dst_rgba[i * 4 + 0] = src_rgb[i * 3 + 0];
        dst_rgba[i * 4 + 1] = src_rgb[i * 3 + 1];
        dst_rgba[i * 4 + 2] = src_rgb[i * 3 + 2];
        dst_rgba[i * 4 + 3] = kHalfOne;
    }
#endif
}

// ---------------------------------------------------------------------------
// Decoder Software Fallback Murni (dipakai saat OCTOPATH0_HAS_BCDEC == 0)
// ---------------------------------------------------------------------------

#if !OCTOPATH0_HAS_BCDEC

inline void unpack_rgb565(uint16_t c, uint8_t& r, uint8_t& g, uint8_t& b) noexcept {
    const uint32_t r5 = (c >> 11) & 0x1Fu;
    const uint32_t g6 = (c >> 5) & 0x3Fu;
    const uint32_t b5 = c & 0x1Fu;
    r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
    g = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
    b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
}

inline void fallback_decode_bc1_block(
    const uint8_t* src,
    uint8_t*       dst_rgba,
    bool           allow_punchthrough_alpha
) noexcept {
    const uint16_t c0 = read_le16(src);
    const uint16_t c1 = read_le16(src + 2);
    const uint32_t indices = read_le32(src + 4);

    uint8_t palette[4][4]{};
    unpack_rgb565(c0, palette[0][0], palette[0][1], palette[0][2]);
    palette[0][3] = 255u;
    unpack_rgb565(c1, palette[1][0], palette[1][1], palette[1][2]);
    palette[1][3] = 255u;

    if (c0 > c1 || !allow_punchthrough_alpha) {
        palette[2][0] = static_cast<uint8_t>((2u * palette[0][0] + palette[1][0] + 1u) / 3u);
        palette[2][1] = static_cast<uint8_t>((2u * palette[0][1] + palette[1][1] + 1u) / 3u);
        palette[2][2] = static_cast<uint8_t>((2u * palette[0][2] + palette[1][2] + 1u) / 3u);
        palette[2][3] = 255u;

        palette[3][0] = static_cast<uint8_t>((palette[0][0] + 2u * palette[1][0] + 1u) / 3u);
        palette[3][1] = static_cast<uint8_t>((palette[0][1] + 2u * palette[1][1] + 1u) / 3u);
        palette[3][2] = static_cast<uint8_t>((palette[0][2] + 2u * palette[1][2] + 1u) / 3u);
        palette[3][3] = 255u;
    } else {
        palette[2][0] = static_cast<uint8_t>((palette[0][0] + palette[1][0]) / 2u);
        palette[2][1] = static_cast<uint8_t>((palette[0][1] + palette[1][1]) / 2u);
        palette[2][2] = static_cast<uint8_t>((palette[0][2] + palette[1][2]) / 2u);
        palette[2][3] = 255u;

        palette[3][0] = 0u;
        palette[3][1] = 0u;
        palette[3][2] = 0u;
        palette[3][3] = 0u;
    }

    for (uint32_t i = 0; i < 16u; ++i) {
        const uint32_t idx = (indices >> (i * 2u)) & 0x3u;
        dst_rgba[i * 4u + 0u] = palette[idx][0];
        dst_rgba[i * 4u + 1u] = palette[idx][1];
        dst_rgba[i * 4u + 2u] = palette[idx][2];
        dst_rgba[i * 4u + 3u] = palette[idx][3];
    }
}

inline void fallback_decode_bc2_block(const uint8_t* src, uint8_t* dst_rgba) noexcept {
    // 8 byte alpha eksplisit 4-bit + 8 byte warna BC1 (mode 4 warna)
    const uint64_t alpha_bits = read_le64(src);
    fallback_decode_bc1_block(src + 8, dst_rgba, false);
    for (uint32_t i = 0; i < 16u; ++i) {
        const uint32_t a4 = static_cast<uint32_t>((alpha_bits >> (i * 4u)) & 0xFu);
        dst_rgba[i * 4u + 3u] = static_cast<uint8_t>((a4 << 4) | a4);
    }
}

inline void fallback_decode_bc4_unorm_channel(
    const uint8_t* src,
    uint8_t*       dst,
    uint32_t       dst_stride
) noexcept {
    const uint8_t a0 = src[0];
    const uint8_t a1 = src[1];
    uint8_t lut[8]{};
    lut[0] = a0;
    lut[1] = a1;

    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i) {
            lut[i + 1] = static_cast<uint8_t>(((7 - i) * a0 + i * a1 + 3) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            lut[i + 1] = static_cast<uint8_t>(((5 - i) * a0 + i * a1 + 2) / 5);
        }
        lut[6] = 0u;
        lut[7] = 255u;
    }

    uint64_t bits = 0u;
    for (int i = 0; i < 6; ++i) {
        bits |= static_cast<uint64_t>(src[2 + i]) << (i * 8);
    }
    for (uint32_t i = 0; i < 16u; ++i) {
        const uint32_t idx = static_cast<uint32_t>((bits >> (i * 3u)) & 0x7u);
        dst[i * dst_stride] = lut[idx];
    }
}

inline void fallback_decode_bc4_snorm_channel(
    const uint8_t* src,
    int8_t*        dst,
    uint32_t       dst_stride
) noexcept {
    const int32_t a0 = static_cast<int8_t>(src[0]);
    const int32_t a1 = static_cast<int8_t>(src[1]);
    int8_t lut[8]{};
    lut[0] = static_cast<int8_t>(a0);
    lut[1] = static_cast<int8_t>(a1);

    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i) {
            lut[i + 1] = static_cast<int8_t>(((7 - i) * a0 + i * a1) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            lut[i + 1] = static_cast<int8_t>(((5 - i) * a0 + i * a1) / 5);
        }
        lut[6] = -127;
        lut[7] = 127;
    }

    uint64_t bits = 0u;
    for (int i = 0; i < 6; ++i) {
        bits |= static_cast<uint64_t>(src[2 + i]) << (i * 8);
    }
    for (uint32_t i = 0; i < 16u; ++i) {
        const uint32_t idx = static_cast<uint32_t>((bits >> (i * 3u)) & 0x7u);
        dst[i * dst_stride] = lut[idx];
    }
}

inline void fallback_decode_bc3_block(const uint8_t* src, uint8_t* dst_rgba) noexcept {
    fallback_decode_bc1_block(src + 8, dst_rgba, false);
    fallback_decode_bc4_unorm_channel(src, dst_rgba + 3, 4u);
}

inline void fallback_decode_bc5_block(const uint8_t* src, uint8_t* dst_rg, bool is_signed) noexcept {
    if (is_signed) {
        auto* sd = reinterpret_cast<int8_t*>(dst_rg);
        fallback_decode_bc4_snorm_channel(src, sd, 2u);
        fallback_decode_bc4_snorm_channel(src + 8, sd + 1, 2u);
    } else {
        fallback_decode_bc4_unorm_channel(src, dst_rg, 2u);
        fallback_decode_bc4_unorm_channel(src + 8, dst_rg + 1, 2u);
    }
}

/**
 * Pembaca bitstream LSB-first untuk fallback ekstraksi mode/endpoint BC6H & BC7.
 */
struct BitReader {
    const uint8_t* data;
    uint32_t       bit_pos = 0;

    uint32_t read(uint32_t count) noexcept {
        uint32_t result = 0u;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t byte_idx = (bit_pos + i) >> 3;
            const uint32_t bit_idx  = (bit_pos + i) & 7u;
            const uint32_t bit = (data[byte_idx] >> bit_idx) & 1u;
            result |= (bit << i);
        }
        bit_pos += count;
        return result;
    }
};

inline void fallback_decode_bc6h_block(const uint8_t* src, uint16_t* dst_rgba16f, bool is_signed) noexcept {
    // Ekstraksi bit mode BC6H untuk membaca endpoint dasar HDR (fallback aman tanpa bcdec.h)
    BitReader br{src};
    const uint32_t mode2 = br.read(2);
    uint32_t r0 = 0, g0 = 0, b0 = 0;
    if (mode2 == 0x0u || mode2 == 0x1u) {
        // Mode 1/2 (10-bit endpoint awal setelah flag mode)
        br.bit_pos = 5;
        r0 = br.read(10);
        g0 = br.read(10);
        b0 = br.read(10);
    } else {
        br.bit_pos = 5;
        r0 = br.read(8) << 2;
        g0 = br.read(8) << 2;
        b0 = br.read(8) << 2;
    }
    auto to_half_val = [is_signed](uint32_t v) noexcept -> uint16_t {
        if (is_signed) {
            const int32_t sv = (v & 0x200u) ? (static_cast<int32_t>(v) - 1024) : static_cast<int32_t>(v);
            return float_to_half(static_cast<float>(sv) / 511.0f);
        }
        return float_to_half(static_cast<float>(v) / 1023.0f);
    };
    const uint16_t hr = to_half_val(r0);
    const uint16_t hg = to_half_val(g0);
    const uint16_t hb = to_half_val(b0);
    for (int i = 0; i < 16; ++i) {
        dst_rgba16f[i * 4 + 0] = hr;
        dst_rgba16f[i * 4 + 1] = hg;
        dst_rgba16f[i * 4 + 2] = hb;
        dst_rgba16f[i * 4 + 3] = kHalfOne;
    }
}

inline void fallback_decode_bc7_block(const uint8_t* src, uint8_t* dst_rgba) noexcept {
    // Ekstraksi mode BC7 (position of lowest set bit pada byte 0) untuk decoding fallback aman
    const uint8_t first = src[0];
    int mode = -1;
    for (int i = 0; i < 8; ++i) {
        if ((first & (1u << i)) != 0u) {
            mode = i;
            break;
        }
    }
    if (mode < 0) {
        // Blok BC7 reserved mode -> transparan hitam sesuai spesifikasi BPTC
        std::memset(dst_rgba, 0, 16u * 4u);
        return;
    }

    // Mode 6 (1 subset, RGBA 7.7.7.7 + p-bit, 4-bit index) adalah mode paling umum UE5
    if (mode == 6) {
        BitReader br{src, 7};
        const uint32_t r0 = br.read(7);
        const uint32_t r1 = br.read(7);
        const uint32_t g0 = br.read(7);
        const uint32_t g1 = br.read(7);
        const uint32_t b0 = br.read(7);
        const uint32_t b1 = br.read(7);
        const uint32_t a0 = br.read(7);
        const uint32_t a1 = br.read(7);
        const uint32_t p0 = br.read(1);
        const uint32_t p1 = br.read(1);

        const uint32_t cr0 = (r0 << 1) | p0, cr1 = (r1 << 1) | p1;
        const uint32_t cg0 = (g0 << 1) | p0, cg1 = (g1 << 1) | p1;
        const uint32_t cb0 = (b0 << 1) | p0, cb1 = (b1 << 1) | p1;
        const uint32_t ca0 = (a0 << 1) | p0, ca1 = (a1 << 1) | p1;

        static constexpr uint32_t kWeights4[16] = {
            0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64
        };
        for (uint32_t i = 0; i < 16u; ++i) {
            const uint32_t idx = (i == 0u) ? br.read(3) : br.read(4);
            const uint32_t w = kWeights4[idx];
            dst_rgba[i * 4u + 0u] = static_cast<uint8_t>(((64u - w) * cr0 + w * cr1 + 32u) >> 6);
            dst_rgba[i * 4u + 1u] = static_cast<uint8_t>(((64u - w) * cg0 + w * cg1 + 32u) >> 6);
            dst_rgba[i * 4u + 2u] = static_cast<uint8_t>(((64u - w) * cb0 + w * cb1 + 32u) >> 6);
            dst_rgba[i * 4u + 3u] = static_cast<uint8_t>(((64u - w) * ca0 + w * ca1 + 32u) >> 6);
        }
        return;
    }

    // Mode BC7 lainnya (0..5, 7) -> ekstraksi endpoint awal jika bcdec.h belum terpasang
    BitReader br{src, static_cast<uint32_t>(mode + 1)};
    uint32_t skip_bits = (mode == 0) ? 4u : (mode == 1) ? 6u : (mode == 2) ? 6u : (mode == 3) ? 6u : (mode == 4) ? 3u : (mode == 5) ? 2u : 6u;
    br.bit_pos += skip_bits;
    const uint8_t er = static_cast<uint8_t>((br.read(6) << 2) | 0x2u);
    const uint8_t eg = static_cast<uint8_t>((br.read(6) << 2) | 0x2u);
    const uint8_t eb = static_cast<uint8_t>((br.read(6) << 2) | 0x2u);
    for (uint32_t i = 0; i < 16u; ++i) {
        dst_rgba[i * 4u + 0u] = er;
        dst_rgba[i * 4u + 1u] = eg;
        dst_rgba[i * 4u + 2u] = eb;
        dst_rgba[i * 4u + 3u] = 255u;
    }
}

#endif // !OCTOPATH0_HAS_BCDEC

/**
 * Mendekode satu blok 4x4 BCn ke tile rapat di stack.
 */
inline bool decode_single_block_4x4(
    BcnFormat      format,
    const uint8_t* src_block,
    uint8_t*       tile_out
) noexcept {
#if OCTOPATH0_HAS_BCDEC
    switch (format) {
        case BcnFormat::BC1_UNORM:
        case BcnFormat::BC1_SRGB:
            bcdec_bc1(src_block, tile_out, 4 * 4);
            return true;

        case BcnFormat::BC2_UNORM:
        case BcnFormat::BC2_SRGB:
            bcdec_bc2(src_block, tile_out, 4 * 4);
            return true;

        case BcnFormat::BC3_UNORM:
        case BcnFormat::BC3_SRGB:
            bcdec_bc3(src_block, tile_out, 4 * 4);
            return true;

        case BcnFormat::BC4_UNORM:
        case BcnFormat::BC4_SNORM:
            bcdec_bc4(src_block, tile_out, 4);
            return true;

        case BcnFormat::BC5_UNORM:
        case BcnFormat::BC5_SNORM:
            bcdec_bc5(src_block, tile_out, 4 * 2);
            return true;

        case BcnFormat::BC6H_UFLOAT:
        case BcnFormat::BC6H_SFLOAT: {
            alignas(16) uint16_t rgb_tile[4 * 4 * 3];
            const int is_signed = (format == BcnFormat::BC6H_SFLOAT) ? 1 : 0;
            bcdec_bc6h_half(src_block, rgb_tile, 4 * 3, is_signed);
            expand_rgb16f_to_rgba16f_4x4(rgb_tile, reinterpret_cast<uint16_t*>(tile_out));
            return true;
        }

        case BcnFormat::BC7_UNORM:
        case BcnFormat::BC7_SRGB:
            bcdec_bc7(src_block, tile_out, 4 * 4);
            return true;

        default:
            return false;
    }
#else
    switch (format) {
        case BcnFormat::BC1_UNORM:
        case BcnFormat::BC1_SRGB:
            fallback_decode_bc1_block(src_block, tile_out, true);
            return true;

        case BcnFormat::BC2_UNORM:
        case BcnFormat::BC2_SRGB:
            fallback_decode_bc2_block(src_block, tile_out);
            return true;

        case BcnFormat::BC3_UNORM:
        case BcnFormat::BC3_SRGB:
            fallback_decode_bc3_block(src_block, tile_out);
            return true;

        case BcnFormat::BC4_UNORM:
            fallback_decode_bc4_unorm_channel(src_block, tile_out, 1u);
            return true;

        case BcnFormat::BC4_SNORM:
            fallback_decode_bc4_snorm_channel(src_block, reinterpret_cast<int8_t*>(tile_out), 1u);
            return true;

        case BcnFormat::BC5_UNORM:
            fallback_decode_bc5_block(src_block, tile_out, false);
            return true;

        case BcnFormat::BC5_SNORM:
            fallback_decode_bc5_block(src_block, tile_out, true);
            return true;

        case BcnFormat::BC6H_UFLOAT:
            fallback_decode_bc6h_block(src_block, reinterpret_cast<uint16_t*>(tile_out), false);
            return true;

        case BcnFormat::BC6H_SFLOAT:
            fallback_decode_bc6h_block(src_block, reinterpret_cast<uint16_t*>(tile_out), true);
            return true;

        case BcnFormat::BC7_UNORM:
        case BcnFormat::BC7_SRGB:
            fallback_decode_bc7_block(src_block, tile_out);
            return true;

        default:
            return false;
    }
#endif
}

/**
 * Menyalin hanya piksel valid (copy_w x copy_h) dari tile 4x4 ke staging buffer.
 * Memastikan mip 2x2, 1x1, maupun tekstur non-kelipatan-4 bebas out-of-bounds.
 */
inline void copy_valid_tile_region(
    const uint8_t* tile_src,
    uint8_t*       dst_mip_base,
    uint32_t       dst_x,
    uint32_t       dst_y,
    uint32_t       copy_w,
    uint32_t       copy_h,
    uint32_t       bytes_per_px,
    uint32_t       dst_row_pitch
) noexcept {
    const uint32_t tile_row_stride = 4u * bytes_per_px;
    const uint32_t copy_row_bytes  = copy_w * bytes_per_px;
    const uint32_t dst_x_offset    = dst_x * bytes_per_px;

    for (uint32_t ty = 0; ty < copy_h; ++ty) {
        const uint8_t* src_row = tile_src + (static_cast<size_t>(ty) * tile_row_stride);
        uint8_t* dst_row = dst_mip_base
            + (static_cast<size_t>(dst_y + ty) * dst_row_pitch)
            + dst_x_offset;
        std::memcpy(dst_row, src_row, copy_row_bytes);
    }
}

/**
 * Mendekode satu bidang 2D (mip level & array layer spesifik) ke buffer tujuan.
 */
bool decode_single_2d_plane(
    BcnFormat      format,
    uint32_t       mip_w,
    uint32_t       mip_h,
    uint32_t       bytes_per_px,
    uint32_t       blk_bytes,
    const uint8_t* mip_src_base,
    uint8_t*       mip_dst_base
) noexcept {
    const uint32_t blocks_x  = compute_block_count_1d(mip_w);
    const uint32_t blocks_y  = compute_block_count_1d(mip_h);
    const uint32_t row_pitch = mip_w * bytes_per_px;

    alignas(16) uint8_t block_tile[4u * 4u * 8u]; // Maks 4x4 RGBA16F = 128 byte

    for (uint32_t by = 0; by < blocks_y; ++by) {
        const uint32_t dst_y  = by * 4u;
        const uint32_t copy_h = std::min(4u, mip_h - dst_y);

        for (uint32_t bx = 0; bx < blocks_x; ++bx) {
            const uint32_t dst_x  = bx * 4u;
            const uint32_t copy_w = std::min(4u, mip_w - dst_x);

            const size_t block_index = (static_cast<size_t>(by) * blocks_x) + bx;
            const uint8_t* src_block = mip_src_base + (block_index * blk_bytes);

            if (!decode_single_block_4x4(format, src_block, block_tile)) {
                return false;
            }

            copy_valid_tile_region(
                block_tile,
                mip_dst_base,
                dst_x,
                dst_y,
                copy_w,
                copy_h,
                bytes_per_px,
                row_pitch
            );
        }
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Pemetaan Format NVN / VkFormat <-> BcnFormat -> Target Mali VkFormat
// ---------------------------------------------------------------------------

BcnFormat bcn_format_from_nvn(uint32_t nvn_format) noexcept {
    switch (nvn_format) {
        case 0x42: return BcnFormat::BC1_UNORM;   // RGBA_DXT1
        case 0x43: return BcnFormat::BC2_UNORM;   // RGBA_DXT3
        case 0x44: return BcnFormat::BC3_UNORM;   // RGBA_DXT5
        case 0x45: return BcnFormat::BC1_SRGB;    // RGB_DXT1_SRGB
        case 0x46: return BcnFormat::BC1_SRGB;    // RGBA_DXT1_SRGB
        case 0x47: return BcnFormat::BC2_SRGB;    // RGBA_DXT3_SRGB
        case 0x48: return BcnFormat::BC3_SRGB;    // RGBA_DXT5_SRGB
        case 0x49: return BcnFormat::BC4_UNORM;   // RGTC1_UNORM
        case 0x4A: return BcnFormat::BC4_SNORM;   // RGTC1_SNORM
        case 0x4B: return BcnFormat::BC5_UNORM;   // RGTC2_UNORM
        case 0x4C: return BcnFormat::BC5_SNORM;   // RGTC2_SNORM
        case 0x4D: return BcnFormat::BC6H_SFLOAT; // RGB_BPTC_SIGNED_FLOAT
        case 0x4E: return BcnFormat::BC6H_UFLOAT; // RGB_BPTC_UNSIGNED_FLOAT
        case 0x4F: return BcnFormat::BC7_UNORM;   // RGBA_BPTC_UNORM
        case 0x50: return BcnFormat::BC7_SRGB;    // RGBA_BPTC_SRGB
        default:   return BcnFormat::Unknown;
    }
}

BcnFormat bcn_format_from_vk(VkFormat vk_format) noexcept {
    switch (vk_format) {
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: return BcnFormat::BC1_UNORM;
        case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
        case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:  return BcnFormat::BC1_SRGB;
        case VK_FORMAT_BC2_UNORM_BLOCK:      return BcnFormat::BC2_UNORM;
        case VK_FORMAT_BC2_SRGB_BLOCK:       return BcnFormat::BC2_SRGB;
        case VK_FORMAT_BC3_UNORM_BLOCK:      return BcnFormat::BC3_UNORM;
        case VK_FORMAT_BC3_SRGB_BLOCK:       return BcnFormat::BC3_SRGB;
        case VK_FORMAT_BC4_UNORM_BLOCK:      return BcnFormat::BC4_UNORM;
        case VK_FORMAT_BC4_SNORM_BLOCK:      return BcnFormat::BC4_SNORM;
        case VK_FORMAT_BC5_UNORM_BLOCK:      return BcnFormat::BC5_UNORM;
        case VK_FORMAT_BC5_SNORM_BLOCK:      return BcnFormat::BC5_SNORM;
        case VK_FORMAT_BC6H_UFLOAT_BLOCK:    return BcnFormat::BC6H_UFLOAT;
        case VK_FORMAT_BC6H_SFLOAT_BLOCK:    return BcnFormat::BC6H_SFLOAT;
        case VK_FORMAT_BC7_UNORM_BLOCK:      return BcnFormat::BC7_UNORM;
        case VK_FORMAT_BC7_SRGB_BLOCK:       return BcnFormat::BC7_SRGB;
        default:                             return BcnFormat::Unknown;
    }
}

VkFormat map_bcn_to_vk_format(BcnFormat format) noexcept {
    switch (format) {
        case BcnFormat::BC1_UNORM:
        case BcnFormat::BC2_UNORM:
        case BcnFormat::BC3_UNORM:
        case BcnFormat::BC7_UNORM:
            return VK_FORMAT_R8G8B8A8_UNORM;

        case BcnFormat::BC1_SRGB:
        case BcnFormat::BC2_SRGB:
        case BcnFormat::BC3_SRGB:
        case BcnFormat::BC7_SRGB:
            return VK_FORMAT_R8G8B8A8_SRGB;

        case BcnFormat::BC4_UNORM:
            return VK_FORMAT_R8_UNORM;
        case BcnFormat::BC4_SNORM:
            return VK_FORMAT_R8_SNORM;

        case BcnFormat::BC5_UNORM:
            return VK_FORMAT_R8G8_UNORM;
        case BcnFormat::BC5_SNORM:
            return VK_FORMAT_R8G8_SNORM;

        case BcnFormat::BC6H_UFLOAT:
        case BcnFormat::BC6H_SFLOAT:
            return VK_FORMAT_R16G16B16A16_SFLOAT;

        default:
            return VK_FORMAT_UNDEFINED;
    }
}

VkFormat map_bcn_to_native_vk_format(BcnFormat format) noexcept {
    switch (format) {
        case BcnFormat::BC1_UNORM:   return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case BcnFormat::BC1_SRGB:    return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
        case BcnFormat::BC2_UNORM:   return VK_FORMAT_BC2_UNORM_BLOCK;
        case BcnFormat::BC2_SRGB:    return VK_FORMAT_BC2_SRGB_BLOCK;
        case BcnFormat::BC3_UNORM:   return VK_FORMAT_BC3_UNORM_BLOCK;
        case BcnFormat::BC3_SRGB:    return VK_FORMAT_BC3_SRGB_BLOCK;
        case BcnFormat::BC4_UNORM:   return VK_FORMAT_BC4_UNORM_BLOCK;
        case BcnFormat::BC4_SNORM:   return VK_FORMAT_BC4_SNORM_BLOCK;
        case BcnFormat::BC5_UNORM:   return VK_FORMAT_BC5_UNORM_BLOCK;
        case BcnFormat::BC5_SNORM:   return VK_FORMAT_BC5_SNORM_BLOCK;
        case BcnFormat::BC6H_UFLOAT: return VK_FORMAT_BC6H_UFLOAT_BLOCK;
        case BcnFormat::BC6H_SFLOAT: return VK_FORMAT_BC6H_SFLOAT_BLOCK;
        case BcnFormat::BC7_UNORM:   return VK_FORMAT_BC7_UNORM_BLOCK;
        case BcnFormat::BC7_SRGB:    return VK_FORMAT_BC7_SRGB_BLOCK;
        default:                     return VK_FORMAT_UNDEFINED;
    }
}

uint32_t bcn_block_bytes(BcnFormat format) noexcept {
    switch (format) {
        case BcnFormat::BC1_UNORM:
        case BcnFormat::BC1_SRGB:
        case BcnFormat::BC4_UNORM:
        case BcnFormat::BC4_SNORM:
            return 8u;

        case BcnFormat::BC2_UNORM:
        case BcnFormat::BC2_SRGB:
        case BcnFormat::BC3_UNORM:
        case BcnFormat::BC3_SRGB:
        case BcnFormat::BC5_UNORM:
        case BcnFormat::BC5_SNORM:
        case BcnFormat::BC6H_UFLOAT:
        case BcnFormat::BC6H_SFLOAT:
        case BcnFormat::BC7_UNORM:
        case BcnFormat::BC7_SRGB:
            return 16u;

        default:
            return 0u;
    }
}

uint32_t bcn_decoded_pixel_bytes(BcnFormat format) noexcept {
    switch (format) {
        case BcnFormat::BC4_UNORM:
        case BcnFormat::BC4_SNORM:
            return 1u;
        case BcnFormat::BC5_UNORM:
        case BcnFormat::BC5_SNORM:
            return 2u;
        case BcnFormat::BC1_UNORM:
        case BcnFormat::BC1_SRGB:
        case BcnFormat::BC2_UNORM:
        case BcnFormat::BC2_SRGB:
        case BcnFormat::BC3_UNORM:
        case BcnFormat::BC3_SRGB:
        case BcnFormat::BC7_UNORM:
        case BcnFormat::BC7_SRGB:
            return 4u;
        case BcnFormat::BC6H_UFLOAT:
        case BcnFormat::BC6H_SFLOAT:
            return 8u;
        default:
            return 0u;
    }
}

uint32_t compute_block_count_1d(uint32_t dim) noexcept {
    return std::max(1u, (dim + 3u) / 4u);
}

size_t compute_mip_compressed_size(BcnFormat format, uint32_t width, uint32_t height) noexcept {
    const uint32_t blk_bytes = bcn_block_bytes(format);
    if (blk_bytes == 0u) {
        return 0u;
    }
    const size_t bx = compute_block_count_1d(std::max(1u, width));
    const size_t by = compute_block_count_1d(std::max(1u, height));
    return bx * by * static_cast<size_t>(blk_bytes);
}

size_t compute_surface_compressed_size(const BcnSurfaceDesc& desc) noexcept {
    if (desc.base_width == 0u || desc.base_height == 0u || desc.mip_levels == 0u) {
        return 0u;
    }
    const uint32_t layers = std::max(1u, desc.array_layers) * std::max(1u, desc.depth);
    size_t per_layer = 0u;
    for (uint32_t mip = 0; mip < desc.mip_levels; ++mip) {
        const uint32_t mw = std::max(1u, desc.base_width >> mip);
        const uint32_t mh = std::max(1u, desc.base_height >> mip);
        per_layer += compute_mip_compressed_size(desc.format, mw, mh);
    }
    return per_layer * static_cast<size_t>(layers);
}

size_t compute_surface_decoded_size(const BcnSurfaceDesc& desc) noexcept {
    const uint32_t bpp = bcn_decoded_pixel_bytes(desc.format);
    if (bpp == 0u || desc.base_width == 0u || desc.base_height == 0u || desc.mip_levels == 0u) {
        return 0u;
    }
    const uint32_t layers = std::max(1u, desc.array_layers) * std::max(1u, desc.depth);
    size_t per_layer = 0u;
    for (uint32_t mip = 0; mip < desc.mip_levels; ++mip) {
        const size_t mw = std::max(1u, desc.base_width >> mip);
        const size_t mh = std::max(1u, desc.base_height >> mip);
        per_layer += mw * mh * static_cast<size_t>(bpp);
    }
    return per_layer * static_cast<size_t>(layers);
}

// ---------------------------------------------------------------------------
// Hash FNV-1a 64-bit
// ---------------------------------------------------------------------------

uint64_t fnv1a_64(const void* data, size_t size, uint64_t seed) noexcept {
    uint64_t h = seed;
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= kFnvPrime;
    }
    return h;
}

uint64_t compute_texture_hash(
    const BcnSurfaceDesc& desc,
    const uint8_t*        src_data,
    size_t                src_size
) noexcept {
    uint64_t h = kFnvOffsetBasis;
    h = fnv1a_64(&desc.format, sizeof(desc.format), h);
    h = fnv1a_64(&desc.base_width, sizeof(desc.base_width), h);
    h = fnv1a_64(&desc.base_height, sizeof(desc.base_height), h);
    h = fnv1a_64(&desc.mip_levels, sizeof(desc.mip_levels), h);
    h = fnv1a_64(&desc.array_layers, sizeof(desc.array_layers), h);
    h = fnv1a_64(&desc.depth, sizeof(desc.depth), h);
    if (src_data != nullptr && src_size > 0u) {
        h = fnv1a_64(src_data, src_size, h);
    }
    return h;
}

// ---------------------------------------------------------------------------
// decode_bcn_surface() & decode_bcn_region()
// ---------------------------------------------------------------------------

DecodedSurface decode_bcn_surface(
    const BcnSurfaceDesc& desc,
    const uint8_t*        src_data,
    size_t                src_size
) {
    DecodedSurface out{};
    out.source_format = desc.format;
    out.target_format = map_bcn_to_vk_format(desc.format);
    out.bytes_per_px  = bcn_decoded_pixel_bytes(desc.format);
    out.base_width    = desc.base_width;
    out.base_height   = desc.base_height;
    out.mip_levels    = desc.mip_levels;
    out.array_layers  = std::max(1u, desc.array_layers) * std::max(1u, desc.depth);

    const uint32_t blk_bytes = bcn_block_bytes(desc.format);
    if (out.target_format == VK_FORMAT_UNDEFINED || blk_bytes == 0u || out.bytes_per_px == 0u) {
        out.error = "Format BCn tidak didukung.";
        return out;
    }
    if (src_data == nullptr || src_size == 0u) {
        out.error = "Buffer sumber BCn kosong.";
        return out;
    }
    if (desc.base_width == 0u || desc.base_height == 0u || desc.mip_levels == 0u) {
        out.error = "Dimensi tekstur atau jumlah mip tidak valid.";
        return out;
    }

    const size_t expected_src = compute_surface_compressed_size(desc);
    if (src_size < expected_src) {
        out.error = "Ukuran buffer input BCn lebih kecil dari ukuran permukaan yang diharapkan.";
        BC_LOGE("decode_bcn_surface: src_size=%zu < expected=%zu (%ux%u, mips=%u, layers=%u)",
                src_size, expected_src, desc.base_width, desc.base_height,
                desc.mip_levels, out.array_layers);
        return out;
    }

    const size_t total_dst = compute_surface_decoded_size(desc);
    out.pixels.resize(total_dst);
    out.subresources.reserve(static_cast<size_t>(out.array_layers) * desc.mip_levels);

    size_t src_cursor = 0u;
    size_t dst_cursor = 0u;

    for (uint32_t layer = 0; layer < out.array_layers; ++layer) {
        for (uint32_t mip = 0; mip < desc.mip_levels; ++mip) {
            const uint32_t mip_w = std::max(1u, desc.base_width >> mip);
            const uint32_t mip_h = std::max(1u, desc.base_height >> mip);
            const uint32_t row_pitch = mip_w * out.bytes_per_px;
            const size_t mip_src_bytes = compute_mip_compressed_size(desc.format, mip_w, mip_h);
            const size_t mip_dst_bytes = static_cast<size_t>(row_pitch) * mip_h;

            DecodedSubresource sub{};
            sub.array_layer = layer;
            sub.mip_level   = mip;
            sub.width       = mip_w;
            sub.height      = mip_h;
            sub.row_pitch   = row_pitch;
            sub.src_offset  = src_cursor;
            sub.src_size    = mip_src_bytes;
            sub.dst_offset  = dst_cursor;
            sub.dst_size    = mip_dst_bytes;

            if (!decode_single_2d_plane(
                    desc.format,
                    mip_w,
                    mip_h,
                    out.bytes_per_px,
                    blk_bytes,
                    src_data + src_cursor,
                    out.pixels.data() + dst_cursor
                )) {
                out.error = "Dekode blok 4x4 gagal pada layer/mip.";
                out.pixels.clear();
                out.subresources.clear();
                return out;
            }

            out.subresources.push_back(sub);
            src_cursor += mip_src_bytes;
            dst_cursor += mip_dst_bytes;
        }
    }

#if !OCTOPATH0_HAS_BCDEC
    static bool logged_fallback_mode = false;
    if (!logged_fallback_mode) {
        logged_fallback_mode = true;
        BC_LOGW("OCTOPATH0_HAS_BCDEC=0: memakai decoder software internal (BC1-BC5 penuh, BC6H/BC7 mode fallback).");
    }
#endif

    out.ok = true;
    return out;
}

DecodedSurface decode_bcn_region(
    BcnFormat      format,
    uint32_t       width,
    uint32_t       height,
    uint32_t       mip_level,
    uint32_t       array_layer,
    const uint8_t* src_data,
    size_t         src_size
) {
    DecodedSurface out{};
    out.source_format = format;
    out.target_format = map_bcn_to_vk_format(format);
    out.bytes_per_px  = bcn_decoded_pixel_bytes(format);
    out.base_width    = width;
    out.base_height   = height;
    out.mip_levels    = 1u;
    out.array_layers  = 1u;

    const uint32_t blk_bytes = bcn_block_bytes(format);
    if (out.target_format == VK_FORMAT_UNDEFINED || blk_bytes == 0u || out.bytes_per_px == 0u) {
        out.error = "Format region BCn tidak didukung.";
        return out;
    }
    if (src_data == nullptr || width == 0u || height == 0u) {
        out.error = "Parameter region BCn tidak valid.";
        return out;
    }

    const size_t required_src = compute_mip_compressed_size(format, width, height);
    if (src_size < required_src) {
        out.error = "Ukuran sumber region BCn tidak mencukupi.";
        return out;
    }

    const uint32_t row_pitch = width * out.bytes_per_px;
    const size_t dst_bytes = static_cast<size_t>(row_pitch) * height;
    out.pixels.resize(dst_bytes);

    if (!decode_single_2d_plane(
            format, width, height, out.bytes_per_px, blk_bytes,
            src_data, out.pixels.data()
        )) {
        out.error = "Gagal mendekode region BCn.";
        out.pixels.clear();
        return out;
    }

    DecodedSubresource sub{};
    sub.array_layer = array_layer;
    sub.mip_level   = mip_level;
    sub.width       = width;
    sub.height      = height;
    sub.row_pitch   = row_pitch;
    sub.src_offset  = 0u;
    sub.src_size    = required_src;
    sub.dst_offset  = 0u;
    sub.dst_size    = dst_bytes;
    out.subresources.push_back(sub);
    out.ok = true;
    return out;
}

// ---------------------------------------------------------------------------
// TextureDiskCache (FNV-1a hash + checksum + eviction oldest-first)
// ---------------------------------------------------------------------------

TextureDiskCache::TextureDiskCache(std::string cache_dir, uint64_t max_total_bytes)
    : cache_dir_(std::move(cache_dir)), max_total_bytes_(max_total_bytes) {
    if (!cache_dir_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(cache_dir_, ec);
        if (ec) {
            BC_LOGW("Gagal membuat direktori cache tekstur '%s': %s",
                    cache_dir_.c_str(), ec.message().c_str());
        } else {
            std::lock_guard<std::mutex> lock(mutex_);
            recompute_directory_size_locked();
        }
    }
}

std::string TextureDiskCache::build_entry_path(uint64_t hash, BcnFormat format) const {
    char filename[64];
    std::snprintf(filename, sizeof(filename), "/bcn_%u_%016llx.o0tex",
                  static_cast<unsigned>(format),
                  static_cast<unsigned long long>(hash));
    return cache_dir_ + filename;
}

void TextureDiskCache::recompute_directory_size_locked() {
    uint64_t total = 0u;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(cache_dir_, ec)) {
        if (ec) {
            break;
        }
        std::error_code fec;
        if (entry.is_regular_file(fec) && entry.path().extension() == ".o0tex") {
            const uint64_t sz = entry.file_size(fec);
            if (!fec) {
                total += sz;
            }
        }
    }
    bytes_stored_ = total;
}

bool TextureDiskCache::load(
    uint64_t              hash,
    const BcnSurfaceDesc& desc,
    DecodedSurface&       out_surface
) {
    if (!is_enabled()) {
        misses_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    const std::string path = build_entry_path(hash, desc.format);
    std::lock_guard<std::mutex> lock(mutex_);

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        misses_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    DiskCacheHeader hdr{};
    if (!ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) {
        misses_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    const uint32_t expected_layers = std::max(1u, desc.array_layers) * std::max(1u, desc.depth);
    if (hdr.magic != kCacheMagic || hdr.version != kCacheVersion ||
        hdr.content_hash != hash ||
        hdr.src_format != static_cast<uint32_t>(desc.format) ||
        hdr.base_width != desc.base_width ||
        hdr.base_height != desc.base_height ||
        hdr.mip_levels != desc.mip_levels ||
        hdr.array_layers != expected_layers ||
        hdr.subres_count == 0u ||
        hdr.payload_size > max_total_bytes_) {
        misses_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    std::vector<DecodedSubresource> subresources(hdr.subres_count);
    const size_t subres_bytes = static_cast<size_t>(hdr.subres_count) * sizeof(DecodedSubresource);
    if (!ifs.read(reinterpret_cast<char*>(subresources.data()),
                  static_cast<std::streamsize>(subres_bytes))) {
        misses_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    std::vector<uint8_t> pixels(static_cast<size_t>(hdr.payload_size));
    if (!ifs.read(reinterpret_cast<char*>(pixels.data()),
                  static_cast<std::streamsize>(hdr.payload_size))) {
        misses_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    uint64_t check = fnv1a_64(subresources.data(), subres_bytes, kFnvOffsetBasis);
    check = fnv1a_64(pixels.data(), pixels.size(), check);
    if (check != hdr.payload_checksum) {
        BC_LOGW("Checksum cache tekstur tidak cocok (hash=%016llx), menghapus entri korup.",
                static_cast<unsigned long long>(hash));
        ifs.close();
        std::error_code ec;
        std::filesystem::remove(path, ec);
        recompute_directory_size_locked();
        misses_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    out_surface = DecodedSurface{};
    out_surface.ok            = true;
    out_surface.source_format = static_cast<BcnFormat>(hdr.src_format);
    out_surface.target_format = static_cast<VkFormat>(hdr.vk_format);
    out_surface.bytes_per_px  = hdr.bytes_per_px;
    out_surface.base_width    = hdr.base_width;
    out_surface.base_height   = hdr.base_height;
    out_surface.mip_levels    = hdr.mip_levels;
    out_surface.array_layers  = hdr.array_layers;
    out_surface.subresources  = std::move(subresources);
    out_surface.pixels        = std::move(pixels);

    hits_.fetch_add(1u, std::memory_order_relaxed);
    return true;
}

bool TextureDiskCache::store(
    uint64_t              hash,
    const DecodedSurface& surface,
    CacheCodec            codec
) {
    if (!is_enabled() || !surface.ok || surface.subresources.empty()) {
        return false;
    }

    const size_t subres_bytes = surface.subresources.size() * sizeof(DecodedSubresource);
    const uint64_t entry_total = sizeof(DiskCacheHeader) + subres_bytes + surface.pixels.size();
    if (entry_total > max_total_bytes_) {
        return false;
    }

    uint64_t checksum = fnv1a_64(surface.subresources.data(), subres_bytes, kFnvOffsetBasis);
    checksum = fnv1a_64(surface.pixels.data(), surface.pixels.size(), checksum);

    DiskCacheHeader hdr{};
    hdr.magic            = kCacheMagic;
    hdr.version          = kCacheVersion;
    hdr.content_hash     = hash;
    hdr.payload_checksum = checksum;
    hdr.src_format       = static_cast<uint32_t>(surface.source_format);
    hdr.vk_format        = static_cast<uint32_t>(surface.target_format);
    hdr.codec            = static_cast<uint32_t>(codec);
    hdr.bytes_per_px     = surface.bytes_per_px;
    hdr.base_width       = surface.base_width;
    hdr.base_height      = surface.base_height;
    hdr.mip_levels       = surface.mip_levels;
    hdr.array_layers     = surface.array_layers;
    hdr.subres_count     = static_cast<uint32_t>(surface.subresources.size());
    hdr.payload_size     = static_cast<uint64_t>(surface.pixels.size());

    const std::string final_path = build_entry_path(hash, surface.source_format);
    const std::string temp_path  = final_path + ".tmp";

    std::lock_guard<std::mutex> lock(mutex_);
    {
        std::ofstream ofs(temp_path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        ofs.write(reinterpret_cast<const char*>(surface.subresources.data()),
                  static_cast<std::streamsize>(subres_bytes));
        if (!surface.pixels.empty()) {
            ofs.write(reinterpret_cast<const char*>(surface.pixels.data()),
                      static_cast<std::streamsize>(surface.pixels.size()));
        }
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

    bytes_stored_ += entry_total;
    if (bytes_stored_ > max_total_bytes_) {
        // Pangkas entri terlama
        struct EntryMeta {
            std::filesystem::path           path;
            std::filesystem::file_time_type mtime;
            uint64_t                        size;
        };
        std::vector<EntryMeta> entries;
        std::error_code it_ec;
        for (const auto& entry : std::filesystem::directory_iterator(cache_dir_, it_ec)) {
            if (it_ec) break;
            std::error_code fec;
            if (entry.is_regular_file(fec) && entry.path().extension() == ".o0tex") {
                const uint64_t sz = entry.file_size(fec);
                const auto mt = entry.last_write_time(fec);
                if (!fec) {
                    entries.push_back({entry.path(), mt, sz});
                }
            }
        }
        std::sort(entries.begin(), entries.end(), [](const EntryMeta& a, const EntryMeta& b) {
            return a.mtime < b.mtime;
        });
        uint64_t total = 0u;
        for (const auto& e : entries) {
            total += e.size;
        }
        for (const auto& e : entries) {
            if (total <= max_total_bytes_) {
                break;
            }
            if (e.path == final_path) {
                continue;
            }
            std::error_code rm_ec;
            if (std::filesystem::remove(e.path, rm_ec) && !rm_ec) {
                total = (total > e.size) ? (total - e.size) : 0u;
                evictions_.fetch_add(1u, std::memory_order_relaxed);
            }
        }
        bytes_stored_ = total;
    }

    BC_LOGI("Cache tekstur disimpan: hash=%016llx (%ux%u, %zu byte)",
            static_cast<unsigned long long>(hash),
            surface.base_width, surface.base_height, surface.pixels.size());
    return true;
}

uint64_t TextureDiskCache::prune_if_needed() {
    if (!is_enabled()) {
        return 0u;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    struct EntryMeta {
        std::filesystem::path           path;
        std::filesystem::file_time_type mtime;
        uint64_t                        size;
    };
    std::vector<EntryMeta> entries;
    uint64_t total = 0u;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(cache_dir_, ec)) {
        if (ec) break;
        std::error_code fec;
        if (entry.is_regular_file(fec) && entry.path().extension() == ".o0tex") {
            const uint64_t sz = entry.file_size(fec);
            const auto mt = entry.last_write_time(fec);
            if (!fec) {
                entries.push_back({entry.path(), mt, sz});
                total += sz;
            }
        }
    }
    uint64_t evicted = 0u;
    if (total > max_total_bytes_) {
        std::sort(entries.begin(), entries.end(), [](const EntryMeta& a, const EntryMeta& b) {
            return a.mtime < b.mtime;
        });
        for (const auto& e : entries) {
            if (total <= max_total_bytes_) break;
            std::error_code rm_ec;
            if (std::filesystem::remove(e.path, rm_ec) && !rm_ec) {
                total = (total > e.size) ? (total - e.size) : 0u;
                evicted += e.size;
                evictions_.fetch_add(1u, std::memory_order_relaxed);
            }
        }
    }
    bytes_stored_ = total;
    return evicted;
}

void TextureDiskCache::clear() {
    if (!is_enabled()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(cache_dir_, ec)) {
        if (ec) break;
        std::error_code rm_ec;
        if (entry.path().extension() == ".o0tex" || entry.path().extension() == ".tmp") {
            std::filesystem::remove(entry.path(), rm_ec);
        }
    }
    bytes_stored_ = 0u;
}

TextureCacheStats TextureDiskCache::stats() const noexcept {
    TextureCacheStats s{};
    s.hits      = hits_.load(std::memory_order_relaxed);
    s.misses    = misses_.load(std::memory_order_relaxed);
    s.evictions = evictions_.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(mutex_);
    s.bytes_stored = bytes_stored_;
    return s;
}

} // namespace octopath0::nvn::bcn
