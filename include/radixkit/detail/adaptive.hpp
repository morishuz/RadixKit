// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
#include "lsd.hpp"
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

// Exact adaptive front ends: order repair, small-domain counting and dictionaries.
namespace radixkit::detail {

// Check the entire range in the requested direction, repairing short local
// inversions by insertion. True means the whole range is now ordered; false
// means the caller must run its general sorting fallback. Equal keys are in
// order in either direction. On false, earlier repairs may remain, but every
// complete record and its key/payload association is still present.
//
// move_budget counts writes to record-array elements: inserting across d
// records costs d+1 writes. Position searches happen before mutation, so an
// exhausted budget never leaves a displaced record or a hole in the array.
// An already ordered input needs no writes, even with a zero budget.
template<class Record, class Key>
bool bounded_order_repair(std::span<Record> values, Key key, bool descending = false,
                          std::size_t move_budget = 64) {
    static_assert(std::is_trivially_copyable_v<Record>);
    using KeyValue = std::remove_cvref_t<std::invoke_result_t<Key, const Record&>>;
    const auto before = [descending](const KeyValue& a, const KeyValue& b) {
        return descending ? a > b : a < b;
    };
    if (values.size() < 2) return true;

    auto previous = key(values.front());
    for (std::size_t i = 1; i < values.size(); ++i) {
        const auto current = key(values[i]);
        if (!before(current, previous)) {
            previous = current;
            continue;
        }

        // The prefix [0,i) is ordered. Locate the insertion point while
        // bounding the eventual record writes, before opening a hole.
        std::size_t position = i;
        std::size_t distance = 0;
        do {
            if (distance >= move_budget || move_budget - distance <= 1) return false;
            --position;
            ++distance;
        } while (position && before(current, key(values[position - 1])));

        const auto held = values[i];
        std::copy_backward(values.data() + position, values.data() + i, values.data() + i + 1);
        values[position] = held;
        move_budget -= distance + 1;
        // The old prefix's last key shifted into values[i], so `previous`
        // remains the correct key for the next adjacent-order comparison.
    }
    return true;
}

struct identity_key64 {
    std::uint64_t operator()(std::uint64_t value) const { return value; }
};

// Four independent reductions allow the compiler to vectorize scalar keys and
// avoid one loop-carried dependency for every record. No sample proves equality.
template<class Record, class Key>
bool all_equal(std::span<Record> values, Key& key, std::uint64_t pivot) {
    std::uint64_t a = 0, b = 0, c = 0, d = 0;
    std::size_t i = 0;
    for (; values.size() - i >= 4; i += 4) {
        a |= key(values[i]) ^ pivot;
        b |= key(values[i + 1]) ^ pivot;
        c |= key(values[i + 2]) ^ pivot;
        d |= key(values[i + 3]) ^ pivot;
    }
    for (; i < values.size(); ++i)
        a |= key(values[i]) ^ pivot;
    return (a | b | c | d) == 0;
}

// A sample proposes a range; the full read verifies it before any records are
// changed. A late outlier therefore safely abandons this path. Unsigned delta
// catches values below minimum, including when minimum is close to UINT64_MAX.
template<class Record, class Key>
bool count_range(std::span<Record> values, Key& key, std::uint64_t minimum, std::uint64_t maximum) {
    const auto delta = maximum - minimum;
    if (delta >= 65536 || delta + 1 > values.size() / 4) return false;
    const auto range = static_cast<std::size_t>(delta + 1);
    constexpr std::size_t small_range = 256;
    std::array<std::uint32_t, 4 * small_range> small_counts{};
    std::unique_ptr<std::uint32_t[]> allocated;
    if (range > small_range) allocated = std::make_unique<std::uint32_t[]>(4 * range);
    auto* counts = range > small_range ? allocated.get() : small_counts.data();

    std::size_t i = 0;
    for (; values.size() - i >= 4; i += 4) {
        const auto a = key(values[i]) - minimum;
        const auto b = key(values[i + 1]) - minimum;
        const auto c = key(values[i + 2]) - minimum;
        const auto d = key(values[i + 3]) - minimum;
        if (a > delta || b > delta || c > delta || d > delta) return false;
        ++counts[a];
        ++counts[range + b];
        ++counts[2 * range + c];
        ++counts[3 * range + d];
    }
    for (; i < values.size(); ++i) {
        const auto bucket = key(values[i]) - minimum;
        if (bucket > delta) return false;
        ++counts[bucket];
    }
    for (std::size_t bucket = 0; bucket < range; ++bucket)
        counts[bucket] +=
            counts[range + bucket] + counts[2 * range + bucket] + counts[3 * range + bucket];

    if constexpr (std::is_same_v<Record, std::uint64_t> &&
                  std::is_same_v<std::remove_cvref_t<Key>, identity_key64>) {
        // Reconstructing keys is valid only for the explicit identity-key API.
        // A uint64_t with some other extractor can itself contain payload bits.
        std::size_t output = 0;
        for (std::size_t bucket = 0; bucket < range; ++bucket) {
            std::fill_n(values.data() + output, counts[bucket], minimum + bucket);
            output += counts[bucket];
        }
    } else {
        std::uint32_t offset = 0;
        for (std::size_t bucket = 0; bucket < range; ++bucket) {
            const auto frequency = counts[bucket];
            counts[bucket] = offset;
            offset += frequency;
        }
        auto scratch = std::make_unique_for_overwrite<Record[]>(values.size());
        i = 0;
        for (; values.size() - i >= 4; i += 4) {
            const auto a = values[i], b = values[i + 1];
            const auto c = values[i + 2], d = values[i + 3];
            const auto pa = counts[key(a) - minimum]++;
            const auto pb = counts[key(b) - minimum]++;
            const auto pc = counts[key(c) - minimum]++;
            const auto pd = counts[key(d) - minimum]++;
            scratch[pa] = a;
            scratch[pb] = b;
            scratch[pc] = c;
            scratch[pd] = d;
        }
        for (; i < values.size(); ++i) {
            const auto record = values[i];
            scratch[counts[key(record) - minimum]++] = record;
        }
        std::copy_n(scratch.get(), values.size(), values.data());
    }
    return true;
}

// Called only after a sample suggests a small alphabet. Discovery and counting
// read the full input before changing any records. If the alphabet exceeds 64
// keys, return false with the input unchanged so the caller can use its kernel.
// Unlike range counting, dictionary keys may span the entire uint64_t domain.
template<class Record, class Key>
bool try_dictionary(std::span<Record> values, Key key) {
    static_assert(std::is_trivially_copyable_v<Record> &&
                  std::is_trivially_default_constructible_v<Record>);
    static_assert(std::is_same_v<std::remove_cvref_t<std::invoke_result_t<Key, const Record&>>,
                                 std::uint64_t>);
    const auto n = values.size();
    if (n < 2) return true;
    if (n > std::numeric_limits<std::uint32_t>::max()) return false;

    constexpr unsigned table_size = 256;
    constexpr unsigned maximum_keys = 64;
    std::array<std::uint64_t, table_size> keys{};
    std::array<bool, table_size> occupied{};
    std::array<std::uint32_t, 4 * table_size> counts{};
    std::array<std::uint8_t, maximum_keys> ordered_slots{};
    unsigned distinct = 0;
    const auto hash = [](std::uint64_t value) {
        value ^= value >> 33;
        // Golden-ratio multiplication spreads small consecutive keys across
        // the high-byte slots with a single multiply.
        value *= 0x9e3779b97f4a7c15ULL;
        return static_cast<unsigned>(value >> 56);
    };
    const auto discover = [&](std::uint64_t value) {
        auto slot = hash(value);
        while (occupied[slot] && keys[slot] != value)
            slot = (slot + 1) & (table_size - 1);
        if (!occupied[slot]) {
            if (distinct == maximum_keys) return table_size;
            keys[slot] = value;
            occupied[slot] = true;
            ordered_slots[distinct++] = static_cast<std::uint8_t>(slot);
        }
        return slot;
    };
    std::size_t i = 0;
    for (; n - i >= 4; i += 4) {
        const auto a = discover(key(values[i]));
        if (a == table_size) return false;
        ++counts[a];
        const auto b = discover(key(values[i + 1]));
        if (b == table_size) return false;
        ++counts[table_size + b];
        const auto c = discover(key(values[i + 2]));
        if (c == table_size) return false;
        ++counts[2 * table_size + c];
        const auto d = discover(key(values[i + 3]));
        if (d == table_size) return false;
        ++counts[3 * table_size + d];
    }
    for (; i < n; ++i) {
        const auto slot = discover(key(values[i]));
        if (slot == table_size) return false;
        ++counts[slot];
    }
    if (distinct == 1) return true;
    std::sort(ordered_slots.begin(), ordered_slots.begin() + distinct,
              [&](unsigned a, unsigned b) { return keys[a] < keys[b]; });
    for (unsigned entry = 0; entry < distinct; ++entry) {
        const auto slot = ordered_slots[entry];
        counts[slot] += counts[table_size + slot] + counts[2 * table_size + slot] +
                        counts[3 * table_size + slot];
    }
    if constexpr (std::is_same_v<Record, std::uint64_t> &&
                  std::is_same_v<std::remove_cvref_t<Key>, identity_key64>) {
        std::size_t output = 0;
        for (unsigned entry = 0; entry < distinct; ++entry) {
            const auto slot = ordered_slots[entry];
            std::fill_n(values.data() + output, counts[slot], keys[slot]);
            output += counts[slot];
        }
    } else {
        std::uint32_t offset = 0;
        for (unsigned entry = 0; entry < distinct; ++entry) {
            const auto slot = ordered_slots[entry];
            const auto frequency = counts[slot];
            counts[slot] = offset;
            offset += frequency;
        }
        const auto find = [&](std::uint64_t value) {
            auto slot = hash(value);
            // All keys were discovered before this loop; the deterministic
            // extractor and absence of deletions guarantee a matching slot.
            while (keys[slot] != value)
                slot = (slot + 1) & (table_size - 1);
            return slot;
        };
        auto scratch = std::make_unique_for_overwrite<Record[]>(n);
        i = 0;
        for (; n - i >= 4; i += 4) {
            const auto a = values[i], b = values[i + 1];
            const auto c = values[i + 2], d = values[i + 3];
            const auto pa = counts[find(key(a))]++;
            const auto pb = counts[find(key(b))]++;
            const auto pc = counts[find(key(c))]++;
            const auto pd = counts[find(key(d))]++;
            scratch[pa] = a;
            scratch[pb] = b;
            scratch[pc] = c;
            scratch[pd] = d;
        }
        for (; i < n; ++i) {
            const auto record = values[i];
            scratch[counts[find(key(record))]++] = record;
        }
        std::copy_n(scratch.get(), n, values.data());
    }
    return true;
}

template<class Record, class Key, class Fallback>
void adaptive_frontend(std::span<Record> values, Key key, Fallback fallback) {
    static_assert(std::is_trivially_copyable_v<Record> &&
                  std::is_trivially_default_constructible_v<Record>);
    static_assert(std::is_same_v<std::remove_cvref_t<std::invoke_result_t<Key, const Record&>>,
                                 std::uint64_t>);
    const auto n = values.size();
    if (n < 2) return;
    if (n < 4096 || n > std::numeric_limits<std::uint32_t>::max()) {
        fallback(values);
        return;
    }
    constexpr std::size_t sample_size = 32;
    std::array<std::uint64_t, sample_size> sample;
    // n is bounded above, so these products cannot overflow size_t on a
    // supported 64-bit target; division includes both the first and last key.
    const auto step = (n - 1) / (sample_size - 1);
    const auto remainder = (n - 1) % (sample_size - 1);
    for (std::size_t i = 0; i < sample_size; ++i)
        sample[i] = key(values[i * step + i * remainder / (sample_size - 1)]);

    bool ascending = true, descending = true;
    for (std::size_t i = 1; i < sample_size; ++i) {
        ascending &= sample[i - 1] <= sample[i];
        descending &= sample[i - 1] >= sample[i];
    }
    if (ascending && descending && all_equal(values, key, sample[0])) return;
    if (ascending && bounded_order_repair(values, key, false)) return;
    if (descending && bounded_order_repair(values, key, true)) {
        std::reverse(values.begin(), values.end());
        return;
    }
    std::sort(sample.begin(), sample.end());
    const auto pivot = sample[sample_size / 2];
    if (std::count(sample.begin(), sample.end(), pivot) >= 28) {
        // Extreme pivots let us omit one whole partition pass. For all other
        // pivots, the two partitions establish < pivot, == pivot, > pivot.
        auto equal = values.begin();
        if (pivot != 0)
            equal = std::partition(values.begin(), values.end(),
                                   [&](const Record& record) { return key(record) < pivot; });
        auto upper = values.end();
        if (pivot != std::numeric_limits<std::uint64_t>::max())
            upper = std::partition(equal, values.end(),
                                   [&](const Record& record) { return key(record) == pivot; });
        const auto left = static_cast<std::size_t>(equal - values.begin());
        const auto right = static_cast<std::size_t>(upper - values.begin());
        if (left > 1) fallback(values.first(left));
        if (n - right > 1) fallback(values.subspan(right));
        return;
    }
    {
        // Widen the sampled range to 256-aligned bounds to absorb unseen keys.
        constexpr std::uint64_t align_mask = 255;
        if (count_range(values, key, sample.front() & ~align_mask, sample.back() | align_mask))
            return;
    }
    unsigned distinct = 1;
    for (unsigned i = 1; i < sample_size; ++i)
        distinct += sample[i] != sample[i - 1];
    if (distinct <= 24 && try_dictionary(values, key)) return;
    fallback(values);
}

template<class Record, class Key>
void sort_kernel(std::span<Record> values, Key key) {
    const auto n = values.size();
    if (n < 32768 || n > std::numeric_limits<std::uint32_t>::max()) {
        radix64_sort(values, key);
        return;
    }
    std::array<std::uint64_t, 16> sample;
    for (unsigned i = 0; i < 16; ++i)
        sample[i] = key(values[(n - 1) / 15 * i]);
    auto ordered = sample;
    std::sort(ordered.begin(), ordered.end());
    // When a narrow sampled range failed exact counting, unseen outliers can
    // make otherwise constant digits active. Run batching handles those passes.
    bool repeated = ordered.back() - ordered.front() < 65536;
    for (unsigned i = 0; i + 8 < 16; ++i)
        repeated |= ordered[i] == ordered[i + 8];
    if (repeated) {
        radix64_sort<true>(values, key);
        return;
    }
    unsigned distinct_top = 1;
    for (unsigned i = 1; i < 16; ++i)
        distinct_top += (ordered[i] >> 54) != (ordered[i - 1] >> 54);
    if (n >= 16777216 / sizeof(Record) && distinct_top >= 12) {
        partitioned_radix64_sort(values, key);
        return;
    }
    radix64_sort(values, key);
}
template<class Record, class Key>
void adaptive_sort(std::span<Record> values, Key key) {
    adaptive_frontend(values, key, [key](std::span<Record> part) { sort_kernel(part, key); });
}

// Preserve the published defaults as the fallback, including uint64 dictionary
// handling. These never call the optional policy recursively.
template<class T>
void key_fallback_sort(std::span<T> values) {
    if constexpr (sizeof(T) == 4)
        scatter_radix_sort(values);
    else
        adaptive_sort(values, identity_key64{});
}

// Exact, read-only validation. A rejection must precede counter allocation.
template<class T>
bool valid_domain(std::span<T> values, T first, T mask) {
    for (std::size_t begin = 0; begin < values.size();) {
        const auto end = begin + std::min(std::size_t(256), values.size() - begin);
        T invalid = 0;
        for (auto i = begin; i < end; ++i)
            invalid |= (values[i] ^ first) & ~mask;
        if (invalid) return false;
        begin = end;
    }
    return true;
}
// Small inputs fuse validation/counting. Large inputs are validated first;
// only the verified path may omit checks during counting.
template<bool Validate, class Counter, class T, class Pack>
bool count_and_reconstruct(std::span<T> values, T first, T mask, Counter* counts,
                           std::size_t domain, Pack pack) {
    for (std::size_t begin = 0; begin < values.size();) {
        const auto end = begin + std::min(std::size_t(256), values.size() - begin);
        T invalid = 0;
        auto i = begin;
        for (; end - i >= 4; i += 4) {
            for (unsigned lane = 0; lane < 4; ++lane) {
                const auto x = values[i + lane];
                if constexpr (Validate) invalid |= (x ^ first) & ~mask;
                ++counts[lane * domain + pack(x)];
            }
        }
        for (; i < end; ++i) {
            const auto x = values[i];
            if constexpr (Validate) invalid |= (x ^ first) & ~mask;
            ++counts[pack(x)];
        }
        if (invalid) return false;
        begin = end;
    }
    const T base = first & ~mask;
    std::size_t out = 0;
    // Deposit successive dense indices into mask positions. Updating only the
    // varying bits enumerates the domain in numeric order without per-bin loops.
    T deposited = 0;
    for (std::size_t b = 0; b < domain; ++b) {
        const std::size_t frequency = std::size_t(counts[b]) + counts[domain + b] +
                                      counts[2 * domain + b] + counts[3 * domain + b];
        std::fill_n(values.data() + out, frequency, base | deposited);
        out += frequency;
        deposited = (deposited - mask) & mask; // unsigned arithmetic, including wrap
    }
    return true;
}

template<bool Validate, class T>
bool mask_histogram(std::span<T> values, T first, T mask) {
    const unsigned bits = std::popcount(mask);
    if (!bits || bits > 16) return false;
    const auto domain = std::size_t(1) << bits;

    const auto shift = std::countr_zero(mask);
    const bool contiguous = (mask >> shift) == T(domain - 1);
    // Small domains need no heap allocation. Use the same counters for all
    // sizes: each lane <=N, and N is bounded by UINT32_MAX at the entry point.
    std::array<std::uint32_t, 1024> local{};
    std::unique_ptr<std::uint32_t[]> allocated;
    if (domain > 256) allocated = std::make_unique<std::uint32_t[]>(4 * domain);
    auto* counts = domain <= 256 ? local.data() : allocated.get();
    if (contiguous) {
        return count_and_reconstruct<Validate>(
            values, first, mask, counts, domain,
            [shift, domain](T x) { return std::size_t((x >> shift) & (domain - 1)); });
    }
    if (values.size() <= 4096 && bits <= 8) {
        std::array<unsigned, 8> positions{};
        unsigned j = 0;
        for (T m = mask; m; m &= m - 1)
            positions[j++] = std::countr_zero(m);
        return count_and_reconstruct<Validate>(values, first, mask, counts, domain, [&](T x) {
            unsigned packed = 0;
            for (unsigned k = 0; k < bits; ++k)
                packed |= unsigned((x >> positions[k]) & 1) << k;
            return packed;
        });
    }
    std::array<std::array<std::uint16_t, 256>, sizeof(T)> lookup{};
    unsigned dense_bit = 0;
    // Recurrence replaces the earlier O(256 * key_bits * sizeof(T)) table setup.
    for (unsigned byte = 0; byte < sizeof(T); ++byte) {
        std::array<std::uint16_t, 8> weights{};
        for (unsigned bit = 0; bit < 8; ++bit)
            if ((mask >> (8 * byte + bit)) & 1) weights[bit] = std::uint16_t(1u << dense_bit++);
        for (unsigned x = 1; x < 256; ++x)
            lookup[byte][x] = lookup[byte][x & (x - 1)] | weights[std::countr_zero(x)];
    }
    return count_and_reconstruct<Validate>(values, first, mask, counts, domain, [&](T x) {
        std::uint16_t packed = 0;
        for (unsigned byte = 0; byte < sizeof(T); ++byte)
            packed |= lookup[byte][(x >> (byte * 8)) & 255];
        return packed;
    });
}

// Large domains need enough input to amortize zeroing and reconstruction.
// This is a performance heuristic, not a promise about all CPUs/distributions.
template<class T>
bool try_histogram(std::span<T> values, T first, T mask) {
    const unsigned bits = std::popcount(mask);
    if (!bits || bits > 16 || values.size() > std::numeric_limits<std::uint32_t>::max())
        return false;
    const auto domain = std::size_t(1) << bits;
    const auto density = bits <= 8 ? 2u : (sizeof(T) == 4 ? 16u : 8u);
    if (domain > values.size() / density) return false;
    if (values.size() <= 4096) return mask_histogram<true>(values, first, mask);
    // On large inputs validate first: a late outlier then costs a read-only
    // scan, without allocating/initializing counters or doing random writes.
    if (!valid_domain(values, first, mask)) return false;
    return mask_histogram<false>(values, first, mask);
}

template<class T>
bool all_equal(std::span<T> values, T first) {
    for (std::size_t begin = 0; begin < values.size();) {
        T differences = 0;
        const auto end = begin + std::min(std::size_t(256), values.size() - begin);
        for (auto i = begin; i < end; ++i)
            differences |= values[i] ^ first;
        if (differences) return false;
        begin = end;
    }
    return true;
}

template<bool Descending, class T>
bool check_and_repair(std::span<T> values) {
    const auto before = [](T a, T b) {
        if constexpr (Descending)
            return a > b;
        else
            return a < b;
    };
    const auto inversion = std::is_sorted_until(values.begin(), values.end(), before);
    if (inversion == values.end()) return true;
    const auto index = static_cast<std::size_t>(inversion - values.begin());
    constexpr std::size_t budget = 64;
    // The prefix is proved ordered. Keep budget preceding elements so that an
    // insertion crossing the checked boundary would require at least budget+1
    // writes and MUST fail. No successful repair can invalidate that prefix.
    // This avoids rescanning a potentially huge prefix before the first repair.
    const auto start = index > budget ? index - budget : 0;
    return bounded_order_repair(values.subspan(start), [](T x) { return x; }, Descending, budget);
}

template<class T>
void adaptive_key_sort(std::span<T> values) {
    static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>);
    const auto n = values.size();
    if (n < 512) {
        // Preserve the previous uint32 policy's cheap tiny-input order paths;
        // do not allocate a radix buffer merely because this is below the
        // histogram cutoff. The same checks also benefit small uint64 inputs.
        if (std::is_sorted(values.begin(), values.end())) return;
        if (std::is_sorted(values.begin(), values.end(), std::greater<>{})) {
            std::reverse(values.begin(), values.end());
            return;
        }
        key_fallback_sort(values);
        return;
    }
    if (n > std::numeric_limits<std::uint32_t>::max()) {
        key_fallback_sort(values);
        return;
    }
    const T first = values[0];
    std::array<T, 32> sample{};
    T mask = 0;
    bool ascending = true, descending = true;
    const auto step = (n - 1) / 31, remainder = (n - 1) % 31;
    for (std::size_t i = 0; i < sample.size(); ++i) {
        sample[i] = values[i * step + i * remainder / 31];
        mask |= sample[i] ^ first;
        if (i) {
            ascending &= sample[i - 1] <= sample[i];
            descending &= sample[i - 1] >= sample[i];
        }
    }
    if (!mask && all_equal(values, first)) return;
    T majority = first;
    unsigned votes = 0;
    for (auto x : sample) {
        if (!votes) majority = x;
        if (x == majority)
            ++votes;
        else
            --votes;
    }
    bool dominated = std::count(sample.begin(), sample.end(), majority) >= 28;
    if (ascending || descending || dominated) {
        bool local_up = true, local_down = true;
        unsigned matches = values[0] == majority;
        for (std::size_t i = 1; i < 64; ++i) {
            local_up &= values[i - 1] <= values[i];
            local_down &= values[i - 1] >= values[i];
            matches += values[i] == majority;
        }
        ascending &= local_up;
        descending &= local_down;
        dominated &= matches >= 56;
    }
    const auto key = [](T x) { return x; };
    if (sizeof(T) == 4 || n <= 4096) {
        // Simple order checks avoid the repair-loop overhead for narrow keys
        // and small wide-key arrays. Repair only after finding an inversion.
        if (ascending && check_and_repair<false>(values)) return;
        if (descending && check_and_repair<true>(values)) {
            std::reverse(values.begin(), values.end());
            return;
        }
    } else {
        if (ascending && bounded_order_repair(values, key)) return;
        if (descending && bounded_order_repair(values, key, true)) {
            std::reverse(values.begin(), values.end());
            return;
        }
    }
    if (dominated) {
        auto equal = values.begin();
        if (majority != 0)
            equal = std::partition(values.begin(), values.end(),
                                   [majority](T x) { return x < majority; });
        auto upper = values.end();
        if (majority != std::numeric_limits<T>::max())
            upper = std::partition(equal, values.end(), [majority](T x) { return x == majority; });
        key_fallback_sort(values.first(static_cast<std::size_t>(equal - values.begin())));
        key_fallback_sort(values.subspan(static_cast<std::size_t>(upper - values.begin())));
        return;
    }
    if (try_histogram(values, first, mask)) return;
    key_fallback_sort(values);
}
} // namespace radixkit::detail
