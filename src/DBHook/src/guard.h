#pragma once

#include <cstdint>

// Crash guard for hook bodies.
//
// A first-chance vectored exception handler watches for faults whose faulting
// RIP falls inside the DBHook module image. When a hook body is running under
// GuardRun(), such a fault is logged and control is rewound to the recovery
// point in GuardRun, which then reports failure; the caller is expected to
// fall back to calling the original function uninstrumented. This is a
// best-effort safety net (it restores RSP/RIP, not the full unwind state), not
// a substitute for correct hook code.
//
// The guard never interferes with exceptions raised outside DBHook.dll.

namespace dbh {

bool GuardInstall();
void GuardUninstall();

// Enable/disable the guard at runtime. Disabling removes the vectored handler
// and turns GuardRun into a direct call, so its cost can be isolated during
// overhead experiments.
void GuardSetEnabled(bool enabled);

// Run `body(ctx)`. Returns true when it completed normally; false when a fault
// inside DBHook was trapped and the body abandoned.
bool GuardRun(void (*body)(void*), void* ctx);

std::uint64_t GuardFaultCount();

}  // namespace dbh
