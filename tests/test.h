#pragma once

// Minimal test framework: TEST(name) { CHECK(cond); } registers itself and
// tests/main.cpp runs everything. No external dependency.

#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include <unistd.h>

namespace testing {

struct Case {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<Case>& registry() {
    static std::vector<Case> cases;
    return cases;
}

inline int& failures() {
    static int n = 0;
    return n;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

// The path of a file a test may write. It is this process's own, because `make
// test` runs several copies of the program at once, and it is gone afterwards.
inline std::string scratch(const std::string& name) {
    struct Files {
        std::set<std::string> paths;
        ~Files() {
            for (const auto& path : paths) std::remove(path.c_str());
        }
    };
    static Files files;
    return *files.paths.insert("build/test-" + std::to_string(getpid()) + "-" + name).first;
}

}  // namespace testing

#define TEST(name)                                                    \
    static void test_##name();                                        \
    static testing::Registrar registrar_##name(#name, test_##name);   \
    static void test_##name()

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("    FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            ++testing::failures();                                               \
        }                                                                        \
    } while (0)
