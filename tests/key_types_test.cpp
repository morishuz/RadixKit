// Signed, floating-point and descending keys across every operation, plus
// stable sorting. References use std algorithms with independently written
// comparators, never the library's own key encoding.
#include <radixkit/radixkit.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {
int failures = 0;
std::size_t checks = 0;
void check(bool ok, const std::string& what) {
    ++checks;
    if (!ok && failures++ < 20) std::cerr << "FAIL: " << what << '\n';
}

// Documented order: integers numerically; floats by IEEE value with
// -0.0 before +0.0 and every NaN after +infinity (NaNs equivalent).
template<class T> bool asc_less(T a, T b) {
    if constexpr (std::is_floating_point_v<T>) {
        if (std::isnan(a)) return false;
        if (std::isnan(b)) return true;
        if (a == b) return std::signbit(a) && !std::signbit(b);
        return a < b;
    } else {
        return a < b;
    }
}
template<class T> bool less(T a, T b, radixkit::sort_order order) {
    return order == radixkit::sort_order::ascending ? asc_less(a, b) : asc_less(b, a);
}
template<class T> bool equivalent(T a, T b) { return !asc_less(a, b) && !asc_less(b, a); }
template<class T> auto bits(T v) {
    using U = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
    return std::bit_cast<U>(v);
}
template<class T> bool same_bits(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](T x, T y) { return bits(x) == bits(y); });
}
template<class T> bool same_multiset(std::vector<T> a, std::vector<T> b) {
    auto by_bits = [](T x, T y) { return bits(x) < bits(y); };
    std::sort(a.begin(), a.end(), by_bits);
    std::sort(b.begin(), b.end(), by_bits);
    return same_bits(a, b);
}

template<class T> std::vector<T> specials() {
    if constexpr (std::is_floating_point_v<T>) {
        using L = std::numeric_limits<T>;
        using U = decltype(bits(T{}));
        constexpr U sign = U{1} << (sizeof(U) * 8 - 1);
        const auto qnan = L::quiet_NaN();
        return {T(0), -T(0), T(1), T(-1), L::infinity(), -L::infinity(), qnan, -qnan,
                std::bit_cast<T>(bits(qnan) | 1), std::bit_cast<T>(bits(qnan) | sign | 3),
                L::signaling_NaN(), L::min(), -L::min(), L::denorm_min(), -L::denorm_min(),
                L::max(), L::lowest(), T(0.5), T(-0.5)};
    } else {
        using L = std::numeric_limits<T>;
        return {T(0), T(1), T(-1), L::min(), L::max(), T(L::min() + 1), T(L::max() - 1)};
    }
}

template<class T> std::vector<T> make_input(std::size_t n, int pattern, std::mt19937_64& rng) {
    std::vector<T> v(n);
    const auto sp = specials<T>();
    for (std::size_t i = 0; i < n; ++i) {
        const auto r = rng();
        if constexpr (std::is_floating_point_v<T>) {
            switch (pattern) {
            case 0: v[i] = std::bit_cast<T>(static_cast<decltype(bits(T{}))>(r)); break; // any bits
            case 1: v[i] = T(std::int64_t(r % 2001) - 1000) / T(8); break;               // duplicates
            case 2: v[i] = sp[r % sp.size()]; break;
            default: v[i] = T(std::ldexp(double(std::int64_t(r % 2000001) - 1000000), int(r >> 58) - 40));
            }
        } else {
            switch (pattern) {
            case 0: v[i] = static_cast<T>(r); break;
            case 1: v[i] = static_cast<T>(std::int64_t(r % 61) - 30); break;
            case 2: v[i] = sp[r % sp.size()]; break;
            default: v[i] = static_cast<T>(std::int64_t(i) - std::int64_t(n / 2)); // ordered
            }
        }
    }
    return v;
}

template<class T>
void check_selection(const std::vector<T>& input, const std::vector<T>& expected,
                     radixkit::sort_order order, const std::string& tag) {
    const auto n = input.size();
    for (std::size_t k : {std::size_t{0}, std::size_t{1}, n / 3, n / 2, n > 0 ? n - 1 : 0, n}) {
        if (k > n) continue;
        {
            auto v = input;
            radixkit::partial_sort(v, k, order);
            bool ok = same_multiset(v, input);
            for (std::size_t i = 0; i < k; ++i) ok &= equivalent(v[i], expected[i]);
            check(ok, tag + " partial_sort k=" + std::to_string(k));
        }
        if (k < n) {
            auto v = input;
            radixkit::nth_element(v, k, order);
            bool ok = same_multiset(v, input) && equivalent(v[k], expected[k]);
            for (std::size_t i = 0; i < k; ++i) ok &= !less(v[k], v[i], order);
            for (std::size_t i = k + 1; i < n; ++i) ok &= !less(v[i], v[k], order);
            check(ok, tag + " nth_element k=" + std::to_string(k));
        }
        if (order == radixkit::sort_order::ascending) {
            auto v = input;
            radixkit::top_k(v, k);
            bool ok = same_multiset(v, input);
            std::sort(v.begin(), v.begin() + k, asc_less<T>);
            for (std::size_t i = 0; i < k; ++i) ok &= equivalent(v[i], expected[n - k + i]);
            check(ok, tag + " top_k k=" + std::to_string(k));
        }
    }
}

template<class T> void plain_keys(const char* name) {
    std::mt19937_64 rng(2026121201);
    for (std::size_t n : {0, 1, 2, 7, 127, 128, 129, 1000, 4097, 40000, 70001}) {
        for (int pattern = 0; pattern < 4; ++pattern) {
            const auto input = make_input<T>(n, pattern, rng);
            for (auto order : {radixkit::sort_order::ascending, radixkit::sort_order::descending}) {
                const std::string tag = std::string(name) + " n=" + std::to_string(n) + " p=" +
                    std::to_string(pattern) + (order == radixkit::sort_order::ascending ? " asc" : " desc");
                auto expected = input;
                std::stable_sort(expected.begin(), expected.end(),
                                 [&](T a, T b) { return less(a, b, order); });
                auto v = input;
                if (order == radixkit::sort_order::ascending) radixkit::sort(v);
                else radixkit::sort(v, order);
                bool ok = same_multiset(v, input);
                for (std::size_t i = 0; i < n; ++i) ok &= equivalent(v[i], expected[i]);
                check(ok, tag + " sort");
                v = input;
                radixkit::stable_sort(v, order);
                check(same_bits(v, expected), tag + " stable_sort");
                check_selection(input, expected, order, tag);
                if constexpr (std::is_integral_v<T>) {
                    for (auto policy : {radixkit::sort_policy::radix, radixkit::sort_policy::adaptive}) {
                        v = input;
                        radixkit::sort(v, policy);
                        auto asc = input;
                        std::sort(asc.begin(), asc.end());
                        check(v == asc, tag + " sort policy");
                    }
                }
            }
        }
    }
}

// Exact positions of the IEEE special values.
template<class T> void float_order(const char* name) {
    using L = std::numeric_limits<T>;
    const T nan = L::quiet_NaN();
    std::vector<T> v{nan, T(1), -T(0), L::infinity(), -nan, T(0), -L::infinity(), T(-1)};
    radixkit::sort(v);
    const std::vector<T> head{-L::infinity(), T(-1), -T(0), T(0), T(1), L::infinity()};
    bool ok = same_bits(std::vector<T>(v.begin(), v.begin() + 6), head) && std::isnan(v[6]) &&
              std::isnan(v[7]);
    check(ok, std::string(name) + " special-value ascending order");
    radixkit::sort(v, radixkit::sort_order::descending);
    ok = std::isnan(v[0]) && std::isnan(v[1]);
    for (std::size_t i = 0; i < 6; ++i) ok &= bits(v[2 + i]) == bits(head[5 - i]);
    check(ok, std::string(name) + " special-value descending order");
}

struct record {
    std::int32_t i32;
    std::int64_t i64;
    float f32;
    double f64;
    std::uint32_t u32;
    std::uint64_t u64;
    std::uint64_t id;
    // Field-wise bit equality: NaN keys must still compare equal to themselves.
    bool operator==(const record& o) const {
        return i32 == o.i32 && i64 == o.i64 && bits(f32) == bits(o.f32) &&
               bits(f64) == bits(o.f64) && u32 == o.u32 && u64 == o.u64 && id == o.id;
    }
};

template<class T, class Key> void records(const char* name, Key key) {
    std::mt19937_64 rng(77);
    for (std::size_t n : {0, 1, 100, 127, 128, 129, 5000, 70001}) {
        std::vector<record> input(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto r = rng();
            const auto small = std::int64_t(r % 9) - 4; // Heavy duplication tests stability.
            input[i] = {std::int32_t(small), small, float(small) * 0.5f, double(small) * 0.25,
                        std::uint32_t(r % 5), (r % 7) << 40, i};
            if (r % 97 == 0) { input[i].f32 = -0.0f; input[i].f64 = -0.0; }
            if (r % 101 == 0) {
                input[i].f32 = std::numeric_limits<float>::quiet_NaN();
                input[i].f64 = -std::numeric_limits<double>::quiet_NaN();
            }
        }
        for (auto order : {radixkit::sort_order::ascending, radixkit::sort_order::descending}) {
            const std::string tag = std::string(name) + " records n=" + std::to_string(n) +
                (order == radixkit::sort_order::ascending ? " asc" : " desc");
            auto cmp = [&](const record& a, const record& b) { return less<T>(key(a), key(b), order); };
            auto expected = input;
            std::stable_sort(expected.begin(), expected.end(), cmp);
            auto v = input;
            radixkit::stable_sort_by_key(std::span(v), key, order);
            check(v == expected, tag + " stable_sort_by_key");
            v = input;
            radixkit::sort_by_key(std::span(v), key, order);
            bool ok = std::is_sorted(v.begin(), v.end(), cmp);
            auto by_id = [](const record& a, const record& b) { return a.id < b.id; };
            std::sort(v.begin(), v.end(), by_id);
            check(ok && v == input, tag + " sort_by_key");
            const std::size_t k = n / 3;
            if (n) {
                v = input;
                radixkit::nth_element_by_key(std::span(v), k, key, order);
                ok = true;
                for (std::size_t i = 0; i < k; ++i) ok &= !cmp(v[k], v[i]);
                for (std::size_t i = k + 1; i < n; ++i) ok &= !cmp(v[i], v[k]);
                ok &= equivalent<T>(key(v[k]), key(expected[k]));
                std::sort(v.begin(), v.end(), by_id);
                ok &= v == input;
                check(ok, tag + " nth_element_by_key");
            }
            v = input;
            radixkit::partial_sort_by_key(std::span(v), k, key, order);
            ok = std::is_sorted(v.begin(), v.begin() + k, cmp);
            for (std::size_t i = 0; i < k; ++i) ok &= equivalent<T>(key(v[i]), key(expected[i]));
            check(ok, tag + " partial_sort_by_key");
        }
    }
}

template<class KV> void default_records(const char* name) {
    std::mt19937_64 rng(5);
    for (std::size_t n : {50, 300, 70001}) {
        std::vector<KV> input(n);
        for (std::size_t i = 0; i < n; ++i) input[i] = {static_cast<decltype(KV::key)>(rng() % 13), i};
        for (auto order : {radixkit::sort_order::ascending, radixkit::sort_order::descending}) {
            auto cmp = [&](const KV& a, const KV& b) {
                return order == radixkit::sort_order::ascending ? a.key < b.key : b.key < a.key;
            };
            auto expected = input;
            std::stable_sort(expected.begin(), expected.end(), cmp);
            auto v = input;
            radixkit::stable_sort(v, order);
            check(v == expected, std::string(name) + " stable_sort n=" + std::to_string(n));
            v = input;
            radixkit::sort(v, order);
            check(std::is_sorted(v.begin(), v.end(), cmp), std::string(name) + " sort order");
        }
    }
}
} // namespace

int main() {
    plain_keys<std::int32_t>("int32");
    plain_keys<std::int64_t>("int64");
    plain_keys<float>("float");
    plain_keys<double>("double");
    plain_keys<std::uint32_t>("uint32");
    plain_keys<std::uint64_t>("uint64");
    float_order<float>("float");
    float_order<double>("double");
    records<std::int32_t>("int32", [](const record& r) { return r.i32; });
    records<std::int64_t>("int64", [](const record& r) { return r.i64; });
    records<float>("float", [](const record& r) { return r.f32; });
    records<double>("double", [](const record& r) { return r.f64; });
    records<std::uint32_t>("uint32", [](const record& r) { return r.u32; });
    records<std::uint64_t>("uint64", [](const record& r) { return r.u64; });
    default_records<radixkit::key_value32>("key_value32");
    default_records<radixkit::key_value64>("key_value64");

    // Fixed-extent arrays and spans accept the new overloads too.
    std::array<std::int64_t, 4> fixed{3, -9, 0, std::numeric_limits<std::int64_t>::min()};
    radixkit::stable_sort(fixed, radixkit::sort_order::descending);
    check(fixed == std::array<std::int64_t, 4>{3, 0, -9, std::numeric_limits<std::int64_t>::min()},
          "fixed array descending");
    std::array<double, 3> fixed_f{2.5, -1.0, 0.0};
    radixkit::sort(std::span(fixed_f));
    check(fixed_f == std::array<double, 3>{-1.0, 0.0, 2.5}, "fixed span double");

    if (failures) {
        std::cerr << failures << " of " << checks << " checks failed\n";
        return 1;
    }
    std::cout << "Passed " << checks << " key-type and stable-sort checks\n";
}
