// DBHook.dll — Detroit: Become Human script hook.
//
// DBHook identifies the host build by SHA-256, resolves its version-database
// anchors, and installs the frame-loop, script-event, task and CppCall detours
// that publish onto an in-process event bus. It also hosts the DBH Lua bridge
// and native plugins under plugins\, which subscribe through a stable C ABI
// (dbh/plugin_api.h).
//
// Everything security-sensitive happens off the loader lock: DllMain only
// spawns worker threads; hook installation and teardown do not run inline.

#include <windows.h>

#include "audio.h"
#include "bootstrap.h"
#include "dbh/plugin_api.h"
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
  return dbh::ResolvedTargetLabel();
}

// Engine frame counter last seen by the dispatcher (0 before the first frame).
extern "C" __declspec(dllexport) unsigned int DBHook_GetFrameCounter(void) {
  return dbh::HookCurrentFrame();
}

// Hooks installed and events observed (diagnostics).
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

// Native audio hook diagnostics (DBH.Audio). Available is 1 only when the
// version anchor resolved and the entry thunk installed; drops stay 0 until a
// mod enables the native filter.
extern "C" __declspec(dllexport) unsigned int DBHook_AudioAvailable(void) {
  return dbh::AudioAvailable() ? 1u : 0u;
}

extern "C" __declspec(dllexport) unsigned long long DBHook_AudioPostCount(void) {
  return dbh::AudioPostCount();
}

extern "C" __declspec(dllexport) unsigned long long DBHook_AudioNativeDropCount(void) {
  return dbh::AudioNativeDropCount();
}

extern "C" __declspec(dllexport) unsigned long long DBHook_AudioScriptDropCount(void) {
  return dbh::AudioScriptDropCount();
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

// In-process consumer entry point for the plugin/provider ABI. Returns the host
// table (static storage, process lifetime) when `abi_version` is compatible and
// the caller's `struct_size` covers the base table; otherwise null. Callers that
// want the provider fields must also require
// `api->struct_size >= sizeof(DBH_Api)` and check `provider_schema_version`.
//
// The plugin host uses the same table; this export exists so a launcher or an
// injected consumer does not have to go through the plugins folder.
extern "C" __declspec(dllexport) const DBH_Api* DBHook_GetApi(
    unsigned int abi_version, unsigned int caller_struct_size) {
  if (abi_version != DBH_PLUGIN_ABI_VERSION) return nullptr;
  if (caller_struct_size < 2 * sizeof(unsigned int)) return nullptr;
  return dbh::PluginApi();
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = inst;
    ::DisableThreadLibraryCalls(inst);
    HANDLE t = ::CreateThread(nullptr, 0, &BootstrapThread, nullptr, 0, nullptr);
    if (t) {
      ::CloseHandle(t);
    } else {
      // Logging is not available yet and the loader lock is held, so this is the
      // only safe diagnostic. The DLL stays resident but never boots.
      ::OutputDebugStringA("DBHook: bootstrap thread creation failed; DLL inactive\n");
    }
  } else if (reason == DLL_PROCESS_DETACH) {
    // Process termination (reserved != nullptr): every module is going away and
    // other threads are already frozen, so there is nothing worth touching here.
    //
    // Explicit unload (reserved == nullptr): also do nothing. DllMain holds the
    // loader lock, and RequestShutdown waits for the frame-watch thread and runs
    // plugin shutdown, which can deadlock against a thread suspended inside a
    // hook or plugin. A helper thread is not a fix either: this image can be
    // unmapped before the thread is scheduled. The supported contract is that the
    // launcher calls DBHook_RequestShutdown before FreeLibrary (DBHLauncher
    // does); hot-unplugging a live hooking DLL is inherently unsafe by design
    // (see RemoveHooks in hooks.cpp).
    (void)reserved;
  }
  return TRUE;
}
