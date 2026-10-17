#pragma once

#include <windows.h>

#include "runtime.h"

namespace dbh {

// DBH Lua bridge (Phase 4).
//
// Injects a `DBH` namespace into the game's Lua 5.1 VM and loads mods. The VM
// is only safely touchable from the Lua thread, so the bridge is driven from the
// `CppCall` detour (see hooks.cpp), which runs at the entry of a Lua C function.
//
//   * First call: bootstrap `DBH` (a Lua chunk, via luaL_loadbuffer + lua_pcall)
//     and load every `mods/*.lua` next to the DLL.
//   * Later calls: when the frame counter advances, dispatch one `DBH._tick`
//     callback (set by `DBH.OnFrame(fn)`).

// Bind the resolved Lua C API from the runtime view. Call once, after
// ResolveRuntime, before any CppCall can fire.
void LuaBridgeInit(const Runtime& rt, HMODULE self);

// Entry point from the CppCall detour. `L` is the live `lua_State*`. Used to
// bootstrap the namespace the first time and (only as a fallback) to tick when
// the frame-event source is unavailable.
void LuaBridgeOnCppCall(void* L);

// Entry point from the frame dispatcher. `frame` is the current frame counter;
// the tick runs at most once per distinct frame, on the Lua thread, using the
// state captured at bootstrap. Independent of script activity.
void LuaBridgeOnFrame(std::uint64_t frame);

// True while a mod callback (or a mod's top-level chunk) is on the stack. The
// CppCall detour uses this to decide whether a fault inside the engine may be
// recovered as a Lua error (a mod issued it) or must be left to the game.
bool LuaBridgeInModCode();

// Called by the CppCall detour after the guard recovered a mod-issued engine
// fault. Arms the fault flag the mod environment's `CppCall` wrapper raises on,
// clears the Lua stack, and leaves a single nil result when it can. Returns the
// number of results actually pushed (1, or 0 when the nil push failed), which is
// the count the detour must hand back to Lua - a hard-coded 1 would claim a
// result that was never placed on the stack.
int LuaBridgeRecoveredCppCall(void* L);

// True once the `DBH` namespace has been injected.
bool LuaBridgeReady();

}  // namespace dbh
