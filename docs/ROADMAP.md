# Library roadmap

The core API is implemented: `sort`, `stable_sort`, `nth_element`,
`partial_sort` and `top_k` support keys and records. Keys may be uint32/uint64,
int32/int64 or float/double, in ascending or descending order, through
order-preserving bit transforms onto the existing unsigned kernels.
`stable_sort` and `stable_sort_by_key` reuse the stable LSD kernel. MIT licensing,
packaging, reproducible correctness tests and Linux x86-64 CI (GCC and Clang,
Release and ASan/UBSan) are in place. See [API](API.md).
The legacy uint32 `topk` entry point is preserved.

Next priorities:

- Extend validation beyond Apple M1 and Linux x86-64 GCC/Clang: Windows/MSVC,
  ARM Linux and MSan.
- Publish x86 benchmark results; current timings cover Apple M1 only.
- Broaden selection benchmarks across sizes, distributions and payload widths.
- Consider reusable caller-owned scratch with precise size/alignment/overlap and
  exception contracts, if allocation measurements justify the added API surface.
- Consider `partial_sort_copy` as a separate addition with its own correctness
  and performance validation.
- Benchmark signed, floating-point, descending and stable sorting; no
  performance claims are made for them yet.

Floating-point keys are supported only as IEEE 754 binary32/binary64 with the
fixed total order in the [API](API.md#key-types-and-order); `long double` and
custom NaN placement stay out. Keep strings, arbitrary comparators, internal threading and
integration with databases outside the core. Preserve research candidates outside
installed headers and require measured advantages before changing defaults.

See the [release audit](PUBLIC_RELEASE_AUDIT.md) for current validation limits.
