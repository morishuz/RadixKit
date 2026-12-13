// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "key.hpp"
#include "adaptive.hpp"
#include "../types.hpp"
#include <new>

namespace radixkit::detail {

// O(1) sampling, then an O(n) check only when the sample is ordered. Sorts
// nearly ascending input by bounded insertion and reverses descending input.
// Returns true when values are now sorted. Stable mode reverses only strictly
// descending input, because reversing equal keys would swap their order; the
// insertion repair moves records only past strictly greater keys, so it is
// stable. On false, values are a permutation of the input (still stable).
template<bool Stable, class Record, class Key>
bool presorted_shortcut(span<Record> values, Key& key) {
    const auto n = values.size();
    if (n < 4096) return false;
    constexpr std::size_t samples = 32;
    const auto step = (n - 1) / (samples - 1);
    bool ascending = true, descending = true;
    auto previous = key(values[0]);
    for (std::size_t i = 1; i < samples; ++i) {
        const auto current = key(values[i == samples - 1 ? n - 1 : i * step]);
        ascending &= previous <= current;
        descending &= previous >= current;
        previous = current;
    }
    if (ascending) return bounded_order_repair(values, key, false);
    if (!descending) return false;
    if constexpr (Stable) {
        for (std::size_t i = 1; i < n; ++i)
            if (!(key(values[i - 1]) > key(values[i]))) return false;
    } else if (!bounded_order_repair(values, key, true)) {
        return false;
    }
    std::reverse(values.begin(), values.end());
    return true;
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
        // The 64-bit adaptive front end has its own order checks.
        if constexpr (std::is_same_v<KeyType, std::uint32_t>) {
            if (!presorted_shortcut<false>(values, key)) radix64_sort(values, key);
        } else {
            adaptive_sort(values, key);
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
    if (!presorted_shortcut<true>(values, key)) radix64_sort(values, key);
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

// Default-extractor full sort for every plain key type and record type.
template<bool Stable, class T>
void sort_default(span<T> values, sort_order order) {
    if constexpr (unsigned_key<T> || signed_key<T>) {
        // Equal integer keys are indistinguishable, so stability is implied.
        with_unsigned_image(values, order,
                            [](auto image) { sort_projected(image, default_key{}); });
    } else if constexpr (floating_key<T>) {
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
