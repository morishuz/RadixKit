# Design

RadixKit sorts by the bits of the key instead of by comparisons. This page
explains how it is put together; you do not need it to use the library.

## One unsigned core

Every key type is mapped to an unsigned integer of the same width whose order
matches the key order: signed integers flip the sign bit, floats flip the sign
bit or all bits depending on sign, and descending order inverts the result. The
kernels therefore only ever sort unsigned 32- and 64-bit digits. Plain integer
and float arrays are rewritten in place to these images and restored
afterwards. Records are moved whole, never rebuilt from the mapped key, so
payloads and float bits are preserved exactly.

## Full sorts

All full sorts run one LSD (least significant digit first) radix core:

1. Read the input once and build histograms for every 11-bit digit, using
   several independent counter lanes to avoid store stalls.
2. Skip digits that are the same in every key.
3. Scatter the remaining digits, alternating between the input and one scratch
   buffer.

Before that, every full sort samples for input that is already sorted or
reversed, and finishes it with a bounded insertion pass or a reversal. For
64-bit keys and records, a front end also samples for other shortcuts: a
dominant repeated key, counting for narrow ranges, or an MSD (most significant
digit) split followed by LSD passes per bucket. Samples only choose a strategy;
correctness never depends on them. `sort_policy::adaptive` enables a similar
front end for plain integers.

## SIMD quicksort for plain keys

Plain keys (integers and floats, mapped to unsigned images like every other
key) skip the radix core on x86-64 with AVX-512, or with AVX2 for 32-bit keys,
after the same order and shortcut checks. Equal plain keys are
indistinguishable, so the unstable quicksort also serves `stable_sort`.

- **Partition:** a pivot is the median of 16 (or, above 64K keys, 64) sampled
  keys. Each vector is compared with the pivot and its two halves are stored to
  the left and right ends with compress (AVX-512) or a table-driven permute
  (AVX2). The first and last few vectors are held in registers so every store
  can be a full unmasked vector; they are placed at the end. If no key is below
  the pivot, keys equal to it are split off instead, so duplicates terminate.
- **Base case:** up to 256 keys are sorted in registers by a sorting network on
  columns (no shuffles), bitonic merges for the rest, and a transpose.
- **Fallback:** after 2·log2(n) unbalanced levels, `std::sort` finishes, so the
  worst case stays O(n log n).
- **Dispatch:** each instruction set's copy of `detail/simd_sort.inl` is
  compiled with a per-function target attribute (`#pragma GCC target` / `clang
  attribute`; MSVC needs none) and selected once by CPUID and XGETBV.
  `RADIXKIT_DISABLE_SIMD` removes it.

`stable_sort` uses the order check (reversing only strictly descending input)
and the LSD core, but none of the other shortcuts, because they reorder ties.
Inputs under 128 elements use `std::sort` or `std::stable_sort`.

## Selection

Ranks near either end (within n/1024 of it) use a small heap kept inside the
input; a vectorizable block test against the heap maximum skips most elements.
Other ranks depend on the element type:

- **Plain keys** (integers and floats) on x86-64 with AVX2 or AVX-512 use a
  vectorized quickselect built on the sort's partition kernel. Each round
  partitions around a sample key near the target's relative rank and keeps
  the side that holds it; a pivot that repeats in the sample also splits off
  its equal keys, so duplicate-heavy input converges. Signed, descending and
  floating-point keys are compared through their order images computed in
  registers (NaNs last), so nothing is rewritten in memory.
- **Records** (and plain keys without vector kernels) first check for input
  already in order. Ranges above 64K elements then take sample selection: two
  sample keys bracketing the target split the range with two block
  partitions (BlockQuicksort style), leaving a few percent that holds the
  target; runs of keys equal to a bracket are split off. The rest is finished
  by MSD radix selection: histogram one digit, follow only the bucket that
  holds the rank.

`partial_sort` selects the first `k` elements and then sorts only that prefix.
None of the selection paths allocates.

## Code layout

| File | Contents |
|---|---|
| `radixkit.hpp` | Includes everything |
| `types.hpp` | Version, `sort_order`, `sort_policy`, `key_value32`/`key_value64` |
| `sort.hpp` | `sort`, `stable_sort` and their `_by_key` forms |
| `selection.hpp` | `nth_element`, `partial_sort`, `top_k` and their `_by_key` forms |
| `detail/key.hpp` | Key and range traits, order-preserving key mappings |
| `detail/compat.hpp` | C++17 stand-ins for `std::span` and `<bit>`; forwards to the standard ones under C++20 |
| `detail/lsd.hpp` | The LSD radix core |
| `detail/adaptive.hpp` | Sampling front ends and shortcuts |
| `detail/dispatch.hpp` | Routing by key type, order and stability |
| `detail/simd_sort.hpp` | CPU detection and AVX-512/AVX2 vector operations |
| `detail/simd_sort.inl` | Vectorized quicksort, included once per instruction set |
| `detail/select.hpp` | Heap, sample and radix selection, and partial sort |

Headers under `detail/` are internal and may change in any release.
