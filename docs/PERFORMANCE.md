# Performance

All numbers are single-threaded full sorts of 1 million elements. Lower is better.
Benchmarks are synthetic; measure your own workload before relying on them.

## x86-64

Intel Xeon (Sapphire Rapids), GCC 13.3, `-O3 -march=native`. Nanoseconds per
element, best of several runs.

**Random keys and records**

| Data | `std::sort` | pdqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|
| `uint32_t` | 74.2 | 28.5 | 20.4 | **9.5** |
| `uint64_t` | 79.8 | 31.4 | 21.9 | **21.5** |
| `float` | 107.5 | 91.7 | 24.6 | **12.0** |
| `double` | 112.5 | 99.5 | 32.4 | **24.3** |
| `key_value32` | 81.9 | 83.9 | 30.2 | **18.3** |
| `key_value64` | 84.7 | 81.8 | **28.8** | 36.3 |

**Other `uint32_t` distributions**

| Data | `std::sort` | pdqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|
| 16-bit range | 70.9 | 20.0 | 11.5 | **5.3** |
| 256 distinct values | 39.8 | 7.5 | 9.7 | **5.0** |
| Normal distribution | 54.8 | 11.4 | 9.0 | **6.6** |
| Already sorted | 10.6 | **0.7** | 12.7 | 12.8 |
| Reversed | 7.2 | **1.4** | 14.4 | 13.3 |
| Nearly sorted | 12.6 | **8.6** | 20.0 | 13.5 |

**Where RadixKit is not the fastest**

- **64-bit records:** ska_sort is about 1.25x faster on random `key_value64`.
- **Already ordered data:** pdqsort detects existing order and wins on sorted,
  reversed and nearly sorted input. RadixKit detects fully sorted or reversed
  64-bit keys and records (under 1.5 ns per element), and `sort_policy::adaptive`
  adds this for 32-bit integers, but nearly sorted input is still 1.5–6x slower
  than pdqsort.
- **SIMD sorts:** Highway's vqsort and Intel's x86-simd-sort are 2–3x faster on
  plain random keys. They need AVX2/AVX-512 (or NEON for vqsort) and do not sort
  records or provide selection.

The x86 VM was noisy (10–30% run to run), so small differences are not meaningful.
Full results for every key type and distribution, and the harness source, are in
[benchmarks/x86-2026-12](benchmarks/x86-2026-12/README.md).

## Apple M1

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

RadixKit's sorts use up to n elements of temporary memory, like `ska_sort_copy`
and `std::stable_sort`. `std::sort`, pdqsort and in-place `ska_sort` need none.

## Running the benchmarks

The repository's benchmark compares RadixKit with `std::sort`, `ska_sort` and
`ska_sort_copy` (vendored, no downloads):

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
