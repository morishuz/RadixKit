// Built with -std=c++17 to keep the public headers C++17-clean. It exercises
// every public entry point with every key type and checks the same overload
// constraints as api_test.cpp, using the C++17 detection idiom.
#include <radixkit/radixkit.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#if __cplusplus > 201703L && !defined(_MSVC_LANG)
#error "cxx17_test must be compiled as C++17"
#endif

namespace {

template<class R, class = void>
struct selectable : std::false_type {};
template<class R>
struct selectable<R, std::void_t<decltype(radixkit::nth_element(std::declval<R>(), 0)),
                                 decltype(radixkit::partial_sort(std::declval<R>(), 0)),
                                 decltype(radixkit::top_k(std::declval<R>(), 0)),
                                 decltype(radixkit::sort(std::declval<R>())),
                                 decltype(radixkit::stable_sort(std::declval<R>()))>>
    : std::true_type {};

template<class R, class = void>
struct policy_sortable : std::false_type {};
template<class R>
struct policy_sortable<
    R, std::void_t<decltype(radixkit::sort(std::declval<R>(), radixkit::sort_policy::adaptive))>>
    : std::true_type {};

template<class T, class K, class = void>
struct projectable : std::false_type {};
template<class T, class K>
struct projectable<
    T, K,
    std::void_t<
        decltype(radixkit::sort_by_key(std::declval<std::vector<T>&>(), std::declval<K>())),
        decltype(radixkit::stable_sort_by_key(std::declval<std::vector<T>&>(), std::declval<K>())),
        decltype(radixkit::nth_element_by_key(std::declval<std::vector<T>&>(), 0,
                                              std::declval<K>())),
        decltype(radixkit::partial_sort_by_key(std::declval<std::vector<T>&>(), 0,
                                               std::declval<K>())),
        decltype(radixkit::top_k_by_key(std::declval<std::vector<T>&>(), 0, std::declval<K>()))>>
    : std::true_type {};

struct row {
    std::uint32_t key;
    std::uint64_t payload;
};
struct narrow_key {
    std::uint32_t operator()(const row& r) const { return r.key; }
};
struct signed_key {
    std::int64_t operator()(const row& r) const { return std::int64_t(r.key) - 1000; }
};
struct float_key {
    double operator()(const row& r) const { return -double(r.key); }
};
struct bad_key {
    std::uint16_t operator()(const row&) const { return 0; }
};
struct mutable_key {
    std::uint32_t operator()(row&) const { return 0; }
};
struct owning_row {
    std::uint64_t key;
    std::string payload;
};
struct owning_key {
    std::uint64_t operator()(const owning_row& r) const { return r.key; }
};
struct convertible {
    operator std::uint32_t() const { return 0; }
};

static_assert(selectable<std::vector<std::uint32_t>&>::value);
static_assert(selectable<std::vector<std::uint32_t>>::value);
static_assert(selectable<std::array<radixkit::key_value32, 4>&>::value);
static_assert(selectable<std::vector<radixkit::key_value64>&>::value);
static_assert(selectable<std::int64_t (&)[8]>::value);
static_assert(selectable<std::vector<float>&>::value);
static_assert(selectable<std::vector<double>&>::value);
static_assert(!selectable<const std::vector<std::uint32_t>&>::value);
static_assert(!selectable<std::vector<convertible>&>::value);
static_assert(!selectable<std::vector<std::uint16_t>&>::value);
static_assert(!selectable<std::vector<row>&>::value);
static_assert(!selectable<int>::value);
static_assert(policy_sortable<std::vector<std::int32_t>&>::value);
static_assert(!policy_sortable<std::vector<float>&>::value);
static_assert(!policy_sortable<std::vector<radixkit::key_value32>&>::value);
static_assert(projectable<row, narrow_key>::value && projectable<row, signed_key>::value);
static_assert(projectable<row, float_key>::value);
static_assert(!projectable<row, bad_key>::value && !projectable<row, mutable_key>::value);
static_assert(!projectable<owning_row, owning_key>::value);

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

template<class T>
std::vector<T> random_values(std::size_t n, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::vector<T> values(n);
    for (auto& v : values) {
        const auto bits = rng();
        if constexpr (std::is_floating_point_v<T>)
            v = T(std::int64_t(bits)) / T(1u << 20);
        else
            v = static_cast<T>(bits);
    }
    return values;
}

template<class T>
void exercise_keys(const char* name) {
    for (std::size_t n : {0u, 1u, 7u, 300u, 5000u, 70000u}) {
        const auto input = random_values<T>(n, n * 31 + sizeof(T));
        auto expected = input;
        std::sort(expected.begin(), expected.end());

        auto values = input;
        radixkit::sort(values);
        check(values == expected, name);
        values = input;
        radixkit::stable_sort(values);
        check(values == expected, name);
        values = input;
        radixkit::sort(values, radixkit::sort_order::descending);
        check(std::equal(values.begin(), values.end(), expected.rbegin()), name);
        if constexpr (std::is_integral_v<T>) {
            values = input;
            radixkit::sort(values, radixkit::sort_policy::adaptive);
            check(values == expected, name);
            values = input;
            radixkit::sort(values, radixkit::sort_policy::radix);
            check(values == expected, name);
        }
        if (!n) continue;
        const auto k = n / 3;
        values = input;
        radixkit::nth_element(values, k);
        check(values[k] == expected[k], name);
        values = input;
        radixkit::partial_sort(values, k);
        check(std::equal(values.begin(), values.begin() + k, expected.begin()), name);
        values = input;
        radixkit::top_k(values, k);
        std::sort(values.begin(), values.begin() + k);
        check(std::equal(values.begin(), values.begin() + k, expected.end() - k), name);
    }
}

void exercise_records() {
    std::mt19937 rng(7);
    std::vector<row> input(20000);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = {std::uint32_t(rng() % 5000), i};
    auto expected = input;
    std::stable_sort(expected.begin(), expected.end(),
                     [](const row& a, const row& b) { return a.key < b.key; });
    auto same = [](const row& a, const row& b) { return a.key == b.key && a.payload == b.payload; };

    auto rows = input;
    radixkit::stable_sort_by_key(rows, narrow_key{});
    check(std::equal(rows.begin(), rows.end(), expected.begin(), same), "stable_sort_by_key");
    rows = input;
    radixkit::stable_sort_by_key(rows, signed_key{});
    check(std::equal(rows.begin(), rows.end(), expected.begin(), same), "signed projection");
    rows = input;
    radixkit::stable_sort_by_key(rows, float_key{}, radixkit::sort_order::descending);
    check(std::equal(rows.begin(), rows.end(), expected.begin(), same), "float projection");
    rows = input;
    radixkit::sort_by_key(rows, [](const row& r) { return r.key; });
    check(std::is_sorted(rows.begin(), rows.end(),
                         [](const row& a, const row& b) { return a.key < b.key; }),
          "sort_by_key lambda");
    rows = input;
    radixkit::partial_sort_by_key(rows, 100, narrow_key{});
    for (std::size_t i = 0; i < 100; ++i)
        check(rows[i].key == expected[i].key, "partial_sort_by_key");
    rows = input;
    radixkit::nth_element_by_key(rows, 500, narrow_key{});
    check(rows[500].key == expected[500].key, "nth_element_by_key");
    rows = input;
    radixkit::top_k_by_key(rows, 10, narrow_key{});
    for (std::size_t i = 0; i < 10; ++i)
        check(rows[i].key >= expected[expected.size() - 10].key, "top_k_by_key");

    std::vector<radixkit::key_value64> pairs{{9, 1}, {2, 2}, {7, 3}, {2, 4}};
    radixkit::stable_sort(pairs);
    const std::vector<radixkit::key_value64> sorted{{2, 2}, {2, 4}, {7, 3}, {9, 1}};
    check(pairs == sorted && !(pairs != sorted), "key_value64 equality");
}

void exercise_special_floats() {
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto inf = std::numeric_limits<float>::infinity();
    std::vector<float> values{nan, 1.0f, -0.0f, inf, 0.0f, -inf, -2.5f, nan};
    radixkit::sort(values);
    check(values[0] == -inf && values[1] == -2.5f && std::signbit(values[2]) &&
              !std::signbit(values[3]) && values[4] == 1.0f && values[5] == inf &&
              values[6] != values[6] && values[7] != values[7],
          "float total order");
}
} // namespace

int main() {
    exercise_keys<std::uint32_t>("uint32");
    exercise_keys<std::uint64_t>("uint64");
    exercise_keys<std::int32_t>("int32");
    exercise_keys<std::int64_t>("int64");
    exercise_keys<float>("float");
    exercise_keys<double>("double");
    exercise_records();
    exercise_special_floats();
    if (failures) return 1;
    std::printf("cxx17: all checks passed\n");
    return 0;
}
