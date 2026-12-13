# API reference

```cpp
#include <radixkit/radixkit.hpp>   // or the single header "radixkit.hpp"
```

Everything is in namespace `radixkit`. Requires C++17; C++20 is not needed.

## Functions

| Function | Result |
|---|---|
| `sort(r, [order])` | `r` sorted |
| `stable_sort(r, [order])` | `r` sorted; equal keys keep their input order |
| `nth_element(r, n, [order])` | `r[n]` holds the element of rank `n`; smaller keys before it, larger after |
| `partial_sort(r, k, [order])` | The `k` smallest elements, sorted, in `r[0..k)`; the rest unordered |
| `top_k(r, k)` | The `k` largest elements in `r[0..k)`; both parts unordered |

Each has a `_by_key` form that takes a key extractor before the optional order:

```cpp
radixkit::sort_by_key(r, key, [order]);
radixkit::partial_sort_by_key(r, k, key, [order]);
```

- `r` is any mutable contiguous range: `std::vector`, `std::array`, a C array or (in C++20) `std::span`.
- `order` is `sort_order::ascending` (default) or `sort_order::descending`.
  `top_k` always selects the largest keys.
- Results are written in place.

## Key types

Supported keys are exactly `uint32_t`, `uint64_t`, `int32_t`, `int64_t`, `float`
and `double`. Other types (`long long`, `char`, `long double`, ...) are rejected
at compile time; convert them in an extractor.

Floating-point keys sort in numeric order, with two additions:

- `-0.0` comes before `+0.0`.
- Every NaN comes after `+infinity` (before everything in descending order).

Original bits, including NaN payloads, are preserved.

## Records

`key_value32` and `key_value64` hold a `uint32_t` or `uint64_t` `.key` and a
`uint64_t` `.value`, and work with every function directly:

```cpp
std::vector<radixkit::key_value32> rows{{9, 100}, {2, 200}};
radixkit::sort(rows);
```

For your own types, use `_by_key`:

```cpp
struct row { std::uint32_t key; std::uint64_t id; float weight; };
radixkit::sort_by_key(rows, [](const row& r) { return r.key; });
```

Records must be trivially copyable and trivially default-constructible. The
extractor must return a supported key type, and must be deterministic, free of
side effects and non-throwing.

## Guarantees

- **Stability:** only `stable_sort` and `stable_sort_by_key` are stable.
- **Memory:** `sort` and `stable_sort` use up to O(n) temporary heap memory,
  `partial_sort` uses O(k), and `nth_element` and `top_k` allocate nothing.
  The sort kernels also use up to about 84 KiB of stack for histograms.
- **Errors:** a rank or count greater than `size()` throws `std::out_of_range`
  before anything is modified. Allocation failure throws `std::bad_alloc`; every
  element is still present, but the input may be partly reordered.
- **Edge cases:** empty inputs, `n == size()`, `k == 0` and `k == size()` are valid.
- **Threads:** no internal threads and no shared state, so separate ranges can
  be sorted concurrently.

## Sort policy

Plain integer arrays also accept a `sort_policy` instead of an order:

```cpp
radixkit::sort(values, radixkit::sort_policy::adaptive);
```

Without a policy, RadixKit picks a strategy itself, which suits most data.
`sort_policy::adaptive` adds checks for sorted runs, dominant keys and unused
bits: much faster on such data, slightly slower on random data.
`sort_policy::radix` skips the shortcuts and always runs the radix kernel.

## SIMD kernels

On x86-64, plain keys are sorted with a vectorized quicksort when the CPU has
AVX-512 (32- and 64-bit keys) or AVX2 (32-bit keys). The kernel is chosen at run
time, so no `-march` flag is needed and the same binary runs on older CPUs.
Records, `sort_policy::radix` and other CPUs use radix sorting. Define
`RADIXKIT_DISABLE_SIMD` before including RadixKit to use only the radix kernels.

## Version

`RADIXKIT_VERSION_MAJOR`, `RADIXKIT_VERSION_MINOR` and `RADIXKIT_VERSION_PATCH`
are defined in `<radixkit/types.hpp>`.
