#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace rctest {

struct TestCase {
    std::string name;
    void (*fn)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

inline int& failures() {
    static int count = 0;
    return count;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) {
        registry().push_back({name, fn});
    }
};

inline void expectTrue(bool cond, const char* expr, const char* file, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
        ++failures();
    }
}

inline void expectNear(double a, double b, double eps, const char* expr, const char* file, int line) {
    if (std::fabs(a - b) > eps) {
        std::fprintf(stderr, "FAIL %s:%d: %s (got %.9f, expected %.9f, eps %.9f)\n",
                     file, line, expr, a, b, eps);
        ++failures();
    }
}

} // namespace rctest

#define RC_TEST(name) \
    static void test_##name(); \
    static ::rctest::Registrar reg_##name(#name, &test_##name); \
    static void test_##name()

#define RC_CHECK(expr) ::rctest::expectTrue((expr), #expr, __FILE__, __LINE__)
#define RC_EXPECT_NEAR(a, b, eps) ::rctest::expectNear((a), (b), (eps), #a " ~= " #b, __FILE__, __LINE__)
