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
template<class R, class Key,
         std::enable_if_t<detail::key_projection<detail::range_record_t<R>, Key>, int> = 0>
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
template<class R, class Key,
         std::enable_if_t<detail::key_projection<detail::range_record_t<R>, Key>, int> = 0>
void top_k_by_key(R&& values, std::size_t k, Key key) {
    using Record = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    detail::check_position(k, span.size());
    if (k && k != span.size())
        detail::with_encoded_key<Record>(key, sort_order::ascending, [&](auto&& encoded) {
            detail::top_k_projected(span, k, encoded);
        });
}

// Sorts the first k records of the requested order into the front.
template<class R, class Key,
         std::enable_if_t<detail::key_projection<detail::range_record_t<R>, Key>, int> = 0>
void partial_sort_by_key(R&& values, std::size_t k, Key key,
                         sort_order order = sort_order::ascending) {
    using Record = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    detail::check_position(k, span.size());
    detail::with_encoded_key<Record>(
        key, order, [&](auto&& encoded) { detail::partial_sort_projected(span, k, encoded); });
}

namespace detail {
// Plain floats select on their in-place unsigned images (see with_float_image),
// so no key is decoded per access. NaNs sit at the end, or at the front for
// descending order; ranks inside the NaN block need no further work. Small
// counts take the heap path instead: three passes of rewriting would cost
// more than the heap itself.
template<class T, class F>
void select_float_image(span<T> values, sort_order order, F&& f) {
    static_assert(floating_key<T>);
    const auto n = values.size();
    with_float_image<false>(values, order, [&](auto image) {
        const auto nans = n - image.size();
        f(image, order == sort_order::descending ? nans : 0);
    });
}
} // namespace detail

template<class R, std::enable_if_t<detail::keyed_range<R>, int> = 0>
void nth_element(R&& values, std::size_t nth, sort_order order = sort_order::ascending) {
    using T = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    if constexpr (detail::floating_key<T>) {
        detail::check_position(nth, span.size());
        if (nth == span.size()) return;
        if (std::min(nth, span.size() - 1 - nth) < span.size() / detail::heap_selection_ratio)
            return radixkit::nth_element_by_key(span, nth, detail::default_key{}, order);
        detail::select_float_image(span, order, [&](auto image, std::size_t before) {
            if (nth < before || nth - before >= image.size()) return;
            radixkit::nth_element_by_key(image, nth - before, detail::identity_key{});
        });
    } else {
        radixkit::nth_element_by_key(values, nth, detail::default_key{}, order);
    }
}
template<class R, std::enable_if_t<detail::keyed_range<R>, int> = 0>
void partial_sort(R&& values, std::size_t k, sort_order order = sort_order::ascending) {
    using T = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    if constexpr (detail::floating_key<T>) {
        if (k <= span.size() / detail::heap_selection_ratio)
            return radixkit::partial_sort_by_key(span, k, detail::default_key{}, order);
        detail::check_position(k, span.size());
        detail::select_float_image(span, order, [&](auto image, std::size_t before) {
            if (k <= before) return;
            radixkit::partial_sort_by_key(image, std::min(k - before, image.size()),
                                          detail::identity_key{});
        });
    } else {
        radixkit::partial_sort_by_key(values, k, detail::default_key{}, order);
    }
}
template<class R, std::enable_if_t<detail::keyed_range<R>, int> = 0>
void top_k(R&& values, std::size_t k) {
    using T = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    if constexpr (detail::floating_key<T>) {
        // The k largest are the k first in descending order, where NaNs lead.
        if (k <= span.size() / detail::heap_selection_ratio)
            return radixkit::top_k_by_key(span, k, detail::default_key{});
        detail::check_position(k, span.size());
        detail::select_float_image(
            span, sort_order::descending, [&](auto image, std::size_t before) {
                if (k <= before || k - before >= image.size()) return;
                radixkit::nth_element_by_key(image, k - before - 1, detail::identity_key{});
            });
    } else {
        radixkit::top_k_by_key(values, k, detail::default_key{});
    }
}
} // namespace radixkit
