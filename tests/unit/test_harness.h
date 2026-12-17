#ifndef TEST_HARNESS_H
#define TEST_HARNESS_H

#include <stdio.h>
#include <stdlib.h>

static int _tests_run = 0;
static int _tests_failed = 0;

#define TEST_ASSERT(cond) do { \
    _tests_run++; \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL: %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        _tests_failed++; \
    } \
} while (0)

#define TEST_ASSERT_EQ(a, b) do { \
    _tests_run++; \
    long long _a = (long long)(a); \
    long long _b = (long long)(b); \
    if (_a != _b) { \
        fprintf(stderr, "  FAIL: %s:%d: %s (%lld) != %s (%lld)\n", \
                __FILE__, __LINE__, #a, _a, #b, _b); \
        _tests_failed++; \
    } \
} while (0)

#define RUN_TEST(fn) do { \
    fprintf(stderr, "[ RUN  ] %s\n", #fn); \
    fn(); \
} while (0)

#define TEST_SUMMARY() do { \
    fprintf(stderr, "\n%d assertion(s), %d failure(s)\n", _tests_run, _tests_failed); \
    return (_tests_failed == 0) ? 0 : 1; \
} while (0)

#endif /* TEST_HARNESS_H */