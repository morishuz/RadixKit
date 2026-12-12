// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "sort.hpp"
#include "detail/select.hpp"
#include <stdexcept>

namespace radixkit {
namespace detail {
inline void check_position(std::size_t position, std::size_t size) {
    if (position > size) throw std::out_of_range("position exceeds input size");
}
} // namespace detail

// nth is a zero-based rank in the requested order (ascending by default).
// nth == size is a no-op, like std::nth_element(end). Throws std::out_of_range
// when nth > size.
template<detail::record_range R, class Key>
    requires detail::key_projection<detail::range_record_t<R>, Key>
void nth_element_by_key(R&& values, std::size_t nth, Key key,
                        sort_order order = sort_order::ascending) {
    using Record = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    detail::check_position(nth, span.size());
    if (nth == span.size()) return;
    detail::with_encoded_key<Record>(key, order, [&](auto&& encoded) {
        if (!detail::select_near_end(span, nth, encoded))
            detail::radix_select<detail::selection_mode::nth>(span, nth, encoded);
    });
}

// Moves the k largest keys to the front, in unspecified order. Use
// partial_sort or nth_element with sort_order::descending for a ranked view.
template<detail::record_range R, class Key>
    requires detail::key_projection<detail::range_record_t<R>, Key>
void top_k_by_key(R&& values, std::size_t k, Key key) {
    using Record = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    detail::check_position(k, span.size());
    if (k && k != span.size())
        detail::with_encoded_key<Record>(key, sort_order::ascending, [&](auto&& encoded) {
            detail::radix_select<detail::selection_mode::largest_prefix>(span, k - 1, encoded);
        });
}

// Sorts the first k records of the requested order into the front.
template<detail::record_range R, class Key>
    requires detail::key_projection<detail::range_record_t<R>, Key>
void partial_sort_by_key(R&& values, std::size_t k, Key key,
                         sort_order order = sort_order::ascending) {
    using Record = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    detail::check_position(k, span.size());
    detail::with_encoded_key<Record>(
        key, order, [&](auto&& encoded) { detail::partial_sort_projected(span, k, encoded); });
}

template<detail::keyed_range R>
void nth_element(R&& values, std::size_t nth, sort_order order = sort_order::ascending) {
    radixkit::nth_element_by_key(values, nth, detail::default_key{}, order);
}
template<detail::keyed_range R>
void partial_sort(R&& values, std::size_t k, sort_order order = sort_order::ascending) {
    radixkit::partial_sort_by_key(values, k, detail::default_key{}, order);
}
template<detail::keyed_range R>
void top_k(R&& values, std::size_t k) {
    radixkit::top_k_by_key(values, k, detail::default_key{});
}
} // namespace radixkit
