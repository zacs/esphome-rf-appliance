/* Minimal test helpers for the host DSP tests. SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEST_UTIL_H_
#define TEST_UTIL_H_

#include <stdio.h>
#include <stdlib.h>

static int test_failures = 0;
static int test_checks   = 0;

#define CHECK(cond, ...)                                                                                       \
    do {                                                                                                       \
        test_checks++;                                                                                         \
        if (!(cond)) {                                                                                         \
            test_failures++;                                                                                   \
            fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);                                    \
            fprintf(stderr, __VA_ARGS__);                                                                      \
            fputc('\n', stderr);                                                                               \
        }                                                                                                      \
    } while (0)

#define RUN(test)                                                                                              \
    do {                                                                                                       \
        int before = test_failures;                                                                            \
        test();                                                                                                \
        printf("%s %s\n", test_failures == before ? "ok  " : "FAIL", #test);                                   \
    } while (0)

static inline int test_summary(void)
{
    printf("\n%d checks, %d failed\n", test_checks, test_failures);
    return test_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

#endif
