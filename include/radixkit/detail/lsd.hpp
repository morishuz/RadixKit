// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>

// Stable LSD radix kernels for unsigned 32/64-bit key images.
namespace radixkit::detail {

// Plain stable LSD sort with size_t counters, used for uint32 inputs whose
// size exceeds the 32-bit counters of the faster kernels below. Counts every
// digit in one traversal and skips digits that are constant across the input.
inline void radix_sort(std::span<std::uint32_t> values) {
    constexpr unsigned Bits = 11;
    if (values.size() < 128) {
        std::sort(values.begin(), values.end());
        return;
    }
    constexpr unsigned passes = (32 + Bits - 1) / Bits;
    constexpr std::size_t buckets = std::size_t{1} << Bits;
    constexpr auto mask = static_cast<std::uint32_t>(buckets - 1);
    std::array<std::array<std::size_t, buckets>, passes> counts{};
    std::uint32_t differences = 0;
    const auto initial = values.front();
    for (auto v : values) {
        differences |= v ^ initial;
        for (unsigned pass = 0; pass < passes; ++pass)
            ++counts[pass][(v >> (pass * Bits)) & mask];
    }
    if (!differences) return;
    // Each active scatter writes every destination before it becomes a source.
    auto scratch = std::make_unique_for_overwrite<std::uint32_t[]>(values.size());
    auto* source = values.data();
    auto* destination = scratch.get();
    for (unsigned pass = 0; pass < passes; ++pass) {
        const auto shift = pass * Bits;
        if (((differences >> shift) & mask) == 0) continue;
        std::size_t offset = 0;
        for (auto& count : counts[pass]) {
            auto frequency = count;
            count = offset;
            offset += frequency;
        }
        for (std::size_t i = 0; i < values.size(); ++i) {
            auto v = source[i];
            destination[counts[pass][(v >> shift) & mask]++] = v;
        }
        std::swap(source, destination);
    }
    if (source != values.data()) std::copy_n(source, values.size(), values.data());
}

template<unsigned Shift, unsigned Mask>
void scatter_u32(const std::uint32_t* source, std::uint32_t* destination, std::size_t n,
                 std::uint32_t* offsets) {
    std::size_t i = 0;
    for (; n - i >= 4; i += 4) {
        // Update offsets sequentially: equal keys must retain their input order.
        const auto a = source[i], b = source[i + 1], c = source[i + 2], d = source[i + 3];
        const auto pa = offsets[(a >> Shift) & Mask]++;
        const auto pb = offsets[(b >> Shift) & Mask]++;
        const auto pc = offsets[(c >> Shift) & Mask]++;
        const auto pd = offsets[(d >> Shift) & Mask]++;
        destination[pa] = a;
        destination[pb] = b;
        destination[pc] = c;
        destination[pd] = d;
    }
    for (; i < n; ++i) {
        const auto v = source[i];
        destination[offsets[(v >> Shift) & Mask]++] = v;
    }
}

// Three stable LSD scatters, using independent histogram chains to expose
// instruction-level parallelism. 32-bit offsets halve histogram traffic.
inline void striped_radix_sort(std::span<std::uint32_t> values) {
    constexpr unsigned Lanes = 4;
    const auto n = values.size();
    if (n < 128) {
        std::sort(values.begin(), values.end());
        return;
    }
    if (n > std::numeric_limits<std::uint32_t>::max()) {
        radix_sort(values);
        return;
    }
    constexpr std::size_t bins = 2048 + 2048 + 1024;
    alignas(64) std::array<std::array<std::uint32_t, bins>, Lanes> counts{};
    std::array<std::uint32_t, Lanes> differences{};
    const auto first = values.front();
    std::size_t i = 0;
    for (; n - i >= Lanes; i += Lanes) {
        for (unsigned lane = 0; lane < Lanes; ++lane) {
            const auto v = values[i + lane];
            ++counts[lane][v & 2047u];
            ++counts[lane][2048 + ((v >> 11) & 2047u)];
            ++counts[lane][4096 + (v >> 22)];
            differences[lane] |= v ^ first;
        }
    }
    for (; i < n; ++i) {
        const auto v = values[i];
        ++counts[0][v & 2047u];
        ++counts[0][2048 + ((v >> 11) & 2047u)];
        ++counts[0][4096 + (v >> 22)];
        differences[0] |= v ^ first;
    }
    std::uint32_t varying = 0;
    for (auto d : differences)
        varying |= d;
    if (!varying) return;
    for (unsigned lane = 1; lane < Lanes; ++lane)
        for (std::size_t b = 0; b < bins; ++b)
            counts[0][b] += counts[lane][b];
    for (unsigned pass = 0; pass < 3; ++pass) {
        const unsigned start = pass * 2048, end = pass == 2 ? 5120 : start + 2048;
        std::uint32_t offset = 0;
        for (unsigned b = start; b < end; ++b) {
            const auto frequency = counts[0][b];
            counts[0][b] = offset;
            offset += frequency;
        }
    }
    auto scratch = std::make_unique_for_overwrite<std::uint32_t[]>(n);
    auto* source = values.data();
    auto* destination = scratch.get();
    if (varying & 2047u) {
        scatter_u32<0, 2047>(source, destination, n, counts[0].data());
        std::swap(source, destination);
    }
    if (varying & (2047u << 11)) {
        scatter_u32<11, 2047>(source, destination, n, counts[0].data() + 2048);
        std::swap(source, destination);
    }
    if (varying >> 22) {
        scatter_u32<22, 1023>(source, destination, n, counts[0].data() + 4096);
        std::swap(source, destination);
    }
    if (source != values.data()) std::copy_n(source, n, values.data());
}

// Stable eight-value run batching. Mixed groups retain sequential offsets.
template<unsigned Shift, unsigned Mask>
void scatter_runs8_u32(const std::uint32_t* source, std::uint32_t* destination, std::size_t n,
                       std::uint32_t* offsets) {
    std::size_t i = 0;
    for (; n - i >= 8; i += 8) {
        const auto a = source[i], b = source[i + 1];
        const auto c = source[i + 2], d = source[i + 3];
        const auto e = source[i + 4], f = source[i + 5];
        const auto g = source[i + 6], h = source[i + 7];
        const auto differences =
            (a ^ b) | (a ^ c) | (a ^ d) | (a ^ e) | (a ^ f) | (a ^ g) | (a ^ h);
        if (((differences >> Shift) & Mask) == 0) {
            const auto bucket = (a >> Shift) & Mask;
            const auto position = offsets[bucket];
            offsets[bucket] = position + 8;
            destination[position] = a;
            destination[position + 1] = b;
            destination[position + 2] = c;
            destination[position + 3] = d;
            destination[position + 4] = e;
            destination[position + 5] = f;
            destination[position + 6] = g;
            destination[position + 7] = h;
        } else {
            const auto pa = offsets[(a >> Shift) & Mask]++;
            const auto pb = offsets[(b >> Shift) & Mask]++;
            const auto pc = offsets[(c >> Shift) & Mask]++;
            const auto pd = offsets[(d >> Shift) & Mask]++;
            destination[pa] = a;
            destination[pb] = b;
            destination[pc] = c;
            destination[pd] = d;
            const auto pe = offsets[(e >> Shift) & Mask]++;
            const auto pf = offsets[(f >> Shift) & Mask]++;
            const auto pg = offsets[(g >> Shift) & Mask]++;
            const auto ph = offsets[(h >> Shift) & Mask]++;
            destination[pe] = e;
            destination[pf] = f;
            destination[pg] = g;
            destination[ph] = h;
        }
    }
    for (; n - i >= 4; i += 4) {
        const auto a = source[i], b = source[i + 1];
        const auto c = source[i + 2], d = source[i + 3];
        const auto pa = offsets[(a >> Shift) & Mask]++;
        const auto pb = offsets[(b >> Shift) & Mask]++;
        const auto pc = offsets[(c >> Shift) & Mask]++;
        const auto pd = offsets[(d >> Shift) & Mask]++;
        destination[pa] = a;
        destination[pb] = b;
        destination[pc] = c;
        destination[pd] = d;
    }
    for (; i < n; ++i) {
        const auto value = source[i];
        destination[offsets[(value >> Shift) & Mask]++] = value;
    }
}

// Use run batching only for passes with an exactly counted majority bucket.
// Smaller inputs use striped_radix_sort to avoid the extra prefix overhead.
inline void scatter_radix_sort(std::span<std::uint32_t> values) {
    constexpr unsigned Lanes = 4;
    const auto n = values.size();
    if (n < 65536) {
        striped_radix_sort(values);
        return;
    }
    if (n > std::numeric_limits<std::uint32_t>::max()) {
        radix_sort(values);
        return;
    }
    constexpr std::size_t bins = 2048 + 2048 + 1024;
    alignas(64) std::array<std::array<std::uint32_t, bins>, Lanes> counts{};
    const auto first = values.front();
    std::size_t i = 0;
    for (; n - i >= Lanes; i += Lanes) {
        for (unsigned lane = 0; lane < Lanes; ++lane) {
            const auto v = values[i + lane];
            ++counts[lane][v & 2047u];
            ++counts[lane][2048 + ((v >> 11) & 2047u)];
            ++counts[lane][4096 + (v >> 22)];
        }
    }
    for (; i < n; ++i) {
        const auto v = values[i];
        ++counts[0][v & 2047u];
        ++counts[0][2048 + ((v >> 11) & 2047u)];
        ++counts[0][4096 + (v >> 22)];
    }
    // A digit is constant exactly when all n values match the first digit.
    std::array<std::uint32_t, 3> matching{};
    for (unsigned lane = 0; lane < Lanes; ++lane) {
        matching[0] += counts[lane][first & 2047u];
        matching[1] += counts[lane][2048 + ((first >> 11) & 2047u)];
        matching[2] += counts[lane][4096 + (first >> 22)];
    }
    const std::uint32_t varying = (matching[0] != n ? 2047u : 0u) |
                                  (matching[1] != n ? (2047u << 11) : 0u) |
                                  (matching[2] != n ? (1023u << 22) : 0u);
    if (!varying) return;
    for (unsigned lane = 1; lane < Lanes; ++lane)
        for (std::size_t b = 0; b < bins; ++b)
            counts[0][b] += counts[lane][b];
    std::array<bool, 3> dominant{};
    for (unsigned pass = 0; pass < 3; ++pass) {
        const unsigned start = pass * 2048, end = pass == 2 ? 5120 : start + 2048;
        std::uint32_t offset = 0;
        for (unsigned b = start; b < end; ++b) {
            const auto frequency = counts[0][b];
            dominant[pass] |= frequency > n / 2;
            counts[0][b] = offset;
            offset += frequency;
        }
    }
    auto scratch = std::make_unique_for_overwrite<std::uint32_t[]>(n);
    auto* source = values.data();
    auto* destination = scratch.get();
    if (varying & 2047u) {
        if (dominant[0])
            scatter_runs8_u32<0, 2047>(source, destination, n, counts[0].data());
        else
            scatter_u32<0, 2047>(source, destination, n, counts[0].data());
        std::swap(source, destination);
    }
    if (varying & (2047u << 11)) {
        if (dominant[1])
            scatter_runs8_u32<11, 2047>(source, destination, n, counts[0].data() + 2048);
        else
            scatter_u32<11, 2047>(source, destination, n, counts[0].data() + 2048);
        std::swap(source, destination);
    }
    if (varying >> 22) {
        if (dominant[2])
            scatter_runs8_u32<22, 1023>(source, destination, n, counts[0].data() + 4096);
        else
            scatter_u32<22, 1023>(source, destination, n, counts[0].data() + 4096);
        std::swap(source, destination);
    }
    if (source != values.data()) std::copy_n(source, n, values.data());
}

// Exact unsigned 32/64-bit LSD sorting of records: 11-bit digits, two
// histogram lanes. Each scatter moves the complete record; equal-key records
// must never be reconstructed from frequencies alone. BatchRuns adds an
// eight-record run check to passes whose majority bucket holds over half of n.
template<bool BatchRuns = false, class Record, class Key>
void radix64_sort(std::span<Record> values, Key key) {
    constexpr unsigned Bits = 11, Lanes = 2;
    static_assert(std::is_trivially_copyable_v<Record> &&
                  std::is_trivially_default_constructible_v<Record>);
    using KeyType = std::remove_cvref_t<std::invoke_result_t<Key, const Record&>>;
    static_assert(std::is_same_v<KeyType, std::uint32_t> || std::is_same_v<KeyType, std::uint64_t>,
                  "Key must return uint32_t or uint64_t");
    // 32-bit projections benefit from direct record copies, especially padded
    // records. Preserve the existing value-load schedule for 64-bit kernels.
    using scatter_value =
        std::conditional_t<std::is_same_v<KeyType, std::uint32_t>, const Record&, const Record>;
    constexpr unsigned key_bits = sizeof(KeyType) * 8;
    const auto n = values.size();
    if (n < 128 || n > std::numeric_limits<std::uint32_t>::max()) {
        std::sort(values.begin(), values.end(),
                  [&](const Record& a, const Record& b) { return key(a) < key(b); });
        return;
    }
    constexpr unsigned passes = (key_bits + Bits - 1) / Bits;
    constexpr unsigned full_bins = 1u << Bits;
    constexpr unsigned last_bits = key_bits - (passes - 1) * Bits;
    constexpr unsigned bins = (passes - 1) * full_bins + (1u << last_bits);
    std::array<std::uint32_t, bins * Lanes> count_storage{};
    auto* counts = count_storage.data();
    const auto first = key(values.front());
    auto count_value = [&](unsigned lane, std::uint64_t value) {
        for (unsigned pass = 0; pass < passes; ++pass) {
            const auto mask = pass + 1 == passes ? (1u << last_bits) - 1 : full_bins - 1;
            ++counts[lane * bins + pass * full_bins + ((value >> (pass * Bits)) & mask)];
        }
    };
    std::size_t i = 0;
    for (; n - i >= Lanes; i += Lanes)
        for (unsigned lane = 0; lane < Lanes; ++lane)
            count_value(lane, key(values[i + lane]));
    for (; i < n; ++i)
        count_value(0, key(values[i]));
    std::array<bool, passes> active{};
    bool any = false;
    for (unsigned pass = 0; pass < passes; ++pass) {
        const auto mask = pass + 1 == passes ? (1u << last_bits) - 1 : full_bins - 1;
        const auto bucket = pass * full_bins + ((first >> (pass * Bits)) & mask);
        std::uint32_t matching = 0;
        for (unsigned lane = 0; lane < Lanes; ++lane)
            matching += counts[lane * bins + bucket];
        any |= active[pass] = matching != n;
    }
    if (!any) return; // Every digit is constant: preserve the input as-is.
    for (unsigned lane = 1; lane < Lanes; ++lane)
        for (unsigned b = 0; b < bins; ++b)
            counts[b] += counts[lane * bins + b];
    // Prefix sums turn frequencies into stable scatter destinations.
    std::array<bool, passes> dominant{};
    for (unsigned pass = 0; pass < passes; ++pass) {
        if (!active[pass]) continue;
        const unsigned start = pass * full_bins;
        const unsigned end = start + (pass + 1 == passes ? (1u << last_bits) : full_bins);
        std::uint32_t offset = 0;
        for (unsigned b = start; b < end; ++b) {
            const auto frequency = counts[b];
            if constexpr (BatchRuns) dominant[pass] |= frequency > n / 2;
            counts[b] = offset;
            offset += frequency;
        }
    }
    // Alternate buffers only for active passes; an odd pass count needs copy-back.
    auto scratch = std::make_unique_for_overwrite<Record[]>(n);
    auto* source = values.data();
    auto* destination = scratch.get();
    for (unsigned pass = 0; pass < passes; ++pass) {
        if (!active[pass]) continue;
        const auto shift = pass * Bits;
        const auto mask = pass + 1 == passes ? (1u << last_bits) - 1 : full_bins - 1;
        auto* offsets = counts + pass * full_bins;
        i = 0;
        if constexpr (BatchRuns) {
            if (dominant[pass])
                for (; n - i >= 8; i += 8) {
                    const auto bucket = (key(source[i]) >> shift) & mask;
                    std::uint64_t differences = 0;
                    for (unsigned j = 1; j < 8; ++j)
                        differences |= key(source[i]) ^ key(source[i + j]);
                    if (((differences >> shift) & mask) == 0) {
                        const auto pos = offsets[bucket];
                        offsets[bucket] += 8;
                        std::copy_n(source + i, 8, destination + pos);
                    } else
                        for (unsigned j = 0; j < 8; ++j) {
                            scatter_value value = source[i + j];
                            destination[offsets[(key(value) >> shift) & mask]++] = value;
                        }
                }
        }
        for (; n - i >= 4; i += 4) {
            // Source and destination are distinct buffers, so source references
            // remain valid until every record in this group has been scattered.
            scatter_value a = source[i], b = source[i + 1];
            scatter_value c = source[i + 2], d = source[i + 3];
            const auto pa = offsets[(key(a) >> shift) & mask]++;
            const auto pb = offsets[(key(b) >> shift) & mask]++;
            const auto pc = offsets[(key(c) >> shift) & mask]++;
            const auto pd = offsets[(key(d) >> shift) & mask]++;
            destination[pa] = a;
            destination[pb] = b;
            destination[pc] = c;
            destination[pd] = d;
        }
        for (; i < n; ++i) {
            scatter_value value = source[i];
            destination[offsets[(key(value) >> shift) & mask]++] = value;
        }
        std::swap(source, destination);
    }
    if (source != values.data()) std::copy_n(source, n, values.data());
}

// One global MSD partition followed by cache-local LSD scatters. The
// top-bit partition fixes each bucket's final range in the caller's array;
// lower-bit sorting can then use matching ranges in the single scratch array.
// A 10-bit top partition leaves 54 bits, sorted locally with six 9-bit
// passes through a single histogram lane (24 KiB, reused per bucket).
template<class Record, class Key>
void partitioned_radix64_sort(std::span<Record> values, Key key) {
    constexpr unsigned TopBits = 10, LocalBits = 9;
    static_assert(std::is_trivially_copyable_v<Record> &&
                  std::is_trivially_default_constructible_v<Record>);
    static_assert(std::is_same_v<std::remove_cvref_t<std::invoke_result_t<Key, const Record&>>,
                                 std::uint64_t>);

    const auto n = values.size();
    // Avoid thousands of mostly empty buckets on very small inputs. Keep the
    // explicit guard on the 32-bit histogram counters.
    if (n < 32768 || n > std::numeric_limits<std::uint32_t>::max()) {
        radix64_sort(values, key);
        return;
    }

    constexpr unsigned top_bins = 1u << TopBits;
    constexpr unsigned top_shift = 64 - TopBits;
    std::array<std::uint32_t, 2 * top_bins> top_counts{};
    std::size_t i = 0;
    for (; n - i >= 2; i += 2) {
        ++top_counts[key(values[i]) >> top_shift];
        ++top_counts[top_bins + (key(values[i + 1]) >> top_shift)];
    }
    for (; i < n; ++i)
        ++top_counts[key(values[i]) >> top_shift];
    for (unsigned b = 0; b < top_bins; ++b)
        top_counts[b] += top_counts[top_bins + b];

    // A common high prefix would leave one huge bucket and provide no cache
    // benefit. The ordinary sorter already skips its constant high digits.
    if (top_counts[key(values.front()) >> top_shift] == n) {
        radix64_sort(values, key);
        return;
    }

    std::array<std::uint32_t, top_bins + 1> boundaries;
    boundaries[0] = 0;
    for (unsigned b = 0; b < top_bins; ++b) {
        boundaries[b + 1] = boundaries[b] + top_counts[b];
        top_counts[b] = boundaries[b];
    }

    auto scratch = std::make_unique_for_overwrite<Record[]>(n);
    i = 0;
    for (; n - i >= 4; i += 4) {
        const auto a = values[i], b = values[i + 1];
        const auto c = values[i + 2], d = values[i + 3];
        const auto pa = top_counts[key(a) >> top_shift]++;
        const auto pb = top_counts[key(b) >> top_shift]++;
        const auto pc = top_counts[key(c) >> top_shift]++;
        const auto pd = top_counts[key(d) >> top_shift]++;
        scratch[pa] = a;
        scratch[pb] = b;
        scratch[pc] = c;
        scratch[pd] = d;
    }
    for (; i < n; ++i) {
        const auto value = values[i];
        scratch[top_counts[key(value) >> top_shift]++] = value;
    }

    constexpr unsigned bits = LocalBits;
    constexpr unsigned full_bins = 1u << bits;
    constexpr unsigned passes = (top_shift + bits - 1) / bits;
    constexpr unsigned last_bits = top_shift - (passes - 1) * bits;
    constexpr unsigned histogram_bins = (passes - 1) * full_bins + (1u << last_bits);
    std::array<std::uint32_t, histogram_bins> counts;
    const auto less = [&](const Record& a, const Record& b) { return key(a) < key(b); };

    for (unsigned bucket = 0; bucket < top_bins; ++bucket) {
        const auto start = boundaries[bucket];
        const auto size = static_cast<std::size_t>(boundaries[bucket + 1] - start);
        auto* source = scratch.get() + start;
        auto* destination = values.data() + start;
        if (size < 128) {
            std::copy_n(source, size, destination);
            std::sort(destination, destination + size, less);
            continue;
        }

        counts.fill(0);
        const auto first = key(source[0]);
        for (i = 0; i < size; ++i) {
            const std::uint64_t value = key(source[i]);
            for (unsigned pass = 0; pass < passes; ++pass) {
                const auto mask = pass + 1 == passes ? (1u << last_bits) - 1 : full_bins - 1;
                ++counts[pass * full_bins + ((value >> (pass * bits)) & mask)];
            }
        }

        std::array<bool, passes> active;
        for (unsigned pass = 0; pass < passes; ++pass) {
            const auto mask = pass + 1 == passes ? (1u << last_bits) - 1 : full_bins - 1;
            const auto b = pass * full_bins + ((first >> (pass * bits)) & mask);
            active[pass] = counts[b] != size;
        }

        for (unsigned pass = 0; pass < passes; ++pass) {
            if (!active[pass]) continue;
            const auto mask = pass + 1 == passes ? (1u << last_bits) - 1 : full_bins - 1;
            auto* offsets = counts.data() + pass * full_bins;
            std::uint32_t offset = 0;
            for (unsigned b = 0; b <= mask; ++b) {
                const auto frequency = offsets[b];
                offsets[b] = offset;
                offset += frequency;
            }
            const auto shift = pass * bits;
            i = 0;
            for (; size - i >= 4; i += 4) {
                const auto a = source[i], b = source[i + 1];
                const auto c = source[i + 2], d = source[i + 3];
                const auto pa = offsets[(key(a) >> shift) & mask]++;
                const auto pb = offsets[(key(b) >> shift) & mask]++;
                const auto pc = offsets[(key(c) >> shift) & mask]++;
                const auto pd = offsets[(key(d) >> shift) & mask]++;
                destination[pa] = a;
                destination[pb] = b;
                destination[pc] = c;
                destination[pd] = d;
            }
            for (; i < size; ++i) {
                const auto value = source[i];
                destination[offsets[(key(value) >> shift) & mask]++] = value;
            }
            std::swap(source, destination);
        }
        if (source != values.data() + start) std::copy_n(source, size, values.data() + start);
    }
}
} // namespace radixkit::detail
