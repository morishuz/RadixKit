# x86-64 benchmark, December 2026

- Intel Xeon (Sapphire Rapids, AVX-512) at 2.1 GHz, KVM guest; GCC 13.3.
- `g++ -std=c++20 -O3 -march=native -DNDEBUG`, all libraries in one executable.
- Single-threaded. Each value is the minimum over several repetitions, in
  nanoseconds per element. The VM was noisy, so trust only large differences.

[results.csv](results.csv) has columns `type,distribution,n,method,ns_per_element`
for sizes 1,000, 100,000 and 1,000,000.

Methods: `std_sort`, `std_stable` (`std::stable_sort`), `pdqsort`, `ska_sort`,
`ska_copy` (`ska_sort_copy`), `x86simd` (Intel x86-simd-sort), `vqsort` (Highway),
`radixkit`, `rk_stable` (`radixkit::stable_sort`) and `rk_adaptive`
(`sort_policy::adaptive`). SIMD sorts do not support records. A few `ska_copy`
runs on 64-bit records failed and are marked `FAIL`.

Distributions: `uniform` (full-width random), `range16` (0–65,535), `few256`
(256 distinct values), `zipf`, `sorted`, `reverse`, `nearly` (sorted with a few
swaps), `sparse8` (8 varying bits), `normal` and `low32` (random low 32 bits).

[bench.cpp](bench.cpp) is the harness. It needs
[pdqsort](https://github.com/orlp/pdqsort),
[x86-simd-sort](https://github.com/intel/x86-simd-sort) and
[Highway](https://github.com/google/highway) (built with `hwy_contrib`):

```sh
g++ -std=c++20 -O3 -march=native -DNDEBUG -I include -isystem <pdqsort> \
    -isystem third_party/ska_sort -isystem <x86-simd-sort>/src -isystem <highway> \
    docs/benchmarks/x86-2026-12/bench.cpp \
    <highway>/build/libhwy_contrib.a <highway>/build/libhwy.a -o bench
./bench [types] [sizes] [distributions] [methods]
# e.g. ./bench u32,kv64 1000000 uniform,sorted radixkit,ska_sort
```
