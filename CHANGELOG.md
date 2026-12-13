# Changelog

## 0.3.0 (2026-12-13)

Improvements:

- The plain-key SIMD quicksort reads eight vectors per partition step on large
  ranges, compresses straight to memory on Intel CPUs, picks pivots from
  per-lane medians of whole vectors, finishes a side made only of pivot keys
  without another pass, and loads partial vectors with masked loads.
  `float` and `double` are converted to order images inside the kernel instead
  of in three extra passes. 10M random keys, ns per element on the benchmark
  VM, before and after: `uint32_t` 6.3 to 5.3, `uint64_t` 13.7 to 11.4,
  `float` 7.8 to 5.3, `double` 17.1 to 10.2.
- Nearly sorted input (sampled keys mostly ascending) is sorted, in unstable
  sorts, by pulling out the misplaced elements, radix sorting them and merging
  them back: 10M records with 1% swapped, 28.7 to 6.2 ns per element;
  `uint32_t`, 6.6 to 2.6.
- Records with a 64-bit key below 256K elements (32-bit key below 2K) are
  sorted on AVX-512 by packing key and index into one word for the vector
  sort, which is stable: 1K random records 18.2 to 6.6, 100K 24.4 to 14.3
  (`stable_sort` 24.8 to 11.9) ns per element.
- Inputs under 4,096 elements check for sorted order first (sorted 1K
  records: 8.6 to 0.66), and records with heavy-tailed keys are counted over a
  sampled dense range with the outliers set aside (10M Zipf-like records: 26.0
  to 14.0). 32-bit-key records now use the same front end as 64-bit ones.
- Selection on plain keys (`nth_element`, `partial_sort`, `top_k` for integers
  and floats, either order) uses a vectorized quickselect on x86-64 with AVX2 or
  AVX-512. Median of 10M `uint32_t`: 3.6 to 0.47 ns per element; on sorted,
  nearly sorted or duplicate-heavy input, 6.5–10 to 0.34–0.39 ns per element.
  Floats are compared as order images in registers instead of being rewritten
  in memory.
- Selection on records first checks for ordered input, and ranges above 64K
  elements take sample selection with block partitions before radix
  selection. Median of 10M 16-byte records: 8.5 to 3.9 ns per element (sorted:
  14 to 2.1).
- The radix selection histogram uses four interleaved counters and finds the
  varying bytes in the same pass, so runs of equal digits no longer serialize.
- Bounded heap selection (k <= n/1024) tests blocks of elements against the
  heap maximum without branches, and `float`/`double` key encoding is branch
  free: `partial_sort` of the smallest 100 of 10M `float`s, 4.6 to 0.27 ns per
  element.

## 0.2.0 (2026-12-13)

Breaking changes:

- Removed the 0.1.0 compatibility headers `sort64.hpp` and `topk.hpp` and the
  `topk(span<uint32_t>, k)` function; use `top_k`.
- `sort_order.hpp`, `sort_policy.hpp` and `key_value.hpp` are merged into
  `types.hpp` (also included by `sort.hpp` and `radixkit.hpp`).
- `sort` is a single template over contiguous ranges instead of twelve concrete
  `std::span` overloads, so `&radixkit::sort` no longer names a function.

Compatibility:

- RadixKit now needs only C++17 (was C++20). The CMake target requires
  `cxx_std_17`. Overloads are constrained with `enable_if` instead of concepts,
  so they still drop out of overload resolution for unsupported types. Under
  C++20 the internals use `std::span` and `<bit>` as before; speed is unchanged.
  Any contiguous range with `std::data` and `std::size` is accepted, as before.

Improvements:

- Plain keys (integers and floats, any order, `sort` and `stable_sort`) use a
  vectorized quicksort on x86-64 with AVX-512 (32- and 64-bit keys) or AVX2
  (32-bit keys), selected at run time without compiler flags: 1.4–3.5x faster
  on random 1M–10M keys, within about 1.25–1.6x of Highway's vqsort. Define
  `RADIXKIT_DISABLE_SIMD` to use only the radix kernels.
- Already sorted or reversed input takes a sampled shortcut for every key and
  record type, including 32-bit keys and `stable_sort` (sorted 1M `uint32_t`:
  11.4 to 0.35 ns per element).
- `float` and `double` keys are sorted and selected in place as their unsigned
  order images instead of being decoded on every access (random 1M floats:
  22.9 to 8.0 ns per element).
- `top_k`, `partial_sort` and `nth_element` use bounded heap selection whenever
  k <= n/1024, and radix selection partitions each level branchlessly when the
  split is balanced (median of 10M `uint32_t`: 67 to 17 ms).
- On x86-64, LSD passes over at least 16 MB of records write with non-temporal
  stores, 20–35% faster on random 10M-element inputs.
- The sort benchmark can compare with vqsort (`-DRADIXKIT_BENCH_VQSORT=ON`).
- README rewritten as a short overview. Documentation is now `docs/API.md`,
  `docs/PERFORMANCE.md` (with new x86-64 results), `docs/DESIGN.md` and
  `CONTRIBUTING.md`, which replace `BENCHMARKING.md`, `ARCHITECTURE.md`,
  `CORRECTNESS.md` and `ROADMAP.md`.
- `sort_by_key`, `stable_sort_by_key`, `nth_element_by_key`,
  `partial_sort_by_key` and `top_k_by_key` now accept `std::vector`,
  `std::array` and C arrays directly, without wrapping them in `std::span`.
- `RADIXKIT_VERSION_MAJOR/MINOR/PATCH` and `RADIXKIT_VERSION` macros; CMake reads
  the project version from them.
- Internal headers reduced from 15 files in five namespaces to 5 files in
  `radixkit::detail`; unused research parameters (alternative digit widths,
  lane counts, hash variants) removed. Kernels and thresholds are unchanged.
- `clang-format` check in CI for headers, tests, benchmarks and examples.
- Copyright holder renamed from "fast32 contributors" to "RadixKit contributors".
- One LSD radix core replaces five separate kernels (key-only uint32 small and
  large, records, `size_t` counters, MSD-partitioned buckets); benchmark parity
  with the previous kernels. Inputs above `UINT32_MAX` records now use the radix
  kernel with `size_t` counters instead of falling back to `std::sort`.
- The two adaptive front ends share their sampling, equality-scan and
  dominant-key partition code.
- Single-header `radixkit.hpp` (`scripts/amalgamate.py`), tested in CI and
  attached with the source archive to GitHub releases by a tag-triggered
  workflow. `CONTRIBUTING.md` replaces `docs/RELEASE.md`; the historical 0.1.0
  release audit is removed (it remains in git history).
- Tests: one `radixkit_tests` binary with shared helpers (`tests/support.hpp`),
  a libFuzzer differential target with a seeded smoke suite, and CI jobs for
  macOS (Apple Clang, Release and sanitizers), Windows (MSVC) and fuzzing.
- `int32_t`, `int64_t`, `float` and `double` keys for every operation, plain and
  through `_by_key` extractors, via order-preserving encodings onto the unsigned
  kernels. Floats order `-0.0` before `+0.0` and all NaNs after `+infinity`.
- `radixkit::sort_order::descending` for `sort`, `stable_sort`, `nth_element`,
  `partial_sort` and their `_by_key` forms.
- `stable_sort` and `stable_sort_by_key`, using the stable LSD radix kernel.
- `sort_policy` overloads for plain `int32_t`/`int64_t` arrays.
- GitHub Actions CI on Linux x86-64 with GCC and Clang, running Release and
  ASan/UBSan test suites (stress tests included) with warnings as errors.
- Fixed the stress-test build with GCC.

## 0.1.0

- Header-only C++20 sorting and selection for uint32/uint64 keys and records.
- `sort`, `nth_element`, `partial_sort` and `top_k`, with custom-key projections.
- Radix kernels with adaptive order, duplicate and key-range strategies, plus
  bounded heap selection for eligible near-end ranks.
- MIT licensing, CMake installation, examples and reproducible source packaging.
- Differential, exhaustive, payload-preservation, allocation-failure and stress
  tests, plus optional standard-library and ska_sort benchmarks.

Developed under the working name fast32; the released namespace is `radixkit`.
