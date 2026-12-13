# Contributing

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DRADIXKIT_BUILD_STRESS_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

All suites build into one binary; run a single suite with
`./build/radixkit_tests key_types`. A longer randomized stress run:

```sh
./build/radixkit_adaptive_stress --seed 2026091104 --cases 2000 --max-size 65537
```

The tests compare every operation against the standard library for every key
type and order, and check that no element or payload is lost or mismatched.
Records carry unique IDs, so a correct key order cannot hide a lost payload.

### Sanitizers

```sh
cmake -S . -B build-san -DCMAKE_BUILD_TYPE=Debug -DRADIXKIT_BUILD_STRESS_TESTS=ON \
  -DCMAKE_CXX_FLAGS="-O1 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all"
cmake --build build-san --parallel
ASAN_OPTIONS=detect_stack_use_after_return=0 ctest --test-dir build-san --output-on-failure
```

`detect_stack_use_after_return=0` keeps the selection suite at seconds instead
of many minutes.

### Fuzzing

`tests/fuzz/fuzz_operations.cpp` is a libFuzzer target covering every operation,
key type and order. The `fuzz_smoke` suite runs it on fixed inputs in every build.

```sh
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release \
  -DRADIXKIT_BUILD_FUZZERS=ON
cmake --build build-fuzz --target radixkit_fuzz
./build-fuzz/radixkit_fuzz -max_total_time=600 -max_len=65536 corpus/
```

### Other checks

- `python3 scripts/check_adaptive_mutations.py` confirms the stress test catches
  deliberately broken kernels.
- `python3 scripts/check_package.py` tests installed and `add_subdirectory` use.

### Continuous integration

Every push to `main` and every pull request runs the Release and sanitizer
suites on Linux (GCC, Clang) and macOS (Apple Clang), the Release suite on
Windows (MSVC), a fuzzing run and a `clang-format` check. Each of those test
jobs runs twice: against `include/radixkit`, and against the generated single
header (`-DRADIXKIT_SINGLE_HEADER=build-dist/radixkit.hpp`), so every test,
stress test included, also passes with only the file that releases ship.
`python3 scripts/amalgamate.py --check` does the same locally.

## Code layout and style

The public API is `include/radixkit/{radixkit,types,sort,selection}.hpp`.
Everything else is in `include/radixkit/detail/` under `radixkit::detail`; see
[design](docs/DESIGN.md). Keep experiments out of the installed headers, and
change a default only with benchmark results that show the gain
([performance](docs/PERFORMANCE.md) explains how to run them).

Format C++ with the repository's `.clang-format` (CI uses `clang-format-18`):

```sh
clang-format -i include/radixkit/*.hpp include/radixkit/detail/*.hpp \
  examples/*.cpp bench/*.cpp tests/*.cpp tests/*.hpp tests/*/*.cpp
```

## Releasing

1. Update `RADIXKIT_VERSION_*` in `include/radixkit/types.hpp` (CMake reads the
   version from there) and move the `Unreleased` changelog entries under it.
2. Run the checks:

   ```sh
   python3 scripts/audit_release.py
   python3 scripts/check_package.py
   python3 scripts/amalgamate.py --check
   ```

3. Push a tag such as `v0.2.0`. The release workflow checks that the tag
   matches the version macros, then publishes a GitHub release with the
   single-header `radixkit.hpp` and a source archive.
