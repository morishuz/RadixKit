// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "compat.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define RADIXKIT_STREAMING_SCATTER 1
#endif

// Stable LSD radix sorting for unsigned 32/64-bit key images. One core
// (count every digit in one read, skip constant digits, prefix-sum, scatter)
// serves key-only uint32 arrays, records, and the buckets of the MSD-first
// variant. Records are always moved whole, never rebuilt from their keys.
namespace radixkit::detail {
struct identity_key {
    template<class T>
    T operator()(T value) const {
        return value;
    }
};

template<class Record, class Key>
using key_image_t = remove_cvref_t<std::invoke_result_t<Key&, const Record&>>;

// Digit geometry for sorting the low KeyBits bits with Bits-wide digits. The
// last digit holds the remaining bits; tables for all passes are contiguous.
template<unsigned KeyBits, unsigned Bits>
struct digit_layout {
    static constexpr unsigned bits = Bits;
    static constexpr unsigned passes = (KeyBits + Bits - 1) / Bits;
    static constexpr unsigned full_bins = 1u << Bits;
    static constexpr unsigned last_bits = KeyBits - (passes - 1) * Bits;
    static constexpr unsigned bins = (passes - 1) * full_bins + (1u << last_bits);
    static constexpr unsigned mask(unsigned pass) {
        return pass + 1 == passes ? (1u << last_bits) - 1 : full_bins - 1;
    }
};

// Calls f(std::integral_constant<unsigned, P>) for every pass P, so
// that every shift and mask below is a compile-time constant.
template<class F, unsigned... P>
void for_each_pass_impl(F& f, std::integer_sequence<unsigned, P...>) {
    (f(std::integral_constant<unsigned, P>{}), ...);
}
template<unsigned Passes, class F>
void for_each_pass(F&& f) {
    for_each_pass_impl(f, std::make_integer_sequence<unsigned, Passes>{});
}

// Counts every digit of every key in one traversal into the zeroed table
// counts[Lanes * bins]. Independent lanes break the store-to-load dependency
// on repeated digits; they are folded into lane 0. A digit is active unless
// all n keys share the first key's digit, in which case its pass is skipped.
template<class Layout, unsigned Lanes, class Record, class Key, class Counter>
std::array<bool, Layout::passes> count_digits(const Record* values, std::size_t n, Key& key,
                                              Counter* counts) {
    const auto count = [&](Counter* table, auto image) {
        for_each_pass<Layout::passes>([&](auto pass) {
            constexpr unsigned P = decltype(pass)::value;
            ++table[P * Layout::full_bins + ((image >> (P * Layout::bits)) & Layout::mask(P))];
        });
    };
    std::size_t i = 0;
    for (; n - i >= Lanes; i += Lanes)
        for (unsigned lane = 0; lane < Lanes; ++lane)
            count(counts + lane * Layout::bins, key(values[i + lane]));
    for (; i < n; ++i)
        count(counts, key(values[i]));
    std::array<bool, Layout::passes> active{};
    const auto first = key(values[0]);
    for_each_pass<Layout::passes>([&](auto pass) {
        constexpr unsigned P = decltype(pass)::value;
        const auto bucket =
            P * Layout::full_bins + ((first >> (P * Layout::bits)) & Layout::mask(P));
        std::size_t matching = 0;
        for (unsigned lane = 0; lane < Lanes; ++lane)
            matching += counts[lane * Layout::bins + bucket];
        active[P] = matching != n;
    });
    for (unsigned lane = 1; lane < Lanes; ++lane)
        for (unsigned b = 0; b < Layout::bins; ++b)
            counts[b] += counts[lane * Layout::bins + b];
    return active;
}

// Scatters that move more data than fits in cache use software write
// combining on x86: each bucket stages one cache line of records and writes it
// with non-temporal stores, so 2048 scattered write streams neither thrash
// the cache and TLB nor pay to read destination lines they fully overwrite.
// Measured 1.3-1.7x from about 16 MB of records; below that it is slower.
inline constexpr std::size_t streaming_scatter_bytes = std::size_t{16} << 20;
inline constexpr std::size_t streaming_scatter_buckets = 256;

#ifdef RADIXKIT_STREAMING_SCATTER
// Returns false, having done nothing, when records cannot tile cache lines or
// when few buckets are occupied.
template<unsigned Shift, unsigned Mask, class Record, class Key, class Counter>
bool streaming_scatter_digit(const Record* source, Record* destination, std::size_t n, Key& key,
                             Counter* offsets) {
    constexpr std::size_t line_bytes = 64;
    if constexpr (line_bytes % sizeof(Record) != 0) {
        return false;
    } else {
        constexpr std::size_t per_line = line_bytes / sizeof(Record);
        const auto address = reinterpret_cast<std::uintptr_t>(destination);
        if (address % sizeof(Record)) return false;
        // Records before index `phase` precede the first line boundary; they
        // are written directly. Lines are then whole runs of per_line records.
        // With few occupied buckets the destination lines stay cached and
        // plain stores win; streaming pays off only for many write streams.
        std::size_t occupied = 0;
        for (std::size_t bucket = 0; bucket < Mask; ++bucket)
            occupied += offsets[bucket + 1] != offsets[bucket];
        occupied += offsets[Mask] != n;
        if (occupied < streaming_scatter_buckets) return false;
        const std::size_t phase = (line_bytes - address % line_bytes) % line_bytes / sizeof(Record);
        struct alignas(line_bytes) line {
            Record records[per_line];
        };
        const auto staging = make_scratch<line>(Mask + 1);
        for (std::size_t i = 0; i < n; ++i) {
            const Record record = source[i];
            const auto bucket = (key(record) >> Shift) & Mask;
            const std::size_t position = offsets[bucket]++;
            if (position < phase) {
                destination[position] = record;
                continue;
            }
            const std::size_t slot = (position - phase) % per_line;
            staging[bucket].records[slot] = record;
            if (slot + 1 == per_line) {
                // A bucket's first line may also cover the tails of earlier
                // buckets; those tails are rewritten from staging below.
                auto* to = reinterpret_cast<__m128i*>(destination + position + 1 - per_line);
                const auto* from = reinterpret_cast<const __m128i*>(&staging[bucket]);
                _mm_stream_si128(to, _mm_load_si128(from));
                _mm_stream_si128(to + 1, _mm_load_si128(from + 1));
                _mm_stream_si128(to + 2, _mm_load_si128(from + 2));
                _mm_stream_si128(to + 3, _mm_load_si128(from + 3));
            }
        }
        _mm_sfence(); // Order the streamed lines before the tail stores.
        std::size_t start = 0;
        for (std::size_t bucket = 0; bucket <= Mask; ++bucket) {
            const std::size_t end = offsets[bucket];
            std::size_t tail = end > phase ? end - (end - phase) % per_line : end;
            tail = std::max({tail, start, phase});
            for (std::size_t position = tail; position < end; ++position)
                destination[position] = staging[bucket].records[(position - phase) % per_line];
            start = end;
        }
        return true;
    }
}
#endif

// Stable scatter of n records by the digit (key >> Shift) & Mask. Offsets
// advance in input order, so equal digits keep their relative order. With
// BatchRuns, eight consecutive records sharing a digit are copied as a block.
template<bool BatchRuns, unsigned Shift, unsigned Mask, bool Streaming = !BatchRuns, class Record,
         class Key, class Counter>
void scatter_digit(const Record* source, Record* destination, std::size_t n, Key& key,
                   Counter* offsets) {
    // 32-bit key loads favour direct record copies (notably for padded
    // records); 64-bit kernels keep their measured value-load schedule.
    using value_t = std::conditional_t<std::is_same_v<key_image_t<Record, Key>, std::uint32_t>,
                                       const Record&, const Record>;
#ifdef RADIXKIT_STREAMING_SCATTER
    if constexpr (Streaming)
        if (n * sizeof(Record) >= streaming_scatter_bytes &&
            streaming_scatter_digit<Shift, Mask>(source, destination, n, key, offsets))
            return;
#endif
    const auto digit = [&](const Record& record) { return (key(record) >> Shift) & Mask; };
    // Source and destination are distinct, so references stay valid here.
    const auto scatter4 = [&](const Record* group) {
        value_t a = group[0], b = group[1], c = group[2], d = group[3];
        const auto pa = offsets[digit(a)]++;
        const auto pb = offsets[digit(b)]++;
        const auto pc = offsets[digit(c)]++;
        const auto pd = offsets[digit(d)]++;
        destination[pa] = a;
        destination[pb] = b;
        destination[pc] = c;
        destination[pd] = d;
    };
    std::size_t i = 0;
    if constexpr (BatchRuns) {
        for (; n - i >= 8; i += 8) {
            const auto first = key(source[i]);
            auto differences = first ^ first;
            for (unsigned j = 1; j < 8; ++j)
                differences |= first ^ key(source[i + j]);
            if (((differences >> Shift) & Mask) == 0) {
                const auto bucket = (first >> Shift) & Mask;
                const auto position = offsets[bucket];
                offsets[bucket] = position + 8;
                std::copy_n(source + i, 8, destination + position);
            } else {
                scatter4(source + i);
                scatter4(source + i + 4);
            }
        }
    }
    for (; n - i >= 4; i += 4)
        scatter4(source + i);
    for (; i < n; ++i) {
        value_t value = source[i];
        destination[offsets[digit(value)]++] = value;
    }
}

// Runs every active pass, alternating between the two buffers, and returns
// the buffer holding the result. BatchRuns enables run batching on passes
// whose largest bucket holds over half of the records.
template<class Layout, bool BatchRuns, class Record, class Key, class Counter>
Record* scatter_passes(Record* source, Record* destination, std::size_t n, Key& key,
                       Counter* counts, const std::array<bool, Layout::passes>& active) {
    for_each_pass<Layout::passes>([&](auto pass) {
        constexpr unsigned P = decltype(pass)::value;
        if (!active[P]) return;
        constexpr unsigned mask = Layout::mask(P);
        auto* offsets = counts + P * Layout::full_bins;
        Counter offset = 0;
        bool dominant = false;
        for (unsigned b = 0; b <= mask; ++b) {
            const auto frequency = offsets[b];
            if constexpr (BatchRuns) dominant |= frequency > n / 2;
            offsets[b] = offset;
            offset += frequency;
        }
        if (dominant)
            scatter_digit<true, P * Layout::bits, mask>(source, destination, n, key, offsets);
        else
            scatter_digit<false, P * Layout::bits, mask>(source, destination, n, key, offsets);
        std::swap(source, destination);
    });
    return source;
}

// The LSD core: n >= 1 records, O(n) scratch. Counter must hold n.
template<unsigned Bits, unsigned Lanes, bool BatchRuns, class Counter, class Record, class Key>
void lsd_sort(span<Record> values, Key key) {
    using K = key_image_t<Record, Key>;
    static_assert(std::is_same_v<K, std::uint32_t> || std::is_same_v<K, std::uint64_t>,
                  "key must return uint32_t or uint64_t");
    static_assert(std::is_trivially_copyable_v<Record> &&
                  std::is_trivially_default_constructible_v<Record>);
    using Layout = digit_layout<sizeof(K) * 8, Bits>;
    alignas(64) std::array<Counter, Lanes * Layout::bins> counts{};
    const auto n = values.size();
    if (n < 2) return;
    const auto active = count_digits<Layout, Lanes>(values.data(), n, key, counts.data());
    if (std::find(active.begin(), active.end(), true) == active.end()) return;
    auto scratch = make_scratch<Record>(n);
    auto* result = scatter_passes<Layout, BatchRuns>(values.data(), scratch.get(), n, key,
                                                     counts.data(), active);
    if (result != values.data()) std::copy_n(result, n, values.data());
}

template<class Record, class Key>
bool sort_small(span<Record> values, Key& key) {
    if (values.size() >= 128) return false;
    std::sort(values.begin(), values.end(),
              [&](const Record& a, const Record& b) { return key(a) < key(b); });
    return true;
}

// Plain LSD with size_t counters, for inputs too large for 32-bit counters.
template<class Record, class Key>
void lsd_sort_huge(span<Record> values, Key key) {
    lsd_sort<11, 1, false, std::size_t>(values, key);
}

// Stable sort of records by a 32- or 64-bit key image: 11-bit digits, two
// histogram lanes. BatchRuns adds run batching to passes with a majority bucket.
template<bool BatchRuns = false, class Record, class Key>
void radix64_sort(span<Record> values, Key key) {
    if (sort_small(values, key)) return;
    if (values.size() > std::numeric_limits<std::uint32_t>::max())
        lsd_sort_huge(values, key);
    else
        lsd_sort<11, 2, BatchRuns, std::uint32_t>(values, key);
}

// Key-only uint32 sort: four histogram lanes; run batching only on inputs
// large enough to amortize the majority check.
inline void scatter_radix_sort(span<std::uint32_t> values) {
    identity_key key;
    if (sort_small(values, key)) return;
    const auto n = values.size();
    if (n > std::numeric_limits<std::uint32_t>::max())
        lsd_sort_huge(values, key);
    else if (n < 65536)
        lsd_sort<11, 4, false, std::uint32_t>(values, key);
    else
        lsd_sort<11, 4, true, std::uint32_t>(values, key);
}

// One global MSD partition on the top 10 key bits, then each bucket is sorted
// locally on the remaining 54 bits with six 9-bit passes and a single 12 KiB
// histogram lane, reused per bucket. The partition fixes each bucket's final
// range, so local passes alternate between matching ranges of the two buffers.
template<class Record, class Key>
void partitioned_radix64_sort(span<Record> values, Key key) {
    static_assert(std::is_same_v<key_image_t<Record, Key>, std::uint64_t>);
    constexpr unsigned top_bits = 10, top_shift = 64 - top_bits;
    const auto n = values.size();
    // Avoid thousands of mostly empty buckets on small inputs.
    if (n < 32768 || n > std::numeric_limits<std::uint32_t>::max()) {
        radix64_sort(values, key);
        return;
    }
    using Top = digit_layout<top_bits, top_bits>;
    std::array<std::uint32_t, 2 * Top::bins> top_counts{};
    auto top_key = [&](const Record& record) { return key(record) >> top_shift; };
    // A common high prefix leaves one huge bucket and no cache benefit; the
    // ordinary sorter skips its constant high digits instead.
    if (!count_digits<Top, 2>(values.data(), n, top_key, top_counts.data())[0]) {
        radix64_sort(values, key);
        return;
    }
    std::array<std::uint32_t, Top::bins + 1> boundaries;
    boundaries[0] = 0;
    for (unsigned b = 0; b < Top::bins; ++b) {
        boundaries[b + 1] = boundaries[b] + top_counts[b];
        top_counts[b] = boundaries[b];
    }
    auto scratch = make_scratch<Record>(n);
    // No streaming: each bucket is re-read from cache right after this pass.
    scatter_digit<false, 0, Top::bins - 1, false>(values.data(), scratch.get(), n, top_key,
                                                  top_counts.data());

    using Local = digit_layout<top_shift, 9>;
    std::array<std::uint32_t, Local::bins> counts;
    for (unsigned bucket = 0; bucket < Top::bins; ++bucket) {
        const auto start = boundaries[bucket];
        const auto size = static_cast<std::size_t>(boundaries[bucket + 1] - start);
        auto* source = scratch.get() + start;
        auto* destination = values.data() + start;
        if (size < 128) {
            std::copy_n(source, size, destination);
            sort_small(span<Record>(destination, size), key);
            continue;
        }
        counts.fill(0);
        const auto active = count_digits<Local, 1>(source, size, key, counts.data());
        auto* result =
            scatter_passes<Local, false>(source, destination, size, key, counts.data(), active);
        if (result != destination) std::copy_n(result, size, destination);
    }
}
} // namespace radixkit::detail
