// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "key.hpp"
#include "adaptive.hpp"
#include "../types.hpp"
#include <cstring>
#include <new>

namespace radixkit::detail {

// O(1) sampling, then an O(n) check only when the sample is ordered. Sorts
// nearly ascending input by bounded insertion, or (unstable only) by
// extracting and merging the misplaced keys, and reverses descending input.
// Returns true when values are now sorted. Stable mode reverses only strictly
// descending input, because reversing equal keys would swap their order; the
// insertion repair moves records only past strictly greater keys, so it is
// stable. On false, values are a permutation of the input (still stable).
template<bool Stable, class Record, class Key>
bool presorted_shortcut(span<Record> values, Key& key) {
    const auto n = values.size();
    if (n < 4096) return small_presorted<Stable>(values, key);
    constexpr std::size_t samples = 32;
    const auto step = (n - 1) / (samples - 1);
    bool ascending = true, descending = true;
    unsigned descents = 0;
    auto previous = key(values[0]);
    for (std::size_t i = 1; i < samples; ++i) {
        const auto current = key(values[i == samples - 1 ? n - 1 : i * step]);
        ascending &= previous <= current;
        descending &= previous >= current;
        descents += previous > current;
        previous = current;
    }
    if (ascending && bounded_order_repair(values, key, false)) return true;
    // Mostly ascending samples: a few percent of keys may be out of place.
    if constexpr (!Stable)
        if (descents <= 2) return extract_and_merge(values, key);
    if (ascending || !descending) return false;
    if constexpr (Stable) {
        for (std::size_t i = 1; i < n; ++i)
            if (!(key(values[i - 1]) > key(values[i]))) return false;
    } else if (!bounded_order_repair(values, key, true)) {
        return false;
    }
    std::reverse(values.begin(), values.end());
    return true;
}

// Records with a 64-bit key below 256K elements, or a 32-bit key below 2K,
// sort faster through the packed key/index vector sort (AVX-512) than through
// radix passes, which need six passes for 64-bit keys and whose histograms do
// not amortize on small inputs.
template<class Record, class Key>
bool small_record_sort(span<Record> values, Key& key) {
    using KeyType = key_image_t<Record, Key>;
    const auto n = values.size();
    const std::size_t limit = sizeof(KeyType) == 8 ? 262144 : 2048;
    if (n < 32 || n >= limit) return false;
    if constexpr (sizeof(KeyType) == 8) {
        if (n >= 16384) {
            // Radix sorting skips digits that never vary; when sampled keys
            // vary only in the low three 11-bit digits, its three passes win.
            KeyType varying = 0;
            const auto first = key(values[0]);
            for (std::size_t i = 1; i < 32; ++i)
                varying |= key(values[i * (n / 32)]) ^ first;
            if (varying < (KeyType(1) << 33)) return false;
        }
    }
    return packed_index_sort(values, key);
}

// Full sorting and prefix sorting enter through the same dispatcher. Only plain
// keys with our identity extractor may use the key-only champion/reconstruction.
template<class Record, class Key>
void sort_projected(span<Record> values, Key&& key) {
    static_assert(encoded_projection<Record, std::remove_reference_t<Key>>);
    using KeyType = remove_cvref_t<decltype(key(std::declval<const Record&>()))>;
    if constexpr (unsigned_key<Record> && std::is_same_v<remove_cvref_t<Key>, default_key>) {
        if constexpr (std::is_same_v<Record, std::uint32_t>) {
            if (!presorted_shortcut<false>(values, key) && !vector_sort(values))
                scatter_radix_sort(values);
        } else {
            adaptive_frontend(values, identity_key{}, [](span<Record> part) {
                if (!vector_sort(part)) sort_kernel(part, identity_key{});
            });
        }
    } else {
        // The front end checks order and duplicate structure; what is left is
        // sorted by the packed vector sort when small enough, else by radix.
        const auto sort_part = [&key](span<Record> part) {
            if (small_record_sort(part, key)) return;
            if constexpr (std::is_same_v<KeyType, std::uint32_t>)
                radix64_sort(part, key);
            else
                sort_kernel(part, key);
        };
        if constexpr (std::is_same_v<KeyType, std::uint32_t>) {
            // The front end works on 64-bit key images.
            const auto wide = [&key](const Record& r) -> std::uint64_t { return key(r); };
            adaptive_frontend(values, wide, sort_part);
        } else {
            adaptive_frontend(values, key, sort_part);
        }
    }
}

template<class T>
void sort_with_policy(span<T> values, sort_policy policy) {
    static_assert(unsigned_key<T>);
    if (policy == sort_policy::adaptive) {
        adaptive_key_sort(values);
    } else if constexpr (std::is_same_v<T, std::uint32_t>) {
        scatter_radix_sort(values);
    } else {
        sort_kernel(values, identity_key{});
    }
}

// LSD radix sorting is stable: every scatter preserves the relative order of
// equal digits, and constant digits are skipped without moving anything. The
// adaptive front ends (partitioning, run reversal, dictionaries) are not, so
// stable sorting always uses the plain LSD kernel, and std::stable_sort where
// that kernel would otherwise fall back to the unstable std::sort.
template<class Record, class Key>
void stable_sort_projected(span<Record> values, Key&& key) {
    static_assert(encoded_projection<Record, std::remove_reference_t<Key>>);
    const auto n = values.size();
    if (n < 128 || n > std::numeric_limits<std::uint32_t>::max()) {
        std::stable_sort(values.begin(), values.end(),
                         [&](const Record& a, const Record& b) { return key(a) < key(b); });
        return;
    }
    if (presorted_shortcut<true>(values, key) || small_record_sort(values, key)) return;
    radix64_sort(values, key);
}

// Integer keys whose order differs from unsigned order are rewritten in place
// as their unsigned images (an XOR with a fixed mask is its own inverse), so
// plain signed and descending keys reach the key-only unsigned kernels. A
// signed integer may be accessed through its corresponding unsigned type. The
// guard restores the caller's values even when the kernel throws bad_alloc.
template<class T, class F>
void with_unsigned_image(span<T> values, sort_order order, F&& f) {
    static_assert(unsigned_key<T> || signed_key<T>);
    using U = typename key_codec<T>::bits;
    static_assert(sizeof(U) == sizeof(T) && alignof(U) == alignof(T));
    U mask = 0;
    if constexpr (signed_key<T>) mask = key_codec<T>::sign;
    if (order == sort_order::descending) mask = static_cast<U>(~mask);
    span<U> image(reinterpret_cast<U*>(values.data()), values.size());
    if (!mask) {
        f(image);
        return;
    }
    auto flip = [&] {
        for (auto& v : image)
            v ^= mask;
    };
    struct restore {
        decltype(flip)& undo;
        ~restore() { undo(); }
    };
    flip();
    restore guard{flip};
    f(image);
}

// Plain floats are rewritten in place as their unsigned order images, so they
// reach the same key-only kernels as unsigned keys instead of decoding a key on
// every access. NaNs have no single image position, so they are first moved
// to the end, or the front for descending order, and left untouched; only
// StableNaNs keeps their relative order (and may allocate to do so).
// Placement new turns each float into an unsigned object of the same size and
// back, so the kernels never read a float through an integer lvalue. Equal
// non-NaN images are bit-identical floats, so stability is implied. The guard
// restores the caller's floats even when the kernel throws bad_alloc.
template<bool StableNaNs, class T, class F>
void with_float_image(span<T> values, sort_order order, F&& f) {
    static_assert(floating_key<T>);
    using codec = key_codec<T>;
    using U = typename codec::bits;
    static_assert(sizeof(U) == sizeof(T) && alignof(U) == alignof(T));
    const bool descending = order == sort_order::descending;
    const auto is_nan = [](T v) { return v != v; };
    std::size_t nans = 0;
    for (const auto v : values)
        nans += is_nan(v);
    const auto nan_first = [&](T v) { return is_nan(v) == descending; };
    if (nans) {
        if constexpr (StableNaNs)
            std::stable_partition(values.begin(), values.end(), nan_first);
        else
            std::partition(values.begin(), values.end(), nan_first);
    }
    auto numbers = descending ? values.subspan(nans) : values.first(values.size() - nans);
    const U invert = descending ? ~U{0} : U{0};
    for (auto& v : numbers) {
        const auto b = detail::bit_cast<U>(v);
        ::new (static_cast<void*>(&v))
            U(static_cast<U>(((b & codec::sign) ? ~b : (b | codec::sign)) ^ invert));
    }
    auto* image = std::launder(reinterpret_cast<U*>(numbers.data()));
    struct restore {
        U* image;
        std::size_t n;
        U invert;
        ~restore() {
            for (std::size_t i = 0; i < n; ++i) {
                const U u = image[i] ^ invert;
                const U b =
                    (u & codec::sign) ? static_cast<U>(u & ~codec::sign) : static_cast<U>(~u);
                ::new (static_cast<void*>(image + i)) T(detail::bit_cast<T>(b));
            }
        }
    } guard{image, numbers.size(), invert};
    f(span<U>(image, numbers.size()));
}

// Reuses the storage of n trivially copyable objects as objects of another
// type of the same size with the same bytes. memmove implicitly creates the
// new objects and compilers remove it (the polyfill for C++23
// std::start_lifetime_as_array); MSVC does not exploit type-based aliasing.
template<class To, class From>
To* reuse_storage_as(From* p, std::size_t n) {
    static_assert(sizeof(To) == sizeof(From) && alignof(To) == alignof(From));
#if defined(_MSC_VER) && !defined(__clang__)
    (void)n;
    return reinterpret_cast<To*>(p);
#else
    return std::launder(static_cast<To*>(std::memmove(p, p, n * sizeof(From))));
#endif
}

// Order image of IEEE 754 bits, with every NaN mapped to the maximum: the
// key the adaptive front ends see when floats are sorted in place.
template<class T>
struct float_bits_key {
    using U = typename key_codec<T>::bits;
    U operator()(U b) const {
        constexpr unsigned top = sizeof(U) * 8 - 1;
        const U image = b ^ (U(U{0} - (b >> top)) | key_codec<T>::sign);
        return (b & ~key_codec<T>::sign) > key_codec<T>::infinity ? ~U{0} : image;
    }
};

// The float kernel sorts NaNs by their images, which puts negative NaNs
// first; rotate them behind the positive NaNs at the end.
template<class T, class U>
void move_leading_nans(span<U> part) {
    std::size_t k = 0;
    while (k < part.size() && (part[k] & ~key_codec<T>::sign) > key_codec<T>::infinity)
        ++k;
    if (k) std::rotate(part.begin(), part.begin() + k, part.end());
}

// Ascending sort of plain floats without separate conversion passes: the
// front ends read the bit patterns through float_bits_key, and the vector
// kernel converts keys as it partitions. Returns false, with values
// untouched, when no vector kernel applies (the caller then uses the image
// path). Stable sorting keeps the image path for inputs with NaNs, because
// this path does not keep NaNs in their original order.
template<bool Stable, class T>
bool float_vector_sort(span<T> values) {
    using U = typename key_codec<T>::bits;
    const auto level = simd_level();
    if (level == simd_isa::none || (sizeof(T) == 8 && level != simd_isa::avx512)) return false;
    if (values.size() < 2) return true;
    if constexpr (Stable) {
        bool nan = false;
        for (const auto v : values)
            nan |= v != v;
        if (nan) return false;
    }
    const auto n = values.size();
    span<U> bits(reuse_storage_as<U>(values.data(), n), n);
    float_bits_key<T> key;
    const auto kernel = [](span<U> part) {
        simd_sort_float(part.data(), part.size());
        move_leading_nans<T>(part);
    };
    if constexpr (sizeof(T) == 4) {
        if (!presorted_shortcut<false>(bits, key)) kernel(bits);
    } else {
        adaptive_frontend(bits, key, kernel);
    }
    reuse_storage_as<T>(bits.data(), n);
    return true;
}

// Default-extractor full sort for every plain key type and record type.
template<bool Stable, class T>
void sort_default(span<T> values, sort_order order) {
    if constexpr (unsigned_key<T> || signed_key<T>) {
        // Equal integer keys are indistinguishable, so stability is implied.
        with_unsigned_image(values, order,
                            [](auto image) { sort_projected(image, default_key{}); });
    } else if constexpr (floating_key<T>) {
        if (order == sort_order::ascending && float_vector_sort<Stable>(values)) return;
        with_float_image<Stable>(values, order,
                                 [](auto image) { sort_projected(image, default_key{}); });
    } else {
        default_key key;
        with_encoded_key<T>(key, order, [&](auto encoded) {
            if constexpr (Stable)
                stable_sort_projected(values, encoded);
            else
                sort_projected(values, encoded);
        });
    }
}
} // namespace radixkit::detail
