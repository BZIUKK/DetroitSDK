#pragma once

#include <cstdint>

#include "runtime.h"

// Hook set: the frame loop, the script-event send primitive, the mid-function
// task/registrar thunks and the CppCall detour.
//
//   * frame dispatcher entry  -> kEventFrameBegin / kEventFrameEnd (per frame)
//   * dispatcher task advance -> kEventFrameTask (per FP task slot, 144/frame)
//   * Luna SendEvent          -> kEventScriptEvent (per script event)
//   * GCP_SCRIPT_EVENT reg.   -> kEventScriptSystemReady (once)
//   * Luna CppCall            -> HookCppCallCount() (per Lua->C++ service call;
//                                also drives the bridge, game state, script
//                                audio filter, and crash breadcrumb; no typed
//                                event yet)
//   * lua_load chunk entry    -> script-load trace: the primary way a mod author
//                                finds the name of a shipped script to edit. Off
//                                by default; enable with trace_scripts=1. Logs
//                                each named chunk and its embedded source name.
//                                See docs/qdlua-tool.md S11.
//
// Event-producing detours publish through the event bus. Guard coverage is per
// call site; see the detour implementations and guard.h.

namespace dbh {

bool InstallHooks(const Runtime& rt);

// The ui_subst detour alone, so Bootstrap can install it before the executable
// is hashed. Needs HooksInit and the four UI-substitution anchors in `rt`; true
// when the detour is live. InstallHooks does not install it a second time.
bool InstallUiSubstHook(const Runtime& rt);
// Switch that detour off again: the hash did not confirm the early match.
void DropUiSubstHook();
void RemoveHooks();

// Detour/guard selection bits (see SetHookMask).
enum HookBit : unsigned {
  kHookFrameDispatcher = 1u << 0,
  kHookFrameTask = 1u << 1,
  kHookSendEvent = 1u << 2,
  kHookRegistrar = 1u << 3,
  kHookGuard = 1u << 4,
  kHookCppCall = 1u << 5,
  // Script-load trace. The detour is installed while mods are enabled (a mod
  // may call DBH.Scripts.Replace after hooks install), plus whenever tracing or
  // substitution is on; the trace logging itself stays opt-in
  // (DBH_TRACE_SCRIPTS=0 disables it). A normal run with it off is unchanged.
  kHookLuaLoad = 1u << 6,
  // Native audio post wrapper (FUN_1406aeca0). Installed by default when the
  // anchor resolves and audio_hook is not disabled; it only drops events after
  // a mod turns on the native filter (DBH.Audio.SetNativeFilter/SetMusicMuted).
  kHookAudio = 1u << 7,
  // SEQUENCE load-path detours (read primitive + SEQ_CHK handler, both carry
  // this bit). Installed by default when the anchors resolve and `seq_patch`
  // is not 0; the rules themselves are mod-owned (DBH.Sequence) and can be
  // registered after hooks install.
  kHookSeqPatch = 1u << 8,
  // UI_MENU_RESOURCE file substitution (ui_file_add entry). Installed by
  // default when its anchors resolve and `ui_subst` is not 0; with no plugin
  // filter registered it is a trampoline call per file.
  kHookUiSubst = 1u << 9,
  // UI movie events (movie bridge FunctionHandler::Call entry). Installed by
  // default when its anchors resolve and `ui_events` is not 0; with no plugin
  // subscribed it is a trampoline call per movie callback.
  kHookUiEvents = 1u << 10,
  // Sequence clip events (sequence event feed entry). Installed by default
  // when its anchor resolves and `seq_events` is not 0; with no plugin
  // subscribed it is a trampoline call per clip start or stop.
  kHookSeqEvents = 1u << 11,
  kHookAll = kHookFrameDispatcher | kHookFrameTask | kHookSendEvent | kHookRegistrar | kHookGuard |
             kHookCppCall | kHookLuaLoad | kHookAudio | kHookSeqPatch | kHookUiSubst |
             kHookUiEvents | kHookSeqEvents,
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
// Chunk loads seen by the lua_load detour (normally nonzero with mods enabled
// even when DBH_TRACE_SCRIPTS=0; 0 when the detour is not installed or the
// session ended before any chunk load).
std::uint64_t HookLuaLoadCount();
// Engine frame counter last seen by the dispatcher (0 before the first frame).
// Independent of the optional frame watcher.
std::uint32_t HookCurrentFrame();

// Log the `top_n` most frequent distinct `CppCall` argument signatures seen so
// far (plus the distinct total). Called periodically from the frame watch.
void LogCppCallCensus(int top_n);

// Called by the frame watch when the frame counter has not moved for a while.
// Logs the last thing the main thread was doing before it stopped (see the
// main-thread breadcrumb in hooks.cpp): that distinguishes "a hook or mod of
// ours is stuck" from "the engine is stuck outside our code".
void ReportMainThreadStall(int seconds);

// Per-frame perf notes used by the lightweight stutter log (hooks.cpp). They
// only record the last duration; no allocation or locking.
void HookPerfNoteOwner(std::uint64_t us);
void HookPerfNotePoll(std::uint64_t us);

// --- Variable owners --------------------------------------------------------
// `Get/Set*Variable*` calls on the script-context container take the variable
// name *and* an owner object. The owner is a real game object, and guessing a
// value for it faults the engine, so DBHook records the owner the engine itself
// passes and hands that pointer back to Lua (see docs/history/phase3-journal.md S18.2).
// A binding only exists once the game has actually used it, so these are empty
// for the first seconds of a session.
//
// A recorded pointer is only *valid* while the engine is still using it: the
// object behind it is destroyed by a scene change, and handing a freed owner
// back faults the engine exactly like inventing one would. Both accessors below
// therefore only return a binding that is recent (within the owner TTL) and
// still structurally alive (the vtable pointer the engine would read at
// `owner + 8` is present and points at module code). See S21.
std::uint32_t HookVarOwnerCount();
std::uint32_t HookVarOwnerVersion();  // bumps on every change; drives republish
std::uint64_t HookVarOwnerOverflow();
std::uint64_t HookVarOwnerTtlFrames();
std::uint64_t HookVarOwnerStaleCount();  // lookups refused: binding too old
std::uint64_t HookVarOwnerDeadCount();   // lookups refused: owner not live
std::uint32_t HookVarOwnerLiveCount();   // bindings currently usable

// One recorded binding, copied out under the owner lock. The strings live in
// hooks.cpp and can be rewritten by RecordVarOwner from the CppCall path, so the
// caller must never read the live table after the lock is dropped: this view is
// a snapshot taken while the lock is held.
struct HookVarOwnerView {
  std::uintptr_t service;
  std::uintptr_t owner;
  std::uint32_t hits;
  char name[80];
  char method[48];
};

// Snapshot the owner table under the owner lock, applying only the cheap TTL
// filter. Liveness (guard/VirtualQuery) is deliberately deferred to
// HookVarOwnerLookup, which is the point where a mod actually receives a
// pointer. This keeps the periodic publish cheap and off the address-space
// lock. Returns the number of views written to `out` (at most `cap`) and stores
// the table version in `version` when non-null.
std::uint32_t HookVarOwnerCollect(HookVarOwnerView* out, std::uint32_t cap,
                                  std::uint32_t* version);
bool HookVarOwnerAt(std::uint32_t index, HookVarOwnerView* out);
// Resolve the single owner binding for (service, name). The out-parameter is the
// owner pointer only; the recording must not hand back a pointer into the live
// table, which RecordVarOwner can rewrite after the owner lock is dropped.
// service == 0 is not a valid binding and is rejected everywhere (record,
// enumerate, lookup), matching the Lua bridge's existing guard.
bool HookVarOwnerLookup(std::uintptr_t service, const char* name, std::uintptr_t* owner);

}  // namespace dbh
