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

`stable_sort` uses the order check (reversing only strictly descending input)
and the LSD core, but none of the other shortcuts, because they reorder ties.
Inputs under 128 elements use `std::sort` or `std::stable_sort`.

## Selection

`nth_element` and `top_k` run an MSD radix select: histogram the top digit,
then follow only the bucket that contains the requested rank. Ranks near either
end use a small heap kept inside the input. Neither allocates.
`partial_sort` selects the first `k` elements and then sorts only that prefix.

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
| `detail/select.hpp` | Radix select, heap select and partial sort |

Headers under `detail/` are internal and may change in any release.
