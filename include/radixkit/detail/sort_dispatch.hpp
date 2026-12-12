// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fast32 contributors
#pragma once
#include "key.hpp"
#include <algorithm>
#include <span>
#include <utility>
#include "adaptive_keys.hpp"
#include "../sort_policy.hpp"

namespace radixkit::detail {
// Full sorting and prefix sorting enter through the same dispatcher. Only plain
// keys with our identity extractor may use the key-only champion/reconstruction.
template<class Record, class Key>
    requires encoded_projection<Record, std::remove_reference_t<Key>>
inline void sort_projected(std::span<Record> values, Key&& key) {
    if constexpr (unsigned_key<Record> && std::same_as<std::remove_cvref_t<Key>, default_key>) {
        if constexpr (std::same_as<Record, std::uint32_t>)
            scatter_radix_sort(values);
        else
            wide::adaptive_sort(values, wide::identity_key64{});
    } else {
        using KeyType = std::remove_cvref_t<decltype(key(std::declval<const Record&>()))>;
        if constexpr (std::same_as<KeyType, std::uint32_t>)
            radix64_sort<11, 2>(values, key);
        else
            wide::adaptive_sort(values, key);
    }
}

template<unsigned_key T>
inline void sort_with_policy(std::span<T> values, sort_policy policy) {
    if (policy == sort_policy::adaptive) {
        adaptive_keys::sort(values);
    } else if constexpr (std::same_as<T, std::uint32_t>) {
        scatter_radix_sort(values);
    } else {
        wide::sort_kernel(values, wide::identity_key64{});
    }
}

// LSD radix sorting is stable: every scatter preserves the relative order of
// equal digits, and constant digits are skipped without moving anything. The
// adaptive front ends (partitioning, run reversal, dictionaries) are not, so
// stable sorting always uses the plain LSD kernel, and std::stable_sort where
// that kernel would otherwise fall back to the unstable std::sort.
template<class Record, class Key>
    requires encoded_projection<Record, std::remove_reference_t<Key>>
inline void stable_sort_projected(std::span<Record> values, Key&& key) {
    const auto n = values.size();
    if (n < 128 || n > std::numeric_limits<std::uint32_t>::max()) {
        std::stable_sort(values.begin(), values.end(),
            [&](const Record& a, const Record& b) { return key(a) < key(b); });
        return;
    }
    radix64_sort<11, 2>(values, key);
}

// Integer keys whose order differs from unsigned order are rewritten in place
// as their unsigned images (an XOR with a fixed mask is its own inverse), so
// plain signed and descending keys reach the key-only unsigned kernels. A
// signed integer may be accessed through its corresponding unsigned type. The
// guard restores the caller's values even when the kernel throws bad_alloc.
template<class T, class F>
    requires(unsigned_key<T> || signed_key<T>)
inline void with_unsigned_image(std::span<T> values, sort_order order, F&& f) {
    using U = typename key_codec<T>::bits;
    static_assert(sizeof(U) == sizeof(T) && alignof(U) == alignof(T));
    U mask = 0;
    if constexpr (signed_key<T>) mask = key_codec<T>::sign;
    if (order == sort_order::descending) mask = static_cast<U>(~mask);
    std::span<U> image(reinterpret_cast<U*>(values.data()), values.size());
    if (!mask) {
        f(image);
        return;
    }
    auto flip = [&] { for (auto& v : image) v ^= mask; };
    struct restore {
        decltype(flip)& undo;
        ~restore() { undo(); }
    };
    flip();
    restore guard{flip};
    f(image);
}

// Default-extractor full sort for every plain key type and record type.
template<class T>
inline void sort_default(std::span<T> values, sort_order order, bool stable) {
    if constexpr (unsigned_key<T> || signed_key<T>) {
        // Equal integer keys are indistinguishable, so stability is implied.
        with_unsigned_image(values, order, [](auto image) {
            sort_projected(image, default_key{});
        });
    } else {
        default_key key;
        with_encoded_key<T>(key, order, [&](auto encoded) {
            if (stable) stable_sort_projected(values, encoded);
            else sort_projected(values, encoded);
        });
    }
}
} // namespace radixkit::detail
