# Changelog

## Unreleased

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
