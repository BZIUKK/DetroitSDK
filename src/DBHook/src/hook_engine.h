#pragma once

#include <cstddef>

// Hook engine: a thin, CFG-aware wrapper over MinHook (vendored, BSD-2).
//
// Responsibilities:
//   - one-time MinHook init/uninit;
//   - create + enable detours at arbitrary addresses (function entries and
//     mid-function instruction boundaries alike), returning the trampoline;
//   - register detour code as a valid CFG call target when the process enables
//     Control Flow Guard;
//   - track installed hooks by name so they can be reported and disabled.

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

// Disable every installed hook but keep the hooks and their trampolines
// registered. This is the safe live-teardown path: MinHook refuses to patch
// under a thread inside the target, new entries stop, and an in-flight detour
// can still reach a valid trampoline. The hooks stay until the process exits.
void HookDisableAll();

std::size_t HookCount();

// OR of the bits of every currently enabled hook. `HookDisableAll` clears them;
// `HookSetEnabled` maintains them. Used to report the real mask rather than the
// last requested one.
unsigned HookEnabledBits();

// True when the host process enforces Control Flow Guard.
bool CfgEnforced();

// Best-effort: mark `count` addresses as valid indirect-call targets. No-op
// when CFG is not enforced. Returns the number of addresses accepted.
std::size_t CfgNoteCallTargets(void* const* addrs, std::size_t count);

const char* LastHookError();

}  // namespace dbh
