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

// Entry point from the CppCall detour. `L` is the live `lua_State*`.
void LuaBridgeOnCppCall(void* L);

// True once the `DBH` namespace has been injected.
bool LuaBridgeReady();

}  // namespace dbh
