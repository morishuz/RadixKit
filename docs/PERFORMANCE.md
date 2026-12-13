# Performance

Single-threaded, synthetic benchmarks. Lower is better. Measure your own workload
before relying on them.

## x86-64

Intel Xeon (Sapphire Rapids, AVX-512) at 2.3 GHz, cloud VM, GCC 13.3,
`-O3 -march=native`. **Nanoseconds per element, median of repeated runs.** The
fastest result in each row is in bold; "–" means the library cannot do it (the
SIMD sorts handle plain keys only).

RadixKit is compared with the libraries C++ developers actually use:

- **The standard library** (libstdc++): `std::sort`, `std::stable_sort`,
  `std::nth_element`, `std::partial_sort`.
- **[Boost.Sort](https://github.com/boostorg/sort)**: `pdqsort` (the basis of
  Rust's and Go's unstable sorts), `spreadsort` (a radix/comparison hybrid),
  and the stable `flat_stable_sort` and `spinsort`.
- **[x86-simd-sort](https://github.com/numpy/x86-simd-sort)** (Intel; used by
  NumPy, OpenJDK and PyTorch) and **vqsort** from
  [Google Highway](https://github.com/google/highway): AVX-512/AVX2 quicksorts
  and selection for plain keys.
- **[miniselect](https://github.com/danlark1/miniselect)** (used by
  ClickHouse): `pdqselect`, `pdqpartial_sort` and Floyd-Rivest selection.
- **[ska_sort](https://github.com/skarupke/ska_sort)**, an in-place radix sort
  vendored by DuckDB, appears in the detailed sort tables only.

Records are 16 bytes: a 32- or 64-bit key and a 64-bit payload.

### Summary: 10 million uniform random elements

| Task | `std::` | Fastest alternative | **RadixKit** | RadixKit vs. fastest |
|---|---:|---|---:|---|
| Sort 32-bit keys | 67.2 | 4.16 (vqsort) | 5.42 | 1.3x slower |
| Sort 64-bit keys | 68.8 | 9.56 (vqsort) | 11.6 | 1.2x slower |
| Sort `double` | 75.8 | 9.13 (x86-simd-sort) | 14.7 | 1.6x slower |
| Sort records, 32-bit key | 71.5 | 53.2 (spreadsort) | 24.6 | **2.2x faster** |
| Sort records, 64-bit key | 73.2 | 70.2 (spreadsort) | 24.9 | **2.8x faster** |
| Stable sort records, 64-bit key | 106.8 | 97.5 (spinsort) | 43.2 | **2.3x faster** |
| Median (`nth_element`), 32-bit keys | 5.80 | 0.50 (vqsort) | 3.63 | 7.3x slower |
| Median (`nth_element`), records | 11.1 | 4.82 (pdqselect) | 8.50 | 1.8x slower |
| Smallest 100, sorted, 32-bit keys | 0.80 | 0.44 (x86-simd-sort) | 0.67 | 1.5x slower |

"Fastest alternative" is the fastest of every library above except ska_sort.

### Where RadixKit is not the fastest

- **Sorting plain keys:** the SIMD sorts (vqsort, x86-simd-sort) are about
  1.2–1.4x faster on integers and `float`, and about 1.6x faster on `double`.
  RadixKit's own SIMD quicksort is 2–12x faster than pdqsort and `std::sort`.
- **Selection on plain keys:** x86-simd-sort and vqsort are 3–7x faster for
  `nth_element` on random keys, and RadixKit's `nth_element` is very slow on
  sorted, nearly sorted or heavily duplicated input (7–10 ns per element against
  under 1 ns for the best). `partial_sort` on `float` and `double` is 5–16x
  slower than the best.
- **`nth_element` on records:** pdqselect is about 2x faster.
- **Small record sorts:** at 1,000 records with 64-bit keys, pdqsort and
  spinsort are 2–2.5x faster.
- **Nearly sorted or heavily duplicated records:** pdqsort is 1.5–2x faster.

RadixKit is fastest for sorting and stable sorting of records at 100K elements
and above (2–8x faster than the best alternative for stable sorts), and for
already sorted input.

The full results (every type, distribution and size of 1K, 100K and 10M) and the
harness are in
[benchmarks/x86-2026-12-alternatives](benchmarks/x86-2026-12-alternatives/README.md).
Older x86 results are in [benchmarks/x86-2026-12-simd](benchmarks/x86-2026-12-simd/README.md)
and [benchmarks/x86-2026-12](benchmarks/x86-2026-12/README.md).

### Sort, 10M uniform random elements

|  | `std::sort` | pdqsort | spreadsort | x86-simd-sort | vqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|---:|
| `uint32_t` | 67.2 | 24.6 | 40.4 | 4.32 | **4.16** | 22.5 | 5.42 |
| `uint64_t` | 68.8 | 26.0 | 49.0 | 9.92 | **9.56** | 24.4 | 11.6 |
| `float` | 72.2 | 28.8 | 33.2 | **3.83** | 4.23 | 27.6 | 5.29 |
| `double` | 75.8 | 32.2 | 55.8 | **9.13** | 9.16 | 33.2 | 14.7 |
| 32-bit key + payload | 71.5 | 74.6 | 53.2 | – | – | 30.1 | **24.6** |
| 64-bit key + payload | 73.2 | 73.2 | 70.2 | – | – | 31.0 | **24.9** |

### Sort `uint32_t`, uniform random, by size

|  | `std::sort` | pdqsort | spreadsort | x86-simd-sort | vqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|---:|
| 1K | 6.10 | 6.00 | 7.79 | **1.28** | 1.51 | 7.71 | 1.57 |
| 100K | 48.8 | 19.2 | 20.6 | **2.48** | 2.65 | 14.6 | 2.83 |
| 10M | 67.2 | 24.6 | 40.4 | 4.32 | **4.16** | 22.5 | 5.42 |

### Sort 64-bit key + payload, uniform random, by size

|  | `std::sort` | pdqsort | spreadsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|
| 1K | 5.95 | **5.27** | 8.25 | 8.24 | 13.2 |
| 100K | 51.0 | 50.0 | 27.3 | 17.1 | **11.9** |
| 10M | 73.2 | 73.2 | 70.2 | 31.0 | **24.9** |

### Sort `uint32_t`, 10M elements, by distribution

|  | `std::sort` | pdqsort | spreadsort | x86-simd-sort | vqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|---:|
| Uniform random | 67.2 | 24.6 | 40.4 | 4.32 | **4.16** | 22.5 | 5.42 |
| 256 distinct values | 30.6 | 6.45 | 21.6 | 1.62 | **1.60** | 9.31 | 2.41 |
| Zipf-like (many duplicates) | 17.1 | 3.22 | 13.4 | **0.55** | **0.55** | 12.0 | 0.78 |
| Already sorted | 8.48 | 0.81 | 0.54 | 4.75 | 4.23 | 11.0 | **0.42** |
| Nearly sorted (1% swapped) | 12.0 | 9.20 | 14.8 | **4.39** | 4.50 | 17.9 | 5.46 |

### Sort 64-bit key + payload, 10M elements, by distribution

|  | `std::sort` | pdqsort | spreadsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|
| Uniform random | 73.2 | 73.2 | 70.2 | 31.0 | **24.9** |
| 256 distinct values | 37.6 | 29.9 | 30.3 | 24.2 | **23.3** |
| Zipf-like (many duplicates) | 26.9 | **13.9** | 20.4 | 33.7 | 21.1 |
| Already sorted | 16.1 | 2.28 | 1.15 | 26.3 | **1.10** |
| Nearly sorted (1% swapped) | 19.8 | **15.3** | 24.8 | 39.7 | 30.4 |

### Stable sort of records, uniform random

|  | `std::stable_sort` | flat_stable_sort | spinsort | **RadixKit** |
|---|---:|---:|---:|---:|
| 32-bit key + payload, 1K | 7.99 | 7.83 | 7.04 | **5.19** |
| 32-bit key + payload, 100K | 68.9 | 62.0 | 60.1 | **8.18** |
| 32-bit key + payload, 10M | 123.0 | 97.1 | 95.2 | **27.3** |
| 64-bit key + payload, 1K | 7.82 | 7.96 | **7.13** | 13.5 |
| 64-bit key + payload, 100K | 63.0 | 60.0 | 60.7 | **12.0** |
| 64-bit key + payload, 10M | 106.8 | 98.0 | 97.5 | **43.2** |

### Stable sort of records, 10M elements, by distribution

|  | `std::stable_sort` | flat_stable_sort | spinsort | **RadixKit** |
|---|---:|---:|---:|---:|
| Uniform random | 106.8 | 98.0 | 97.5 | **43.2** |
| 256 distinct values | 69.8 | 56.7 | 55.5 | **22.8** |
| Zipf-like (many duplicates) | 67.1 | 35.7 | 45.0 | **32.1** |
| Already sorted | 65.9 | **1.50** | 1.51 | 1.63 |
| Nearly sorted (1% swapped) | 64.2 | 27.0 | 25.6 | **25.5** |

### Median (`nth_element`), 10M uniform random elements

|  | `std::nth_element` | pdqselect | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| `uint32_t` | 5.80 | 1.54 | 4.41 | 0.53 | **0.50** | 3.63 |
| `uint64_t` | 8.71 | 3.43 | 4.83 | 1.65 | **1.43** | 3.85 |
| `float` | 7.86 | 2.08 | 4.61 | **0.29** | 0.45 | 1.87 |
| `double` | 9.21 | 2.92 | 5.25 | **1.44** | 1.91 | 7.90 |
| 32-bit key + payload | 7.48 | **4.13** | 5.55 | – | – | 8.48 |
| 64-bit key + payload | 11.1 | **4.82** | 5.71 | – | – | 8.50 |

### Median (`nth_element`), `uint32_t`, by size

|  | `std::nth_element` | pdqselect | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| 1K | 1.07 | 1.32 | 1.40 | 0.55 | **0.51** | 1.44 |
| 100K | 5.41 | 0.87 | 4.58 | **0.25** | 0.28 | 1.29 |
| 10M | 5.80 | 1.54 | 4.41 | 0.53 | **0.50** | 3.63 |

### Median (`nth_element`), `uint32_t`, 10M elements, by distribution

|  | `std::nth_element` | pdqselect | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| Uniform random | 5.80 | 1.54 | 4.41 | 0.53 | **0.50** | 3.63 |
| 256 distinct values | 5.48 | 1.40 | 4.41 | **0.47** | 0.50 | 2.39 |
| Zipf-like (many duplicates) | 5.36 | 4.28 | 6.34 | **0.23** | 0.28 | 9.80 |
| Already sorted | 0.86 | **0.38** | 0.40 | 0.79 | 0.81 | 7.10 |
| Nearly sorted (1% swapped) | 0.86 | 0.44 | **0.44** | **0.44** | 0.52 | 6.49 |

### Smallest 100, sorted (`partial_sort`), 10M uniform random elements

|  | `std::partial_sort` | pdqpartial_sort | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| `uint32_t` | 0.80 | 1.52 | 0.52 | **0.44** | 0.51 | 0.67 |
| `uint64_t` | 1.32 | 2.20 | 1.04 | 1.19 | 1.13 | **0.86** |
| `float` | 0.50 | 1.42 | 0.41 | **0.28** | 0.43 | 4.58 |
| `double` | **1.05** | 2.10 | 1.21 | 1.10 | 1.60 | 5.23 |
| 32-bit key + payload | 1.45 | 3.82 | **1.40** | – | – | 1.43 |
| 64-bit key + payload | **1.61** | 3.38 | 1.65 | – | – | 1.61 |

### Smallest 100, sorted (`partial_sort`), `uint32_t`, by size

|  | `std::partial_sort` | pdqpartial_sort | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| 1K | 2.81 | 1.42 | 1.41 | 0.64 | **0.58** | 1.52 |
| 100K | 0.40 | 0.83 | 0.76 | **0.23** | 0.25 | 0.87 |
| 10M | 0.80 | 1.52 | 0.52 | **0.44** | 0.51 | 0.67 |

### Smallest 100, sorted (`partial_sort`), `uint32_t`, 10M elements, by distribution

|  | `std::partial_sort` | pdqpartial_sort | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| Uniform random | 0.80 | 1.52 | 0.52 | **0.44** | 0.51 | 0.67 |
| 256 distinct values | 0.59 | 1.19 | 0.52 | 0.46 | 0.45 | **0.45** |
| Zipf-like (many duplicates) | 0.32 | 3.67 | 3.06 | **0.21** | 0.22 | 0.30 |
| Already sorted | 0.81 | 1.29 | **0.56** | 0.85 | 0.57 | 0.64 |
| Nearly sorted (1% swapped) | 0.76 | 1.02 | 0.47 | **0.41** | **0.41** | 0.49 |

## Apple M1

An earlier, smaller comparison (before the SIMD kernels and the wider set of
competitors above).

Apple Clang 21, `-O3 -march=native`. Milliseconds for 1 million elements,
median of 27 runs.

| Data | `std::sort` | ska_sort¹ | **RadixKit** |
|---|---:|---:|---:|
| `uint32_t` | 20.8 | 4.3 | **2.6** |
| `uint64_t` | 21.9 | 12.5 | **6.6** |
| `key_value32` | 57.0 | 7.1 | **6.2** |
| `key_value64` | 56.4 | 13.6 | **12.4** |

¹ The faster of `ska_sort` and `ska_sort_copy`.

Full results, including other distributions and sizes, are in
[benchmarks/m1-2026-09-13-record-copy](benchmarks/m1-2026-09-13-record-copy/README.md).

## Memory

RadixKit's radix sorts (records, stable sorts, and plain keys without the SIMD
kernels) use up to n elements of temporary memory, like `std::stable_sort` and
`ska_sort_copy`. Its SIMD quicksort for plain keys sorts in place, like
`std::sort`, pdqsort, `spreadsort`, x86-simd-sort and vqsort.

## Running the benchmarks

The comparison with other libraries above uses the standalone harness in
[benchmarks/x86-2026-12-alternatives](benchmarks/x86-2026-12-alternatives/README.md),
which needs Boost, x86-simd-sort, Highway and miniselect; its README has the
build commands.

The quick benchmark inside the repository needs no downloads. It compares
RadixKit with `std::sort`, `ska_sort` and `ska_sort_copy` (vendored). Add
`-DRADIXKIT_BENCH_VQSORT=ON` to also compare with vqsort on plain keys; CMake
then downloads Google Highway.

```sh
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DRADIXKIT_BUILD_BENCHMARKS=ON
cmake --build build-bench --parallel
./build-bench/radixkit_sort_bench 1000000 7 13579 > sort.csv
python3 scripts/summarize_sort.py sort.csv
./build-bench/radixkit_selection_bench 1000000 > selection.csv
python3 scripts/summarize_selection.py selection.csv
```

The sort benchmark takes the input size, number of repetitions and random seed.
Add `-DRADIXKIT_NATIVE_BENCHMARKS=ON` to compile every competitor with
`-march=native`. Every output is checked against `std::sort`; input copying is
not timed, but each algorithm's own allocations are.
