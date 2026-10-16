#include "process_util.h"

#include <cstring>

namespace dbh {
namespace {

struct Region {
  std::uintptr_t base;
  std::uintptr_t end;
};

// Per-thread cache of validated readable regions. In this host, VirtualQuery is
// far more expensive than a plain read (the engine and its protection layer
// churn the address space, so NtQueryVirtualMemory contends on the address
// space lock). The hot paths re-read the same scheduler addresses every frame,
// so a tiny cache removes essentially all of those queries.
constexpr int kRegionCache = 8;
#if defined(__GNUC__)
thread_local Region t_regions[kRegionCache];
thread_local int t_next_region = 0;
#else
__declspec(thread) Region t_regions[kRegionCache];
__declspec(thread) int t_next_region = 0;
#endif

bool RegionCached(std::uintptr_t addr, std::uintptr_t end) {
  for (int i = 0; i < kRegionCache; ++i) {
    if (t_regions[i].end != 0 && addr >= t_regions[i].base && end <= t_regions[i].end) {
      return true;
    }
  }
  return false;
}

void RegionRemember(std::uintptr_t base, std::uintptr_t end) {
  t_regions[t_next_region] = Region{base, end};
  t_next_region = (t_next_region + 1) % kRegionCache;
}

}  // namespace

std::uintptr_t MainModuleBase() {
  return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
}

std::wstring MainModulePath() {
  wchar_t path[MAX_PATH * 2]{};
  const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  if (n == 0 || n >= std::size(path)) return std::wstring();
  return std::wstring(path, n);
}

bool IsReadable(const void* addr, std::size_t len) {
  if (addr == nullptr || len == 0) return false;
  auto base = reinterpret_cast<std::uintptr_t>(addr);
  const auto end = base + len;

  if (RegionCached(base, end)) return true;

  std::uintptr_t first_base = 0;
  std::uintptr_t first_end = 0;
  while (base < end) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(base), &mbi, sizeof(mbi)) == 0) {
      return false;
    }
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & PAGE_GUARD) != 0) return false;
    if ((mbi.Protect & (PAGE_NOACCESS)) != 0) return false;
    const auto region_end =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (region_end <= base) return false;  // no forward progress
    if (first_base == 0) {
      first_base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
      first_end = region_end;
    }
    base = region_end;
  }

  if (first_base != 0) RegionRemember(first_base, first_end);
  return true;
}

bool SafeReadU32(std::uintptr_t addr, std::uint32_t& out) {
  if (!IsReadable(reinterpret_cast<const void*>(addr), sizeof(out))) return false;
  std::memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(out));
  return true;
}

bool SafeReadPtr(std::uintptr_t addr, std::uintptr_t& out) {
  if (!IsReadable(reinterpret_cast<const void*>(addr), sizeof(out))) return false;
  std::memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(out));
  return true;
}

double MeasureReadCostUs(int iterations) {
  if (iterations <= 0) return 0.0;
  const auto addr = reinterpret_cast<LPCVOID>(GetModuleHandleW(nullptr));
  if (addr == nullptr) return 0.0;

  LARGE_INTEGER freq{}, a{}, b{};
  QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&a);
  volatile SIZE_T sink = 0;
  for (int i = 0; i < iterations; ++i) {
    MEMORY_BASIC_INFORMATION mbi{};
    sink += VirtualQuery(addr, &mbi, sizeof(mbi));
  }
  QueryPerformanceCounter(&b);
  (void)sink;

  if (freq.QuadPart == 0) return 0.0;
  const double us = static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 /
                    static_cast<double>(freq.QuadPart);
  return us / static_cast<double>(iterations);
}

}  // namespace dbh
