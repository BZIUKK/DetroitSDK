#include <cstdint>

#include "check.h"
#include "guard.h"
#include "tests.h"

namespace {

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
void FaultOnce(void*) {
  // A real access violation, not a C++ exception: the guard must recover it.
  // Use a runtime-zero value so the compiler cannot diagnose the write as
  // undefined behaviour and optimise it away.
  const std::uintptr_t zero = 0;
  *reinterpret_cast<volatile int*>(zero) = 1;
}

}  // namespace

void RunGuardTests() {
  using namespace dbh;

  // The bookkeeping tests below run before GuardInstall(), so the DBHook image
  // range is empty and only explicitly registered code ranges match.
  constexpr std::uintptr_t base = 0x10000000;
  CHECK(!GuardCoversAddress(base));

  CHECK(GuardAddCodeRange(base, base + 0x2000));
  CHECK(GuardCoversAddress(base));
  CHECK(GuardCoversAddress(base + 0x1fff));
  CHECK(!GuardCoversAddress(base + 0x2000));
  CHECK(!GuardCoversAddress(base - 1));

  // Re-registering the same range is idempotent; the same begin with a
  // different end is rejected rather than silently resized.
  CHECK(GuardAddCodeRange(base, base + 0x2000));
  CHECK(!GuardAddCodeRange(base, base + 0x4000));

  // Invalid ranges are rejected.
  CHECK(!GuardAddCodeRange(0, base));
  CHECK(!GuardAddCodeRange(base + 0x3000, base + 0x3000));

  // A second range is independent of the first.
  CHECK(GuardAddCodeRange(base + 0x4000, base + 0x5000));
  CHECK(GuardCoversAddress(base + 0x4000));
  CHECK(!GuardCoversAddress(base + 0x5000));

  // Exercise the actual recovery path once, not just the range table. This test
  // binary contains guard.cpp, so GuardInstall() treats the test image as the
  // guarded module and a fault in FaultOnce() takes the same VEH path as a
  // faulting hook or plugin callback.
  const std::uint64_t faults_before = GuardFaultCount();
  const bool installed = GuardInstall();
  CHECK(installed);
  if (installed) {
    CHECK(GuardEnabled());
    CHECK(!GuardRun(&FaultOnce, nullptr));
    CHECK_EQ(GuardFaultCount(), faults_before + 1);
    GuardSetEnabled(false);
  }
}
