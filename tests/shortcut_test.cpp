// Ordered-input shortcuts, the in-place float image path and heap selection
// thresholds. Inputs are large enough to reach each shortcut, and include
// near misses that must fall back to the radix kernels.
#include <radixkit/radixkit.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <vector>
#include "support.hpp"

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok && failures++ < 20) std::cerr << "FAIL: " << what << '\n';
}

using namespace radixkit_test;

template<class T>
bool same_keys(std::vector<T> a, std::vector<T> b) {
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    return std::equal(a.begin(), a.end(), b.begin(), b.end());
}

// O(n log n); std::is_permutation is quadratic on these sizes.
template<class T, class Less>
bool permutation_of(std::vector<T> a, std::vector<T> b, Less less) {
    std::sort(a.begin(), a.end(), less);
    std::sort(b.begin(), b.end(), less);
    return a == b;
}

// Ordered shapes: 0 ascending, 1 strictly descending, 2 descending with runs of
// equal keys, 3 ascending with a few local swaps, 4 ascending with one far
// outlier (defeats bounded repair), 5 all equal, 6 random.
template<class K>
std::vector<K> shaped_keys(std::size_t n, int shape, std::mt19937_64& rng) {
    std::vector<K> v(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto x = static_cast<std::int64_t>(i);
        switch (shape) {
        case 0:
        case 3:
        case 4:
            v[i] = static_cast<K>(x - static_cast<std::int64_t>(n / 3));
            break;
        case 1:
            v[i] = static_cast<K>(static_cast<std::int64_t>(n) - x);
            break;
        case 2:
            v[i] = static_cast<K>(static_cast<std::int64_t>(n) - x / 4);
            break;
        case 5:
            v[i] = static_cast<K>(7);
            break;
        default:
            v[i] = static_cast<K>(rng());
            break;
        }
    }
    if (shape == 3)
        for (std::size_t i = 0; i + 1 < n; i += n / 7)
            std::swap(v[i], v[i + 1]);
    if (shape == 4 && n) v[n / 2] = v[n - 1];
    return v;
}

template<class Row, class K>
void record_shortcuts(const char* name) {
    std::mt19937_64 rng(31);
    for (std::size_t n : {4095, 4096, 5000, 100000}) {
        for (int shape = 0; shape < 7; ++shape) {
            auto keys = shaped_keys<K>(n, shape, rng);
            std::vector<Row> input(n);
            for (std::size_t i = 0; i < n; ++i)
                input[i] = Row{keys[i], i};
            for (auto order : {radixkit::sort_order::ascending, radixkit::sort_order::descending}) {
                const bool asc = order == radixkit::sort_order::ascending;
                auto expected = input;
                std::stable_sort(expected.begin(), expected.end(), [&](const Row& a, const Row& b) {
                    return asc ? a.key < b.key : b.key < a.key;
                });
                const std::string tag = std::string(name) + " n=" + std::to_string(n) +
                                        " shape=" + std::to_string(shape) +
                                        (asc ? " asc" : " desc");
                auto v = input;
                radixkit::stable_sort(v, order);
                check(v == expected, tag + " stable_sort");
                v = input;
                radixkit::sort(v, order);
                bool ok = permutation_of(
                    v, input, [](const Row& a, const Row& b) { return a.value < b.value; });
                for (std::size_t i = 0; i < n; ++i)
                    ok &= v[i].key == expected[i].key;
                check(ok, tag + " sort");
            }
        }
    }
}

template<class T>
void plain_shortcuts(const char* name) {
    std::mt19937_64 rng(32);
    for (std::size_t n : {4096, 100000}) {
        for (int shape = 0; shape < 7; ++shape) {
            const auto input = shaped_keys<T>(n, shape, rng);
            for (auto order : {radixkit::sort_order::ascending, radixkit::sort_order::descending}) {
                const bool asc = order == radixkit::sort_order::ascending;
                auto expected = input;
                std::sort(expected.begin(), expected.end(),
                          [&](T a, T b) { return asc ? asc_less(a, b) : asc_less(b, a); });
                auto v = input;
                radixkit::sort(v, order);
                check(same_bits(v, expected), std::string(name) + " n=" + std::to_string(n) +
                                                  " shape=" + std::to_string(shape) +
                                                  (asc ? " asc" : " desc"));
            }
        }
    }
}

// NaNs anywhere (with distinct payloads and signs) must keep their relative
// order under stable_sort and sit after +inf (before it when descending).
template<class T>
void float_images(const char* name) {
    using U = decltype(bits(T{}));
    std::mt19937_64 rng(33);
    const auto sp = specials<T>();
    for (std::size_t n : {300, 5000, 100000}) {
        for (int nan_rate : {0, 1, 50}) {
            std::vector<T> input(n);
            for (auto& x : input) {
                const auto r = rng();
                if (static_cast<int>(r % 100) < nan_rate) {
                    x = std::bit_cast<T>(static_cast<U>(
                        std::bit_cast<U>(std::numeric_limits<T>::quiet_NaN()) | (r >> 40 & 0xff) |
                        (r & 1 ? U{1} << (sizeof(U) * 8 - 1) : 0)));
                } else if (r % 7 == 0) {
                    x = sp[(r >> 8) % sp.size()];
                    if (std::isnan(x)) x = T(r % 13);
                } else {
                    x = T(
                        std::ldexp(double(std::int64_t(r % 2000001) - 1000000), int(r >> 58) - 40));
                }
            }
            for (auto order : {radixkit::sort_order::ascending, radixkit::sort_order::descending}) {
                const bool asc = order == radixkit::sort_order::ascending;
                auto expected = input;
                std::stable_sort(expected.begin(), expected.end(),
                                 [&](T a, T b) { return asc ? asc_less(a, b) : asc_less(b, a); });
                const std::string tag = std::string(name) + " n=" + std::to_string(n) +
                                        " nan%=" + std::to_string(nan_rate) +
                                        (asc ? " asc" : " desc");
                auto v = input;
                radixkit::stable_sort(v, order);
                check(same_bits(v, expected), tag + " stable_sort");
                v = input;
                radixkit::sort(v, order);
                bool ok = same_multiset(v, input);
                for (std::size_t i = 0; i < n; ++i)
                    ok &= equivalent(v[i], expected[i]);
                check(ok, tag + " sort");
            }
        }
    }
}

// Small k on large inputs takes the bounded heap; sorted and reversed inputs
// exhaust its budget and must fall back to radix selection.
template<class T>
void heap_selection(const char* name) {
    std::mt19937_64 rng(34);
    const std::size_t n = 200000;
    for (int shape : {0, 1, 6}) {
        const auto input = shaped_keys<T>(n, shape, rng);
        auto sorted = input;
        std::sort(sorted.begin(), sorted.end());
        for (std::size_t k : {1, 2, 17, 64, 100, 195, 196, 1000}) {
            const std::string tag =
                std::string(name) + " shape=" + std::to_string(shape) + " k=" + std::to_string(k);
            std::vector<T> v(n);
            std::copy(input.begin(), input.end(), v.begin());
            radixkit::partial_sort(v, k);
            check(std::equal(v.begin(), v.begin() + k, sorted.begin()) && same_keys(v, input),
                  tag + " partial_sort");
            std::copy(input.begin(), input.end(), v.begin());
            radixkit::top_k(v, k);
            auto top = std::vector<T>(v.begin(), v.begin() + k);
            std::sort(top.begin(), top.end());
            check(std::equal(top.begin(), top.end(), sorted.end() - k) && same_keys(v, input),
                  tag + " top_k");
            for (std::size_t rank : {k - 1, n - k}) {
                std::copy(input.begin(), input.end(), v.begin());
                radixkit::nth_element(v, rank);
                bool ok = v[rank] == sorted[rank];
                for (std::size_t i = 0; i < n; ++i)
                    ok &= i < rank ? v[i] <= v[rank] : v[i] >= v[rank];
                check(ok, tag + " nth_element rank=" + std::to_string(rank));
            }
        }
    }
}

// Small inputs take the comparison-sort cutoff.
template<class T>
void small_inputs(const char* name) {
    std::mt19937_64 rng(35);
    for (std::size_t n = 0; n < 1200; n += 37) {
        std::vector<T> v(n);
        for (auto& x : v)
            x = static_cast<T>(rng() % 50);
        auto expected = v;
        std::sort(expected.begin(), expected.end());
        radixkit::sort(v);
        check(v == expected, std::string(name) + " small n=" + std::to_string(n));
    }
}
// Passes over 16 MB take the streaming (write-combining) scatter on x86. Every
// offset into a buffer gives a different cache-line phase; record payloads
// prove stability and that no record is lost or duplicated.
template<class Row, class K>
void large_scatter(const char* name, std::size_t n) {
    std::mt19937_64 rng(36);
    for (std::size_t offset : {0, 1, 3}) {
        std::vector<Row> buffer(n + offset);
        for (std::size_t i = 0; i < n; ++i) {
            K key = static_cast<K>(rng());
            if (i % 3 == 0) key &= static_cast<K>(0xffff); // dense buckets and repeats
            buffer[offset + i] = Row{key, i};
        }
        std::span<Row> v(buffer.data() + offset, n);
        std::vector<Row> expected(v.begin(), v.end());
        std::stable_sort(expected.begin(), expected.end(),
                         [](const Row& a, const Row& b) { return a.key < b.key; });
        radixkit::stable_sort(v);
        check(std::equal(v.begin(), v.end(), expected.begin()),
              std::string(name) + " large stable_sort offset=" + std::to_string(offset));
    }
}

void large_scatter_keys() {
    std::mt19937_64 rng(37);
    const std::size_t n = (std::size_t{16} << 20) / 4 + 1001;
    for (std::size_t offset : {0, 1, 2, 3, 5}) {
        std::vector<std::uint32_t> buffer(n + offset);
        for (auto& x : buffer)
            x = static_cast<std::uint32_t>(rng() >> (rng() & 15));
        std::span<std::uint32_t> v(buffer.data() + offset, n);
        std::vector<std::uint32_t> expected(v.begin(), v.end());
        std::sort(expected.begin(), expected.end());
        radixkit::sort(v);
        check(std::equal(v.begin(), v.end(), expected.begin()),
              "uint32 large sort offset=" + std::to_string(offset));
    }
}
} // namespace

RADIXKIT_TEST_SUITE(shortcuts) {
    record_shortcuts<radixkit::key_value32, std::uint32_t>("key_value32");
    record_shortcuts<radixkit::key_value64, std::uint64_t>("key_value64");
    plain_shortcuts<std::uint32_t>("uint32");
    plain_shortcuts<std::int32_t>("int32");
    plain_shortcuts<std::uint64_t>("uint64");
    plain_shortcuts<float>("float");
    plain_shortcuts<double>("double");
    float_images<float>("float");
    float_images<double>("double");
    heap_selection<std::uint32_t>("uint32");
    heap_selection<std::uint64_t>("uint64");
    small_inputs<std::uint32_t>("uint32");
    small_inputs<std::uint64_t>("uint64");
    large_scatter_keys();
    large_scatter<radixkit::key_value32, std::uint32_t>("key_value32", (std::size_t{1} << 20) + 77);
    large_scatter<radixkit::key_value64, std::uint64_t>("key_value64", (std::size_t{1} << 20) + 77);
    return failures != 0;
}
