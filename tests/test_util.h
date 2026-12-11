#ifndef CLACK_TEST_UTIL_H
#define CLACK_TEST_UTIL_H

// Minimal dependency-free test harness: CHECK records a failure and keeps
// going so one run reports every broken expectation.

#include <errno.h>
#include <stdio.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#endif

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

// usleep() is not in POSIX.1-2008 (glibc hides it under _POSIX_C_SOURCE),
// so tests sleep through this instead.
static inline void test_sleep_us(long usec) {
#if defined(_WIN32)
    Sleep((DWORD)((usec + 999) / 1000));
#else
    struct timespec ts = {0};
    ts.tv_sec = (time_t)(usec / 1000000L);
    ts.tv_nsec = (usec % 1000000L) * 1000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        // Interrupted by a signal: sleep for the remainder.
    }
#endif
}

#endif
