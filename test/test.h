/*
 * Minimal host-side test helpers. Each test_*.c is its own executable whose
 * main() runs the checks and returns TEST_RESULT(); ctest treats a non-zero
 * exit code as failure.
 */
#ifndef TEST_H
#define TEST_H

#include <stdio.h>
#include <string.h>

static int test_failures = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
      test_failures++;                                                         \
    }                                                                          \
  } while (0)

#define CHECK_EQ_INT(actual, expected)                                         \
  do {                                                                         \
    long long a_ = (long long)(actual), e_ = (long long)(expected);            \
    if (a_ != e_) {                                                            \
      fprintf(stderr, "%s:%d: %s == %lld, expected %lld\n", __FILE__,          \
              __LINE__, #actual, a_, e_);                                      \
      test_failures++;                                                         \
    }                                                                          \
  } while (0)

#define CHECK_EQ_STR(actual, expected)                                         \
  do {                                                                         \
    const char *a_ = (actual), *e_ = (expected);                               \
    if (strcmp(a_, e_) != 0) {                                                 \
      fprintf(stderr, "%s:%d: %s == \"%s\", expected \"%s\"\n", __FILE__,      \
              __LINE__, #actual, a_, e_);                                      \
      test_failures++;                                                         \
    }                                                                          \
  } while (0)

#define TEST_RESULT()                                                          \
  (test_failures == 0                                                          \
       ? (printf("OK\n"), 0)                                                   \
       : (fprintf(stderr, "%d check(s) failed\n", test_failures), 1))

#endif
