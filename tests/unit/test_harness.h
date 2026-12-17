/*
 * test_harness.h - minimal macros for the unit tests (M6).
 *
 * A failed check prints its location and the test program carries on;
 * TEST_SUMMARY() then makes main() return 1, so "make test" stops.
 */
#ifndef LANTASKER_TEST_HARNESS_H
#define LANTASKER_TEST_HARNESS_H

#include <stdio.h>

static int test_failures;

#define TEST_ASSERT(condition)                                              \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__,      \
                    #condition);                                            \
            test_failures++;                                                \
        }                                                                   \
    } while (0)

#define TEST_ASSERT_EQ(actual, expected)                                    \
    do {                                                                    \
        long long actual_value = (long long)(actual);                       \
        long long expected_value = (long long)(expected);                   \
        if (actual_value != expected_value) {                               \
            fprintf(stderr, "%s:%d: failed: %s is %lld, expected %lld\n",   \
                    __FILE__, __LINE__, #actual, actual_value,              \
                    expected_value);                                        \
            test_failures++;                                                \
        }                                                                   \
    } while (0)

#define RUN_TEST(test_function)                                             \
    do {                                                                    \
        printf("  %s\n", #test_function);                                   \
        test_function();                                                    \
    } while (0)

/* Use as the last line of main(). */
#define TEST_SUMMARY()                                                      \
    do {                                                                    \
        printf("%s: %s\n", __FILE__, test_failures ? "FAILED" : "ok");      \
        return test_failures ? 1 : 0;                                       \
    } while (0)

#endif /* LANTASKER_TEST_HARNESS_H */
