// Every vector sorting level the CPU supports, checked against std::sort on
// sizes around the kernel boundaries (vector widths, base case, partition
// unroll) and on distributions that stress duplicate and pivot handling.
#include <radixkit/radixkit.hpp>
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <random>
#include <vector>
#include "support.hpp"

namespace {
using radixkit::detail::simd_isa;

struct level_guard {
    simd_isa saved = radixkit::detail::simd_level_cap;
    ~level_guard() { radixkit::detail::simd_level_cap = saved; }
};

template<class T>
T draw(int dist, std::size_t i, std::size_t n, std::mt19937_64& rng) {
    const auto r = rng();
    switch (dist) {
    case 0:
        return T(r); // uniform
    case 1:
        return T(r & 3); // four values
    case 2:
        return T(42); // constant
    case 3:
        return (r & 1) ? std::numeric_limits<T>::max() : T(0); // extremes
    case 4:
        return T(i); // ascending
    case 5:
        return T(n - i); // descending
    case 6:
        return T(r % 256) << (sizeof(T) * 8 - 8); // few, high bits only
    default:
        return T(i % 17 == 0 ? r : 7); // one dominant value
    }
}

template<class T>
int check_kernel(simd_isa level, std::size_t& checks) {
    std::mt19937_64 rng(4242);
    int failures = 0;
    for (std::size_t n : {0,   1,   2,   3,   7,   8,   9,   15,   16,   17,    31,    32,
                          33,  63,  64,  65,  127, 128, 129, 143,  144,  145,   200,   255,
                          256, 257, 300, 511, 512, 513, 999, 1000, 4097, 10007, 65537, 300001}) {
        for (int dist = 0; dist < 8; ++dist) {
            std::vector<T> values(n);
            for (std::size_t i = 0; i < n; ++i)
                values[i] = draw<T>(dist, i, n, rng);
            auto expected = values;
            std::sort(expected.begin(), expected.end());
            radixkit::detail::simd_sort(values.data(), values.size());
            ++checks;
            if (values != expected) {
                std::cerr << "simd level " << int(level) << " u" << sizeof(T) * 8 << " n=" << n
                          << " dist=" << dist << " not sorted\n";
                ++failures;
            }
        }
    }
    return failures;
}

template<class T>
int check_public(std::size_t& checks) {
    std::mt19937_64 rng(99);
    int failures = 0;
    for (std::size_t n : {100, 5000, 70000}) {
        std::vector<T> values(n);
        for (auto& v : values) {
            if constexpr (std::is_floating_point_v<T>)
                v = T(std::int64_t(rng()) % 100000) / T(7);
            else
                v = T(rng());
        }
        for (auto order : {radixkit::sort_order::ascending, radixkit::sort_order::descending}) {
            auto sorted = values, expected = values;
            radixkit::sort(sorted, order);
            std::sort(expected.begin(), expected.end());
            if (order == radixkit::sort_order::descending)
                std::reverse(expected.begin(), expected.end());
            ++checks;
            if (sorted != expected) {
                std::cerr << "simd public sort n=" << n << " size=" << sizeof(T) << " wrong\n";
                ++failures;
            }
        }
    }
    return failures;
}
} // namespace

RADIXKIT_TEST_SUITE(simd) {
    level_guard guard;
    const auto available = radixkit::detail::simd_level();
    std::size_t checks = 0;
    int failures = 0;
    for (auto level : {simd_isa::none, simd_isa::avx2, simd_isa::avx512}) {
        if (level > available) break;
        radixkit::detail::simd_level_cap = level;
        if (level != simd_isa::none) {
            failures += check_kernel<std::uint32_t>(level, checks);
            failures += check_kernel<std::uint64_t>(level, checks);
        }
        failures += check_public<std::uint32_t>(checks);
        failures += check_public<std::uint64_t>(checks);
        failures += check_public<std::int32_t>(checks);
        failures += check_public<std::int64_t>(checks);
        failures += check_public<float>(checks);
        failures += check_public<double>(checks);
    }
    std::cout << "simd: highest level " << int(available) << ", " << checks << " checks\n";
    return failures != 0;
}
