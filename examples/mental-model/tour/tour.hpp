// tour.hpp - a check that reports and counts, shared by the tour programs.
#pragma once

#include <cstdio>

inline int g_failures = 0;

#define CHECK(condition)                                                    \
  do {                                                                      \
    if (!(condition)) {                                                     \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #condition);      \
      ++g_failures;                                                         \
    }                                                                       \
  } while (false)

inline int tour_result(const char* name) {
  if (g_failures == 0) std::printf("%s: all checks pass\n", name);
  return g_failures == 0 ? 0 : 1;
}
