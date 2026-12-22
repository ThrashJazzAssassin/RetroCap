#include "TestHarness.h"

#include <cstdio>

int main() {
    const auto& cases = rctest::registry();
    int passed = 0;
    for (const auto& tc : cases) {
        const int before = rctest::failures();
        tc.fn();
        if (rctest::failures() == before) {
            std::printf("[PASS] %s\n", tc.name.c_str());
            ++passed;
        } else {
            std::printf("[FAIL] %s\n", tc.name.c_str());
        }
    }

    std::printf("\nSummary: %d/%zu tests passed, %d assertion failure(s).\n",
                passed, cases.size(), rctest::failures());
    return (rctest::failures() == 0) ? 0 : 1;
}
