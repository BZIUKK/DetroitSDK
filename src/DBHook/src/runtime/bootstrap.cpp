#include "bootstrap.h"

#include <atomic>
#include <mutex>
#include <string>

#include "dbhsdk/aob.h"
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
#include "provider.h"
#include "runtime.h"
#include "seq_events.h"
#include "ui_events.h"
#include "ui_subst.h"

namespace dbh {
namespace {

std::atomic<bool> g_shutdown{false};
// Label of the version-DB entry this session actually resolved, published for
// DBHook_TargetLabel. Empty until Bootstrap identifies the host build.
std::atomic<const char*> g_target_label{""};
// Serializes install and teardown. RequestShutdown sets g_shutdown before taking
// this lock, so a request made while Bootstrap() is running is visible to the
// bootstrap thread's checkpoints instead of blocking behind the whole startup.
// Recursive so a reentrant RequestShutdown from the bootstrap thread can take it.
std::recursive_mutex g_lifecycle;
// Guarded by g_lifecycle. True only while Bootstrap() is on the stack. A
// reentrant RequestShutdown from a plugin init callback sets g_shutdown and
// returns; the bootstrap thread's checkpoints finish the teardown. Cross-thread
// callers block on g_lifecycle and run the (idempotent) teardown themselves once
// bootstrap has finished.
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
  // and drain in-flight callbacks (the BeginShutdown gates), then tear down the
  // consumers. A detour that already entered cannot reach a plugin whose
  // shutdown callback has run.
  // Wake held startup movies into the shutdown gate, stop ui_subst offers and
  // the hook observers, then drain the remaining event deliverers.
  UiSubstBeginShutdown();
  UiSubstSetPluginsReady();
  RemoveHooks();
  EventsBeginShutdown();
  UiEventsBeginShutdown();
  SeqEventsBeginShutdown();
  PluginHostShutdown();
  ProviderShutdown();
  LuaBridgeShutdown();
  HooksShutdown();
  EventsShutdown();
  GuardUninstall();
  LogInfo("============================================================");
  LogClose();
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

  // The ui_subst detour holds boot movies until plugins have loaded. Whatever
  // way this function returns, nothing may stay held.
  struct GateScope {
    ~GateScope() { UiSubstSetPluginsReady(); }
  } gate_scope;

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
    LogInfo("DBHook: idle.");
    return;
  }

  // Hashing reads the whole executable, which can take seconds from a cold disk
  // cache, and the engine loads its boot movies meanwhile. So recognise the build
  // in memory first, by every signature of one entry matching at its RVA, and
  // install only the ui_subst detour on that. The hash stays the authority: the
  // detour goes again if it does not confirm the same entry.
  const std::uintptr_t base = MainModuleBase();
  const dbhsdk::TargetVersion* early =
      dbhsdk::FindTargetVersionByAnchors(base, dbhsdk::ModuleImageSize(base));
  std::uintptr_t early_hook = 0;  // ui_file_add once its detour is in
  if (early != nullptr && UiSubstEnabled()) {
    Runtime early_rt;
    ResolveUiSubstAnchors(base, *early, early_rt);
    if (early_rt.ui_file_add != 0 && HooksInit() && InstallUiSubstHook(early_rt)) {
      early_hook = early_rt.ui_file_add;
    }
  }
  if (stop_requested()) return;

  const std::string sha = dbhsdk::Sha256FileHex(exe_path.c_str());
  const dbhsdk::TargetVersion* tv =
      sha.empty() ? nullptr : dbhsdk::FindTargetVersion(sha.c_str());
  if (early_hook != 0 && tv != early) {
    LogWarn("bootstrap: the hash does not confirm the build recognised in memory; "
            "ui_subst switched off.");
    DropUiSubstHook();
    early_hook = 0;
  }
  if (sha.empty()) {
    LogWarn("bootstrap: SHA-256 of host executable failed; no target identification possible.");
    LogInfo("DBHook: idle.");
    return;
  }
  LogInfo("bootstrap: host sha256=%s", sha.c_str());
  if (tv == nullptr) {
    LogWarn("bootstrap: unknown target (expected %s).", dbhsdk::kTargetExeSha256);
    LogWarn("bootstrap: no version-database entry for this build; "
            "no engine anchors resolved (safe no-op).");
    LogInfo("DBHook: idle.");
    return;
  }

  LogInfo("bootstrap: using version entry '%s'", tv->label);
  g_target_label.store(tv->label, std::memory_order_release);

  Runtime rt;
  LogInfo("bootstrap: resolved anchors:");
  const bool core_ok = ResolveRuntime(base, *tv, rt, early_hook);
  SetRuntime(rt);
  ProviderInit();
  if (stop_requested()) return;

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

  // Reset the bus explicitly rather than relying on zero-initialised globals.
  // This keeps the publishing contract in one place for tests and future re-init.
  EventsInit();

  if (!GuardInstall()) {
    LogWarn("bootstrap: crash guard failed to install (hook faults will not be trapped).");
  }
  if (stop_requested()) return;

  if (!HooksInit()) {
    LogError("bootstrap: hook engine failed to initialize.");
    LogInfo("DBHook: idle.");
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

  if (!PluginHostInit(self)) {
    LogWarn("bootstrap: plugin host unavailable; continuing without plugins.");
  }
  // Plugins have registered their UI file filters: release held boot movies.
  UiSubstSetPluginsReady();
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

  // A reentrant shutdown request during the last phase has no later checkpoint;
  // honor it here so the teardown is not lost.
  if (stop_requested()) return;
}

void RequestShutdown() {
  // Publish the request before taking the lifecycle lock. If Bootstrap() holds
  // the lock, its checkpoints will see this and tear down; a cross-thread caller
  // would otherwise block behind the entire startup.
  if (g_shutdown.exchange(true)) return;
  std::lock_guard<std::recursive_mutex> life(g_lifecycle);
  if (g_bootstrapping) {
    // Reentrant request from the bootstrap thread (a plugin init callback).
    // The bootstrap thread will run the teardown at its next checkpoint.
    LogWarn("bootstrap: shutdown requested during startup; the bootstrap thread will finish it.");
    return;
  }
  ShutdownLocked();
}

const char* ResolvedTargetLabel() {
  return g_target_label.load(std::memory_order_acquire);
}

}  // namespace dbh
