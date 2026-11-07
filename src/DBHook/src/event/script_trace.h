#pragma once

#include <cstdint>

namespace dbh {

// `trace_scripts` / `DBH_TRACE_SCRIPTS`: log every chunk the engine loads.
// Opt-in (default off); the primary discovery surface for script mod authors.
bool TraceScriptsEnabled();

// True when `script_subst` or a mod-owned replacement has at least one rule.
bool SubstConfigured();

// Mod-owned chunk replacement (`DBH.Scripts.Replace`). `path` is an absolute
// path (the Lua closure resolves it under <game>\mods). The file is loaded
// lazily on the first matching lua_load, exactly like a `script_subst` rule.
// Returns false when the rule is malformed or the table is full.
bool ScriptsAddReplace(const char* owner, const char* match, const char* path);

// Drop every replacement owned by `owner` (mod unload/reload). Frees the loaded
// chunk bytes of the removed rules.
void ScriptsReleaseOwner(const char* owner);

// The lua_load detour and its trampoline slot, for HookInstall.
void* ScriptTraceDetour();
void** ScriptTraceTrampolineSlot();

// Chunks observed by the detour (DBHook_LuaLoadCount).
std::uint64_t ScriptTraceLoadCount();

}  // namespace dbh
