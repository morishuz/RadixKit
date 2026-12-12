# Performance

All numbers are single-threaded full sorts of 1 million elements. Lower is better.
Benchmarks are synthetic; measure your own workload before relying on them.

## x86-64

Intel Xeon (Sapphire Rapids), GCC 13.3, `-O3 -march=native`. Nanoseconds per
element, best of several runs.

**Random keys and records**

| Data | `std::sort` | pdqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|
| `uint32_t` | 75.5 | 27.8 | 20.2 | **9.1** |
| `uint64_t` | 77.7 | 29.2 | 21.9 | **21.7** |
| `float` | 109.7 | 98.6 | 24.4 | **8.2** |
| `double` | 113.8 | 90.8 | 36.1 | **21.9** |
| `key_value32` | 80.2 | 76.8 | 23.9 | **13.9** |
| `key_value64` | 81.3 | 78.5 | **21.4** | 25.8 |

**Other `uint32_t` distributions**

| Data | `std::sort` | pdqsort | ska_sort | **RadixKit** |
|---|---:|---:|---:|---:|
| 16-bit range | 68.2 | 19.5 | 11.6 | **4.3** |
| 256 distinct values | 39.0 | 8.1 | 9.5 | **5.0** |
| Normal distribution | 53.8 | 11.4 | 8.6 | **6.0** |
| Already sorted | 10.2 | 0.7 | 11.4 | **0.3** |
| Reversed | 7.1 | 1.2 | 13.6 | **0.5** |
| Nearly sorted | 12.4 | **11.5** | 22.7 | 12.0 |

**Where RadixKit is not the fastest**

- **64-bit records:** ska_sort is about 1.2x faster on random `key_value64`.
- **Nearly sorted input:** pdqsort is about even on 32-bit keys and 1.5–2x
  faster on records. Fully sorted or reversed input is fast for every type.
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
