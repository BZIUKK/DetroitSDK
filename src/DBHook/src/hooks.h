#pragma once

#include <cstdint>

#include "runtime.h"

// Phase 3 hook set: the frame loop and the script-event send primitive.
//
//   * frame dispatcher entry  -> kEventFrameBegin / kEventFrameEnd (per frame)
//   * dispatcher task advance -> kEventFrameTask (per FP task slot, 144/frame)
//   * Luna SendEvent          -> kEventScriptEvent (per script event)
//   * GCP_SCRIPT_EVENT reg.   -> kEventScriptSystemReady (once)
//   * Luna CppCall            -> HookCppCallCount() (per Lua->C++ service call;
//                                counted only for now, no typed event yet)
//
// All detours publish through the event bus and fall back to calling the
// original uninstrumented if their own body faults (see guard.h).

namespace dbh {

bool InstallHooks(const Runtime& rt);
void RemoveHooks();

// Detour/guard selection bits (see SetHookMask).
enum HookBit : unsigned {
  kHookFrameDispatcher = 1u << 0,
  kHookFrameTask = 1u << 1,
  kHookSendEvent = 1u << 2,
  kHookRegistrar = 1u << 3,
  kHookGuard = 1u << 4,
  kHookCppCall = 1u << 5,
  kHookAll = 0x3Fu,
};

// Enable exactly the detours (and crash guard) named by `mask` and disable the
// rest, at runtime. Used by DBHook_SetHookMask to bisect overhead.
void SetHookMask(unsigned mask);
unsigned HookMask();

// Diagnostics.
std::uint64_t HookFrameCount();
std::uint64_t HookTaskCount();
std::uint64_t HookScriptEventCount();
std::uint64_t HookCppCallCount();

// Log the `top_n` most frequent distinct `CppCall` argument signatures seen so
// far (plus the distinct total). Called periodically from the frame watch.
void LogCppCallCensus(int top_n);

// Called by the frame watch when the frame counter has not moved for a while.
// Logs the last thing the main thread was doing before it stopped (see the
// main-thread breadcrumb in hooks.cpp): that distinguishes "a hook or mod of
// ours is stuck" from "the engine is stuck outside our code".
void ReportMainThreadStall(int seconds);

}  // namespace dbh
