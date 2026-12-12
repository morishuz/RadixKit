// Cross-library sort benchmark for the RadixKit performance audit.
#include <radixkit/radixkit.hpp>
#include <pdqsort.h>
#include <ska_sort.hpp>
#include <x86simdsort-static-incl.h>
#include <hwy/contrib/sort/vqsort.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

using radixkit::key_value32;
using radixkit::key_value64;

template<class T> auto key_of(const T& r) {
    if constexpr (std::is_arithmetic_v<T>) return r; else return r.key;
}
template<class T> using key_t_ = decltype(key_of(T{}));

static const char* dists[] = {"uniform", "range16", "few256", "zipf", "sorted", "reverse",
                              "nearly", "sparse8", "normal", "low32"};

template<class K> K make_key(int d, std::size_t i, std::size_t n, std::mt19937_64& rng,
                             const std::vector<std::uint64_t>& alphabet,
                             std::normal_distribution<double>& nd) {
    std::uint64_t r = rng();
    if constexpr (std::is_floating_point_v<K>) {
        switch (d) {
        case 0: return K(std::ldexp(double(r >> 11), -53) * 2 - 1);  // [-1,1)
        case 1: return K(int(r & 65535));
        case 2: return K(double(alphabet[r & 255]) / 1e9);
        case 3: return K(std::floor(1.0 / (std::ldexp(double(r >> 11), -53) + 1e-6)));
        case 4: return K(i);
        case 5: return K(n - i);
        case 6: return K(i);
        case 7: return K(double(r & 255) * 1e6);
        case 8: return K(nd(rng) * 1000);
        default: return K(double(std::uint32_t(r)));
        }
    } else {
        using U = std::make_unsigned_t<K>;
        U v = U(r);
        switch (d) {
        case 0: break;
        case 1: v &= 65535; break;
        case 2: v = U(alphabet[r & 255]); break;
        case 3: v = U(std::floor(1.0 / (std::ldexp(double(r >> 11), -53) + 1e-6))); break;
        case 4: v = U(i); break;
        case 5: v = U(n - i); break;
        case 6: v = U(i); break;
        case 7: { U s = 0; for (unsigned b = 0; b < 8; ++b) s |= U((r >> b) & 1) << (b * sizeof(U)); v = s; break; }
        case 8: v = U(std::int64_t(nd(rng) * 1000)); break;
        default: v = U(std::uint32_t(r)); break;
        }
        return K(v);
    }
}

template<class T> std::vector<T> make_input(int d, std::size_t n, std::uint64_t seed) {
    using K = key_t_<T>;
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> nd;
    std::vector<std::uint64_t> alphabet(256);
    for (auto& a : alphabet) a = rng();
    std::vector<T> v(n);
    for (std::size_t i = 0; i < n; ++i) {
        K k = make_key<K>(d, i, n, rng, alphabet, nd);
        if constexpr (std::is_arithmetic_v<T>) v[i] = k; else v[i] = T{k, i};
    }
    if (d == 6 && n) for (std::size_t i = 0; i < n / 100 + 1; ++i) {
        auto a = rng() % n, b = rng() % n;
        std::swap(v[a], v[b]);
    }
    return v;
}

template<class T> bool less_(const T& a, const T& b) {
    using K = key_t_<T>;
    auto ka = key_of(a), kb = key_of(b);
    if constexpr (std::is_floating_point_v<K>) return std::isnan(kb) ? !std::isnan(ka) : ka < kb;
    else return ka < kb;
}

struct method { const char* name; };

template<class T, class F> double time_it(const std::vector<T>& in, F f, int reps,
                                          const std::vector<T>* expect, bool stable_check) {
    std::vector<T> w(in.size());
    std::vector<double> t;
    for (int r = -1; r < reps; ++r) {
        std::memcpy(w.data(), in.data(), in.size() * sizeof(T));
        auto s = std::chrono::steady_clock::now();
        f(w);
        auto e = std::chrono::steady_clock::now();
        if (r >= 0) t.push_back(std::chrono::duration<double, std::nano>(e - s).count());
        if (r == -1 && expect) {
            bool ok = std::equal(w.begin(), w.end(), expect->begin(), [&](const T& a, const T& b) {
                if (stable_check) return std::memcmp(&a, &b, sizeof(T)) == 0;
                auto ka = key_of(a), kb = key_of(b);
                return std::memcmp(&ka, &kb, sizeof ka) == 0 || (!less_(a, b) && !less_(b, a));
            });
            if (!ok) return -1;
        }
    }
    std::sort(t.begin(), t.end());
    return t[0];
}

template<class T> void run(const char* tname, std::size_t n, int d, const std::string& only) {
    auto in = make_input<T>(d, n, 12345 + d);
    auto expect = in;
    std::stable_sort(expect.begin(), expect.end(), less_<T>);
    int reps = n <= 10000 ? 51 : n <= 1000000 ? 11 : 5;
    using K = key_t_<T>;
    auto report = [&](const char* m, double ns) {
        if (ns < 0) std::printf("%s,%s,%zu,%s,FAIL\n", tname, dists[d], n, m);
        else std::printf("%s,%s,%zu,%s,%.3f\n", tname, dists[d], n, m, ns / n);
        std::fflush(stdout);
    };
    auto want = [&](const char* m) { return only.empty() || only.find(m) != std::string::npos; };
    if (want("std_sort")) report("std_sort", time_it(in, [](auto& w) { std::sort(w.begin(), w.end(), less_<T>); }, reps, &expect, false));
    if (want("std_stable")) report("std_stable", time_it(in, [](auto& w) { std::stable_sort(w.begin(), w.end(), less_<T>); }, reps, &expect, true));
    if (want("pdqsort")) {
        if constexpr (std::is_arithmetic_v<T> && !std::is_floating_point_v<T>)
            report("pdqsort", time_it(in, [](auto& w) { pdqsort_branchless(w.begin(), w.end()); }, reps, &expect, false));
        else
            report("pdqsort", time_it(in, [](auto& w) { pdqsort(w.begin(), w.end(), less_<T>); }, reps, &expect, false));
    }
    if (want("ska_sort")) {
        if constexpr (!std::is_floating_point_v<K> || true)
            report("ska_sort", time_it(in, [](auto& w) { ska_sort(w.begin(), w.end(), [](const T& r) { return key_of(r); }); }, reps, &expect, false));
    }
    if (want("ska_copy")) {
        report("ska_copy", time_it(in, [](auto& w) {
            std::vector<T> buf(w.size());
            if (ska_sort_copy(w.begin(), w.end(), buf.begin(), [](const T& r) { return key_of(r); }))
                std::copy(buf.begin(), buf.end(), w.begin());
        }, reps, &expect, true));
    }
    if constexpr (std::is_arithmetic_v<T>) {
        if (want("x86simd")) report("x86simd", time_it(in, [](auto& w) { x86simdsortStatic::qsort(w.data(), w.size(), true); }, reps, &expect, false));
        if (want("vqsort")) report("vqsort", time_it(in, [](auto& w) { hwy::VQSort(w.data(), w.size(), hwy::SortAscending()); }, reps, &expect, false));
    }
    if (want("radixkit")) report("radixkit", time_it(in, [](auto& w) { radixkit::sort(w); }, reps, &expect, false));
    if (want("rk_stable")) report("rk_stable", time_it(in, [](auto& w) { radixkit::stable_sort(w); }, reps, &expect, true));
    if constexpr (std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>)
        if (want("rk_adaptive")) report("rk_adaptive", time_it(in, [](auto& w) { radixkit::sort(std::span<T>(w), radixkit::sort_policy::adaptive); }, reps, &expect, false));
}

int main(int argc, char** argv) {
    // usage: bench types sizes dists [methods]
    std::string types = argc > 1 ? argv[1] : "u32,u64,i32,i64,f32,f64,kv32,kv64";
    std::string sizes = argc > 2 ? argv[2] : "1000,100000,1000000,10000000";
    std::string ds = argc > 3 ? argv[3] : "all";
    std::string only = argc > 4 ? argv[4] : "";
    std::vector<std::size_t> ns;
    for (std::size_t p = 0; p < sizes.size();) {
        auto q = sizes.find(',', p); if (q == std::string::npos) q = sizes.size();
        ns.push_back(std::stoull(sizes.substr(p, q - p))); p = q + 1;
    }
    auto has = [](const std::string& list, const std::string& x) {
        return list == "all" || ("," + list + ",").find("," + x + ",") != std::string::npos;
    };
    for (auto n : ns) for (int d = 0; d < 10; ++d) {
        if (!has(ds, dists[d])) continue;
        if (has(types, "u32")) run<std::uint32_t>("u32", n, d, only);
        if (has(types, "u64")) run<std::uint64_t>("u64", n, d, only);
        if (has(types, "i32")) run<std::int32_t>("i32", n, d, only);
        if (has(types, "i64")) run<std::int64_t>("i64", n, d, only);
        if (has(types, "f32")) run<float>("f32", n, d, only);
        if (has(types, "f64")) run<double>("f64", n, d, only);
        if (has(types, "kv32")) run<key_value32>("kv32", n, d, only);
        if (has(types, "kv64")) run<key_value64>("kv64", n, d, only);
    }
}
