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
| Sort 32-bit keys | 85.6 | 4.40 (vqsort) | 5.29 | 1.2x slower |
| Sort 64-bit keys | 87.0 | 9.29 (x86-simd-sort) | 11.4 | 1.2x slower |
| Sort `double` | 97.7 | 8.01 (x86-simd-sort) | 10.2 | 1.3x slower |
| Sort records, 32-bit key | 94.2 | 69.2 (spreadsort) | 28.0 | **2.5x faster** |
| Sort records, 64-bit key | 94.1 | 91.8 (pdqsort) | 31.3 | **2.9x faster** |
| Stable sort records, 64-bit key | 136.3 | 122.6 (spinsort) | 47.2 | **2.6x faster** |
| Median (`nth_element`), 32-bit keys | 7.19 | 0.34 (vqsort) | 0.47 | 1.4x slower |
| Median (`nth_element`), records | 13.3 | 6.14 (pdqselect) | 3.88 | **1.6x faster** |
| Smallest 100, sorted, 32-bit keys | 0.42 | 0.31 (x86-simd-sort) | 0.18 | **1.7x faster** |

"Fastest alternative" is the fastest of every library above except ska_sort.

### Where RadixKit is not the fastest

- **Sorting plain keys:** the SIMD sorts (vqsort, x86-simd-sort) are about
  1.05–1.3x faster on random integers and `float`, 1.3–1.5x on random
  `double`, and 1.2–1.5x on duplicate-heavy 64-bit keys and `double`.
  RadixKit's own SIMD quicksort is 4–17x faster than pdqsort and `std::sort`
  on random keys, and fastest of all on nearly sorted keys (about 2x).
- **Selection on plain keys:** for `nth_element` on random keys, vqsort and
  x86-simd-sort are about 1.2–1.4x faster; on sorted or duplicate-heavy keys
  they are within about 1.2x either way. For the smallest 100 of 10M keys,
  RadixKit is fastest except on `double`, where x86-simd-sort is about 1.05x
  faster.
- **`nth_element` on records:** pdqselect is about 1.3x faster on sorted and
  2–3x faster on nearly sorted records, 1.5–2x faster at 1,000 records, and
  about 1.3x faster on random 32-bit-key records at 100K. At 10M, RadixKit is
  1.2–1.6x faster on random and duplicate-heavy records.
- **Small duplicate-heavy record sorts:** at 1,000 records with Zipf-like
  keys, pdqsort is about 1.7x faster.
- **Already sorted input:** spreadsort and spinsort check order slightly
  faster (0.35–0.5 against 0.6–0.7 ns per element at 1K–100K, up to 1.25x
  at 10M).

RadixKit is fastest for sorting and stable sorting of records at 100K
elements and above on every distribution except already sorted input (2–6x
faster than the best alternative on random records), for random records at
1,000 elements, for nearly sorted input of every type, for `partial_sort`
with small `k`, and for `nth_element` on large random records.

The selection rows (`nth_element` and `partial_sort`) and the sort rows were
each measured again, with every competitor, after the December 2026 selection
and sort rewrites, on the same harness and machine type. The VM's speed
drifted between runs (`std::sort` takes about 25% longer in the sort run), so
compare numbers within a table rather than across the two groups.

The full results (every type, distribution and size of 1K, 100K and 10M) and the
harness are in
[benchmarks/x86-2026-12-alternatives](benchmarks/x86-2026-12-alternatives/README.md).
Older x86 results are in [benchmarks/x86-2026-12-simd](benchmarks/x86-2026-12-simd/README.md)
and [benchmarks/x86-2026-12](benchmarks/x86-2026-12/README.md).

### Sort, 10M uniform random elements

|  | `std::sort` | pdqsort | spreadsort | x86-simd-sort | vqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|---:|
| `uint32_t` | 85.6 | 30.1 | 40.8 | 4.58 | **4.40** | 27.9 | 5.29 |
| `uint64_t` | 87.0 | 34.3 | 55.6 | **9.29** | 9.71 | 29.9 | 11.4 |
| `float` | 97.5 | 41.6 | 39.7 | **4.38** | 5.27 | 33.7 | 5.28 |
| `double` | 97.7 | 40.0 | 54.6 | **8.01** | 8.87 | 35.0 | 10.2 |
| 32-bit key + payload | 94.2 | 108.0 | 69.2 | – | – | 37.1 | **28.0** |
| 64-bit key + payload | 94.1 | 91.8 | 98.5 | – | – | 40.4 | **31.3** |

### Sort `uint32_t`, uniform random, by size

|  | `std::sort` | pdqsort | spreadsort | x86-simd-sort | vqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|---:|
| 1K | 7.29 | 7.17 | 10.2 | **1.66** | 1.96 | 10.0 | 1.85 |
| 100K | 64.1 | 25.3 | 26.0 | **3.07** | 3.27 | 18.7 | 3.18 |
| 10M | 85.6 | 30.1 | 40.8 | 4.58 | **4.40** | 27.9 | 5.29 |

### Sort 64-bit key + payload, uniform random, by size

|  | `std::sort` | pdqsort | spreadsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|
| 1K | 8.30 | 7.74 | 10.8 | 10.6 | **6.58** |
| 100K | 69.7 | 63.3 | 44.1 | 27.3 | **14.3** |
| 10M | 94.1 | 91.8 | 98.5 | 40.4 | **31.3** |

### Sort `uint32_t`, 10M elements, by distribution

|  | `std::sort` | pdqsort | spreadsort | x86-simd-sort | vqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|---:|
| Uniform random | 85.6 | 30.1 | 40.8 | 4.58 | **4.40** | 27.9 | 5.29 |
| 256 distinct values | 39.0 | 9.36 | 18.7 | **1.43** | 1.64 | 12.4 | 1.75 |
| Zipf-like (many duplicates) | 23.2 | 4.73 | 18.3 | 0.68 | 0.63 | 14.4 | **0.58** |
| Already sorted | 14.0 | 0.73 | 0.69 | 4.52 | 4.96 | 12.7 | **0.46** |
| Nearly sorted (1% swapped) | 18.4 | 12.0 | 18.1 | 5.26 | 6.18 | 20.3 | **2.63** |

### Sort 64-bit key + payload, 10M elements, by distribution

|  | `std::sort` | pdqsort | spreadsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|---:|
| Uniform random | 94.1 | 91.8 | 98.5 | 40.4 | **31.3** |
| 256 distinct values | 48.8 | 36.3 | 48.1 | 31.2 | **24.6** |
| Zipf-like (many duplicates) | 30.0 | 16.5 | 21.3 | 31.9 | **14.1** |
| Already sorted | 24.4 | 3.81 | **2.07** | 31.0 | 2.16 |
| Nearly sorted (1% swapped) | 27.8 | 18.8 | 24.7 | 35.7 | **6.24** |

### Stable sort of records, uniform random

|  | `std::stable_sort` | flat_stable_sort | spinsort | **RadixKit** |
|---|---:|---:|---:|---:|
| 32-bit key + payload, 1K | 12.4 | 11.2 | 10.9 | **5.11** |
| 32-bit key + payload, 100K | 86.1 | 80.3 | 77.6 | **14.6** |
| 32-bit key + payload, 10M | 137.2 | 122.8 | 116.7 | **28.5** |
| 64-bit key + payload, 1K | 10.1 | 11.3 | 10.7 | **6.37** |
| 64-bit key + payload, 100K | 87.3 | 86.7 | 77.9 | **11.9** |
| 64-bit key + payload, 10M | 136.3 | 125.7 | 122.6 | **47.2** |

### Stable sort of records, 10M elements, by distribution

|  | `std::stable_sort` | flat_stable_sort | spinsort | **RadixKit** |
|---|---:|---:|---:|---:|
| Uniform random | 136.3 | 125.7 | 122.6 | **47.2** |
| 256 distinct values | 96.8 | 81.2 | 79.4 | **33.3** |
| Zipf-like (many duplicates) | 82.7 | 47.9 | 53.1 | **27.8** |
| Already sorted | 65.6 | 2.09 | **2.08** | 2.62 |
| Nearly sorted (1% swapped) | 75.1 | 37.8 | 36.5 | **27.7** |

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
