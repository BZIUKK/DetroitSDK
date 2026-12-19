#pragma once

#include <windows.h>

#include <cstddef>

#include "runtime.h"

namespace dbh {

// DBH Lua bridge.
//
// Injects a `DBH` namespace into the game's Lua 5.1 VM and loads mods. The VM
// is only safely touchable from the Lua thread, so the bridge is driven from the
// `CppCall` detour (see hooks.cpp), which runs at the entry of a Lua C function.
//
//   * First call: bootstrap `DBH` (a Lua chunk, via lua_load + lua_pcall) and
//     load every `mods/*.lua` next to the DLL.
//   * Later frames: once the frame dispatcher has proven it runs on the Lua
//     thread, `DBH._tick(frame)` dispatches the callbacks registered with
//     `DBH.OnFrame(fn)`. Until then the tick runs on the CppCall cadence.
//
// Ordering: LuaBridgeInit binds the API and must run before the first CppCall
// reaches LuaBridgeOnCppCall. Bootstrap calls it right after InstallHooks; that
// is safe because the detour returns while the API is still unbound, but the
// requirement on the caller stands.
void LuaBridgeInit(const Runtime& rt, HMODULE self);

// Entry point from the CppCall detour. `L` is the live `lua_State*`. Used to
// bootstrap the namespace the first time and (only as a fallback) to tick when
// the frame-event source is unavailable.
void LuaBridgeOnCppCall(void* L);

// Entry point from the frame dispatcher. `frame` is the current frame counter;
// the tick runs at most once per distinct frame, on the Lua thread, using the
// state captured at bootstrap. Independent of script activity.
void LuaBridgeOnFrame(std::uint64_t frame);

// Called when the frame-dispatcher hook is disabled (DBHook_SetHookMask). The
// CppCall fast path stops trusting the frame source and falls back to ticking
// from CppCalls instead of freezing every mod callback.
void LuaBridgeOnFrameSourceDisabled();

// True while a mod callback (or a mod's top-level chunk) is on the stack. The
// CppCall detour uses this to decide whether a fault inside the engine may be
// recovered as a Lua error (a mod issued it) or must be left to the game.
bool LuaBridgeInModCode();

// True once a mod has asked for an owner-aware helper (DBH.Dev.OwnerOf,
// GetVariable, HasVariable, SetVariable, or Handle/OwnerFor). The CppCall detour uses
// this to skip the 1-in-8 owner probe for sessions that never read owners.
bool LuaBridgeOwnerTrackingRequested();

// Called by the CppCall detour after the guard recovered a mod-issued engine
// fault. Arms the fault flag the mod environment's `CppCall` wrapper raises on,
// clears the Lua stack, and leaves a single nil result when it can. Returns the
// number of results actually pushed (1, or 0 when the nil push failed), which is
// the count the detour must hand back to Lua - a hard-coded 1 would claim a
// result that was never placed on the stack.
int LuaBridgeRecoveredCppCall(void* L);

// True once the `DBH` namespace has been injected.
bool LuaBridgeReady();

// Stop reporting ready during process teardown. Deliberately does not touch the
// VM: the Lua thread is still live and mods stay registered in it.
void LuaBridgeShutdown();

}  // namespace dbh
