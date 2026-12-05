#pragma once

#include <windows.h>

#include <cstddef>

#include "dbh/plugin_api.h"

// Native plugin host: loads every `plugins\*.dll` sitting next to DBHook.dll
// and calls its exported DBH_PluginInit with the host API (see plugin_api.h).
// Plugins are loaded in directory order and shut down in reverse load order;
// nothing else about them is assumed.

namespace dbh {

// Enumerate and load plugins relative to `self`. Always returns true unless the
// DLL's own directory cannot be determined; a missing plugins folder is a
// no-op. Safe to call once.
bool PluginHostInit(HMODULE self);

// Call each plugin's DBH_PluginShutdown (best effort). Does not unload the
// modules: a plugin may still hold host callbacks, and unlinking code that could
// be on another thread's stack is never safe. (Shutdown itself no longer runs
// under the loader lock; see dllmain.cpp.)
void PluginHostShutdown();

std::size_t PluginCount();

// Host API table, for in-process consumers that are not loaded through the
// plugins folder (the DBHook_GetApi export). The table is static storage and
// remains valid for the process lifetime.
const DBH_Api* PluginApi();

}  // namespace dbh
