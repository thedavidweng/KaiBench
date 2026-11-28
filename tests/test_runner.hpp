#pragma once

#include <chrono>
#include <cstdio>
#include <thread>
#include <cstdlib>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace kaibench::test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        registry().push_back(TestCase{name, std::move(fn)});
    }
};

template <class Predicate>
bool wait_until(Predicate ready, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

inline int run_all() {
    int failures = 0;
    for (const auto& tc : registry()) {
        try {
            tc.fn();
            std::printf("[PASS] %s\n", tc.name.c_str());
        } catch (const std::exception& ex) {
            ++failures;
            std::fprintf(stderr, "[FAIL] %s: %s\n", tc.name.c_str(), ex.what());
        } catch (...) {
            ++failures;
            std::fprintf(stderr, "[FAIL] %s: unknown exception\n", tc.name.c_str());
        }
    }
    std::printf("Ran %zu tests, %d failed\n", registry().size(), failures);
    return failures == 0 ? 0 : 1;
}

}  // namespace kaibench::test

#define KB_TEST(name)                                                              \
    static void kb_test_##name();                                                  \
    static ::kaibench::test::Registrar kb_reg_##name(#name, &kb_test_##name);      \
    static void kb_test_##name()

#define KB_EXPECT_TRUE(cond)                                                       \
    do {                                                                           \
        if (!(cond)) {                                                             \
            throw std::runtime_error(std::string("Expected true: ") + #cond +      \
                                     " at line " + std::to_string(__LINE__));      \
        }                                                                          \
    } while (0)

#define KB_EXPECT_FALSE(cond) KB_EXPECT_TRUE(!(cond))

#define KB_EXPECT_EQ(lhs, rhs)                                                     \
    do {                                                                           \
        if (!((lhs) == (rhs))) {                                                   \
            throw std::runtime_error(std::string("Expected equality: ") + #lhs +   \
                                     " == " + #rhs + " at line " +                 \
                                     std::to_string(__LINE__));                    \
        }                                                                          \
    } while (0)
