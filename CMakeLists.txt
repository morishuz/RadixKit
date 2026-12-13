cmake_minimum_required(VERSION 3.20)
# The version lives in one place: the macros in include/radixkit/types.hpp.
file(STRINGS include/radixkit/types.hpp radixkit_version_lines
     REGEX "^#define RADIXKIT_VERSION_(MAJOR|MINOR|PATCH) ")
foreach(part MAJOR MINOR PATCH)
  string(REGEX REPLACE ".*RADIXKIT_VERSION_${part} ([0-9]+).*" "\\1" radixkit_${part}
         "${radixkit_version_lines}")
endforeach()
project(radixkit VERSION ${radixkit_MAJOR}.${radixkit_MINOR}.${radixkit_PATCH} LANGUAGES CXX)

set(RADIXKIT_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
  set(RADIXKIT_TOP_LEVEL ON)
endif()
option(RADIXKIT_BUILD_TESTS "Build library correctness tests" ${RADIXKIT_TOP_LEVEL})
option(RADIXKIT_BUILD_EXAMPLES "Build the library usage example" ${RADIXKIT_TOP_LEVEL})
option(RADIXKIT_BUILD_BENCHMARKS "Build benchmark runners and bundled baselines" OFF)
option(RADIXKIT_BUILD_STRESS_TESTS "Build sustained differential sorting tests" OFF)
option(RADIXKIT_BUILD_FUZZERS "Build the libFuzzer differential target (Clang only)" OFF)
option(RADIXKIT_NATIVE_BENCHMARKS "Tune every benchmark competitor for this CPU" OFF)
option(RADIXKIT_BENCH_VQSORT "Download Google Highway and add vqsort to the sort benchmark" OFF)

add_library(radixkit INTERFACE)
add_library(radixkit::radixkit ALIAS radixkit)
include(GNUInstallDirs)
target_compile_features(radixkit INTERFACE cxx_std_17)
# RADIXKIT_SINGLE_HEADER (a path; relative paths are from the source directory)
# builds the tests, stress tests and example against a
# generated radixkit.hpp (scripts/amalgamate.py) instead of the include tree:
# each public header name becomes a stub that includes the single file.
set(RADIXKIT_SINGLE_HEADER "" CACHE FILEPATH
  "Test this amalgamated radixkit.hpp instead of the include tree")
if(RADIXKIT_SINGLE_HEADER)
  if(NOT RADIXKIT_TOP_LEVEL)
    message(FATAL_ERROR "RADIXKIT_SINGLE_HEADER is only for testing RadixKit itself")
  endif()
  get_filename_component(radixkit_single "${RADIXKIT_SINGLE_HEADER}" ABSOLUTE)
  if(NOT EXISTS "${radixkit_single}")
    message(FATAL_ERROR "RADIXKIT_SINGLE_HEADER not found: ${radixkit_single}")
  endif()
  set(radixkit_include_dir ${CMAKE_CURRENT_BINARY_DIR}/single_header)
  configure_file("${radixkit_single}" ${radixkit_include_dir}/radixkit_single.hpp COPYONLY)
  file(GLOB radixkit_public_headers RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/include/radixkit
       ${CMAKE_CURRENT_SOURCE_DIR}/include/radixkit/*.hpp)
  foreach(name IN LISTS radixkit_public_headers)
    file(WRITE ${radixkit_include_dir}/radixkit/${name}
         "#include \"../radixkit_single.hpp\"\n")
  endforeach()
  message(STATUS "Testing the single header ${radixkit_single}")
else()
  set(radixkit_include_dir ${CMAKE_CURRENT_SOURCE_DIR}/include)
endif()
target_include_directories(radixkit INTERFACE
  $<BUILD_INTERFACE:${radixkit_include_dir}>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

include(CMakePackageConfigHelpers)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/radixkit)
install(TARGETS radixkit EXPORT radixkitTargets)
install(DIRECTORY include/radixkit DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT radixkitTargets NAMESPACE radixkit:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/radixkit)
configure_package_config_file(cmake/radixkitConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/radixkitConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/radixkit)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/radixkitConfigVersion.cmake
  VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion ARCH_INDEPENDENT)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/radixkitConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/radixkitConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/radixkit)

# The library needs C++17. Development targets default to C++20 because the
# test suites use std::span and concepts; radixkit_cxx17_test and the example
# pin C++17 so the headers stay C++17-clean.
function(radixkit_executable target source)
  cmake_parse_arguments(PARSE_ARGV 2 arg "" "STANDARD" "")
  if(NOT arg_STANDARD)
    set(arg_STANDARD 20)
  endif()
  add_executable(${target} ${source})
  target_link_libraries(${target} PRIVATE radixkit::radixkit)
  set_target_properties(${target} PROPERTIES CXX_STANDARD ${arg_STANDARD}
    CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

if(RADIXKIT_BUILD_TESTS)
  enable_testing()
  # One binary holds every suite; ctest runs each suite as its own test.
  set(radixkit_suites api sort sort64 sort64_adaptive adaptive_policy key_types selection top_k
      fuzz_smoke shortcuts simd)
  radixkit_executable(radixkit_tests tests/main.cpp)
  target_sources(radixkit_tests PRIVATE
    tests/api_test.cpp tests/sort_test.cpp tests/sort64_test.cpp tests/sort64_adaptive_test.cpp
    tests/adaptive_policy_test.cpp tests/key_types_test.cpp tests/selection_test.cpp
    tests/topk_test.cpp tests/shortcut_test.cpp tests/simd_test.cpp tests/fuzz_smoke_test.cpp tests/fuzz/fuzz_operations.cpp)
  foreach(suite IN LISTS radixkit_suites)
    add_test(NAME radixkit_${suite} COMMAND radixkit_tests ${suite})
  endforeach()
  radixkit_executable(radixkit_cxx17_test tests/cxx17_test.cpp STANDARD 17)
  add_test(NAME radixkit_cxx17 COMMAND radixkit_cxx17_test)
endif()

if(RADIXKIT_BUILD_EXAMPLES)
  radixkit_executable(radixkit_example examples/basic.cpp STANDARD 17)
endif()

if(RADIXKIT_BUILD_STRESS_TESTS)
  radixkit_executable(radixkit_adaptive_stress tests/stress/adaptive_stress.cpp)
  radixkit_executable(radixkit_allocation_failure_test tests/stress/allocation_failure_test.cpp)
  radixkit_executable(radixkit_partition_boundary_test tests/stress/partition_boundary_test.cpp)
  if(RADIXKIT_BUILD_TESTS)
    add_test(NAME radixkit_stress_smoke COMMAND radixkit_adaptive_stress --cases 1000 --max-size 65537)
    add_test(NAME radixkit_allocation_failures COMMAND radixkit_allocation_failure_test)
    add_test(NAME radixkit_partition_boundaries COMMAND radixkit_partition_boundary_test)
  endif()
endif()

if(RADIXKIT_BUILD_FUZZERS)
  radixkit_executable(radixkit_fuzz tests/fuzz/fuzz_operations.cpp)
  target_compile_options(radixkit_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
  target_link_options(radixkit_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

# Benchmark dependencies are optional and never installed with the library.
if(RADIXKIT_BUILD_BENCHMARKS)
  radixkit_executable(radixkit_sort_bench bench/sort_benchmark.cpp)
  radixkit_executable(radixkit_selection_bench bench/selection_benchmark.cpp)
  target_include_directories(radixkit_sort_bench SYSTEM PRIVATE third_party/ska_sort)
  if(RADIXKIT_BENCH_VQSORT)
    # vqsort (Highway's vectorized quicksort) dispatches to the best SIMD
    # target at run time, like RadixKit, so it needs no -march flags either.
    include(FetchContent)
    set(HWY_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
    set(HWY_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(HWY_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(HWY_ENABLE_CONTRIB ON CACHE BOOL "" FORCE)
    FetchContent_Declare(highway
      GIT_REPOSITORY https://github.com/google/highway.git
      GIT_TAG 1.3.0
      GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(highway)
    target_link_libraries(radixkit_sort_bench PRIVATE hwy hwy_contrib)
    # Treat Highway's headers as system headers so our warning flags skip them.
    get_target_property(radixkit_hwy_includes hwy INTERFACE_INCLUDE_DIRECTORIES)
    target_include_directories(radixkit_sort_bench SYSTEM PRIVATE ${radixkit_hwy_includes})
    target_compile_definitions(radixkit_sort_bench PRIVATE RADIXKIT_BENCH_HAVE_VQSORT=1)
  endif()
  if(RADIXKIT_NATIVE_BENCHMARKS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(radixkit_sort_bench PRIVATE -march=native)
    target_compile_options(radixkit_selection_bench PRIVATE -march=native)
  endif()
endif()
