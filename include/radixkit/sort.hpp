// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "detail/dispatch.hpp"

namespace radixkit {
// Sorts any mutable contiguous range of supported keys or key_value records.
template<class R, std::enable_if_t<detail::keyed_range<R>, int> = 0>
void sort(R&& values, sort_order order = sort_order::ascending) {
    detail::sort_default<false>(detail::as_span(values), order);
}

// Integer keys only, ascending: choose the radix kernel or the adaptive front end.
template<class R, std::enable_if_t<detail::keyed_range<R> &&
                                       (detail::unsigned_key<detail::range_record_t<R>> ||
                                        detail::signed_key<detail::range_record_t<R>>),
                                   int> = 0>
void sort(R&& values, sort_policy policy) {
    detail::with_unsigned_image(detail::as_span(values), sort_order::ascending,
                                [policy](auto image) { detail::sort_with_policy(image, policy); });
}

// Equal keys keep their original relative order.
template<class R, std::enable_if_t<detail::keyed_range<R>, int> = 0>
void stable_sort(R&& values, sort_order order = sort_order::ascending) {
    detail::sort_default<true>(detail::as_span(values), order);
}

// The projection must be deterministic, non-mutating and non-throwing.
template<class R, class Key,
         std::enable_if_t<detail::key_projection<detail::range_record_t<R>, Key>, int> = 0>
void sort_by_key(R&& values, Key key, sort_order order = sort_order::ascending) {
    using Record = detail::range_record_t<R>;
    detail::with_encoded_key<Record>(key, order, [&](auto&& encoded) {
        detail::sort_projected(detail::as_span(values), encoded);
    });
}

// Records with equal keys keep their original relative order.
template<class R, class Key,
         std::enable_if_t<detail::key_projection<detail::range_record_t<R>, Key>, int> = 0>
void stable_sort_by_key(R&& values, Key key, sort_order order = sort_order::ascending) {
    using Record = detail::range_record_t<R>;
    detail::with_encoded_key<Record>(key, order, [&](auto&& encoded) {
        detail::stable_sort_projected(detail::as_span(values), encoded);
    });
}
} // namespace radixkit
