#include "perf.h"
#include <windows.h>

namespace dbh {
LONGLONG PerfFreq() {
  static LONGLONG freq = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
  }();
  return freq;
}
LONGLONG PerfNow() {
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return c.QuadPart;
}
std::uint64_t PerfUs(LONGLONG a, LONGLONG b) {
  const LONGLONG f = PerfFreq();
  if (b <= a || f <= 0) return 0;
  return static_cast<std::uint64_t>(((b - a) * 1000000) / f);
}
}
