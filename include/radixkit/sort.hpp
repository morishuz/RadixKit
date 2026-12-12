// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fast32 contributors
#pragma once
#include "detail/sort_dispatch.hpp"

namespace radixkit {
namespace detail {
template<keyed_range R> auto as_span(R&& values) {
    return std::span<std::remove_reference_t<std::ranges::range_reference_t<R>>>(values);
}
} // namespace detail

// Concrete overloads preserve implicit vector/array-to-span conversion.
inline void sort(std::span<std::uint32_t> values) {
    detail::sort_projected(values, detail::default_key{});
}
inline void sort(std::span<std::uint64_t> values) {
    detail::sort_projected(values, detail::default_key{});
}
inline void sort(std::span<std::int32_t> values) {
    detail::sort_default(values, sort_order::ascending, false);
}
inline void sort(std::span<std::int64_t> values) {
    detail::sort_default(values, sort_order::ascending, false);
}
inline void sort(std::span<float> values) {
    detail::sort_default(values, sort_order::ascending, false);
}
inline void sort(std::span<double> values) {
    detail::sort_default(values, sort_order::ascending, false);
}
inline void sort(std::span<key_value32> values) {
    detail::sort_projected(values, detail::default_key{});
}
inline void sort(std::span<key_value64> values) {
    detail::sort_projected(values, detail::default_key{});
}
inline void sort(std::span<std::uint32_t> values, sort_policy policy) {
    detail::sort_with_policy(values, policy);
}
inline void sort(std::span<std::uint64_t> values, sort_policy policy) {
    detail::sort_with_policy(values, policy);
}
inline void sort(std::span<std::int32_t> values, sort_policy policy) {
    detail::with_unsigned_image(values, sort_order::ascending,
        [policy](auto image) { detail::sort_with_policy(image, policy); });
}
inline void sort(std::span<std::int64_t> values, sort_policy policy) {
    detail::with_unsigned_image(values, sort_order::ascending,
        [policy](auto image) { detail::sort_with_policy(image, policy); });
}

template<detail::keyed_range R>
void sort(R&& values, sort_order order) {
    detail::sort_default(detail::as_span(values), order, false);
}

// Equal keys keep their original relative order.
template<detail::keyed_range R>
void stable_sort(R&& values, sort_order order = sort_order::ascending) {
    detail::sort_default(detail::as_span(values), order, true);
}

// The projection must be deterministic, non-mutating and non-throwing.
template<class Record, class Key, std::size_t Extent>
    requires detail::key_projection<Record, Key>
inline void sort_by_key(std::span<Record, Extent> values, Key key,
                        sort_order order = sort_order::ascending) {
    detail::with_encoded_key<Record>(key, order, [&](auto&& encoded) {
        detail::sort_projected(std::span<Record>(values), encoded);
    });
}

// Records with equal keys keep their original relative order.
template<class Record, class Key, std::size_t Extent>
    requires detail::key_projection<Record, Key>
inline void stable_sort_by_key(std::span<Record, Extent> values, Key key,
                               sort_order order = sort_order::ascending) {
    detail::with_encoded_key<Record>(key, order, [&](auto&& encoded) {
        detail::stable_sort_projected(std::span<Record>(values), encoded);
    });
}
} // namespace radixkit
