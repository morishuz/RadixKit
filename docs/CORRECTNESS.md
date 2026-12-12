# Correctness validation

Run the ordinary and stress tests with:

```sh
cmake -S . -B build-check -DCMAKE_BUILD_TYPE=Release -DRADIXKIT_BUILD_STRESS_TESTS=ON
cmake --build build-check --parallel 2
ctest --test-dir build-check --output-on-failure
./build-check/radixkit_adaptive_stress --seed 2026091104 --cases 2000 --max-size 65537
```

All suites live in one binary, `radixkit_tests`, built from `tests/*_test.cpp`
with shared reference helpers in `tests/support.hpp`. Each suite is its own
ctest entry; run one directly with `./build-check/radixkit_tests key_types`.

Tests compare against full `std::sort` references, check both nth-element
partitions, verify selected prefixes, and check the complete input permutation.
Records have unique payload identifiers so a sorted key array alone cannot hide
lost or mismatched payloads. Projected integer records retain their payload bits.

The `key_types` suite covers int32/int64/float/double/uint32/uint64 keys in both
orders across every operation, IEEE special values (signed zeros, infinities,
NaNs of both signs and several payloads, subnormals), and exact-sequence
comparison of `stable_sort`/`stable_sort_by_key` against `std::stable_sort` on
heavily duplicated records. Its references use independently written
comparators, not the library's key encoding.

Coverage includes exhaustive tiny arrays, empty/no-op/out-of-range boundaries,
all active-digit combinations, sparse keys, duplicates, adversarial samples,
radix/heap cutoff boundaries and heap-budget fallback. Allocation injection
checks that selection stays allocation-free and that sort failures preserve
records for retry. Rollback to the original order is not promised.

For Clang or GCC sanitizers, use a separate build:

```sh
cmake -S . -B build-san -DCMAKE_BUILD_TYPE=Debug -DRADIXKIT_BUILD_STRESS_TESTS=ON \
  -DCMAKE_CXX_FLAGS="-O1 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all"
cmake --build build-san --parallel 2
ASAN_OPTIONS=detect_stack_use_after_return=0 ctest --test-dir build-san --output-on-failure
```

Recent sanitizer runtimes enable stack-use-after-return detection by default,
which makes the selection test's reference sorts many times slower (over
14 minutes instead of about 20 seconds with GCC 13); the option above disables it.

`tests/fuzz/fuzz_operations.cpp` is a libFuzzer differential target over every
operation, key type and order, for plain keys and for records with projections
(checking stability and that records are moved, not rebuilt). The
`fuzz_smoke` suite runs it on seeded inputs in every build; CI also fuzzes for
two minutes with Clang:

```sh
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release \
  -DRADIXKIT_BUILD_FUZZERS=ON
cmake --build build-fuzz --target radixkit_fuzz
./build-fuzz/radixkit_fuzz -max_total_time=600 -max_len=65536 corpus/
```

`python3 scripts/check_adaptive_mutations.py` optionally checks that the stress
oracle catches three deliberately broken copies in an ignored build directory.
It does not edit the installed/library sources. `scripts/check_package.py`
checks both relocated installation and add_subdirectory consumers.

Tests reduce risk; they are not a proof of correctness. CI (`.github/workflows/ci.yml`)
runs the Release and ASan/UBSan suites on Linux x86-64 with GCC/libstdc++ and
Clang and on macOS arm64 with Apple Clang, a Release suite on Windows with MSVC,
and the fuzzer. MSan,
small-stack workers and arrays above UINT32_MAX elements remain unvalidated.
Extractor determinism and non-mutation are caller preconditions, as explained in
[the API contract](API.md).
