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
| Median (`nth_element`), 32-bit keys | 7.19 | 0.34 (vqsort) | 0.47 | 1.4x slower |
| Median (`nth_element`), records | 13.3 | 6.14 (pdqselect) | 3.88 | **1.6x faster** |
| Smallest 100, sorted, 32-bit keys | 0.42 | 0.31 (x86-simd-sort) | 0.18 | **1.7x faster** |

"Fastest alternative" is the fastest of every library above except ska_sort.

### Where RadixKit is not the fastest

- **Sorting plain keys:** the SIMD sorts (vqsort, x86-simd-sort) are about
  1.2–1.4x faster on integers and `float`, and about 1.6x faster on `double`.
  RadixKit's own SIMD quicksort is 2–12x faster than pdqsort and `std::sort`.
- **Selection on plain keys:** for `nth_element` on random keys, vqsort and
  x86-simd-sort are about 1.2–1.4x faster; on sorted or duplicate-heavy keys
  they are within about 1.2x either way. For the smallest 100 of 10M keys,
  RadixKit is fastest except on `double`, where x86-simd-sort is about 1.05x
  faster.
- **`nth_element` on records:** pdqselect is about 1.3x faster on sorted and
  2–3x faster on nearly sorted records, 1.5–2x faster at 1,000 records, and
  about 1.3x faster on random 32-bit-key records at 100K. At 10M, RadixKit is
  1.2–1.6x faster on random and duplicate-heavy records.
- **Small record sorts:** at 1,000 records with 64-bit keys, pdqsort and
  spinsort are 2–2.5x faster.
- **Nearly sorted or heavily duplicated records:** pdqsort is 1.5–2x faster.

RadixKit is fastest for sorting and stable sorting of records at 100K elements
and above (2–8x faster than the best alternative for stable sorts), for
already sorted input, for `partial_sort` with small `k`, and for `nth_element`
on large random records.

The selection rows (`nth_element` and `partial_sort`) were measured again after
the selection rewrite in December 2026, with every competitor, on the same
harness and machine type; the sort rows are from the earlier run.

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
| `uint32_t` | 7.19 | 1.75 | 5.58 | 0.37 | **0.34** | 0.47 |
| `uint64_t` | 10.9 | 2.46 | 6.03 | 1.05 | **0.79** | 1.00 |
| `float` | 10.4 | 2.70 | 6.26 | **0.36** | 0.54 | 0.51 |
| `double` | 11.4 | 3.25 | 6.43 | **1.05** | 1.36 | 1.28 |
| 32-bit key + payload | 9.19 | 5.65 | 7.64 | – | – | **4.08** |
| 64-bit key + payload | 13.3 | 6.14 | 7.04 | – | – | **3.88** |

### Median (`nth_element`), `uint32_t`, by size

|  | `std::nth_element` | pdqselect | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| 1K | 1.33 | 1.75 | 1.87 | 0.75 | **0.68** | 0.79 |
| 100K | 7.00 | 1.10 | 6.23 | **0.28** | 0.35 | 0.33 |
| 10M | 7.19 | 1.75 | 5.58 | 0.37 | **0.34** | 0.47 |

### Median (`nth_element`), `uint32_t`, 10M elements, by distribution

|  | `std::nth_element` | pdqselect | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| Uniform random | 7.19 | 1.75 | 5.58 | 0.37 | **0.34** | 0.47 |
| 256 distinct values | 6.97 | 1.68 | 5.73 | **0.34** | 0.36 | 0.34 |
| Zipf-like (many duplicates) | 7.01 | 6.23 | 8.72 | **0.29** | 0.32 | 0.36 |
| Already sorted | 1.46 | 0.49 | 0.40 | **0.33** | 0.44 | 0.36 |
| Nearly sorted (1% swapped) | 1.57 | 0.52 | 0.69 | **0.37** | 0.49 | 0.39 |

### Smallest 100, sorted (`partial_sort`), 10M uniform random elements

|  | `std::partial_sort` | pdqpartial_sort | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| `uint32_t` | 0.42 | 1.70 | 0.59 | 0.31 | 0.35 | **0.18** |
| `uint64_t` | 1.47 | 2.31 | 1.27 | 0.99 | 0.85 | **0.80** |
| `float` | 0.64 | 1.85 | 0.68 | 0.35 | 0.51 | **0.27** |
| `double` | 1.36 | 2.50 | 1.36 | **1.02** | 1.57 | 1.08 |
| 32-bit key + payload | 2.30 | 5.52 | 1.92 | – | – | **1.29** |
| 64-bit key + payload | 2.12 | 4.06 | 1.83 | – | – | **1.45** |

### Smallest 100, sorted (`partial_sort`), `uint32_t`, by size

|  | `std::partial_sort` | pdqpartial_sort | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| 1K | 3.36 | 1.80 | 2.14 | 0.84 | **0.76** | 0.76 |
| 100K | 0.49 | 1.13 | 1.03 | 0.25 | 0.35 | **0.17** |
| 10M | 0.42 | 1.70 | 0.59 | 0.31 | 0.35 | **0.18** |

### Smallest 100, sorted (`partial_sort`), `uint32_t`, 10M elements, by distribution

|  | `std::partial_sort` | pdqpartial_sort | Floyd-Rivest | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| Uniform random | 0.42 | 1.70 | 0.59 | 0.31 | 0.35 | **0.18** |
| 256 distinct values | 0.41 | 1.41 | 0.67 | 0.33 | 0.36 | **0.20** |
| Zipf-like (many duplicates) | 0.40 | 5.66 | 4.62 | 0.26 | 0.25 | **0.15** |
| Already sorted | 0.40 | 0.82 | 0.77 | 0.43 | 0.29 | **0.19** |
| Nearly sorted (1% swapped) | 0.42 | 1.01 | 0.45 | 0.35 | 0.46 | **0.16** |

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
