# Performance

All numbers are single-threaded full sorts of 1 million elements. Lower is better.
Benchmarks are synthetic; measure your own workload before relying on them.

## x86-64

Intel Xeon (Sapphire Rapids, AVX-512), GCC 13.3, `-O3 -march=native`. Nanoseconds
per element, best of several runs. vqsort (Google Highway) and x86-simd-sort
(Intel) are SIMD quicksorts for plain keys; they do not sort records.

**Random keys and records**

| Data | `std::sort` | pdqsort | ska_sort | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| `uint32_t` | 55.3 | 24.7 | 19.3 | 4.2 | **3.5** | 4.5 |
| `uint64_t` | 56.5 | 21.7 | 15.5 | 5.8 | **5.6** | 7.2 |
| `float` | 98.2 | 65.6 | 18.1 | 5.0 | **3.9** | 5.0 |
| `double` | 78.0 | 67.4 | 23.5 | 5.7 | **5.0** | 8.0 |
| `key_value32` | 57.1 | 56.9 | 18.1 | – | – | **10.5** |
| `key_value64` | 56.4 | 57.5 | 17.8 | – | – | **15.0** |

**Other `uint32_t` distributions**

| Data | `std::sort` | pdqsort | ska_sort | x86-simd-sort | vqsort | **RadixKit** |
|---|---:|---:|---:|---:|---:|---:|
| 16-bit range | 50.1 | 14.1 | 9.8 | 3.1 | **2.8** | 3.6 |
| 256 distinct values | 27.7 | 5.4 | 7.4 | **1.05** | **1.05** | 1.5 |
| Normal distribution | 38.4 | 10.0 | 8.3 | 2.7 | **1.8** | 2.7 |
| Already sorted | 6.3 | 0.6 | 8.9 | 3.1 | 3.0 | **0.3** |
| Reversed | 4.5 | 1.0 | 10.2 | 3.1 | 2.9 | **0.4** |
| Nearly sorted | 8.0 | 6.2 | 14.6 | 3.2 | **3.1** | 3.6 |

Plain keys (integers and floats) use a vectorized quicksort on x86-64 with AVX2
or AVX-512, chosen at run time; records and other CPUs use radix sorting. 64-bit
keys use it only with AVX-512, because on AVX2 radix sorting is about as fast.

**Where RadixKit is not the fastest**

- **SIMD sorts on random plain keys:** vqsort is about 1.25x faster on 32-bit keys
  and floats and about 1.3–1.6x faster on 64-bit keys and doubles. With AVX2
  only, RadixKit and vqsort are about even.
- **64-bit records:** results vary between runs; ska_sort has been up to 1.2x
  faster on random `key_value64` in earlier runs.
- **Nearly sorted records:** pdqsort is 1.5–2x faster. Fully sorted or reversed
  input is fast for every type.

The x86 VM was noisy (10–30% run to run), so small differences are not meaningful.
Results are in [benchmarks/x86-2026-12-simd](benchmarks/x86-2026-12-simd/README.md);
results for every key type, distribution and size before the SIMD kernels, and the
harness source, are in [benchmarks/x86-2026-12](benchmarks/x86-2026-12/README.md).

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
`ska_sort_copy` (vendored, no downloads). Add `-DRADIXKIT_BENCH_VQSORT=ON` to also
compare with vqsort on plain keys; CMake then downloads Google Highway.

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
