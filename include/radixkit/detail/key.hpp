// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "../types.hpp"
#include "compat.hpp"
#include <cstdint>
#include <iterator>
#include <limits>
#include <type_traits>
#include <utility>

namespace radixkit::detail {
template<class T>
inline constexpr bool unsigned_key = std::is_same_v<remove_cvref_t<T>, std::uint32_t> ||
                                     std::is_same_v<remove_cvref_t<T>, std::uint64_t>;

template<class T>
inline constexpr bool signed_key = std::is_same_v<remove_cvref_t<T>, std::int32_t> ||
                                   std::is_same_v<remove_cvref_t<T>, std::int64_t>;

template<class T>
inline constexpr bool floating_key =
    std::is_same_v<remove_cvref_t<T>, float> || std::is_same_v<remove_cvref_t<T>, double>;

// Every supported key maps to a 32- or 64-bit unsigned image whose unsigned
// order is the documented key order, so all kernels remain unsigned-only.
template<class T>
inline constexpr bool supported_key = unsigned_key<T> || signed_key<T> || floating_key<T>;

static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4,
              "radixkit requires IEEE 754 binary32 float");
static_assert(std::numeric_limits<double>::is_iec559 && sizeof(double) == 8,
              "radixkit requires IEEE 754 binary64 double");

template<class T, class = void>
struct key_codec;
template<class T>
struct key_codec<T, std::enable_if_t<unsigned_key<T>>> {
    using bits = T;
    static constexpr bits encode(T value) noexcept { return value; }
};
template<class T>
struct key_codec<T, std::enable_if_t<signed_key<T>>> {
    using bits = std::make_unsigned_t<T>;
    static constexpr bits sign = bits{1} << (sizeof(bits) * 8 - 1);
    // Flipping the sign bit maps INT_MIN..INT_MAX onto 0..UINT_MAX in order.
    static constexpr bits encode(T value) noexcept { return static_cast<bits>(value) ^ sign; }
};
template<class T>
struct key_codec<T, std::enable_if_t<floating_key<T>>> {
    using bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
    static constexpr bits sign = bits{1} << (sizeof(bits) * 8 - 1);
    // The IEEE 754 bit pattern of +infinity: all exponent bits set, no mantissa.
    static constexpr bits infinity =
        sizeof(T) == 4 ? bits{0x7F800000u} : static_cast<bits>(0x7FF0000000000000ull);
    // IEEE 754 total order for non-NaN values: negatives are bit-inverted,
    // non-negatives get the sign bit set. -0.0 therefore precedes +0.0. Every
    // NaN, whatever its sign or payload, maps to the largest image and so sorts
    // after +infinity; NaNs compare equal to each other.
    static bits encode(T value) noexcept {
        // Branch-free: the sign of random input is unpredictable.
        const auto b = detail::bit_cast<bits>(value);
        const auto flip = static_cast<bits>(bits{0} - (b >> (sizeof(bits) * 8 - 1))) | sign;
        const auto nan = static_cast<bits>(bits{0} - bits((b & ~sign) > infinity));
        return static_cast<bits>((b ^ flip) | nan);
    }
};

template<class Record, class Key>
using projected_key_t = remove_cvref_t<std::invoke_result_t<Key&, const Record&>>;

// Trivially copyable, default constructible and copyable, not cv-qualified.
template<class T>
inline constexpr bool sortable_record =
    std::is_same_v<T, std::remove_cv_t<T>> && std::is_object_v<T> &&
    std::is_trivially_copyable_v<T> && std::is_trivially_default_constructible_v<T> &&
    std::is_copy_constructible_v<T> && std::is_copy_assignable_v<T> &&
    std::is_move_constructible_v<T> && std::is_move_assignable_v<T> && std::is_swappable_v<T>;

template<class Record, class Key, class = void>
inline constexpr bool callable_with_key_result = false;
template<class Record, class Key>
inline constexpr bool callable_with_key_result<
    Record, Key, std::void_t<decltype(std::declval<Key&>()(std::declval<const Record&>()))>> = true;

template<class Record, class Key, bool Callable = callable_with_key_result<Record, Key>>
struct projection_result {
    using type = void;
};
template<class Record, class Key>
struct projection_result<Record, Key, true> {
    using type = decltype(std::declval<Key&>()(std::declval<const Record&>()));
};

// This checks callable shape, not semantic purity. Repeated calls (including
// copies of the extractor) must agree and must not mutate records or throw.
// Requiring const/noexcept syntax cannot prove those properties and would
// reject ordinary valid lambdas without an explicit noexcept annotation.
template<class Record, class Key>
inline constexpr bool key_projection =
    sortable_record<Record> && std::is_copy_constructible_v<Key> &&
    supported_key<typename projection_result<Record, Key>::type>;

// Internal kernels see only extractors that already return unsigned images.
template<class Record, class Key>
inline constexpr bool encoded_projection =
    sortable_record<Record> && std::is_copy_constructible_v<Key> &&
    unsigned_key<typename projection_result<Record, Key>::type>;

// Wraps a public extractor so that it returns the order-preserving unsigned
// image; Descending inverts every bit, exactly reversing the ascending order.
template<class Key, bool Descending>
struct encoded_key {
    mutable Key key;
    template<class Record>
    auto operator()(const Record& record) const {
        using T = remove_cvref_t<decltype(key(record))>;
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
    template<class T, std::enable_if_t<supported_key<T>, int> = 0>
    T operator()(T value) const {
        return value;
    }
    std::uint32_t operator()(const key_value32& row) const { return row.key; }
    std::uint64_t operator()(const key_value64& row) const { return row.key; }
};

template<class T>
inline constexpr bool default_record =
    supported_key<T> || std::is_same_v<T, key_value32> || std::is_same_v<T, key_value64>;

// A mutable contiguous range of records, e.g. std::vector, std::array, C arrays
// and std::span: anything with std::data and std::size. Like std::ranges, an
// rvalue range is inspected as an lvalue, so a temporary std::span works.
template<class R, class = void>
struct range_traits {
    static constexpr bool contiguous = false;
    using record = void;
};
template<class R>
struct range_traits<R, std::void_t<decltype(std::data(std::declval<R&>())),
                                   decltype(std::size(std::declval<R&>()))>> {
    using pointer = decltype(std::data(std::declval<R&>()));
    static constexpr bool contiguous =
        std::is_pointer_v<pointer> &&
        std::is_convertible_v<decltype(std::size(std::declval<R&>())), std::size_t>;
    using record = std::remove_pointer_t<pointer>;
};

template<class R>
using range_record_t = typename range_traits<std::remove_reference_t<R>>::record;

template<class R>
inline constexpr bool record_range =
    range_traits<std::remove_reference_t<R>>::contiguous && sortable_record<range_record_t<R>>;

// A record range that the default extractor can sort without a projection.
template<class R>
inline constexpr bool keyed_range = record_range<R> && default_record<range_record_t<R>>;

template<class R>
span<range_record_t<R>> as_span(R&& values) {
    static_assert(record_range<R>);
    return span<range_record_t<R>>(std::data(values), std::size(values));
}
} // namespace radixkit::detail
