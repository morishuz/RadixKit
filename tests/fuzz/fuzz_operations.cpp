// libFuzzer differential target: every operation, key type and order, on plain
// keys and on records with a projection, checked against reference orderings.
// Build with -DRADIXKIT_BUILD_FUZZERS=ON using Clang; run e.g.
//   ./radixkit_fuzz -max_total_time=60 -max_len=65536
#include "../support.hpp"
#include <radixkit/radixkit.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
using radixkit::sort_order;
using namespace radixkit_test;

void require(bool ok) {
    if (!ok) std::abort();
}

template<class T>
struct record {
    T key;
    std::uint32_t id;
};

template<class T>
bool before(T a, T b, sort_order order) {
    return order == sort_order::ascending ? asc_less(a, b) : asc_less(b, a);
}

// Checks one operation's postcondition given the input and the output keys.
template<class T>
void check_keys(unsigned op, sort_order order, std::size_t k, const std::vector<T>& input,
                const std::vector<T>& output) {
    require(same_multiset(input, output));
    auto expected = input;
    std::stable_sort(expected.begin(), expected.end(),
                     [&](T a, T b) { return before(a, b, order); });
    const auto n = input.size();
    switch (op) {
    case 0: // sort
    case 1: // stable_sort: bit-exact for plain keys, since equal keys keep order
        for (std::size_t i = 0; i < n; ++i)
            require(op == 1 ? bits(output[i]) == bits(expected[i])
                            : equivalent(output[i], expected[i]));
        break;
    case 2: // nth_element
        if (k == n) break;
        require(equivalent(output[k], expected[k]));
        for (std::size_t i = 0; i < k; ++i)
            require(!before(output[k], output[i], order));
        for (std::size_t i = k + 1; i < n; ++i)
            require(!before(output[i], output[k], order));
        break;
    case 3: // partial_sort
        for (std::size_t i = 0; i < k; ++i)
            require(equivalent(output[i], expected[i]));
        break;
    default: { // top_k: largest k keys in the prefix
        auto largest = input;
        std::stable_sort(largest.begin(), largest.end(), [](T a, T b) { return asc_less(b, a); });
        auto prefix = std::vector<T>(output.begin(), output.begin() + std::ptrdiff_t(k));
        std::sort(prefix.begin(), prefix.end(), [](T a, T b) { return asc_less(b, a); });
        for (std::size_t i = 0; i < k; ++i)
            require(equivalent(prefix[i], largest[i]));
    }
    }
}

template<class R, class... Key>
void run(unsigned op, sort_order order, std::size_t k, std::vector<R>& v, Key... key) {
    switch (op) {
    case 0:
        if constexpr (sizeof...(Key))
            radixkit::sort_by_key(v, key..., order);
        else
            radixkit::sort(v, order);
        break;
    case 1:
        if constexpr (sizeof...(Key))
            radixkit::stable_sort_by_key(v, key..., order);
        else
            radixkit::stable_sort(v, order);
        break;
    case 2:
        if constexpr (sizeof...(Key))
            radixkit::nth_element_by_key(v, k, key..., order);
        else
            radixkit::nth_element(v, k, order);
        break;
    case 3:
        if constexpr (sizeof...(Key))
            radixkit::partial_sort_by_key(v, k, key..., order);
        else
            radixkit::partial_sort(v, k, order);
        break;
    default:
        if constexpr (sizeof...(Key))
            radixkit::top_k_by_key(v, k, key...);
        else
            radixkit::top_k(v, k);
    }
}

template<class T>
void exercise(unsigned op, sort_order order, unsigned k_fraction, bool records,
              const std::uint8_t* data, std::size_t size) {
    std::vector<T> input(size / sizeof(T));
    if (!input.empty()) std::memcpy(input.data(), data, input.size() * sizeof(T));
    const auto n = input.size();
    const std::size_t k = n * k_fraction / 255;
    if (!records) {
        auto v = input;
        run(op, order, k, v);
        check_keys(op, order, k, input, v);
        return;
    }
    // Records carry their input position: they must be moved, never rebuilt.
    std::vector<record<T>> rows(n);
    for (std::size_t i = 0; i < n; ++i)
        rows[i] = {input[i], std::uint32_t(i)};
    run(op, order, k, rows, [](const record<T>& r) { return r.key; });
    std::vector<T> keys(n);
    std::vector<bool> seen(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto id = rows[i].id;
        require(id < n && !seen[id] && bits(rows[i].key) == bits(input[id]));
        seen[id] = true;
        keys[i] = rows[i].key;
    }
    check_keys(op, order, k, input, keys);
    if (op == 1) // Stable record sorting keeps equal keys in input order.
        for (std::size_t i = 1; i < n; ++i)
            if (equivalent(keys[i - 1], keys[i])) require(rows[i - 1].id < rows[i].id);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 3) return 0;
    const unsigned type = data[0] % 6, op = data[1] % 5, k_fraction = data[2];
    const bool records = data[1] & 0x10;
    const auto order = data[1] & 0x20 ? sort_order::descending : sort_order::ascending;
    data += 3;
    size -= 3;
    switch (type) {
    case 0:
        exercise<std::uint32_t>(op, order, k_fraction, records, data, size);
        break;
    case 1:
        exercise<std::uint64_t>(op, order, k_fraction, records, data, size);
        break;
    case 2:
        exercise<std::int32_t>(op, order, k_fraction, records, data, size);
        break;
    case 3:
        exercise<std::int64_t>(op, order, k_fraction, records, data, size);
        break;
    case 4:
        exercise<float>(op, order, k_fraction, records, data, size);
        break;
    default:
        exercise<double>(op, order, k_fraction, records, data, size);
    }
    return 0;
}
