// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include <cstdint>

#define RADIXKIT_VERSION_MAJOR 0
#define RADIXKIT_VERSION_MINOR 3
#define RADIXKIT_VERSION_PATCH 0
#define RADIXKIT_VERSION                                                                           \
    (RADIXKIT_VERSION_MAJOR * 10000 + RADIXKIT_VERSION_MINOR * 100 + RADIXKIT_VERSION_PATCH)

namespace radixkit {
enum class sort_order {
    ascending, // Smallest key first (the default for every operation).
    descending // Largest key first: the exact reverse of the ascending key order.
};

enum class sort_policy {
    radix,   // Use the radix kernel without the optional adaptive front end.
    adaptive // Exact shortcuts for order, duplicates and few varying bits.
};

// Records sorted by their key with the default extractor; value is a payload.
struct key_value32 {
    std::uint32_t key;
    std::uint64_t value;
    friend constexpr bool operator==(const key_value32& a, const key_value32& b) noexcept {
        return a.key == b.key && a.value == b.value;
    }
    friend constexpr bool operator!=(const key_value32& a, const key_value32& b) noexcept {
        return !(a == b);
    }
};
struct key_value64 {
    std::uint64_t key;
    std::uint64_t value;
    friend constexpr bool operator==(const key_value64& a, const key_value64& b) noexcept {
        return a.key == b.key && a.value == b.value;
    }
    friend constexpr bool operator!=(const key_value64& a, const key_value64& b) noexcept {
        return !(a == b);
    }
};
} // namespace radixkit
