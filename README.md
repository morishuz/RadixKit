<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/radixkit-banner-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="assets/radixkit-banner-light.svg">
  <img alt="RadixKit: radix sorting and selection for C++17" src="assets/radixkit-banner-light.svg">
</picture>

**Fast radix sorting and selection for C++17.** A drop-in, header-only
alternative to `std::sort`, `std::stable_sort`, `std::nth_element` and
`std::partial_sort` for numeric keys and key/value records.

```cpp
#include <radixkit/radixkit.hpp>

std::vector<std::uint32_t> ids = load_ids();
radixkit::sort(ids);                       // same result as std::sort, several times faster

std::vector<double> scores = load_scores();
radixkit::top_k(scores, 100);              // the 100 largest scores, in the first 100 slots
```

## Why RadixKit

- **Fast.** Radix kernels for records and SIMD quicksort for plain keys, with
  shortcuts for sorted and duplicate-heavy data. 5–14x faster than `std::sort`
  on plain keys and 2–3x faster than Boost.Sort on records
  (see [Performance](#performance)).
- **Familiar API.** Same names and semantics as the standard algorithms. Works on
  `std::vector`, `std::array`, C arrays and `std::span`.
- **Sorts and selects.** Full sort, stable sort, `nth_element`, `partial_sort`
  and `top_k`, ascending or descending.
- **Every common key type.** `uint32_t`, `uint64_t`, `int32_t`, `int64_t`,
  `float` and `double`, with a well-defined order for `-0.0` and NaN.
- **Records, not just keys.** Sort structs by any key field with `_by_key`, and
  payloads travel with their keys.
- **Zero dependencies.** Header-only, standard library only, MIT licensed.
- **Thoroughly tested.** Differential tests against the standard library,
  stress tests, sanitizers and fuzzing on GCC, Clang and MSVC.

## Usage

```cpp
// Sort structs by a key field, keeping equal keys in input order.
struct order { std::uint64_t timestamp; std::uint32_t user; double amount; };
std::vector<order> orders = load_orders();
radixkit::stable_sort_by_key(orders, [](const order& o) { return o.timestamp; });

// Descending order.
radixkit::sort(scores, radixkit::sort_order::descending);

// Selection without a full sort.
radixkit::nth_element(ids, ids.size() / 2);   // median in ids[size/2]
radixkit::partial_sort(ids, 10);              // 10 smallest, sorted, at the front
```

| Function | Result |
|---|---|
| `sort` | Sorted, ascending by default |
| `stable_sort` | Sorted; equal keys keep their input order |
| `nth_element` | Element at rank `n` in place, partitioned around it |
| `partial_sort` | Smallest `k` elements sorted at the front |
| `top_k` | Largest `k` elements at the front, unordered |

Each has a `_by_key` form for custom records. See the [API reference](docs/API.md).

## Performance

Single-threaded, 10 million uniform random elements, on x86-64 (Intel Sapphire
Rapids, GCC 13, `-O3 -march=native`). Nanoseconds per element, lower is better.
"Fastest alternative" is the fastest of `std::`, Boost.Sort (pdqsort,
spreadsort, flat_stable_sort, spinsort), Intel x86-simd-sort, Google Highway
vqsort and miniselect.

| Task | `std::` | Fastest alternative | **RadixKit** | RadixKit vs. fastest |
|---|---:|---|---:|---|
| Sort 32-bit keys | 85.6 | 4.40 (vqsort) | 5.29 | 1.2x slower |
| Sort 64-bit keys | 87.0 | 9.29 (x86-simd-sort) | 11.4 | 1.2x slower |
| Sort `double` | 97.7 | 8.01 (x86-simd-sort) | 10.2 | 1.3x slower |
| Sort records, 32-bit key | 94.2 | 69.2 (spreadsort) | 28.0 | **2.5x faster** |
| Sort records, 64-bit key | 94.1 | 91.8 (pdqsort) | 31.3 | **2.9x faster** |
| Stable sort records, 64-bit key | 136.3 | 122.6 (spinsort) | 47.2 | **2.6x faster** |
| Median (`nth_element`), 32-bit keys | 7.19 | 0.34 (vqsort) | 0.47 | 1.4x slower |
| Median (`nth_element`), records | 13.3 | 6.14 (pdqselect) | 3.88 | **1.6x faster** |
| Smallest 100, sorted, 32-bit keys | 0.42 | 0.31 (x86-simd-sort) | 0.18 | **1.7x faster** |

RadixKit is fastest at sorting records, with or without stability (from
1,000 random records up, and on every distribution but already sorted input
from 100K), on nearly sorted input of every type, and at selecting from large
record arrays. On plain integer and float keys it uses an in-place vectorized
quicksort and quickselect (AVX2 or AVX-512, chosen at run time) that is within
1.05–1.3x of the dedicated SIMD sorts on random integers and `float` (1.3–1.5x
on `double`) and within 1.2–1.4x for `nth_element`; those libraries handle
plain keys only. Every size, distribution and library is in
[docs/PERFORMANCE.md](docs/PERFORMANCE.md).

## Install

RadixKit is header-only with no dependencies and needs a C++17 compiler.
Download [`radixkit.hpp`](https://github.com/morishuz/RadixKit/releases/latest/download/radixkit.hpp)
from the [latest release](https://github.com/morishuz/RadixKit/releases/latest),
add it to your project and include it:

```cpp
#include "radixkit.hpp"
```

**Optional: CMake.** Fetch a release and link the `radixkit::radixkit` target:

```cmake
include(FetchContent)
FetchContent_Declare(radixkit GIT_REPOSITORY https://github.com/morishuz/RadixKit.git GIT_TAG v0.3.0)
FetchContent_MakeAvailable(radixkit)
target_link_libraries(your_target PRIVATE radixkit::radixkit)
```

## Documentation

- [API reference](docs/API.md): every function, key type and guarantee
- [Performance](docs/PERFORMANCE.md): full results and how to reproduce them
- [Design](docs/DESIGN.md): how the library works inside
- [Contributing](CONTRIBUTING.md): building, testing and releasing

## License

[MIT](LICENSE). The optional benchmarks include ska_sort under its
[own license](THIRD_PARTY_NOTICES.md).
