#pragma once

#include <cstddef>
#include <cstdint>

// Hook engine: a thin, CFG-aware wrapper over MinHook (vendored, BSD-2).
//
// Responsibilities:
//   - one-time MinHook init/uninit;
//   - create + enable detours at arbitrary addresses (function entries and
//     mid-function instruction boundaries alike), returning the trampoline;
//   - register detour code as a valid CFG call target when the process enables
//     Control Flow Guard;
//   - track installed hooks by name so they can be reported and removed.

namespace dbh {

bool HooksInit();
void HooksShutdown();

// Create and immediately enable a hook at `target` (a code address). On success
// `*original` receives the trampoline that runs the displaced instructions and
// continues into the original code. `name` is used only for logging.
bool HookInstall(const char* name, unsigned bit, void* target, void* detour, void** original);

// Enable/disable a previously installed hook (matched by `bit`). Returns false
// when no hook carries that bit. Lets overhead be attributed to one detour.
bool HookSetEnabled(unsigned bit, bool enabled);

// Remove every hook created through this module (safe to call repeatedly).
void HookRemoveAll();

std::size_t HookCount();

// True when the host process enforces Control Flow Guard.
bool CfgEnforced();

// Best-effort: mark `count` addresses as valid indirect-call targets. No-op
// when CFG is not enforced. Returns the number of addresses accepted.
std::size_t CfgNoteCallTargets(void* const* addrs, std::size_t count);

const char* LastHookError();

}  // namespace dbh
