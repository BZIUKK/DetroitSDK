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

// Record the engine call the hook is about to make, so that a fault arriving
// from *outside* DBHook can be logged with the call that was running. This is
// the one thing the game's own minidumps cannot recover: they capture the thread
// stacks and the faulting code page, but not the Lua heap the arguments live in.
//
// Called on every hooked call, so it is a handful of plain stores (no lock, no
// allocation); the reader retries until it sees a consistent sequence.
void GuardNoteCall(std::uintptr_t svc, int nargs, std::uint32_t frame, const char* method);

}  // namespace dbh
