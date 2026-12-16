#pragma once

#include <cstddef>
#include <cstdint>

#include "dbh/plugin_api.h"

// UI_MENU_RESOURCE file substitution (implemented ui_subst detour;
// capability DBH_CAP_UI_FILES).
//
// Every MENU_RES reader hands each file of a type-18002 container (the
// Scaleform movie, then its inflated images) to the engine's ui_file_add
// before anything else sees it. That function wraps the buffer in a named
// in-memory file which the UI service's own Scaleform FileOpener serves when
// CreateMovie asks for the name, and the wrapper takes ownership (it frees the
// buffer through the engine allocator). The detour offers the file to plugin
// filters first; a replacement is copied into a new engine allocation and the
// original freed, so ownership stays exactly as the engine expects. The
// archive is never touched. See docs/hooks.md S7.3.
//
// The filter table and the replacement logic are kept apart from the detour so
// they are testable with fake allocator functions and no game process.

namespace dbh {

using UiEngineAllocFn = void* (*)(void* allocator, std::uint32_t size, const void* tag);
using UiEngineFreeFn = void (*)(void* p);

struct UiSubstEngine {
  UiEngineAllocFn alloc = nullptr;
  UiEngineFreeFn free = nullptr;
  // Address of the global that holds the allocator object (read at use).
  void* const* allocator_global = nullptr;
};

// Kill switch (`ui_subst` / DBH_UI_SUBST, default on). The filter count does
// not gate installation: plugins register after hooks install.
bool UiSubstEnabled();

// Engine functions; set once before the detour is installed.
void UiSubstConfigure(const UiSubstEngine& engine);
void UiSubstSetInstalled(bool installed);
// Engine configured and detour installed: DBH_CAP_UI_FILES.
bool UiSubstAvailable();

// Filter table (process lifetime; at most kUiSubstMaxFilters entries).
constexpr std::size_t kUiSubstMaxFilters = 16;
int UiSubstAddFilter(DBH_UiFileFilterFn fn, void* user);
int UiSubstRemoveFilter(DBH_UiFileFilterFn fn, void* user);
std::size_t UiSubstFilterCount();

enum class UiSubstResult {
  kUnchanged,    // no filter replaced the file (or none registered / unavailable)
  kReplaced,     // *data/*size now name a new engine allocation; original freed
  kFaulted,      // a filter faulted under the guard; file left unchanged
  kNoMemory,     // allocator missing or allocation failed; file left unchanged
};

// Offer one file to the filters. `name` may be null (offered as "").
UiSubstResult UiSubstOffer(const char* name, std::uint8_t** data, std::uint32_t* size);

// Startup gate. Hooks install before plugins load, and the engine loads its
// boot movies (tutorial, gauges) on another thread meanwhile: a movie offered
// in that gap would pass unchanged with no filter to see it. Until the host
// marks plugin loading finished, the detour holds the first such file for at
// most `ui_subst_wait_ms` (default below), then lets startup files go on; the
// deadline is shared so later files never wait again. A shutdown wakes held
// files and disables filtering before plugins tear down.
// The default leaves ample room for a cold-cache hash of the executable.
constexpr std::uint32_t kUiSubstStartupWaitMs = 30000;
void UiSubstSetPluginsReady();
bool UiSubstPluginsReady();
// Wait until plugins are ready or `timeout_ms` passes; true when ready.
bool UiSubstAwaitPlugins(std::uint32_t timeout_ms);
// Shutdown: stop accepting offers, wait for an in-flight filter to return, and
// clear the filter table before the plugin host tears plugins down.
void UiSubstBeginShutdown();

std::uint64_t UiSubstOfferCount();
std::uint64_t UiSubstReplaceCount();

// Detour for ui_file_add and its trampoline slot, for InstallHooks.
void* UiSubstDetour();
void** UiSubstTrampolineSlot();

}  // namespace dbh
