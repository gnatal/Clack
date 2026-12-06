#ifndef CLACK_TEST_UTIL_H
#define CLACK_TEST_UTIL_H

// Minimal dependency-free test harness: CHECK records a failure and keeps
// going so one run reports every broken expectation.

#include <stdio.h>

static int g_test_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            g_test_failures++;                                                   \
        }                                                                        \
    } while (0)

#define RUN_TEST(fn)                            \
    do {                                        \
        fprintf(stderr, "- %s\n", #fn);         \
        fn();                                   \
    } while (0)

static inline int test_finish(const char *suite) {
    if (g_test_failures == 0) {
        fprintf(stderr, "%s: all tests passed\n", suite);
        return 0;
    }
    fprintf(stderr, "%s: %d failure(s)\n", suite, g_test_failures);
    return 1;
}

#endif
