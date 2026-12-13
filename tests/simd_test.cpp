// Every vector sorting level the CPU supports, checked against std::sort on
// sizes around the kernel boundaries (vector widths, base case, partition
// unroll) and on distributions that stress duplicate and pivot handling.
#include <radixkit/radixkit.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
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

// Order image used as the selection reference: key_codec's total order (NaNs
// after +infinity, -0 before +0), inverted for descending order.
template<class T>
auto order_image(T v, radixkit::sort_order order) {
    auto image = radixkit::detail::key_codec<T>::encode(v);
    return order == radixkit::sort_order::descending ? decltype(image)(~image) : image;
}

template<class T>
auto bits_of(const std::vector<T>& v) {
    using U = typename radixkit::detail::key_codec<T>::bits;
    std::vector<U> out(v.size());
    if (!v.empty()) std::memcpy(out.data(), v.data(), v.size() * sizeof(T));
    std::sort(out.begin(), out.end());
    return out;
}

template<class T>
T draw_plain(int dist, std::size_t i, std::size_t n, std::mt19937_64& rng) {
    const auto r = rng();
    if constexpr (std::is_floating_point_v<T>) {
        switch (dist) {
        case 0:
            return T(std::ldexp(double(r >> 11), -53) * 2 - 1);
        case 1: { // specials: signed zeros, infinities, NaNs of both signs
            static const T specials[] = {T(0.0),
                                         T(-0.0),
                                         std::numeric_limits<T>::infinity(),
                                         -std::numeric_limits<T>::infinity(),
                                         std::numeric_limits<T>::quiet_NaN(),
                                         -std::numeric_limits<T>::quiet_NaN(),
                                         T(1.5),
                                         T(-1.5)};
            return specials[r % 8];
        }
        case 2:
            return T(double(r % 4));
        case 3:
            return T(double(i));
        case 4:
            return T(double(n - i)) * T(-1);
        default:
            // Mostly finite with a sprinkling of NaNs carrying payloads.
            if (r % 50 == 0) {
                using U = typename radixkit::detail::key_codec<T>::bits;
                U b = radixkit::detail::key_codec<T>::infinity | U(1 + (r >> 40) % 1000);
                if (r & 2) b |= radixkit::detail::key_codec<T>::sign;
                T out;
                std::memcpy(&out, &b, sizeof(T));
                return out;
            }
            return T(std::int64_t(r % 2001) - 1000);
        }
    } else {
        switch (dist) {
        case 0:
            return T(r);
        case 1:
            return T(r & 3);
        case 2:
            return T(i % 17 == 0 ? r : 7);
        case 3:
            return T(i);
        case 4:
            return T(n - i);
        default:
            return T((r & 1) ? std::numeric_limits<T>::max() : std::numeric_limits<T>::min());
        }
    }
}

// nth_element, partial_sort and top_k on plain keys against a reference
// order, in both orders, for every size class of the vector selection.
template<class T>
int check_selection(std::size_t& checks, std::size_t max_n) {
    using radixkit::sort_order;
    std::mt19937_64 rng(777);
    int failures = 0;
    for (std::size_t n : {300, 1000, 4097, 70001}) {
        if (n > max_n) break;
        for (int dist = 0; dist < 6; ++dist) {
            std::vector<T> input(n);
            for (std::size_t i = 0; i < n; ++i)
                input[i] = draw_plain<T>(dist, i, n, rng);
            const auto input_bits = bits_of(input);
            for (auto order : {sort_order::ascending, sort_order::descending}) {
                auto less = [&](T a, T b) { return order_image(a, order) < order_image(b, order); };
                auto expected = input;
                std::sort(expected.begin(), expected.end(), less);
                for (std::size_t k :
                     {std::size_t(1), n / 1000 + 1, n / 3, n / 2, n - n / 7, n - 1}) {
                    auto a = input;
                    radixkit::nth_element(a, k, order);
                    bool ok = order_image(a[k], order) == order_image(expected[k], order);
                    for (std::size_t i = 0; ok && i < n; ++i)
                        ok = i < k ? !less(a[k], a[i]) : !less(a[i], a[k]);
                    ok = ok && bits_of(a) == input_bits;

                    auto p = input;
                    radixkit::partial_sort(p, k, order);
                    for (std::size_t i = 0; ok && i < k; ++i)
                        ok = order_image(p[i], order) == order_image(expected[i], order);
                    ok = ok && bits_of(p) == input_bits;

                    if (order == sort_order::descending) {
                        auto t = input;
                        radixkit::top_k(t, k);
                        std::vector<T> prefix(t.begin(), t.begin() + std::ptrdiff_t(k));
                        std::sort(prefix.begin(), prefix.end(), less);
                        for (std::size_t i = 0; ok && i < k; ++i)
                            ok = order_image(prefix[i], order) == order_image(expected[i], order);
                        ok = ok && bits_of(t) == input_bits;
                    }
                    ++checks;
                    if (!ok) {
                        std::cerr << "simd selection " << sizeof(T) * 8
                                  << (std::is_floating_point_v<T> ? "f" : "i") << " n=" << n
                                  << " dist=" << dist << " k=" << k << " order=" << int(order)
                                  << " wrong\n";
                        ++failures;
                    }
                }
            }
        }
    }
    return failures;
}

template<class T>
int check_all_selection(std::size_t& checks) {
    int failures = check_selection<T>(checks, 70001);
    // Round limits force the hand-off to radix selection, before and after
    // some partitioning.
    for (int limit : {0, 1, 2}) {
        radixkit::detail::simd_select_round_limit = limit;
        failures += check_selection<T>(checks, 4097);
    }
    radixkit::detail::simd_select_round_limit = -1;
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
        failures += check_all_selection<std::uint32_t>(checks);
        failures += check_all_selection<std::uint64_t>(checks);
        failures += check_all_selection<std::int32_t>(checks);
        failures += check_all_selection<std::int64_t>(checks);
        failures += check_all_selection<float>(checks);
        failures += check_all_selection<double>(checks);
    }
    std::cout << "simd: highest level " << int(available) << ", " << checks << " checks\n";
    return failures != 0;
}
