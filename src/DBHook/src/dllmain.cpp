// DBHook.dll — Detroit: Become Human script hook.
//
// Phase 3 (hook framework): DBHook identifies the host build by SHA-256,
// resolves its version-database anchors, and installs the frame-loop and
// script-event hooks that publish onto an in-process event bus. Native plugins
// under plugins\ subscribe through a stable C ABI (dbh/plugin_api.h).
//
// Everything security-sensitive happens off the loader lock: DllMain only
// spawns a bootstrap thread that does the work.

#include <windows.h>

#include "bootstrap.h"
#include "dbhsdk/version.h"
#include "event_bus.h"
#include "frame_watch.h"
#include "guard.h"
#include "hook_engine.h"
#include "hooks.h"
#include "lua_bridge.h"
#include "plugin_host.h"

namespace {

HMODULE g_self = nullptr;

DWORD WINAPI BootstrapThread(LPVOID) {
  dbh::Bootstrap(g_self);
  return 0;
}

}  // namespace

// --- Exported control surface (used by DBHLauncher / plugin tooling) ---

extern "C" __declspec(dllexport) void DBHook_RequestShutdown(void) {
  dbh::RequestShutdown();
}

extern "C" __declspec(dllexport) const char* DBHook_SdkVersion(void) {
  return dbhsdk::version_string();
}

extern "C" __declspec(dllexport) const char* DBHook_TargetLabel(void) {
  const dbhsdk::TargetVersion* tv = dbhsdk::KnownTargetVersion();
  return (tv != nullptr) ? tv->label : "";
}

// Frame counter straight from the live scheduler sample (0 before the first).
extern "C" __declspec(dllexport) unsigned int DBHook_GetFrameCounter(void) {
  return dbh::LastFrameSnapshot().frame_counter;
}

// Hooks installed and events observed (Phase 3 diagnostics).
extern "C" __declspec(dllexport) unsigned int DBHook_HookCount(void) {
  return static_cast<unsigned int>(dbh::HookCount());
}

extern "C" __declspec(dllexport) unsigned long long DBHook_FrameEventCount(void) {
  return dbh::HookFrameCount();
}

extern "C" __declspec(dllexport) unsigned long long DBHook_TaskEventCount(void) {
  return dbh::HookTaskCount();
}

extern "C" __declspec(dllexport) unsigned long long DBHook_ScriptEventCount(void) {
  return dbh::HookScriptEventCount();
}

// Lua->C++ service-bridge invocations (the primary script-traffic probe).
extern "C" __declspec(dllexport) unsigned long long DBHook_CppCallCount(void) {
  return dbh::HookCppCallCount();
}

// 1 once the DBH Lua namespace has been injected, else 0.
extern "C" __declspec(dllexport) unsigned int DBHook_LuaBridgeReady(void) {
  return dbh::LuaBridgeReady() ? 1u : 0u;
}

extern "C" __declspec(dllexport) unsigned long long DBHook_EventCount(unsigned int type) {
  return dbh::EventsPublishCount(type);
}

extern "C" __declspec(dllexport) unsigned int DBHook_SubscriberCount(void) {
  return static_cast<unsigned int>(dbh::EventsSubscriberCount());
}

extern "C" __declspec(dllexport) unsigned long long DBHook_GuardFaultCount(void) {
  return dbh::GuardFaultCount();
}

extern "C" __declspec(dllexport) unsigned int DBHook_PluginCount(void) {
  return static_cast<unsigned int>(dbh::PluginCount());
}

// Enable/disable detours at runtime (bit mask; see dbh::HookBit). Lets tooling
// attribute frame-time cost to a specific hook without relaunching.
extern "C" __declspec(dllexport) void DBHook_SetHookMask(unsigned int mask) {
  dbh::SetHookMask(mask);
}

extern "C" __declspec(dllexport) unsigned int DBHook_HookMask(void) {
  return dbh::HookMask();
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = inst;
    ::DisableThreadLibraryCalls(inst);
    HANDLE t = ::CreateThread(nullptr, 0, &BootstrapThread, nullptr, 0, nullptr);
    if (t) ::CloseHandle(t);
  } else if (reason == DLL_PROCESS_DETACH) {
    // Only tear down on explicit unload. During process termination the loader
    // lock is held and every module is going away anyway, so touching hooks or
    // plugins here would be unsafe.
    if (reserved == nullptr && g_self != nullptr) {
      dbh::RequestShutdown();
    }
  }
  return TRUE;
}
