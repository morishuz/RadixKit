# Design

RadixKit sorts by the bits of the key instead of by comparisons. This page
explains how it is put together; you do not need it to use the library.

## One unsigned core

Every key type is mapped to an unsigned integer of the same width whose order
matches the key order: signed integers flip the sign bit, floats flip the sign
bit or all bits depending on sign, and descending order inverts the result. The
kernels therefore only ever sort unsigned 32- and 64-bit digits. Plain integer
arrays are rewritten in place to these images and restored afterwards; plain
floats sorted ascending by the SIMD quicksort are converted inside the kernel
instead (below). Records are moved whole, never rebuilt from the mapped key, so
payloads and float bits are preserved exactly.

## Full sorts

All full sorts run one LSD (least significant digit first) radix core:

1. Read the input once and build histograms for every 11-bit digit, using
   several independent counter lanes to avoid store stalls.
2. Skip digits that are the same in every key.
3. Scatter the remaining digits, alternating between the input and one scratch
   buffer.

Before that, every full sort samples for input that is already sorted or
reversed, and finishes it with a bounded insertion pass or a reversal (inputs
under 4,096 elements get a linear order check instead). When the sample is
mostly ascending, unstable sorts pull the misplaced keys out in one pass (each
kept key must be ordered against the last kept key and its successor), radix
sort just those, and merge them back from the end. For records and 64-bit plain
keys, a front end also samples for other shortcuts: a dominant repeated key,
counting for narrow ranges (for records, also with the few keys outside a
sampled dense range set aside and sorted separately, which suits heavy-tailed
keys), small
dictionaries, or an MSD (most significant digit) split followed by LSD passes
per bucket. Samples only choose a strategy; correctness never depends on them.
`sort_policy::adaptive` enables a similar front end for plain integers.

Records below 256K elements with a 64-bit key, or below 2K with a 32-bit key,
skip the radix passes on AVX-512: each key, shifted down if needed, is packed
above the record's index into one `uint64_t`, those words are sorted by the
SIMD quicksort, and the records are gathered in that order. Equal packed keys
stay in index order, so this is stable; runs whose shifted-out low bits differ
are repaired by insertion (or radix sorted if that would take too long).

## SIMD quicksort for plain keys

Plain keys (integers and floats, mapped to unsigned images like every other
key) skip the radix core on x86-64 with AVX-512, or with AVX2 for 32-bit keys,
after the same order and shortcut checks. Equal plain keys are
indistinguishable, so the unstable quicksort also serves `stable_sort`.

- **Pivot:** three (or, above 16K keys, five) whole vectors are loaded at
  pseudo-random offsets, reduced to per-lane medians, and the median lane of
  that vector is the pivot. Everything stays in registers.
- **Partition:** each vector is compared with the pivot and its two halves are
  stored to the left and right ends with compress (AVX-512; straight to memory
  on Intel, where that is faster, and through a register elsewhere, because it
  is very slow on AMD Zen 4) or a table-driven permute (AVX2). Eight vectors
  are read per step on large ranges, four on small ones. The first and last
  vectors are held back so every store has room; they are placed at the end.
- **Duplicates:** when the pivot is the smallest sampled key, keys <= pivot go
  left, and when it is the largest, keys < pivot go left; in those two cases
  the partition pass also tracks the range's minimum and maximum, so a side
  made only of pivot keys is finished without another pass.
- **Base case:** up to 256 keys are sorted in registers by a sorting network on
  columns (no shuffles), bitonic merges for the rest, and a transpose. Partial
  vectors are read and written with masked loads and stores.
- **Floats:** for ascending `float`/`double`, the first partition pass converts
  IEEE 754 bit patterns to order images as it reads them, and each finished
  piece is converted back as it is stored, so no separate conversion passes
  run. NaNs sort by their images; negative ones are rotated to the end
  afterwards. `stable_sort` uses this path only when there are no NaNs.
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
