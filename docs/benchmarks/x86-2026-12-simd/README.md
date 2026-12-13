# x86-64 benchmark with SIMD kernels, December 2026

Same machine, compiler and harness as [x86-2026-12](../x86-2026-12/README.md),
rerun after plain keys gained the vectorized quicksort (AVX-512 here).

- Intel Xeon (Sapphire Rapids, AVX-512) at 2.1 GHz, KVM guest; GCC 13.3.
- `g++ -std=c++20 -O3 -march=native -DNDEBUG`, all libraries in one executable.
  RadixKit selects its kernel at run time and does not need `-march=native`.
- Single-threaded, 1,000,000 elements. Each value is the minimum over three runs
  of several repetitions, in nanoseconds per element. The VM was noisy (10–30%
  run to run), so trust only large differences.

[results.csv](results.csv) has columns `type,distribution,n,method,ns_per_element`.
Methods and distributions are described in the earlier benchmark's README.
