// Offline check for the owner-liveness probe added for S21.
//
// The probe lives in hooks.cpp and is only exercised against the running game,
// so this mirrors the same two-step criterion against synthetic objects and
// asserts the accept/reject outcome. It exists because the failure modes are
// asymmetric: accepting a freed owner crashes the game, while rejecting a live
// one only costs a read, so the boundary has to be visible in a test rather than
// discovered live.
//
// Build (not part of the DLL build):
//   g++ -O1 -o probe_check.exe tools/probe_check.cpp
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

bool FreshReadable(std::uintptr_t addr, std::size_t len) {
  if (addr < 0x10000) return false;
  std::uintptr_t p = addr;
  const std::uintptr_t end = addr + len;
  while (p < end) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(p), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) return false;
    const std::uintptr_t region_end =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (region_end <= p) return false;
    p = region_end;
  }
  return true;
}

bool OwnerLooksLiveRaw(std::uintptr_t owner) {
  if (!FreshReadable(owner, 16)) return false;
  std::uintptr_t vtbl = 0;
  std::memcpy(&vtbl, reinterpret_cast<const void*>(owner + 8), sizeof(vtbl));
  if (vtbl < 0x10000 || (vtbl & 7u) != 0) return false;
  if (!FreshReadable(vtbl, 16)) return false;
  std::uintptr_t fn = 0;
  std::memcpy(&fn, reinterpret_cast<const void*>(vtbl + 8), sizeof(fn));
  if (!FreshReadable(fn, 8)) return false;
  MEMORY_BASIC_INFORMATION mbi{};
  if (VirtualQuery(reinterpret_cast<LPCVOID>(fn), &mbi, sizeof(mbi)) == 0) return false;
  return mbi.Type == MEM_IMAGE;
}

void RealCodeTarget() {}

void* Alloc(std::size_t n) {
  return VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

void* BuildObject(std::uintptr_t fn) {
  auto* obj = static_cast<std::uint8_t*>(Alloc(0x1000));
  auto* tbl = static_cast<std::uint8_t*>(Alloc(0x1000));
  std::memcpy(obj + 8, &tbl, sizeof(tbl));
  std::memcpy(tbl + 8, &fn, sizeof(fn));
  return obj;
}

int failures = 0;

void Check(const char* what, std::uintptr_t owner, bool want) {
  const bool got = OwnerLooksLiveRaw(owner);
  const char* verdict = (got == want) ? "ok  " : "FAIL";
  if (got != want) ++failures;
  std::printf("  %s  %-46s expect=%-5s got=%-5s\n", verdict, what,
              want ? "live" : "dead", got ? "live" : "dead");
}

}  // namespace

int main() {
  std::printf("owner-liveness probe (S21)\n");

  // The crash case from the 00:07 session: an object that has been released.
  void* freed = BuildObject(reinterpret_cast<std::uintptr_t>(&RealCodeTarget));
  VirtualFree(freed, 0, MEM_RELEASE);
  Check("released object (the 0.6.0 crash)", reinterpret_cast<std::uintptr_t>(freed), false);

  // A live object whose call target is real module code.
  void* live = BuildObject(reinterpret_cast<std::uintptr_t>(&RealCodeTarget));
  Check("live object, code target in a module",
        reinterpret_cast<std::uintptr_t>(live), true);

  Check("null", 0, false);
  Check("tiny address", 0x1000, false);
  Check("unmapped high address", 0x00007F0000000000ull, false);

  // Mapped, but the +8 slot holds junk rather than a pointer.
  auto* junk = static_cast<std::uint8_t*>(Alloc(0x1000));
  const std::uintptr_t notaptr = 0x1234;
  std::memcpy(junk + 8, &notaptr, sizeof(notaptr));
  Check("mapped object with junk at +8", reinterpret_cast<std::uintptr_t>(junk), false);

  // Reused block: +8 points at readable memory whose +8 is *not* code, which is
  // what a heap block recycled into data tends to look like.
  auto* reused = static_cast<std::uint8_t*>(Alloc(0x1000));
  auto* cold = static_cast<std::uint8_t*>(Alloc(0x1000));
  const std::uintptr_t cold_value = 0xDEADBEEF;
  std::memcpy(cold + 8, &cold_value, sizeof(cold_value));
  std::memcpy(reused + 8, &cold, sizeof(cold));
  Check("reused block pointing at cold data",
        reinterpret_cast<std::uintptr_t>(reused), false);

  // ...and the same shape with a data pointer instead of a code pointer.
  auto* data_target = static_cast<std::uint8_t*>(Alloc(0x1000));
  std::memcpy(cold + 8, &data_target, sizeof(data_target));
  Check("reused block pointing at a data page",
        reinterpret_cast<std::uintptr_t>(reused), false);

  std::printf("%s\n", failures == 0 ? "all cases passed" : "FAILURES");
  return failures == 0 ? 0 : 1;
}
