// RadixKit vs. widely used C++ sort and selection libraries.
//
// Competitors: the standard library, Boost.Sort (pdqsort, spreadsort,
// flat_stable_sort, spinsort), Intel x86-simd-sort, Google Highway vqsort,
// miniselect, and ska_sort (the radix sort vendored by DuckDB).
//
// Output (CSV on stdout): task,type,dist,n,method,ns_per_element
// Each value is the median over repetitions. Small inputs are timed in batches
// of distinct copies so that timer overhead does not dominate.
#include <radixkit/radixkit.hpp>

#include <boost/sort/sort.hpp>
#include <hwy/contrib/sort/vqsort.h>
#include <miniselect/floyd_rivest_select.h>
#include <miniselect/pdqselect.h>
#include <ska_sort.hpp>
#include <x86simdsort-static-incl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

using radixkit::key_value32;
using radixkit::key_value64;

template <class T> auto key_of(const T& r) {
    if constexpr (std::is_arithmetic_v<T>) return r;
    else return r.key;
}
template <class T> using key_type = decltype(key_of(T{}));
template <class T> constexpr bool is_record = !std::is_arithmetic_v<T>;

struct key_less {
    template <class T> bool operator()(const T& a, const T& b) const { return key_of(a) < key_of(b); }
};
struct key_greater {
    template <class T> bool operator()(const T& a, const T& b) const { return key_of(b) < key_of(a); }
};
struct key_shift {  // Boost spreadsort right-shift functor for integer-keyed records
    template <class T> auto operator()(const T& r, unsigned offset) const { return key_of(r) >> offset; }
};

// ---------------------------------------------------------------- inputs

static const char* const dist_names[] = {"uniform", "few256", "zipf", "sorted", "nearly"};
constexpr int n_dists = 5;

template <class K> K make_key(int d, std::size_t i, std::mt19937_64& rng, const std::vector<std::uint64_t>& alphabet) {
    std::uint64_t r = rng();
    double u = std::ldexp(double(r >> 11), -53);
    double z = std::floor(1.0 / (u + 1e-7));  // heavy-tailed, many duplicates of small values
    if constexpr (std::is_floating_point_v<K>) {
        switch (d) {
        case 0: return K(u * 2 - 1);
        case 1: return K(double(alphabet[r & 255] >> 11) * 1e-6);
        case 2: return K(z);
        default: return K(i);
        }
    } else {
        switch (d) {
        case 0: return K(r);
        case 1: return K(alphabet[r & 255]);
        case 2: return K(std::uint64_t(z));
        default: return K(i);
        }
    }
}

template <class T> std::vector<T> make_input(int d, std::size_t n, std::uint64_t seed) {
    using K = key_type<T>;
    std::mt19937_64 rng(seed);
    std::vector<std::uint64_t> alphabet(256);
    for (auto& a : alphabet) a = rng();
    std::vector<T> v(n);
    for (std::size_t i = 0; i < n; ++i) {
        K k = make_key<K>(d, i, rng, alphabet);
        if constexpr (is_record<T>) v[i] = T{k, i};
        else v[i] = k;
    }
    if (d == 4)  // nearly sorted: 1% of positions swapped at random
        for (std::size_t s = 0; s < n / 100 + 1; ++s) std::swap(v[rng() % n], v[rng() % n]);
    return v;
}

// ---------------------------------------------------------------- timing

static int reps_for(std::size_t n) { return n <= 10000 ? 201 : n <= 1000000 ? 31 : 7; }
static std::size_t batch_for(std::size_t n) { return std::max<std::size_t>(1, 65536 / n); }

// Runs f on `batch` fresh copies of `in` per repetition and returns the median
// nanoseconds per element. `check` validates the first result.
template <class T, class F, class C>
double time_it(const std::vector<T>& in, F f, C check) {
    const std::size_t n = in.size(), batch = batch_for(n);
    const int reps = reps_for(n);
    std::vector<T> buf(n * batch);
    std::vector<double> t;
    for (int r = -1; r < reps; ++r) {
        for (std::size_t b = 0; b < batch; ++b) std::memcpy(buf.data() + b * n, in.data(), n * sizeof(T));
        auto s = std::chrono::steady_clock::now();
        for (std::size_t b = 0; b < batch; ++b) f(buf.data() + b * n, n);
        auto e = std::chrono::steady_clock::now();
        if (r < 0) {
            if (!check(buf.data(), n)) return -1;
        } else {
            t.push_back(std::chrono::duration<double, std::nano>(e - s).count() / double(batch * n));
        }
    }
    std::nth_element(t.begin(), t.begin() + t.size() / 2, t.end());
    return t[t.size() / 2];
}

static std::string g_only;
static bool want(const char* m) {
    return g_only.empty() || ("," + g_only + ",").find("," + std::string(m) + ",") != std::string::npos;
}
static void report(const char* task, const char* type, const char* dist, std::size_t n, const char* m, double ns) {
    if (ns < 0) std::printf("%s,%s,%s,%zu,%s,FAIL\n", task, type, dist, n, m);
    else std::printf("%s,%s,%s,%zu,%s,%.3f\n", task, type, dist, n, m, ns);
    std::fflush(stdout);
}

// ---------------------------------------------------------------- sort

template <class T> void run_sort(const char* type, std::size_t n, int d) {
    auto in = make_input<T>(d, n, 1000 + d);
    auto expect = in;
    std::stable_sort(expect.begin(), expect.end(), key_less{});
    const char* dist = dist_names[d];
    auto same_keys = [&](T* p, std::size_t m) {
        for (std::size_t i = 0; i < m; ++i)
            if (key_of(p[i]) != key_of(expect[i])) return false;
        return true;
    };
    auto same_records = [&](T* p, std::size_t m) {
        return std::memcmp(p, expect.data(), m * sizeof(T)) == 0;
    };
    std::vector<key_type<T>> key_of_value;  // payloads are unique ids
    if constexpr (is_record<T>) {
        key_of_value.resize(n);
        for (const auto& r : in) key_of_value[r.value] = r.key;
    }
    auto sorted_permutation = [&](T* p, std::size_t m) {
        if (!same_keys(p, m)) return false;
        if constexpr (is_record<T>) {
            std::vector<bool> seen(m);
            for (std::size_t i = 0; i < m; ++i) {
                auto v = p[i].value;
                if (v >= m || seen[v] || key_of_value[v] != p[i].key) return false;
                seen[v] = true;
            }
        }
        return true;
    };
    auto go = [&](const char* m, auto f, auto check) {
        if (want(m)) report("sort", type, dist, n, m, time_it(in, f, check));
    };

    // Unstable sorts.
    go("std::sort", [](T* p, std::size_t m) { std::sort(p, p + m, key_less{}); }, sorted_permutation);
    if constexpr (is_record<T>)
        go("pdqsort", [](T* p, std::size_t m) { boost::sort::pdqsort(p, p + m, key_less{}); }, sorted_permutation);
    else
        go("pdqsort", [](T* p, std::size_t m) { boost::sort::pdqsort_branchless(p, p + m); }, sorted_permutation);
    if constexpr (is_record<T>)
        go("spreadsort", [](T* p, std::size_t m) { boost::sort::spreadsort::integer_sort(p, p + m, key_shift{}, key_less{}); }, sorted_permutation);
    else if constexpr (std::is_floating_point_v<T>)
        go("spreadsort", [](T* p, std::size_t m) { boost::sort::spreadsort::float_sort(p, p + m); }, sorted_permutation);
    else
        go("spreadsort", [](T* p, std::size_t m) { boost::sort::spreadsort::integer_sort(p, p + m); }, sorted_permutation);
    go("ska_sort", [](T* p, std::size_t m) { ska_sort(p, p + m, [](const T& r) { return key_of(r); }); }, sorted_permutation);
    if constexpr (!is_record<T>) {
        go("x86-simd-sort", [](T* p, std::size_t m) { x86simdsortStatic::qsort(p, m, false); }, sorted_permutation);
        go("vqsort", [](T* p, std::size_t m) { hwy::VQSort(p, m, hwy::SortAscending()); }, sorted_permutation);
    }
    go("radixkit", [](T* p, std::size_t m) { radixkit::sort(std::span<T>(p, m)); }, sorted_permutation);

    // Stable sorts (records only: stability is meaningless for plain keys).
    if constexpr (is_record<T>) {
        auto gs = [&](const char* m, auto f) {
            if (want(m)) report("stable_sort", type, dist, n, m, time_it(in, f, same_records));
        };
        gs("std::stable_sort", [](T* p, std::size_t m) { std::stable_sort(p, p + m, key_less{}); });
        gs("flat_stable_sort", [](T* p, std::size_t m) { boost::sort::flat_stable_sort(p, p + m, key_less{}); });
        gs("spinsort", [](T* p, std::size_t m) { boost::sort::spinsort(p, p + m, key_less{}); });
        gs("radixkit", [](T* p, std::size_t m) { radixkit::stable_sort(std::span<T>(p, m)); });
    }
}

// ---------------------------------------------------------------- selection

template <class T> void run_select(const char* type, std::size_t n, int d) {
    auto in = make_input<T>(d, n, 2000 + d);
    auto sorted = in;
    std::sort(sorted.begin(), sorted.end(), key_less{});
    const char* dist = dist_names[d];
    const std::size_t mid = n / 2, k = std::min<std::size_t>(100, n);

    auto nth_ok = [&](T* p, std::size_t m) {
        if (key_of(p[mid]) != key_of(sorted[mid])) return false;
        for (std::size_t i = 0; i < mid; ++i) if (key_of(sorted[mid]) < key_of(p[i])) return false;
        for (std::size_t i = mid + 1; i < m; ++i) if (key_of(p[i]) < key_of(sorted[mid])) return false;
        return true;
    };
    auto partial_ok = [&](T* p, std::size_t) {
        for (std::size_t i = 0; i < k; ++i) if (key_of(p[i]) != key_of(sorted[i])) return false;
        return true;
    };
    auto gn = [&](const char* m, auto f) {
        if (want(m)) report("nth_element", type, dist, n, m, time_it(in, f, nth_ok));
    };
    auto gp = [&](const char* m, auto f) {
        if (want(m)) report("partial_sort", type, dist, n, m, time_it(in, f, partial_ok));
    };

    gn("std::nth_element", [&](T* p, std::size_t m) { std::nth_element(p, p + mid, p + m, key_less{}); });
    gn("pdqselect", [&](T* p, std::size_t m) { miniselect::pdqselect_branchless(p, p + mid, p + m, key_less{}); });
    gn("floyd_rivest", [&](T* p, std::size_t m) { miniselect::floyd_rivest_select(p, p + mid, p + m, key_less{}); });
    if constexpr (!is_record<T>) {
        gn("x86-simd-sort", [&](T* p, std::size_t m) { x86simdsortStatic::qselect(p, mid, m, false); });
        gn("vqsort", [&](T* p, std::size_t m) { hwy::VQSelect(p, m, mid, hwy::SortAscending()); });
    }
    gn("radixkit", [&](T* p, std::size_t m) { radixkit::nth_element(std::span<T>(p, m), mid); });

    gp("std::partial_sort", [&](T* p, std::size_t m) { std::partial_sort(p, p + k, p + m, key_less{}); });
    gp("pdqpartial_sort", [&](T* p, std::size_t m) { miniselect::pdqpartial_sort_branchless(p, p + k, p + m, key_less{}); });
    gp("floyd_rivest", [&](T* p, std::size_t m) { miniselect::floyd_rivest_partial_sort(p, p + k, p + m, key_less{}); });
    if constexpr (!is_record<T>) {
        gp("x86-simd-sort", [&](T* p, std::size_t m) { x86simdsortStatic::partial_qsort(p, k, m, false); });
        gp("vqsort", [&](T* p, std::size_t m) { hwy::VQPartialSort(p, m, k, hwy::SortAscending()); });
    }
    gp("radixkit", [&](T* p, std::size_t m) { radixkit::partial_sort(std::span<T>(p, m), k); });
}

// ---------------------------------------------------------------- main

static std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> out;
    for (std::size_t p = 0; p <= s.size();) {
        auto q = s.find(',', p);
        if (q == std::string::npos) q = s.size();
        if (q > p) out.push_back(s.substr(p, q - p));
        p = q + 1;
    }
    return out;
}
static bool has(const std::string& list, const std::string& x) {
    return list == "all" || ("," + list + ",").find("," + x + ",") != std::string::npos;
}

int main(int argc, char** argv) {
    // usage: bench <tasks: sort,select> <types> <sizes> <dists> [methods]
    std::string tasks = argc > 1 ? argv[1] : "sort,select";
    std::string types = argc > 2 ? argv[2] : "u32,u64,f32,f64,kv32,kv64";
    std::string sizes = argc > 3 ? argv[3] : "1000,100000,10000000";
    std::string dists = argc > 4 ? argv[4] : "all";
    g_only = argc > 5 ? argv[5] : "";
    std::printf("task,type,dist,n,method,ns_per_element\n");
    for (auto& ns : split(sizes)) {
        std::size_t n = std::stoull(ns);
        for (int d = 0; d < n_dists; ++d) {
            if (!has(dists, dist_names[d])) continue;
            auto both = [&](auto tag, const char* name) {
                using T = typename decltype(tag)::type;
                if (!has(types, name)) return;
                if (has(tasks, "sort")) run_sort<T>(name, n, d);
                if (has(tasks, "select")) run_select<T>(name, n, d);
            };
            both(std::type_identity<std::uint32_t>{}, "u32");
            both(std::type_identity<std::uint64_t>{}, "u64");
            both(std::type_identity<float>{}, "f32");
            both(std::type_identity<double>{}, "f64");
            both(std::type_identity<key_value32>{}, "kv32");
            both(std::type_identity<key_value64>{}, "kv64");
        }
    }
}
