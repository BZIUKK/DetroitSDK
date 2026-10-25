#pragma once
#include <windows.h>
#include <cstdint>

namespace dbh {
LONGLONG PerfFreq();
LONGLONG PerfNow();
std::uint64_t PerfUs(LONGLONG a, LONGLONG b);
}
