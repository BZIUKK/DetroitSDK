#include <windows.h>

#include <cstdint>
#include <cstring>

#include "check.h"
#include "process_util.h"
#include "tests.h"

void RunProcessUtilTests() {
  SYSTEM_INFO si{};
  GetSystemInfo(&si);
  const std::size_t page = si.dwPageSize ? si.dwPageSize : 0x1000;

  void* mem = VirtualAlloc(nullptr, page, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  CHECK(mem != nullptr);
  if (mem == nullptr) return;
  std::memset(mem, 0x41, 16);

  // An execute-only page must not be treated as readable data: a memcpy from it
  // faults even though the page is committed.
  DWORD old = 0;
  CHECK(VirtualProtect(mem, page, PAGE_EXECUTE, &old) != 0);
  CHECK(!dbh::IsReadable(mem, 16));
  CHECK(!dbh::FreshReadable(reinterpret_cast<std::uintptr_t>(mem), 16));

  // Execute-read is both readable and executable; this is the normal code-page
  // shape used by OwnerLooksLiveRaw.
  CHECK(VirtualProtect(mem, page, PAGE_EXECUTE_READ, &old) != 0);
  CHECK(dbh::IsReadable(mem, 16));
  CHECK(dbh::FreshReadable(reinterpret_cast<std::uintptr_t>(mem), 16));

  // PAGE_READONLY is data-readable but not executable.
  CHECK(VirtualProtect(mem, page, PAGE_READONLY, &old) != 0);
  CHECK(dbh::IsReadable(mem, 16));
  CHECK(dbh::FreshReadable(reinterpret_cast<std::uintptr_t>(mem), 16));

  // OwnerLooksLiveRaw must follow the engine's two pointer hops and require the
  // final target to be executable module memory. This is the regression test for
  // a stale vtable pointing at .rdata instead of code.
  struct FakeOwner {
    std::uintptr_t pad;
    std::uintptr_t vtbl;
  };
  struct FakeVtable {
    std::uintptr_t pad;
    std::uintptr_t fn;
  };
  FakeOwner owner{0, 0};
  FakeVtable vtbl{0, reinterpret_cast<std::uintptr_t>(&RunProcessUtilTests)};
  owner.vtbl = reinterpret_cast<std::uintptr_t>(&vtbl);
  CHECK(dbh::OwnerLooksLiveRaw(reinterpret_cast<std::uintptr_t>(&owner)));

  static const char kData[] = "DBHook owner-liveness data page";
  vtbl.fn = reinterpret_cast<std::uintptr_t>(kData);
  CHECK(!dbh::OwnerLooksLiveRaw(reinterpret_cast<std::uintptr_t>(&owner)));

  VirtualFree(mem, 0, MEM_RELEASE);
}
