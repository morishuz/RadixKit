// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "dispatch.hpp"
#include <cassert>
#include <algorithm>
#include <array>
#include <cmath>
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
    auto insert = [&](Iterator it) {
        if (!less(*it, *first)) return true;
        if (budget == 0) return false;
        --budget;
        std::pop_heap(first, end, less);
        std::iter_swap(end - 1, it);
        std::push_heap(first, end, less);
        return true;
    };
    // Most records lose to the heap maximum: test blocks of them against a
    // copy of it without branches (vectorizable for plain keys), and insert
    // only from blocks that hold a candidate.
    constexpr std::ptrdiff_t block = 32;
    auto it = end;
    for (; last - it >= block; it += block) {
        const auto top = *first;
        unsigned any = 0;
        for (std::ptrdiff_t j = 0; j < block; ++j)
            any |= unsigned(less(it[j], top));
        if (!any) continue;
        for (std::ptrdiff_t j = 0; j < block; ++j)
            if (!insert(it + j)) return false;
    }
    for (; it != last; ++it)
        if (!insert(it)) return false;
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

// Partitions when the number of selected records is already known: records
// satisfying pred belong in [0, split), the rest in [split, size). Each zone
// is scanned in blocks that record the offsets of misplaced records without
// branches; misplaced pairs are then swapped. Both zones hold the same number
// of misplaced records, so only those move, and ordered input moves nothing.
template<class Record, class Pred>
void partition_known(span<Record> values, std::size_t split, Pred pred) {
    const auto n = values.size();
    if (split == 0 || split == n) return;
    constexpr std::size_t block = 64;
    std::size_t left_offsets[block], right_offsets[block];
    std::size_t left = 0, right = split;
    std::size_t left_count = 0, left_next = 0, right_count = 0, right_next = 0;
    for (;;) {
        if (left_next == left_count) {
            if (left == split) break;
            left_next = left_count = 0;
            for (const auto end = std::min(left + block, split); left < end; ++left) {
                left_offsets[left_count] = left;
                left_count += !pred(values[left]);
            }
        }
        if (right_next == right_count) {
            if (right == n) break;
            right_next = right_count = 0;
            for (const auto end = std::min(right + block, n); right < end; ++right) {
                right_offsets[right_count] = right;
                right_count += bool(pred(values[right]));
            }
        }
        const auto pairs = std::min(left_count - left_next, right_count - right_next);
        for (std::size_t j = 0; j < pairs; ++j)
            std::swap(values[left_offsets[left_next + j]], values[right_offsets[right_next + j]]);
        left_next += pairs;
        right_next += pairs;
    }
}

// True when values are already in less order: a 32-point sample first, then
// a scan that stops at the first descent (early on nearly ordered input).
template<class Record, class Less>
bool already_ordered(span<Record> values, Less less) {
    const auto n = values.size();
    if (n < 4096) return false;
    constexpr std::size_t samples = 32;
    const auto step = (n - 1) / (samples - 1);
    for (std::size_t i = 1; i < samples; ++i)
        if (less(values[i * step], values[(i - 1) * step])) return false;
    return std::is_sorted(values.begin(), values.end(), less);
}

// Partitions with an unknown split (BlockQuicksort): blocks at both ends
// record the offsets of misplaced records without branches, then misplaced
// pairs are swapped. Returns the number of records satisfying pred, which
// end up in front. Ordered input moves nothing.
template<class Record, class Pred>
std::size_t partition_blocks(span<Record> values, Pred pred) {
    constexpr std::size_t block = 64;
    std::size_t first = 0, last = values.size();
    unsigned char left_offsets[block], right_offsets[block];
    std::size_t left_count = 0, left_next = 0, right_count = 0, right_next = 0;
    // Outside [first, last) every record is already on its side.
    while (last - first >= 2 * block) {
        if (left_next == left_count) {
            left_next = left_count = 0;
            for (std::size_t j = 0; j < block; ++j) {
                left_offsets[left_count] = static_cast<unsigned char>(j);
                left_count += !pred(values[first + j]);
            }
        }
        if (right_next == right_count) {
            right_next = right_count = 0;
            for (std::size_t j = 0; j < block; ++j) {
                right_offsets[right_count] = static_cast<unsigned char>(j);
                right_count += bool(pred(values[last - 1 - j]));
            }
        }
        const auto pairs = std::min(left_count - left_next, right_count - right_next);
        for (std::size_t j = 0; j < pairs; ++j)
            std::swap(values[first + left_offsets[left_next + j]],
                      values[last - 1 - right_offsets[right_next + j]]);
        left_next += pairs;
        right_next += pairs;
        if (left_next == left_count) first += block;
        if (right_next == right_count) last -= block;
    }
    return std::size_t(std::partition(values.begin() + first, values.begin() + last, pred) -
                       values.begin());
}

// Sample selection for large ranges: two sample keys bracketing the target's
// relative rank split the range in two partition passes, leaving a middle
// part of a few percent that holds the target with high probability. Unlike
// radix histograms, this takes no counting pass and keeps its pace on
// ordered and duplicate-heavy input (a bracket of equal keys ends the work).
// Narrows values and rank in place; returns true when the selection is done.
template<bool Largest, class Record, class Key>
bool sample_select(span<Record>& values, std::size_t& rank, Key& key) {
    using K = remove_cvref_t<std::invoke_result_t<Key&, const Record&>>;
    auto image = [&](const Record& r) {
        K k = key(r);
        if constexpr (Largest) k = static_cast<K>(~k);
        return k;
    };
    constexpr std::size_t max_samples = 4096, stop = std::size_t(1) << 16;
    std::uint64_t state = 0x9E3779B97F4A7C15ull ^ values.size();
    for (int round = 0; round < 8 && values.size() > stop; ++round) {
        const auto n = values.size();
        const std::size_t samples = n >= (std::size_t(1) << 20) ? max_samples : 1024;
        K sample[max_samples];
        for (std::size_t i = 0; i < samples; ++i) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            sample[i] = image(values[std::size_t((state >> 32) * n >> 32)]);
        }
        std::sort(sample, sample + samples);
        // Three standard deviations of the target's rank within the sample.
        const auto at = std::size_t(double(rank) / double(n) * double(samples));
        const auto spread = std::size_t(1.5 * std::sqrt(double(samples))) + 2;
        const bool has_low = at > spread, has_high = at + spread < samples;
        const K low = sample[has_low ? at - spread : 0];
        const K high = sample[has_high ? at + spread : samples - 1];
        // Partition the larger side first so the second pass is short.
        std::size_t below = 0, through = n;
        if (rank < n / 2) {
            if (has_high)
                through =
                    partition_blocks(values, [&](const Record& r) { return image(r) <= high; });
            if (has_low && rank < through)
                below = partition_blocks(values.first(through),
                                         [&](const Record& r) { return image(r) < low; });
        } else {
            if (has_low)
                below = partition_blocks(values, [&](const Record& r) { return image(r) < low; });
            if (has_high && rank >= below)
                through = below + partition_blocks(values.subspan(below), [&](const Record& r) {
                              return image(r) <= high;
                          });
        }
        if (rank < below) {
            values = values.first(below);
        } else if (rank >= through) {
            values = values.subspan(through);
            rank -= through;
        } else {
            values = values.subspan(below, through - below);
            rank -= below;
            if (has_low && has_high && low == high) return true; // all keys equal
            // A middle this large means runs of keys equal to low or high
            // (duplicate-heavy input): split those runs off, since a rank
            // inside one is done.
            if (has_low && has_high && values.size() > n / 4) {
                const auto equal_low =
                    partition_blocks(values, [&](const Record& r) { return image(r) <= low; });
                if (rank < equal_low) return true;
                values = values.subspan(equal_low);
                rank -= equal_low;
                const auto before_high =
                    partition_blocks(values, [&](const Record& r) { return image(r) < high; });
                if (rank >= before_high) return true;
                values = values.first(before_high);
            }
        }
    }
    return false;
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
    if (already_ordered(values, less)) return;
    if (sample_select<largest>(values, rank, key)) return;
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
        auto digit_of = [&](K k) {
            unsigned d = (k >> shift) & 255u;
            if constexpr (largest) d ^= 255u;
            return d;
        };
        auto digit = [&](const Record& v) { return digit_of(key(v)); };
        // Four interleaved histograms: runs of equal digits (ordered or
        // duplicate-heavy input) would otherwise serialize on one counter.
        // The variation mask comes for free in the same pass.
        std::array<std::array<std::size_t, 256>, 4> partial{};
        K variation = 0;
        const K first_key = key(values.front());
        const auto n = values.size();
        std::size_t i = 0;
        for (; i + 4 <= n; i += 4) {
            const K k0 = key(values[i]), k1 = key(values[i + 1]);
            const K k2 = key(values[i + 2]), k3 = key(values[i + 3]);
            ++partial[0][digit_of(k0)];
            ++partial[1][digit_of(k1)];
            ++partial[2][digit_of(k2)];
            ++partial[3][digit_of(k3)];
            variation |= (k0 ^ first_key) | (k1 ^ first_key) | (k2 ^ first_key) | (k3 ^ first_key);
        }
        for (; i < n; ++i) {
            const K k0 = key(values[i]);
            ++partial[0][digit_of(k0)];
            variation |= k0 ^ first_key;
        }
        std::array<std::size_t, 256> counts;
        for (std::size_t d = 0; d < 256; ++d)
            counts[d] = partial[0][d] + partial[1][d] + partial[2][d] + partial[3][d];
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
            // Earlier digits agree throughout this range. The exact variation
            // mask lets narrow-domain inputs skip all remaining constant bytes.
            if (!variation) return;
            shift = static_cast<int>((detail::bit_width(variation) - 1) / 8 * 8) + 8;
            continue; // The loop decrement advances to the highest varying byte.
        }
        // Order the range as digit < bucket, == bucket, > bucket.
        partition_known(values, preceding, [&](const Record& v) { return digit(v) < bucket; });
        partition_known(values.subspan(preceding), counts[bucket],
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
