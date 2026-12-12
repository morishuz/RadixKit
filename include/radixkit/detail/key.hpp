// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "../types.hpp"
#include <bit>
#include <concepts>
#include <cstdint>
#include <limits>
#include <ranges>
#include <span>
#include <type_traits>

namespace radixkit::detail {
template<class T>
concept unsigned_key = std::same_as<std::remove_cvref_t<T>, std::uint32_t> ||
                       std::same_as<std::remove_cvref_t<T>, std::uint64_t>;

template<class T>
concept signed_key = std::same_as<std::remove_cvref_t<T>, std::int32_t> ||
                     std::same_as<std::remove_cvref_t<T>, std::int64_t>;

template<class T>
concept floating_key =
    std::same_as<std::remove_cvref_t<T>, float> || std::same_as<std::remove_cvref_t<T>, double>;

// Every supported key maps to a 32- or 64-bit unsigned image whose unsigned
// order is the documented key order, so all kernels remain unsigned-only.
template<class T>
concept supported_key = unsigned_key<T> || signed_key<T> || floating_key<T>;

static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4,
              "radixkit requires IEEE 754 binary32 float");
static_assert(std::numeric_limits<double>::is_iec559 && sizeof(double) == 8,
              "radixkit requires IEEE 754 binary64 double");

template<class T>
struct key_codec;
template<unsigned_key T>
struct key_codec<T> {
    using bits = T;
    static constexpr bits encode(T value) noexcept { return value; }
};
template<signed_key T>
struct key_codec<T> {
    using bits = std::make_unsigned_t<T>;
    static constexpr bits sign = bits{1} << (sizeof(bits) * 8 - 1);
    // Flipping the sign bit maps INT_MIN..INT_MAX onto 0..UINT_MAX in order.
    static constexpr bits encode(T value) noexcept { return static_cast<bits>(value) ^ sign; }
};
template<floating_key T>
struct key_codec<T> {
    using bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
    static constexpr bits sign = bits{1} << (sizeof(bits) * 8 - 1);
    static constexpr bits infinity = std::bit_cast<bits>(std::numeric_limits<T>::infinity());
    // IEEE 754 total order for non-NaN values: negatives are bit-inverted,
    // non-negatives get the sign bit set. -0.0 therefore precedes +0.0. Every
    // NaN, whatever its sign or payload, maps to the largest image and so sorts
    // after +infinity; NaNs compare equal to each other.
    static constexpr bits encode(T value) noexcept {
        const auto b = std::bit_cast<bits>(value);
        if ((b & ~sign) > infinity) return ~bits{0};
        return (b & sign) ? ~b : (b | sign);
    }
};

template<class Record, class Key>
using projected_key_t = std::remove_cvref_t<std::invoke_result_t<Key&, const Record&>>;

template<class T>
concept sortable_record = std::same_as<T, std::remove_cv_t<T>> && std::is_trivially_copyable_v<T> &&
                          std::is_trivially_default_constructible_v<T> && std::copyable<T>;

template<class Record, class Key>
// This checks callable shape, not semantic purity. Repeated calls (including
// copies of the extractor) must agree and must not mutate records or throw.
// Requiring const/noexcept syntax cannot prove those properties and would
// reject ordinary valid lambdas without an explicit noexcept annotation.
concept key_projection = sortable_record<Record> && std::is_copy_constructible_v<Key> &&
                         requires(Key key, const Record& record) {
                             { key(record) } -> supported_key;
                         };

// Internal kernels see only extractors that already return unsigned images.
template<class Record, class Key>
concept encoded_projection = sortable_record<Record> && std::is_copy_constructible_v<Key> &&
                             requires(Key key, const Record& record) {
                                 { key(record) } -> unsigned_key;
                             };

// Wraps a public extractor so that it returns the order-preserving unsigned
// image; Descending inverts every bit, exactly reversing the ascending order.
template<class Key, bool Descending>
struct encoded_key {
    mutable Key key;
    template<class Record>
    auto operator()(const Record& record) const {
        using T = std::remove_cvref_t<decltype(key(record))>;
        auto image = key_codec<T>::encode(key(record));
        if constexpr (Descending) image = ~image;
        return image;
    }
};

// Calls f with an unsigned-image extractor for the requested order. An
// ascending unsigned extractor is passed through unchanged so the existing
// identity-key fast paths keep applying.
template<class Record, class Key, class F>
decltype(auto) with_encoded_key(Key& key, sort_order order, F&& f) {
    using T = projected_key_t<Record, Key>;
    if (order == sort_order::descending) return f(encoded_key<Key, true>{key});
    if constexpr (unsigned_key<T>)
        return f(key);
    else
        return f(encoded_key<Key, false>{key});
}

struct default_key {
    template<supported_key T>
    T operator()(T value) const {
        return value;
    }
    std::uint32_t operator()(const key_value32& row) const { return row.key; }
    std::uint64_t operator()(const key_value64& row) const { return row.key; }
};

template<class T>
concept default_record =
    supported_key<T> || std::same_as<T, key_value32> || std::same_as<T, key_value64>;

// A mutable contiguous range of records, e.g. std::vector, std::array, C arrays
// and std::span.
template<class R>
using range_record_t = std::remove_reference_t<std::ranges::range_reference_t<R>>;

template<class R>
concept record_range = std::ranges::contiguous_range<R> && std::ranges::sized_range<R> &&
                       sortable_record<range_record_t<R>>;

// A record range that the default extractor can sort without a projection.
template<class R>
concept keyed_range = record_range<R> && default_record<std::ranges::range_value_t<R>>;

template<record_range R>
std::span<range_record_t<R>> as_span(R&& values) {
    return std::span<range_record_t<R>>(values);
}
} // namespace radixkit::detail
