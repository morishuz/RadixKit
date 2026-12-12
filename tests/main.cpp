// Runs every registered suite, or only the suites named on the command line.
#include "support.hpp"
#include <exception>
#include <iostream>
#include <set>
#include <string>

int main(int argc, char** argv) {
    const std::set<std::string> selected(argv + 1, argv + argc);
    int failed = 0, ran = 0;
    for (const auto& [name, suite] : radixkit_test::suites()) {
        if (!selected.empty() && !selected.contains(name)) continue;
        ++ran;
        int status = 1;
        try {
            status = suite();
        } catch (const std::exception& error) {
            std::cerr << name << ": uncaught exception: " << error.what() << '\n';
        }
        std::cout << (status ? "FAIL " : "ok   ") << name << '\n';
        failed += status != 0;
    }
    if (ran == 0 || ran < static_cast<int>(selected.size())) {
        std::cerr << "unknown suite name\n";
        return 2;
    }
    return failed != 0;
}
