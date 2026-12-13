// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "dispatch.hpp"
#include <cassert>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace radixkit::detail {

// MSD radix selection: only recurse into the bucket containing the requested
// zero-based rank. Entire records move together. Earlier digits already agree
// inside that bucket, so unsigned byte order determines the remaining order.
enum class selection_mode { nth, smallest_prefix, largest_prefix };

// Keep the smallest count values in a max-heap, then place its maximum at
// count-1. Reverse iterators and a reversed comparator handle the upper end.
// At most 16*count+32 replacements limit wasted work on adversarial inputs.
// On failure the input is still a permutation, ready for ordinary radix selection.
template<class Iterator, class Less>
bool select_heap_end(Iterator first, Iterator last, std::size_t count, Less less) {
    auto end = first + count;
    std::make_heap(first, end, less);
    std::size_t budget = 16 * count + 32;
    for (auto it = end; it != last; ++it) {
        if (!less(*it, *first)) continue;
        if (budget == 0) return false;
        --budget;
        std::pop_heap(first, end, less);
        std::iter_swap(end - 1, it);
        std::push_heap(first, end, less);
    }
    std::iter_swap(first, end - 1);
    return true;
}

// Bounded heap selection beats radix selection while the selected end holds at
// most 1/heap_selection_ratio of the input: on random input a heap of k
// records sees about k*ln(n/k) replacements, well inside its budget.
inline constexpr std::size_t heap_selection_ratio = 1024;

// Keep the nth-only frontend separate so prefix selection and the radix kernel
// retain their existing control flow. The caller falls back on a false result.
template<class Record, class Key>
bool select_near_end(span<Record> values, std::size_t rank, Key& key) {
    const auto count = std::min(rank, values.size() - 1 - rank) + 1;
    if (count <= 1 || count > values.size() / heap_selection_ratio) return false;
    auto less = [&](const Record& a, const Record& b) { return key(a) < key(b); };
    return rank < values.size() / 2
               ? select_heap_end(values.begin(), values.end(), count, less)
               : select_heap_end(values.rbegin(), values.rend(), count,
                                 [&](const Record& a, const Record& b) { return less(b, a); });
}

// Branchless Lomuto partition: records satisfying pred move to the front,
// with two unconditional stores per record instead of a mispredicted branch.
// Returns the number of records that satisfy pred.
template<class Record, class Pred>
std::size_t partition_branchless(span<Record> values, Pred pred) {
    std::size_t boundary = 0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const Record held = values[i];
        const bool selected = pred(held);
        values[i] = values[boundary];
        values[boundary] = held;
        boundary += selected;
    }
    return boundary;
}

// Partitions when the number of selected records is already known. Skewed
// splits keep std::partition, whose branch then predicts well; balanced
// splits use the branchless form.
template<class Record, class Pred>
void partition_counted(span<Record> values, std::size_t selected, Pred pred) {
    const auto n = values.size();
    if (selected == 0 || selected == n) return;
    if (selected < n / 16 || selected > n - n / 16)
        std::partition(values.begin(), values.end(), pred);
    else
        partition_branchless(values, pred);
}

template<selection_mode Mode, class Record, class Key>
void radix_select(span<Record> values, std::size_t rank, Key key) {
    // static: MSVC in C++17 mode rejects captured constexpr locals in if constexpr.
    static constexpr bool largest = Mode == selection_mode::largest_prefix;
    static constexpr bool prefix_only = Mode != selection_mode::nth;
    using K = remove_cvref_t<std::invoke_result_t<Key, const Record&>>;
    static_assert(std::is_same_v<K, std::uint32_t> || std::is_same_v<K, std::uint64_t>);
    static_assert(std::is_trivially_copyable_v<Record>);
    assert(values.empty() || rank < values.size());
    if (values.size() < 2) return;
    auto less = [&](const Record& a, const Record& b) {
        if constexpr (largest)
            return key(a) > key(b);
        else
            return key(a) < key(b);
    };
    if (rank == 0) {
        std::iter_swap(values.begin(), std::min_element(values.begin(), values.end(), less));
        return;
    }
    if (rank == values.size() - 1) {
        if constexpr (!prefix_only)
            std::iter_swap(values.end() - 1, std::max_element(values.begin(), values.end(), less));
        return;
    }
    for (int shift = sizeof(K) * 8 - 8; shift >= 0 && values.size() > 1; shift -= 8) {
        auto digit = [&](const Record& v) {
            unsigned d = (key(v) >> shift) & 255u;
            if constexpr (largest) d ^= 255u;
            return d;
        };
        std::array<std::size_t, 256> counts{};
        for (const auto& v : values)
            ++counts[digit(v)];
        unsigned bucket = 0;
        std::size_t preceding = 0;
        // Every record contributes exactly once, so rank < size implies a
        // matching bucket. Keep the array bound explicit as well.
        while (bucket + 1 < counts.size() && rank - preceding >= counts[bucket])
            preceding += counts[bucket++];
        assert(rank >= preceding && rank - preceding < counts[bucket]);
        // Constant digits need no partition, but still advance to the next byte.
        if (counts[bucket] == values.size()) {
            if constexpr (prefix_only)
                if (rank + 1 == values.size()) return;
            // Earlier digits agree throughout this range. An exact variation
            // mask lets narrow-domain inputs skip all remaining constant bytes.
            K variation = 0;
            const K first_key = key(values.front());
            for (const auto& v : values)
                variation |= key(v) ^ first_key;
            if (!variation) return;
            shift = static_cast<int>((detail::bit_width(variation) - 1) / 8 * 8) + 8;
            continue; // The loop decrement advances to the highest varying byte.
        }
        // Order the range as digit < bucket, == bucket, > bucket.
        partition_counted(values, preceding, [&](const Record& v) { return digit(v) < bucket; });
        partition_counted(values.subspan(preceding), counts[bucket],
                          [&](const Record& v) { return digit(v) == bucket; });
        rank -= preceding;
        values = values.subspan(preceding, counts[bucket]);
        if constexpr (prefix_only)
            if (rank + 1 == values.size()) return;
    }
}

// The public boundary has already checked k <= size. Keep the measured tiny-heap
// strategy here, beside selection + prefix-sort composition, rather than in APIs.
template<class Record, class Key>
void partial_sort_projected(span<Record> values, std::size_t k, Key& key) {
    static_assert(encoded_projection<Record, Key>);
    if (!k) return;
    auto prefix = values.first(k);
    // A bounded heap avoids radix histogram/partition passes for small prefixes.
    if (k != values.size() &&
        !(k <= values.size() / heap_selection_ratio &&
          select_heap_end(values.begin(), values.end(), k,
                          [&](const Record& a, const Record& b) { return key(a) < key(b); })))
        radix_select<selection_mode::smallest_prefix>(values, k - 1, key);
    sort_projected(prefix, key);
}
} // namespace radixkit::detail

namespace radixkit::detail {
// Moves the k largest records to the front, in unspecified order.
template<class Record, class Key>
void top_k_projected(span<Record> values, std::size_t k, Key& key) {
    static_assert(encoded_projection<Record, Key>);
    if (k <= values.size() / heap_selection_ratio &&
        select_heap_end(values.begin(), values.end(), k,
                        [&](const Record& a, const Record& b) { return key(a) > key(b); }))
        return;
    radix_select<selection_mode::largest_prefix>(values, k - 1, key);
}
} // namespace radixkit::detail
