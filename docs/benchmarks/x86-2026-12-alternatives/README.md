# RadixKit vs. widely used alternatives, x86-64, December 2026

- Intel Xeon (Sapphire Rapids, AVX-512) at 2.3 GHz, 4 vCPUs, cloud VM; GCC 13.3.
- `g++ -std=c++20 -O3 -march=native -DNDEBUG`, every library in one executable.
- Single-threaded. Each value is the **median** over repetitions (201 at 1K
  elements, 31 at 100K, 7 at 10M), in **nanoseconds per element**. Inputs of
  1K elements are timed in batches of 64 distinct copies. Copying the input is
  not timed; each algorithm's own allocations are.
- Every result is checked against `std::stable_sort` (sorts), and stable sorts
  must match it byte for byte.

The `nth_element` and `partial_sort` rows were measured again after the
selection rewrite, and the `sort` and `stable_sort` rows after the sort
rewrite (same harness, compiler and machine type; all competitors re-run each
time; the `uint64_t` and `double` sort rows are the faster of two complete
runs for every method). Competitor times differ between runs by up to about
30% in either direction (cloud VM variance), so compare within a task rather
than across tasks.

[results.csv](results.csv) has columns `task,type,dist,n,method,ns_per_element`.
[tables.py](tables.py) turns it into the tables in [PERFORMANCE.md](../../PERFORMANCE.md).

## Competitors

| Method | Library | Why it is here |
|---|---|---|
| `std::sort`, `std::stable_sort`, `std::nth_element`, `std::partial_sort` | libstdc++ 13 | The default everyone has |
| `pdqsort` | [Boost.Sort](https://github.com/boostorg/sort) 1.83 (`pdqsort_branchless` for plain keys) | Basis of Rust's and Go's unstable sorts; used by ClickHouse |
| `spreadsort` | Boost.Sort 1.83 (`integer_sort`, `float_sort`) | The radix/hybrid sort most C++ users already have |
| `flat_stable_sort`, `spinsort` | Boost.Sort 1.83 | Boost's fast stable sorts |
| `x86-simd-sort` | [numpy/x86-simd-sort](https://github.com/numpy/x86-simd-sort) (`qsort`, `qselect`, `partial_qsort`) | AVX-512/AVX2 sort used by NumPy, OpenJDK and PyTorch; plain keys only |
| `vqsort` | [Google Highway](https://github.com/google/highway) (`VQSort`, `VQSelect`, `VQPartialSort`) | Portable SIMD sort, NumPy's sort on Arm; plain keys only |
| `pdqselect`, `pdqpartial_sort`, Floyd-Rivest | [miniselect](https://github.com/danlark1/miniselect) | Selection library used by ClickHouse |
| `ska_sort` | [skarupke/ska_sort](https://github.com/skarupke/ska_sort) (vendored in this repository) | In-place radix sort vendored by DuckDB; detailed tables only |

Distributions: `uniform` (full-width random keys; floats in [-1, 1)), `few256`
(256 distinct random values), `zipf` (heavy-tailed, many duplicates of small
values), `sorted`, and `nearly` (sorted, then 1% of positions swapped).
Records are 16 bytes: a 32- or 64-bit key and a 64-bit payload
(`radixkit::key_value32` and `key_value64`). Selection finds the median, or the
smallest 100 elements in sorted order.

## Reproducing

```sh
git clone --depth 1 https://github.com/numpy/x86-simd-sort
git clone --depth 1 https://github.com/danlark1/miniselect
git clone --depth 1 https://github.com/google/highway
cmake -S highway -B highway/build -DCMAKE_BUILD_TYPE=Release -DHWY_ENABLE_TESTS=OFF \
      -DHWY_ENABLE_EXAMPLES=OFF -DHWY_ENABLE_CONTRIB=ON
cmake --build highway/build --parallel
# Boost 1.83+ headers, e.g. apt install libboost-dev

g++ -std=c++20 -O3 -march=native -DNDEBUG -pthread -I include \
    -isystem miniselect/include -isystem third_party/ska_sort \
    -isystem x86-simd-sort/src -isystem highway \
    docs/benchmarks/x86-2026-12-alternatives/bench.cpp \
    highway/build/libhwy_contrib.a highway/build/libhwy.a -o bench
./bench > results.csv                       # about 25 minutes
python3 docs/benchmarks/x86-2026-12-alternatives/tables.py results.csv
```

`./bench <tasks> <types> <sizes> <dists> [methods]` runs a subset, for example
`./bench sort u32,kv64 1000000 uniform,sorted radixkit,pdqsort`.
