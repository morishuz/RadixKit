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
// Plain keys select on their in-place unsigned images (see with_unsigned_image
// and with_float_image), so no key is decoded per access and the vector
// kernels apply. f receives the image and the number of NaNs placed before it:
// NaNs sit at the end, or at the front for descending order, and ranks inside
// the NaN block need no further work.
template<class T, class F>
void with_plain_image(span<T> values, sort_order order, F&& f) {
    if constexpr (floating_key<T>) {
        const auto n = values.size();
        with_float_image<false>(values, order, [&](auto image) {
            const auto nans = n - image.size();
            f(image, order == sort_order::descending ? nans : 0);
        });
    } else {
        with_unsigned_image(values, order, [&](auto image) { f(image, std::size_t{0}); });
    }
}

// Rank nth of an unsigned image by radix selection.
template<class U>
void radix_select_image(span<U> image, std::size_t nth) {
    identity_key key;
    if (!select_near_end(image, nth, key))
        radix_select<selection_mode::nth>(image, nth, key);
}

// Rank nth of plain keys: the vector quickselect compares order images in
// registers (NaNs last, or first for descending order); radix selection on
// rewritten images finishes whatever it leaves (everything when no vector
// kernel is available).
template<class T>
void select_plain(span<T> values, std::size_t nth, sort_order order) {
    using U = typename key_codec<T>::bits;
    constexpr bool is_float = floating_key<T>;
    constexpr U sign = U(U(1) << (sizeof(U) * 8 - 1));
    constexpr U base_mask = signed_key<T> ? sign : U(0);
    std::size_t first = 0, n = values.size(), k = nth;
    auto* data = reinterpret_cast<U*>(values.data());
    const bool done = order == sort_order::ascending
                          ? simd_select<U, is_float, base_mask>(data, first, n, k)
                          : simd_select<U, is_float, U(~base_mask)>(data, first, n, k);
    if (done) return;
    with_plain_image(values.subspan(first, n), order, [&](auto image, std::size_t before) {
        if (k >= before && k - before < image.size()) radix_select_image(image, k - before);
    });
}

// Ranks near either end take the bounded heap on the caller's keys instead:
// rewriting the keys into images would cost more than the heap itself.
inline bool near_end(std::size_t rank, std::size_t size) {
    return std::min(rank, size - 1 - rank) < size / heap_selection_ratio;
}
} // namespace detail

template<class R, std::enable_if_t<detail::keyed_range<R>, int> = 0>
void nth_element(R&& values, std::size_t nth, sort_order order = sort_order::ascending) {
    using T = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    if constexpr (detail::supported_key<T>) {
        detail::check_position(nth, span.size());
        if (nth == span.size()) return;
        if (detail::near_end(nth, span.size()))
            return radixkit::nth_element_by_key(span, nth, detail::default_key{}, order);
        detail::select_plain(span, nth, order);
    } else {
        radixkit::nth_element_by_key(values, nth, detail::default_key{}, order);
    }
}
template<class R, std::enable_if_t<detail::keyed_range<R>, int> = 0>
void partial_sort(R&& values, std::size_t k, sort_order order = sort_order::ascending) {
    using T = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    if constexpr (detail::supported_key<T>) {
        if (k <= span.size() / detail::heap_selection_ratio)
            return radixkit::partial_sort_by_key(span, k, detail::default_key{}, order);
        detail::check_position(k, span.size());
        if (k < span.size()) detail::select_plain(span, k - 1, order);
        detail::sort_default<false>(span.first(k), order);
    } else {
        radixkit::partial_sort_by_key(values, k, detail::default_key{}, order);
    }
}
template<class R, std::enable_if_t<detail::keyed_range<R>, int> = 0>
void top_k(R&& values, std::size_t k) {
    using T = detail::range_record_t<R>;
    const auto span = detail::as_span(values);
    if constexpr (detail::supported_key<T>) {
        // The k largest are the k first in descending order, where NaNs lead.
        if (k <= span.size() / detail::heap_selection_ratio)
            return radixkit::top_k_by_key(span, k, detail::default_key{});
        detail::check_position(k, span.size());
        if (k && k < span.size()) detail::select_plain(span, k - 1, sort_order::descending);
    } else {
        radixkit::top_k_by_key(values, k, detail::default_key{});
    }
}
} // namespace radixkit
