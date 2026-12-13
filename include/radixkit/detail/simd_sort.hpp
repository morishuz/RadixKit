// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

// Vectorized quicksort for plain unsigned 32/64-bit key images on x86-64.
// Partitioning compresses each vector into its < pivot and >= pivot lanes;
// pieces of up to a few hundred keys are finished by an in-register bitonic
// network. AVX-512 and AVX2 kernels are compiled with per-function target
// attributes and chosen at run time, so callers need no -march flags.
// Define RADIXKIT_DISABLE_SIMD to compile only the portable radix kernels.
#if !defined(RADIXKIT_DISABLE_SIMD) && (defined(__x86_64__) || defined(_M_X64)) &&                 \
    (defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER))
#define RADIXKIT_SIMD_X86 1
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#endif

namespace radixkit::detail {

enum class simd_isa : int { none = 0, avx2 = 1, avx512 = 2 };

// Tests set this to force a lower level; it can never raise the level above
// what the CPU and OS support.
inline simd_isa simd_level_cap = simd_isa::avx512;

// When non-negative, the number of partition rounds a vector selection may
// take before it hands the rest to radix selection (by default, twice the
// bit width of the input size). Tests set it to exercise that hand-off.
inline int simd_select_round_limit = -1;

#if defined(RADIXKIT_SIMD_X86)
inline simd_isa detect_simd_isa() {
    unsigned a = 0, b = 0, c = 0, d = 0;
    const auto cpuid = [&](unsigned leaf, unsigned sub) {
#if defined(_MSC_VER) && !defined(__clang__)
        int r[4];
        __cpuidex(r, int(leaf), int(sub));
        a = unsigned(r[0]), b = unsigned(r[1]), c = unsigned(r[2]), d = unsigned(r[3]);
#else
        __cpuid_count(leaf, sub, a, b, c, d);
#endif
    };
    cpuid(0, 0);
    if (a < 7) return simd_isa::none;
    cpuid(1, 0);
    const bool osxsave = c & (1u << 27), avx = c & (1u << 28), popcnt = c & (1u << 23);
    if (!osxsave || !avx || !popcnt) return simd_isa::none;
#if defined(_MSC_VER) && !defined(__clang__)
    const auto xcr0 = static_cast<std::uint64_t>(_xgetbv(0));
#else
    unsigned lo = 0, hi = 0;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    const auto xcr0 = (std::uint64_t(hi) << 32) | lo;
#endif
    if ((xcr0 & 0x6) != 0x6) return simd_isa::none;
    cpuid(7, 0);
    const bool avx2 = b & (1u << 5), bmi1 = b & (1u << 3), bmi2 = b & (1u << 8);
    const bool avx512f = b & (1u << 16);
    if (!avx2 || !bmi1 || !bmi2) return simd_isa::none;
    if (avx512f && (xcr0 & 0xE6) == 0xE6) return simd_isa::avx512;
    return simd_isa::avx2;
}

inline simd_isa simd_level() {
    static const simd_isa detected = detect_simd_isa();
    return std::min(detected, simd_level_cap);
}

// Compressing straight to memory (vpcompressd/q with a memory operand) is
// the faster partition store on Intel cores, but microcoded and very slow on
// AMD Zen 4, so it is used only on Intel CPUs.
inline bool detect_memory_compress() {
    unsigned a = 0, b = 0, c = 0, d = 0;
#if defined(_MSC_VER) && !defined(__clang__)
    int r[4];
    __cpuidex(r, 0, 0);
    b = unsigned(r[1]), c = unsigned(r[2]), d = unsigned(r[3]);
#else
    __cpuid_count(0, 0, a, b, c, d);
#endif
    (void)a;
    // "GenuineIntel" in EBX, EDX, ECX.
    return b == 0x756e6547u && d == 0x49656e69u && c == 0x6c65746eu;
}

inline bool simd_memory_compress() {
    static const bool fast = detect_memory_compress();
    return fast;
}
#else
inline simd_isa simd_level() { return simd_isa::none; }
inline bool simd_memory_compress() { return false; }
#endif

namespace simd_common {
// Bitmask of the lanes whose index has any bit of j set.
template<int W>
constexpr unsigned lane_bits(int j) {
    unsigned m = 0;
    for (int i = 0; i < W; ++i)
        if (i & j) m |= 1u << i;
    return m;
}

template<class T, int W>
constexpr std::array<T, W> xor_index(int x) {
    std::array<T, W> a{};
    for (int i = 0; i < W; ++i)
        a[i] = T(i ^ x);
    return a;
}

// 32-bit lane indices that move a 64-bit lane i to lane i ^ x.
template<int W>
constexpr std::array<std::int32_t, 2 * W> xor_index_pairs(int x) {
    std::array<std::int32_t, 2 * W> a{};
    for (int i = 0; i < W; ++i) {
        a[2 * i] = 2 * (i ^ x);
        a[2 * i + 1] = 2 * (i ^ x) + 1;
    }
    return a;
}

// For every lane mask of W lanes: a permutation (as packed 4-bit lane
// indices) that moves selected lanes to the front and the others behind them.
// Pairs doubles every index for 64-bit lanes addressed as 32-bit lanes.
template<int W, bool Pairs>
constexpr std::array<std::uint32_t, (1u << W)> compress_table() {
    std::array<std::uint32_t, (1u << W)> t{};
    for (unsigned m = 0; m < (1u << W); ++m) {
        std::uint32_t packed = 0;
        int out = 0;
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < W; ++i)
                if (bool(m & (1u << i)) == (pass == 0)) {
                    if constexpr (Pairs) {
                        packed |= std::uint32_t(2 * i) << (4 * out++);
                        packed |= std::uint32_t(2 * i + 1) << (4 * out++);
                    } else {
                        packed |= std::uint32_t(i) << (4 * out++);
                    }
                }
        t[m] = packed;
    }
    return t;
}

inline unsigned popcount32(unsigned x) {
#if defined(_MSC_VER) && !defined(__clang__)
    return unsigned(__popcnt(x));
#else
    return unsigned(__builtin_popcount(x));
#endif
}

inline int bit_width(std::size_t n) {
    int w = 0;
    for (; n; n >>= 1)
        ++w;
    return w;
}

// Immediate for a 4-block shuffle that moves block b to block b ^ x.
constexpr int block_xor_imm(int x) {
    int imm = 0;
    for (int b = 0; b < 4; ++b)
        imm |= (b ^ x) << (2 * b);
    return imm;
}

template<class T>
constexpr T median3(T a, T b, T c) {
    return std::max(std::min(a, b), std::min(std::max(a, b), c));
}
} // namespace simd_common

#if defined(RADIXKIT_SIMD_X86)

#if defined(__clang__)
#define RADIXKIT_SIMD_BEGIN(features)                                                              \
    _Pragma(RADIXKIT_SIMD_STR(                                                                     \
        clang attribute push(__attribute__((target(features))), apply_to = function)))
#define RADIXKIT_SIMD_END _Pragma("clang attribute pop")
#elif defined(__GNUC__)
#define RADIXKIT_SIMD_BEGIN(features)                                                              \
    _Pragma("GCC push_options") _Pragma(RADIXKIT_SIMD_STR(GCC target(features)))
#define RADIXKIT_SIMD_END _Pragma("GCC pop_options")
#else
#define RADIXKIT_SIMD_BEGIN(features)
#define RADIXKIT_SIMD_END
#endif
#define RADIXKIT_SIMD_STR(x) #x

// ---------------------------------------------------------------- AVX-512
namespace simd_avx512 {
RADIXKIT_SIMD_BEGIN("avx512f,avx2,bmi,bmi2,popcnt")

template<class T>
struct ops;

template<>
struct ops<std::uint32_t> {
    using T = std::uint32_t;
    using V = __m512i;
    static constexpr int W = 16;
    static constexpr int base_vectors = 16;
    static constexpr std::size_t unroll = 4;
    static V load(const T* p) { return _mm512_loadu_si512(p); }
    static void store(T* p, V v) { _mm512_storeu_si512(p, v); }
    static V set1(T x) { return _mm512_set1_epi32(int(x)); }
    static V bxor(V a, V b) { return _mm512_xor_si512(a, b); }
    static V bor(V a, V b) { return _mm512_or_si512(a, b); }
    static V sign_fill(V v) { return _mm512_srai_epi32(v, 31); }
    static V set_above(V v, V test, V limit) {
        return _mm512_mask_mov_epi32(v, _mm512_cmpgt_epu32_mask(test, limit),
                                     _mm512_set1_epi32(-1));
    }
    static T image(T x) { return x; }
    // The first count < W lanes from p; the others hold the maximum key.
    static V load_partial(const T* p, std::size_t count, T fill) {
        return _mm512_mask_loadu_epi32(set1(fill), __mmask16((1u << count) - 1), p);
    }
    // IEEE 754 bits to their unsigned order image and back (see key_codec).
    static V float_image(V x) {
        return _mm512_xor_si512(x, _mm512_or_si512(_mm512_srai_epi32(x, 31), set1(0x80000000u)));
    }
    static V float_bits(V u) {
        return _mm512_xor_si512(
            u, _mm512_or_si512(_mm512_srai_epi32(_mm512_ternarylogic_epi32(u, u, u, 0x55), 31),
                               set1(0x80000000u)));
    }
    static void store_partial(T* p, V v, std::size_t count) {
        _mm512_mask_storeu_epi32(p, __mmask16((1u << count) - 1), v);
    }
    static V min(V a, V b) { return _mm512_min_epu32(a, b); }
    static V max(V a, V b) { return _mm512_max_epu32(a, b); }
    template<int X>
    static V xor_lanes(V v) {
        // Cheaper in-lane and whole-block shuffles where they suffice.
        if constexpr (X == 1)
            return _mm512_shuffle_epi32(v, _MM_PERM_CDAB);
        else if constexpr (X == 2)
            return _mm512_shuffle_epi32(v, _MM_PERM_BADC);
        else if constexpr (X == 3)
            return _mm512_shuffle_epi32(v, _MM_PERM_ABCD);
        else if constexpr (X % 4 == 0)
            return _mm512_shuffle_i32x4(v, v, simd_common::block_xor_imm(X / 4));
        alignas(64) static constexpr auto idx = simd_common::xor_index<std::int32_t, W>(X);
        return _mm512_permutexvar_epi32(_mm512_load_si512(idx.data()), v);
    }
    // Lanes in Bits take max(a, b), the others min(a, b).
    template<unsigned Bits>
    static V blend(V a, V b) {
        return _mm512_mask_blend_epi32(__mmask16(Bits), a, b);
    }
    template<unsigned Bits>
    static V minmax(V a, V b) {
        return _mm512_mask_max_epu32(_mm512_min_epu32(a, b), __mmask16(Bits), a, b);
    }
    static unsigned below(V v, V p) { return _mm512_cmplt_epu32_mask(v, p); }
    static unsigned not_above(V v, V p) { return _mm512_cmple_epu32_mask(v, p); }
    template<bool MemoryCompress>
    static void store_split(V v, unsigned mask, unsigned low, T* left, T* right_end) {
        if constexpr (MemoryCompress) {
            _mm512_mask_compressstoreu_epi32(left, __mmask16(mask), v);
            _mm512_mask_compressstoreu_epi32(right_end - (W - low), __mmask16(~mask), v);
        } else {
            _mm512_storeu_si512(left, _mm512_maskz_compress_epi32(__mmask16(mask), v));
            const unsigned high = W - low;
            _mm512_mask_storeu_epi32(right_end - high, __mmask16((1u << high) - 1),
                                     _mm512_maskz_compress_epi32(__mmask16(~mask), v));
        }
    }
};

template<>
struct ops<std::uint64_t> {
    using T = std::uint64_t;
    using V = __m512i;
    static constexpr int W = 8;
    static constexpr int base_vectors = 16;
    static constexpr std::size_t unroll = 4;
    static V load(const T* p) { return _mm512_loadu_si512(p); }
    static void store(T* p, V v) { _mm512_storeu_si512(p, v); }
    static V set1(T x) { return _mm512_set1_epi64(static_cast<long long>(x)); }
    static V bxor(V a, V b) { return _mm512_xor_si512(a, b); }
    static V bor(V a, V b) { return _mm512_or_si512(a, b); }
    static V sign_fill(V v) { return _mm512_srai_epi64(v, 63); }
    static V set_above(V v, V test, V limit) {
        return _mm512_mask_mov_epi64(v, _mm512_cmpgt_epu64_mask(test, limit),
                                     _mm512_set1_epi64(-1));
    }
    static T image(T x) { return x; }
    static V load_partial(const T* p, std::size_t count, T fill) {
        return _mm512_mask_loadu_epi64(set1(fill), __mmask8((1u << count) - 1), p);
    }
    static V float_image(V x) {
        return _mm512_xor_si512(x, _mm512_or_si512(_mm512_srai_epi64(x, 63), set1(T(1) << 63)));
    }
    static V float_bits(V u) {
        return _mm512_xor_si512(
            u, _mm512_or_si512(_mm512_srai_epi64(_mm512_ternarylogic_epi64(u, u, u, 0x55), 63),
                               set1(T(1) << 63)));
    }
    static void store_partial(T* p, V v, std::size_t count) {
        _mm512_mask_storeu_epi64(p, __mmask8((1u << count) - 1), v);
    }
    static V min(V a, V b) { return _mm512_min_epu64(a, b); }
    static V max(V a, V b) { return _mm512_max_epu64(a, b); }
    template<int X>
    static V xor_lanes(V v) {
        if constexpr (X == 1)
            return _mm512_shuffle_epi32(v, _MM_PERM_BADC);
        else if constexpr (X % 2 == 0)
            return _mm512_shuffle_i64x2(v, v, simd_common::block_xor_imm(X / 2));
        alignas(64) static constexpr auto idx = simd_common::xor_index<std::int64_t, W>(X);
        return _mm512_permutexvar_epi64(_mm512_load_si512(idx.data()), v);
    }
    template<unsigned Bits>
    static V blend(V a, V b) {
        return _mm512_mask_blend_epi64(__mmask8(Bits), a, b);
    }
    template<unsigned Bits>
    static V minmax(V a, V b) {
        return _mm512_mask_max_epu64(_mm512_min_epu64(a, b), __mmask8(Bits), a, b);
    }
    static unsigned below(V v, V p) { return _mm512_cmplt_epu64_mask(v, p); }
    static unsigned not_above(V v, V p) { return _mm512_cmple_epu64_mask(v, p); }
    template<bool MemoryCompress>
    static void store_split(V v, unsigned mask, unsigned low, T* left, T* right_end) {
        if constexpr (MemoryCompress) {
            _mm512_mask_compressstoreu_epi64(left, __mmask8(mask), v);
            _mm512_mask_compressstoreu_epi64(right_end - (W - low), __mmask8(~mask), v);
        } else {
            _mm512_storeu_si512(left, _mm512_maskz_compress_epi64(__mmask8(mask), v));
            const unsigned high = W - low;
            _mm512_mask_storeu_epi64(right_end - high, __mmask8((1u << high) - 1),
                                     _mm512_maskz_compress_epi64(__mmask8(~mask), v));
        }
    }
};

#include "simd_sort.inl"
RADIXKIT_SIMD_END
} // namespace simd_avx512

// ---------------------------------------------------------------- AVX2
namespace simd_avx2 {
RADIXKIT_SIMD_BEGIN("avx2,bmi,bmi2,popcnt")

template<class T>
struct ops;

template<>
struct ops<std::uint32_t> {
    using T = std::uint32_t;
    using V = __m256i;
    static constexpr int W = 8;
    static constexpr int base_vectors = 16;
    static constexpr std::size_t unroll = 4;
    static V load(const T* p) { return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)); }
    static void store(T* p, V v) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), v); }
    static V set1(T x) { return _mm256_set1_epi32(int(x)); }
    static V bxor(V a, V b) { return _mm256_xor_si256(a, b); }
    static V bor(V a, V b) { return _mm256_or_si256(a, b); }
    static V sign_fill(V v) { return _mm256_srai_epi32(v, 31); }
    // test and limit must be below 2^31 here (signed comparison).
    static V set_above(V v, V test, V limit) {
        return _mm256_or_si256(v, _mm256_cmpgt_epi32(test, limit));
    }
    static T image(T x) { return x; }
    static V lanes_below(std::size_t count) {
        return _mm256_cmpgt_epi32(_mm256_set1_epi32(int(count)),
                                  _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
    }
    static V load_partial(const T* p, std::size_t count, T fill) {
        const V m = lanes_below(count);
        return _mm256_or_si256(_mm256_maskload_epi32(reinterpret_cast<const int*>(p), m),
                               _mm256_andnot_si256(m, set1(fill)));
    }
    static V float_image(V x) {
        return _mm256_xor_si256(x, _mm256_or_si256(_mm256_srai_epi32(x, 31), set1(0x80000000u)));
    }
    static V float_bits(V u) {
        const V not_u = _mm256_xor_si256(u, _mm256_set1_epi32(-1));
        return _mm256_xor_si256(u,
                                _mm256_or_si256(_mm256_srai_epi32(not_u, 31), set1(0x80000000u)));
    }
    static void store_partial(T* p, V v, std::size_t count) {
        _mm256_maskstore_epi32(reinterpret_cast<int*>(p), lanes_below(count), v);
    }
    static V min(V a, V b) { return _mm256_min_epu32(a, b); }
    static V max(V a, V b) { return _mm256_max_epu32(a, b); }
    template<int X>
    static V xor_lanes(V v) {
        alignas(32) static constexpr auto idx = simd_common::xor_index<std::int32_t, W>(X);
        return _mm256_permutevar8x32_epi32(
            v, _mm256_load_si256(reinterpret_cast<const __m256i*>(idx.data())));
    }
    template<unsigned Bits>
    static V blend(V a, V b) {
        return _mm256_blend_epi32(a, b, int(Bits));
    }
    template<unsigned Bits>
    static V minmax(V a, V b) {
        return _mm256_blend_epi32(_mm256_min_epu32(a, b), _mm256_max_epu32(a, b), int(Bits));
    }
    static V flip(V v) { return _mm256_xor_si256(v, _mm256_set1_epi32(int(0x80000000u))); }
    static unsigned below(V v, V p) {
        return unsigned(
            _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpgt_epi32(flip(p), flip(v)))));
    }
    static unsigned not_above(V v, V p) {
        return ~unsigned(
                   _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpgt_epi32(flip(v), flip(p))))) &
               0xFF;
    }
    template<bool>
    static void store_split(V v, unsigned mask, unsigned, T* left, T* right_end) {
        static constexpr auto table = simd_common::compress_table<W, false>();
        const auto packed = _mm256_set1_epi32(int(table[mask]));
        const auto shifts = _mm256_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28);
        const auto idx = _mm256_and_si256(_mm256_srlv_epi32(packed, shifts), _mm256_set1_epi32(15));
        const auto p = _mm256_permutevar8x32_epi32(v, idx);
        store(left, p);
        store(right_end - W, p);
    }
};

template<>
struct ops<std::uint64_t> {
    using T = std::uint64_t;
    using V = __m256i;
    static constexpr int W = 4;
    static constexpr int base_vectors = 16;
    static constexpr std::size_t unroll = 4;
    static V load(const T* p) { return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)); }
    static void store(T* p, V v) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), v); }
    static V set1(T x) { return _mm256_set1_epi64x(static_cast<long long>(x)); }
    static V bxor(V a, V b) { return _mm256_xor_si256(a, b); }
    static V bor(V a, V b) { return _mm256_or_si256(a, b); }
    static V sign_fill(V v) { return _mm256_cmpgt_epi64(_mm256_setzero_si256(), v); }
    // test and limit must be below 2^63 here (signed comparison).
    static V set_above(V v, V test, V limit) {
        return _mm256_or_si256(v, _mm256_cmpgt_epi64(test, limit));
    }
    static T image(T x) { return x; }
    static V lanes_below(std::size_t count) {
        return _mm256_cmpgt_epi64(_mm256_set1_epi64x(static_cast<long long>(count)),
                                  _mm256_setr_epi64x(0, 1, 2, 3));
    }
    static V load_partial(const T* p, std::size_t count, T fill) {
        const V m = lanes_below(count);
        return _mm256_or_si256(_mm256_maskload_epi64(reinterpret_cast<const long long*>(p), m),
                               _mm256_andnot_si256(m, set1(fill)));
    }
    static V float_image(V x) {
        const V sign = _mm256_cmpgt_epi64(_mm256_setzero_si256(), x);
        return _mm256_xor_si256(x, _mm256_or_si256(sign, set1(T(1) << 63)));
    }
    static V float_bits(V u) {
        const V positive = _mm256_cmpgt_epi64(_mm256_setzero_si256(), u);
        return _mm256_xor_si256(
            u,
            _mm256_or_si256(_mm256_xor_si256(positive, _mm256_set1_epi64x(-1)), set1(T(1) << 63)));
    }
    static void store_partial(T* p, V v, std::size_t count) {
        _mm256_maskstore_epi64(reinterpret_cast<long long*>(p), lanes_below(count), v);
    }
    static V flip(V v) {
        return _mm256_xor_si256(v,
                                _mm256_set1_epi64x(static_cast<long long>(0x8000000000000000ull)));
    }
    static V greater(V a, V b) { return _mm256_cmpgt_epi64(flip(a), flip(b)); }
    static V min(V a, V b) { return _mm256_blendv_epi8(a, b, greater(a, b)); }
    static V max(V a, V b) { return _mm256_blendv_epi8(b, a, greater(a, b)); }
    template<int X>
    static V xor_lanes(V v) {
        alignas(32) static constexpr auto idx = simd_common::xor_index_pairs<W>(X);
        return _mm256_permutevar8x32_epi32(
            v, _mm256_load_si256(reinterpret_cast<const __m256i*>(idx.data())));
    }
    static constexpr int pair_bits(unsigned bits) {
        int r = 0;
        for (int i = 0; i < W; ++i)
            if (bits & (1u << i)) r |= 3 << (2 * i);
        return r;
    }
    template<unsigned Bits>
    static V blend(V a, V b) {
        return _mm256_blend_epi32(a, b, pair_bits(Bits));
    }
    template<unsigned Bits>
    static V minmax(V a, V b) {
        const auto g = greater(a, b);
        return _mm256_blend_epi32(_mm256_blendv_epi8(a, b, g), _mm256_blendv_epi8(b, a, g),
                                  pair_bits(Bits));
    }
    static unsigned below(V v, V p) {
        return unsigned(_mm256_movemask_pd(_mm256_castsi256_pd(greater(p, v))));
    }
    static unsigned not_above(V v, V p) {
        return ~unsigned(_mm256_movemask_pd(_mm256_castsi256_pd(greater(v, p)))) & 0xF;
    }
    template<bool>
    static void store_split(V v, unsigned mask, unsigned, T* left, T* right_end) {
        static constexpr auto table = simd_common::compress_table<W, true>();
        const auto packed = _mm256_set1_epi32(int(table[mask]));
        const auto shifts = _mm256_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28);
        const auto idx = _mm256_and_si256(_mm256_srlv_epi32(packed, shifts), _mm256_set1_epi32(15));
        const auto p = _mm256_permutevar8x32_epi32(v, idx);
        store(left, p);
        store(right_end - W, p);
    }
};

#include "simd_sort.inl"
RADIXKIT_SIMD_END
} // namespace simd_avx2

#undef RADIXKIT_SIMD_BEGIN
#undef RADIXKIT_SIMD_END
#undef RADIXKIT_SIMD_STR
#endif // RADIXKIT_SIMD_X86

// Sorts an unsigned key image with the best available vector kernel. Returns
// false, leaving values untouched, when no kernel is available.
template<class T>
bool simd_sort(T* data, std::size_t n) {
    static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>);
#if defined(RADIXKIT_SIMD_X86)
    switch (simd_level()) {
    case simd_isa::avx512:
        simd_avx512::quicksort(data, n);
        return true;
    case simd_isa::avx2:
        simd_avx2::quicksort(data, n);
        return true;
    default:
        return false;
    }
#else
    (void)data;
    (void)n;
    return false;
#endif
}

// Selects rank k with the best available vector kernel, comparing keys by
// the image described by key_view<T, Float, Mask> (for Float, NaNs order
// after +infinity before Mask applies). Returns false when no
// kernel is available ([first, first + n) is then untouched) or when the
// kernel gives up; in both cases [first, first + n) holds rank k afterwards.
template<class T, bool Float, T Mask>
bool simd_select(T* data, std::size_t& first, std::size_t& n, std::size_t& k) {
    static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>);
#if defined(RADIXKIT_SIMD_X86)
    switch (simd_level()) {
    case simd_isa::avx512:
        if constexpr (!Float && Mask == 0)
            return simd_avx512::quickselect(data, first, n, k);
        else
            return simd_avx512::quickselect<T, simd_avx512::key_view<T, Float, Mask>>(data, first,
                                                                                      n, k);
    case simd_isa::avx2:
        if constexpr (!Float && Mask == 0)
            return simd_avx2::quickselect(data, first, n, k);
        else
            return simd_avx2::quickselect<T, simd_avx2::key_view<T, Float, Mask>>(data, first, n,
                                                                                  k);
    default:
        return false;
    }
#else
    (void)data;
    (void)first;
    (void)n;
    (void)k;
    return false;
#endif
}

// Sorts the IEEE 754 bit patterns of floats (as uint32_t) or doubles (as
// uint64_t) in their total order, converting to order images inside the
// kernel. Returns false, leaving values untouched, when no kernel is
// available. NaNs sort by their image: negative ones first, positive last.
template<class T>
bool simd_sort_float(T* data, std::size_t n) {
    static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>);
#if defined(RADIXKIT_SIMD_X86)
    switch (simd_level()) {
    case simd_isa::avx512:
        simd_avx512::quicksort_float(data, n);
        return true;
    case simd_isa::avx2:
        simd_avx2::quicksort_float(data, n);
        return true;
    default:
        return false;
    }
#else
    (void)data;
    (void)n;
    return false;
#endif
}

} // namespace radixkit::detail
