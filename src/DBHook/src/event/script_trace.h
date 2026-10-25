#pragma once

#include <cstdint>

namespace dbh {

// `trace_scripts` / `DBH_TRACE_SCRIPTS`: log every chunk the engine loads.
// Opt-in (default off); the primary discovery surface for script mod authors.
bool TraceScriptsEnabled();

// True when `script_subst` has at least one rule: the lua_load detour is
// installed even with tracing off.
bool SubstConfigured();

// The lua_load detour and its trampoline slot, for HookInstall.
void* ScriptTraceDetour();
void** ScriptTraceTrampolineSlot();

// Chunks observed by the detour (DBHook_LuaLoadCount).
std::uint64_t ScriptTraceLoadCount();

}  // namespace dbh
