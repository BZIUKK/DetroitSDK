#include "bootstrap.h"

#include <atomic>
#include <mutex>
#include <string>

#include "dbhsdk/sha256.h"
#include "dbhsdk/version.h"
#include "dbhsdk/version_db.h"
#include "dbh_version.h"
#include "config.h"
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
// Label of the version-DB entry this session actually resolved, published for
// DBHook_TargetLabel. Empty until Bootstrap identifies the host build.
std::atomic<const char*> g_target_label{""};
// Serializes the whole lifecycle. Bootstrap can be mid-install when the launcher
// (or DllMain's teardown path) asks for shutdown; without this, hooks could be
// installed after MinHook was uninitialized and the log closed underneath the
// bootstrap thread. Recursive so a shutdown request from a plugin callback that
// is itself running inside shutdown does not self-deadlock.
std::recursive_mutex g_lifecycle;
// Guarded by g_lifecycle. A shutdown requested while Bootstrap() is running only
// sets g_shutdown; the bootstrap thread performs the teardown at its next
// checkpoint. Tearing down inline would close the log and uninit MinHook under
// the code that is still installing hooks.
bool g_bootstrapping = false;
bool g_shutdown_done = false;

// Caller holds g_lifecycle.
void ShutdownLocked() {
  if (g_shutdown_done) return;
  g_shutdown_done = true;
  StopFrameWatch();
  LogInfo("DBHook: shutting down (frames=%llu tasks=%llu scriptEvents=%llu cppCalls=%llu luaLoads=%llu faults=%llu).",
          static_cast<unsigned long long>(HookFrameCount()),
          static_cast<unsigned long long>(HookTaskCount()),
          static_cast<unsigned long long>(HookScriptEventCount()),
          static_cast<unsigned long long>(HookCppCallCount()),
          static_cast<unsigned long long>(HookLuaLoadCount()),
          static_cast<unsigned long long>(GuardFaultCount()));
  // Order matters: stop producing first (RemoveHooks), then stop delivering
  // (EventsBeginShutdown), then tear down the consumers. An in-flight detour
  // that already entered cannot reach a plugin whose shutdown callback has run.
  RemoveHooks();
  EventsBeginShutdown();
  PluginHostShutdown();
  LuaBridgeShutdown();
  HooksShutdown();
  EventsShutdown();
  GuardUninstall();
  LogInfo("============================================================");
  LogClose();
}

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
  std::lock_guard<std::recursive_mutex> life(g_lifecycle);
  if (g_shutdown.load()) return;  // shutdown won the race; do not touch the log

  // Cleared on every return path, including the early ones below.
  struct BootScope {
    BootScope() { g_bootstrapping = true; }
    ~BootScope() { g_bootstrapping = false; }
  } boot_scope;

  // A shutdown requested during startup is finished here, once the phase that
  // was in flight has returned.
  auto stop_requested = [&]() {
    if (!g_shutdown.load()) return false;
    ShutdownLocked();
    return true;
  };

  if (!LogInit(self)) {
    // Nothing else we can usefully do without a log; keep the process stable.
    return;
  }
  if (stop_requested()) return;

  LogInfo("============================================================");
  LogInfo("DBHook loaded. version=%s sdk=%s target=%s", DBHOOK_VERSION_STRING,
          dbhsdk::version_string(), dbhsdk::kTargetExeName);
  LogInfo("DBHook: pid=%lu base=0x%llx", GetCurrentProcessId(),
          static_cast<unsigned long long>(MainModuleBase()));
  ConfigLogSummary();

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
  g_target_label.store(tv->label, std::memory_order_release);

  Runtime rt;
  const bool core_ok = ResolveRuntime(base, *tv, rt);
  SetRuntime(rt);
  if (stop_requested()) return;

  LogAnchor("frame dispatcher", rt.frame_dispatcher, rt.frame_dispatcher_by_sig);
  LogAnchor("frame task advance", rt.frame_task_advance, rt.frame_task_advance_by_sig);
  LogAnchor("luna send-event", rt.send_event, rt.send_event_by_sig);
  LogAnchor("gcp script-event reg.", rt.gcp_script_event_registrar, rt.registrar_by_sig);
  LogAnchor("gcp script-event acc.", rt.gcp_script_event_accessor, false);
  LogAnchor("gcp script-event global", rt.gcp_script_event, false);
  LogAnchor("cppcall handler", rt.cpp_call_handler, rt.cpp_call_by_sig);
  LogAnchor("luna vm manager", rt.luna_vm_manager, false);
  LogAnchor("gs vm service", rt.gs_vm_service, false);
  LogAnchor("lua_tolstring", rt.lua_tolstring, false);
  LogAnchor("lua_pushcclosure", rt.lua_pushcclosure, false);
  LogAnchor("lua_load", rt.lua_load, false);
  LogAnchor("lua_pcall", rt.lua_pcall, false);
  LogAnchor("lua_pushlstring", rt.lua_pushlstring, false);
  LogAnchor("audio post", rt.audio_post, rt.audio_post_by_sig);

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
  if (LogEnabled(LogLevel::Debug)) {
    LogDebug("bootstrap: read probe: VirtualQuery ~%.2f us/call", MeasureReadCostUs(16));
  }

  if (!core_ok) {
    LogError("bootstrap: core anchors (frame dispatcher / send-event) unresolved; "
             "hook framework idle.");
    LogInfo("DBHook: idle.");
    return;
  }

  if (!GuardInstall()) {
    LogWarn("bootstrap: crash guard failed to install (hook faults will not be trapped).");
  }
  if (stop_requested()) return;

  if (!HooksInit()) {
    LogError("bootstrap: hook engine failed to initialize.");
    return;
  }
  if (stop_requested()) return;

  if (!InstallHooks(rt)) {
    LogWarn("bootstrap: one or more hooks failed to install; see messages above.");
  }
  if (stop_requested()) return;

  // Optional runtime bisection mask. -1 keeps the hooks exactly as installed;
  // 0 disables every detour, and e.g. `hook_mask=0x1` leaves only the frame
  // dispatcher (and therefore the perf histogram) active. Upper bound covers
  // every defined bit, incl. audio (128) and seqpatch (256).
  const int hook_mask = ConfigGetInt("hook_mask", "DBH_HOOK_MASK", -1, -1, 0xFFFF);
  if (hook_mask >= 0) {
    SetHookMask(static_cast<unsigned>(hook_mask));
  }

  // Bind the Lua C API for the DBH bridge. The namespace is injected lazily
  // from the first CppCall (see LuaBridgeOnCppCall).
  LuaBridgeInit(rt, self);
  if (stop_requested()) return;

  PluginHostInit(self);
  if (stop_requested()) return;

  // Optional 1 Hz liveness signal. Off by default: it costs a thread plus a
  // 30 s census burst, and the frame dispatcher already covers liveness.
  if (ConfigGetBool("frame_watch", "DBH_FRAME_WATCH", false)) {
    if (!StartFrameWatch()) {
      LogWarn("bootstrap: frame watch failed to start.");
    }
  } else {
    LogDebug("bootstrap: frame watch disabled (frame_watch=0).");
  }

  LogInfo("DBHook: online. %zu hook(s), %zu plugin(s), CFG=%s.", HookCount(), PluginCount(),
          CfgEnforced() ? "enforced" : "off");
  LogInfo("DBHook: log_level=%s log_cppcalls=%d.", LogLevelName(LogGetLevel()),
          ConfigGetBool("log_cppcalls", "DBH_LOG_CPPCALLS", false) ? 1 : 0);
}

void RequestShutdown() {
  std::lock_guard<std::recursive_mutex> life(g_lifecycle);
  if (g_shutdown.exchange(true)) return;
  if (g_bootstrapping) {
    // Bootstrap owns the teardown; it is either the current thread (a plugin
    // called the export from its init) or has already finished and dropped the
    // guard. Either way, do not run it here.
    LogWarn("bootstrap: shutdown requested during startup; the bootstrap thread will finish it.");
    return;
  }
  ShutdownLocked();
}

const char* ResolvedTargetLabel() {
  return g_target_label.load(std::memory_order_acquire);
}

}  // namespace dbh
