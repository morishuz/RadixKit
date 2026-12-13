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

- **Fast.** Radix kernels instead of comparisons, with shortcuts for sorted
  and duplicate-heavy data. 1.7–3x faster than pdqsort and ska_sort on 32-bit
  keys, floats and records (see [Performance](#performance)).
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

Sorting 1 million uniformly random elements, single-threaded, on x86-64
(Intel Sapphire Rapids, GCC 13, `-O3 -march=native`). Nanoseconds per element,
lower is better.

| Data | `std::sort` | pdqsort | ska_sort | vqsort¹ | **RadixKit** |
|---|---:|---:|---:|---:|---:|
| 32-bit keys | 55.3 | 24.7 | 19.3 | **3.5** | 4.5 |
| 64-bit keys | 56.5 | 21.7 | 15.5 | **5.6** | 7.2 |
| `float` keys | 98.2 | 65.6 | 18.1 | **3.9** | 5.0 |
| 32-bit key + 64-bit payload | 57.1 | 56.9 | 18.1 | – | **10.5** |
| 64-bit key + 64-bit payload | 56.4 | 57.5 | 17.8 | – | **15.0** |

¹ Google Highway's SIMD quicksort; it sorts plain keys only.

On x86-64 with AVX2 or AVX-512, plain keys use an in-place vectorized quicksort
chosen at run time (no compiler flags needed), within about 1.25–1.6x of vqsort.
Records, and plain keys on other CPUs, use radix sorting with O(n) temporary
memory. Already sorted or reversed input takes under 2 ns per element, far less
than the SIMD sorts. Results, Apple M1 numbers and how to reproduce them are in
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
FetchContent_Declare(radixkit GIT_REPOSITORY https://github.com/morishuz/RadixKit.git GIT_TAG v0.2.0)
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
