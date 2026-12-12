// Runs the fuzz target on seeded random inputs so every build exercises it,
// including compilers without libFuzzer. Structured buffers bias the keys
// towards duplicates, narrow ranges and boundary values.
#include "support.hpp"
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace {
RADIXKIT_TEST_SUITE(fuzz_smoke) {
    std::mt19937_64 rng(20261212);
    std::size_t cases = 0;
    for (unsigned header = 0; header < 6 * 64; ++header) {
        for (std::size_t size : {0, 3, 17, 515, 4099, 20000, 65539}) {
            std::vector<std::uint8_t> input(size);
            const auto style = rng() % 4;
            for (auto& byte : input) {
                const auto r = rng();
                byte = style == 0   ? std::uint8_t(r)                 // arbitrary bits
                       : style == 1 ? std::uint8_t(r % 3)             // few distinct keys
                       : style == 2 ? std::uint8_t(r & 0x81)          // sparse varying bits
                                    : std::uint8_t(r % 2 ? 0xff : 0); // extremes, NaN, -0
            }
            if (size >= 3) {
                input[0] = std::uint8_t(header % 6);
                input[1] = std::uint8_t(header / 6);
                input[2] = std::uint8_t(rng());
            }
            LLVMFuzzerTestOneInput(input.data(), input.size());
            ++cases;
        }
    }
    std::cout << "Passed " << cases << " fuzz-target smoke cases\n";
    return 0;
}
} // namespace
