# Library structure

The API exposes sorting, stable sorting and three selection operations, with the
same contracts for all supported keys and records. Signed, floating-point and
descending keys are encoded as order-preserving unsigned 32/64-bit images, so
every kernel remains unsigned-only. Implementations share key projections
and whole-record movement rather than reconstructing projected records.

| Module | Responsibility |
|---|---|
| `radixkit.hpp` | Includes the whole library |
| `types.hpp` | Version macros, `sort_order`, `sort_policy`, `key_value32`/`key_value64` |
| `sort.hpp` | `sort`, `stable_sort`, `sort_by_key`, `stable_sort_by_key` |
| `selection.hpp` | Rank/count validation and `nth_element`, `partial_sort`, `top_k` (plain and `_by_key`) |
| `detail/key.hpp` | Key and range concepts, order-preserving key encodings, default projection |
| `detail/lsd.hpp` | Stable LSD radix kernels: uint32 key-only, record and MSD-partitioned |
| `detail/adaptive.hpp` | Exact adaptive front ends: order repair, range/bit-mask counting, dictionaries |
| `detail/dispatch.hpp` | Type, order and stability routing for every full sort |
| `detail/select.hpp` | Near-end heap, MSD radix selection and partial sorting |

Everything internal lives in `radixkit::detail`. The supported API is documented
in [API.md](API.md); detail headers are private.

Full sorting and prefix sorting share the dispatcher. Only a built-in identity
projection on plain keys may use key-only reconstruction. Custom projections
preserve every original record, including integer records with payload bits.
Stable sorting uses only the plain LSD record kernel (or `std::stable_sort`
below 128 elements); the adaptive front ends are excluded because they reorder
ties. Plain signed and descending integer arrays are XOR-rewritten in place to
their unsigned images around the key-only kernels.
Every full radix sort runs one LSD core in `lsd.hpp` (`lsd_sort`): count all
digits in one read with independent histogram lanes, skip digits that are
constant across the input, prefix-sum, then scatter with compile-time shifts.
Key-only uint32 arrays, records, run-batched passes, the `size_t`-counter path
for huge inputs and the per-bucket passes of the MSD-first partitioned sort are
instantiations of it. The two adaptive front ends in `adaptive.hpp` (one for
plain integer keys under `sort_policy::adaptive`, one for 64-bit keys and
records by default) share their sampling, equality scan and dominant-key
partition helpers.

Selection follows only the bucket containing the rank. Near-end nth-element
ranks may use a small heap in the input, with a bounded number of replacements
before falling back to radix. Samples elsewhere choose strategies; full checks,
not samples, establish correctness of order, range or duplicate shortcuts.

Tests check public constraints, complete permutations, key/payload associations,
partition boundaries, allocation failures and adversarial distributions. See
[correctness validation](CORRECTNESS.md).
