#include "bootstrap.h"

#include <atomic>
#include <string>

#include "dbhsdk/sha256.h"
#include "dbhsdk/version.h"
#include "dbhsdk/version_db.h"
#include "dbh_version.h"
#include "event_bus.h"
#include "frame_watch.h"
#include "guard.h"
#include "hook_engine.h"
#include "hooks.h"
#include "log.h"
#include "lua_bridge.h"
#include "plugin_host.h"
#include "process_util.h"
#include "runtime.h"

namespace dbh {
namespace {

std::atomic<bool> g_shutdown{false};

void LogAnchor(const char* name, std::uintptr_t addr, bool by_sig) {
  if (addr == 0) {
    LogWarn("  %-26s : unresolved", name);
  } else if (by_sig) {
    LogWarn("  %-26s : 0x%llx (by signature; RVA did not validate)", name,
            static_cast<unsigned long long>(addr));
  } else {
    LogInfo("  %-26s : 0x%llx", name, static_cast<unsigned long long>(addr));
  }
}

}  // namespace

void Bootstrap(HMODULE self) {
  if (!LogInit(self)) {
    // Nothing else we can usefully do without a log; keep the process stable.
    return;
  }

  LogInfo("============================================================");
  LogInfo("DBHook loaded. version=%s sdk=%s target=%s", DBHOOK_VERSION_STRING,
          dbhsdk::version_string(), dbhsdk::kTargetExeName);
  LogInfo("DBHook: pid=%lu base=0x%llx", GetCurrentProcessId(),
          static_cast<unsigned long long>(MainModuleBase()));

  const std::wstring exe_path = MainModulePath();
  if (exe_path.empty()) {
    LogError("bootstrap: could not resolve host executable path; aborting.");
    return;
  }

  const std::string sha = dbhsdk::Sha256FileHex(exe_path.c_str());
  const dbhsdk::TargetVersion* tv = nullptr;
  if (sha.empty()) {
    LogWarn("bootstrap: SHA-256 of host executable failed; running unverified.");
  } else {
    LogInfo("bootstrap: host sha256=%s", sha.c_str());
    tv = dbhsdk::FindTargetVersion(sha.c_str());
    if (tv == nullptr) {
      LogWarn("bootstrap: unknown target (expected %s).", dbhsdk::kTargetExeSha256);
    }
  }

  if (tv == nullptr) {
    LogWarn("bootstrap: no version-database entry for this build; "
            "no engine anchors resolved (safe no-op).");
    LogInfo("DBHook: idle.");
    return;
  }

  const std::uintptr_t base = MainModuleBase();
  LogInfo("bootstrap: using version entry '%s'", tv->label);

  Runtime rt;
  const bool core_ok = ResolveRuntime(base, *tv, rt);
  SetRuntime(rt);

  LogAnchor("frame dispatcher", rt.frame_dispatcher, rt.frame_dispatcher_by_sig);
  LogAnchor("frame task advance", rt.frame_task_advance, rt.frame_task_advance_by_sig);
  LogAnchor("luna send-event", rt.send_event, rt.send_event_by_sig);
  LogAnchor("gcp script-event reg.", rt.gcp_script_event_registrar, rt.registrar_by_sig);
  LogAnchor("gcp script-event acc.", rt.gcp_script_event_accessor, false);
  LogAnchor("cppcall handler", rt.cpp_call_handler, rt.cpp_call_by_sig);
  LogAnchor("luna vm manager", rt.luna_vm_manager, false);
  LogAnchor("lua_tolstring", rt.lua_tolstring, false);
  LogAnchor("lua_pushcclosure", rt.lua_pushcclosure, false);
  LogAnchor("lua_load", rt.lua_load, false);
  LogAnchor("lua_pcall", rt.lua_pcall, false);

  // Lua VM probe (read-only). Injected at process start the manager usually does
  // not exist yet; the frame watch reports the first live state(s) instead.
  {
    std::uintptr_t states[8];
    const std::size_t n = ReadLuaStates(rt, states, 8);
    if (n == 0) {
      LogInfo("bootstrap: luna vm not created yet (state probe deferred to frame watch).");
    } else {
      for (std::size_t i = 0; i < n; ++i) {
        LogInfo("bootstrap: lua state[%zu] = 0x%llx", i,
                static_cast<unsigned long long>(states[i]));
      }
    }
  }

  // Confirm whether memory validation is pathologically expensive here: it is
  // the single biggest contributor to hook overhead in this title.
  LogInfo("bootstrap: read probe: VirtualQuery ~%.2f us/call", MeasureReadCostUs(16));

  if (!core_ok) {
    LogError("bootstrap: core anchors (frame dispatcher / send-event) unresolved; "
             "hook framework idle.");
    LogInfo("DBHook: idle.");
    return;
  }

  if (!GuardInstall()) {
    LogWarn("bootstrap: crash guard failed to install (hook faults will not be trapped).");
  }

  EventsInit();

  if (!HooksInit()) {
    LogError("bootstrap: hook engine failed to initialize.");
    return;
  }

  if (!InstallHooks(rt)) {
    LogWarn("bootstrap: one or more hooks failed to install; see messages above.");
  }

  // Bind the Lua C API for the DBH bridge. The namespace is injected lazily
  // from the first CppCall (see LuaBridgeOnCppCall).
  LuaBridgeInit(rt, self);

  PluginHostInit(self);

  // Redundant liveness signal (1 Hz) in case a hook was rejected.
  if (!StartFrameWatch()) {
    LogWarn("bootstrap: frame watch failed to start.");
  }

  LogInfo("DBHook: online. %zu hook(s), %zu plugin(s), CFG=%s.", HookCount(), PluginCount(),
          CfgEnforced() ? "enforced" : "off");
}

void RequestShutdown() {
  if (g_shutdown.exchange(true)) return;
  StopFrameWatch();
  LogInfo("DBHook: shutting down (frames=%llu tasks=%llu scriptEvents=%llu cppCalls=%llu faults=%llu).",
          static_cast<unsigned long long>(HookFrameCount()),
          static_cast<unsigned long long>(HookTaskCount()),
          static_cast<unsigned long long>(HookScriptEventCount()),
          static_cast<unsigned long long>(HookCppCallCount()),
          static_cast<unsigned long long>(GuardFaultCount()));
  PluginHostShutdown();
  RemoveHooks();
  HooksShutdown();
  EventsShutdown();
  GuardUninstall();
  LogInfo("============================================================");
  LogClose();
}

}  // namespace dbh
