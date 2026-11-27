#pragma once

#include <cstdio>

// Minimal assertion helpers for the unit tests. No external framework: the test
// binary is plain C++ so it builds with the same toolchain as DBHook and needs
// nothing beyond the repo. Failures are accumulated rather than thrown, so one
// run reports every broken check instead of stopping at the first.

namespace dbh_test {

inline int g_checks = 0;
inline int g_failures = 0;

inline void Check(bool ok, const char* expr, const char* file, int line) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::printf("FAIL %s:%d: %s\n", file, line, expr);
}

}  // namespace dbh_test

#define CHECK(expr) ::dbh_test::Check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define CHECK_EQ(a, b) ::dbh_test::Check((a) == (b), #a " == " #b, __FILE__, __LINE__)
