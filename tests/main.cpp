// Runs the tests.
//
//   build/tests            all of them
//   build/tests PART OF    every OF-th test, starting at PART (from 0), so that
//                          `make test` can run several programs side by side

#include <chrono>
#include <cstdlib>

#include "test.h"

int main(int argc, char** argv) {
    const int of = argc > 2 ? std::atoi(argv[2]) : 1, part = argc > 2 ? std::atoi(argv[1]) : 0;
    if (of < 1 || part < 0 || part >= of) return std::fprintf(stderr, "usage: tests [PART OF]\n"), 2;
    int run = 0, failed = 0;
    for (size_t i = static_cast<size_t>(part); i < testing::registry().size(); i += static_cast<size_t>(of)) {
        const auto& c = testing::registry()[i];
        const int before = testing::failures();
        const auto start = std::chrono::steady_clock::now();
        c.fn();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const bool ok = testing::failures() == before;
        std::printf("%s  %s (%.1f s)\n", ok ? "ok  " : "FAIL", c.name.c_str(), seconds);
        std::fflush(stdout);
        ++run, failed += !ok;
    }
    std::printf("%d tests, %d failed\n", run, failed);
    return failed == 0 ? 0 : 1;
}
