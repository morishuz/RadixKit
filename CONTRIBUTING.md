# Contributing

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DRADIXKIT_BUILD_STRESS_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

All test suites build into one binary; run a single suite with
`./build/radixkit_tests key_types`. Sanitizer builds, fuzzing and the mutation
check are described in [correctness validation](docs/CORRECTNESS.md), and
benchmarks in [benchmarking](docs/BENCHMARKING.md).

## Code layout and style

The public API is `include/radixkit/{radixkit,types,sort,selection}.hpp`.
Everything else lives in `include/radixkit/detail/` under `radixkit::detail`
and is described in [architecture](docs/ARCHITECTURE.md). Keep research
variants and tuning experiments out of the installed headers, and change a
default only with benchmark results that show the gain.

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
   single-header `radixkit.hpp` and the deterministic source archive from
   `scripts/package_release.py`.

The source archive contains the headers, CMake integration, examples, tests,
documentation and the optional benchmarks with the vendored ska_sort and its
license. It needs no network access to build.
