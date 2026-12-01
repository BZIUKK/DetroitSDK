#pragma once

#include <cstdint>

// Crash guard for hook bodies.
//
// A first-chance vectored exception handler watches for faults whose faulting
// RIP falls inside the DBHook module image or a registered plugin image. When a
// hook body is running under GuardRun(), such a fault is logged and control is
// unwound straight to the caller of GuardRun() - the rest of the body and its
// epilogue are skipped and GuardRun() returns false. The caller is expected to
// fall back to calling the original function uninstrumented. This is a
// best-effort safety net (it restores RSP/RIP and the caller's non-volatile
// registers, not the full unwind state), not a substitute for correct hook code.
//
// Faults raised outside DBHook.dll are normally left to the game untouched. The
// one exception is GuardRunRecoveringForeign() with `allow_foreign`: an opted-in
// frame also recovers an access violation (never stack growth, never a C++
// exception the engine raises on purpose) raised inside an engine call the body
// made, so a mod-issued CppCall that faults becomes a Lua error instead of a
// crash.

namespace dbh {

bool GuardInstall();
void GuardUninstall();

// True while the guard is installed and enabled. Reflects configuration, not
// whether any thread currently has an armed GuardRun frame.
bool GuardEnabled();

// Enable/disable the guard at runtime. Disabling removes the vectored handler
// and turns GuardRun into a direct call, so its cost can be isolated during
// overhead experiments. Only safe to disable when no other thread is inside
// GuardRun: a frame armed at that moment loses its handler mid-body, and a fault
// in it then propagates instead of being recovered.
void GuardSetEnabled(bool enabled);

// Run `body(ctx)`. Returns true when it completed normally; false when a fault
// inside DBHook (or a registered plugin image) was trapped and the body
// abandoned.
bool GuardRun(void (*body)(void*), void* ctx);

// Register a code range as guarded. The plugin host registers each loaded
// plugin image so a fault in plugin code running under an armed GuardRun() is
// recovered the same way as a DBHook fault. Registration is process-lifetime
// (plugins are never unloaded), thread-safe, and intended for startup.
// Returns false for an invalid range (begin == 0 or end <= begin), a duplicate
// begin with a different end, or a full table.
bool GuardAddCodeRange(std::uintptr_t begin, std::uintptr_t end);

// True when `rip` lies inside DBHook or a registered code range. Exposed for
// diagnostics and tests; the fault handler uses the same check.
bool GuardCoversAddress(std::uintptr_t rip);

// Like GuardRun(), but when `allow_foreign` is true the frame also recovers a
// fault raised *outside* DBHook while the body runs - i.e. inside an engine call
// the body made. This is what turns a mod-issued CppCall that faults inside the
// engine into a Lua error instead of a crash: without it, only faults whose RIP
// is in DBHook.dll are recovered, and an engine fault propagates.
//
// A foreign fault is only recovered for an armed frame that opted in, and only
// for an access violation that is not stack growth (the latter is a fault the
// kernel commits and retries, not a crash). The body abandoned this way is
// still reported through GuardRun()'s false return.
bool GuardRunRecoveringForeign(void (*body)(void*), void* ctx, bool allow_foreign);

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
