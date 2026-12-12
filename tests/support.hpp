// Shared test infrastructure: a minimal suite registry, and reference helpers
// that define the documented key order independently of the library's encoding.
#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace radixkit_test {
using suite_function = int (*)();
inline std::vector<std::pair<std::string, suite_function>>& suites() {
    static std::vector<std::pair<std::string, suite_function>> registry;
    return registry;
}
struct registrar {
    registrar(const char* name, suite_function function) { suites().emplace_back(name, function); }
};

// Documented order: integers numerically; floats by IEEE value with -0.0 before
// +0.0 and every NaN after +infinity (NaNs equivalent to each other).
template<class T>
bool asc_less(T a, T b) {
    if constexpr (std::is_floating_point_v<T>) {
        if (std::isnan(a)) return false;
        if (std::isnan(b)) return true;
        if (a == b) return std::signbit(a) && !std::signbit(b);
        return a < b;
    } else {
        return a < b;
    }
}
template<class T>
bool equivalent(T a, T b) {
    return !asc_less(a, b) && !asc_less(b, a);
}

// Bit images let float tests compare NaN payloads and signed zeros exactly.
template<class T>
auto bits(T v) {
    if constexpr (std::is_floating_point_v<T>) {
        using U = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
        return std::bit_cast<U>(v);
    } else {
        return v;
    }
}
template<class T>
bool same_bits(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](T x, T y) { return bits(x) == bits(y); });
}
// True when b is a permutation of a, comparing exact bits.
template<class T>
bool same_multiset(std::vector<T> a, std::vector<T> b) {
    auto by_bits = [](T x, T y) { return bits(x) < bits(y); };
    std::sort(a.begin(), a.end(), by_bits);
    std::sort(b.begin(), b.end(), by_bits);
    return same_bits(a, b);
}

// Boundary values for every supported key type, including every NaN class.
template<class T>
std::vector<T> specials() {
    using L = std::numeric_limits<T>;
    if constexpr (std::is_floating_point_v<T>) {
        using U = decltype(bits(T{}));
        constexpr U sign = U{1} << (sizeof(U) * 8 - 1);
        const auto qnan = L::quiet_NaN();
        return {T(0),
                -T(0),
                T(1),
                T(-1),
                L::infinity(),
                -L::infinity(),
                qnan,
                -qnan,
                std::bit_cast<T>(U(bits(qnan) | 1)),
                std::bit_cast<T>(U(bits(qnan) | sign | 3)),
                L::signaling_NaN(),
                L::min(),
                -L::min(),
                L::denorm_min(),
                -L::denorm_min(),
                L::max(),
                L::lowest(),
                T(0.5),
                T(-0.5)};
    } else {
        return {T(0), T(1), T(-1), L::min(), L::max(), T(L::min() + 1), T(L::max() - 1)};
    }
}
} // namespace radixkit_test

// Defines a test suite; the body returns 0 on success and may throw on failure.
#define RADIXKIT_TEST_SUITE(name)                                                                  \
    int name##_suite();                                                                            \
    const radixkit_test::registrar name##_registrar{#name, name##_suite};                          \
    int name##_suite()
