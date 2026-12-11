#include "plugin_host.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "bootstrap.h"
#include "dbh/plugin_api.h"
#include "dbhsdk/aob.h"
#include "dbhsdk/version.h"
#include "event_bus.h"
#include "guard.h"
#include "log.h"
#include "provider.h"
#include "seq_events.h"
#include "ui_events.h"
#include "ui_subst.h"

namespace dbh {
namespace {

// The C ABI event and the internal event must stay layout-compatible: the host
// hands plugins a pointer to its own Event through the API.
static_assert(sizeof(DBH_Event) == sizeof(Event), "DBH_Event/Event size mismatch");
static_assert(offsetof(DBH_Event, type) == offsetof(Event, type), "DBH_Event.type offset");
static_assert(offsetof(DBH_Event, task) == offsetof(Event, task), "DBH_Event.task offset");
static_assert(offsetof(DBH_Event, frame) == offsetof(Event, frame), "DBH_Event.frame offset");
static_assert(offsetof(DBH_Event, data) == offsetof(Event, data), "DBH_Event.data offset");

// The C enum mirrors must stay numerically identical on both sides of the ABI;
// a silent renumbering would route every plugin callback to the wrong event.
// (Compared as integers: they are distinct enum types on the C++ side.)
static_assert(static_cast<std::uint32_t>(DBH_EVENT_NONE) ==
                  static_cast<std::uint32_t>(kEventNone), "DBH_EVENT_NONE");
static_assert(static_cast<std::uint32_t>(DBH_EVENT_FRAME_BEGIN) ==
                  static_cast<std::uint32_t>(kEventFrameBegin), "DBH_EVENT_FRAME_BEGIN");
static_assert(static_cast<std::uint32_t>(DBH_EVENT_FRAME_END) ==
                  static_cast<std::uint32_t>(kEventFrameEnd), "DBH_EVENT_FRAME_END");
static_assert(static_cast<std::uint32_t>(DBH_EVENT_FRAME_TASK) ==
                  static_cast<std::uint32_t>(kEventFrameTask), "DBH_EVENT_FRAME_TASK");
static_assert(static_cast<std::uint32_t>(DBH_EVENT_SCRIPT_EVENT) ==
                  static_cast<std::uint32_t>(kEventScriptEvent), "DBH_EVENT_SCRIPT_EVENT");
static_assert(static_cast<std::uint32_t>(DBH_EVENT_SCRIPT_SYSTEM_READY) ==
                  static_cast<std::uint32_t>(kEventScriptSystemReady),
              "DBH_EVENT_SCRIPT_SYSTEM_READY");
static_assert(static_cast<std::uint32_t>(DBH_EVENT_MOD_MESSAGE) ==
                  static_cast<std::uint32_t>(kEventModMessage), "DBH_EVENT_MOD_MESSAGE");
static_assert(static_cast<std::uint32_t>(DBH_EVENT_TYPE_COUNT) ==
                  static_cast<std::uint32_t>(kEventTypeCount), "DBH_EVENT_TYPE_COUNT");
static_assert(DBH_LOG_INFO == 0 && DBH_LOG_WARN == 1 && DBH_LOG_ERROR == 2,
              "DBH_LOG_* levels");

struct LoadedPlugin {
  DBH_PluginShutdownFn shutdown;
};

// See hook_engine.cpp: route the FARPROC through void* so the typed function
// pointer conversion states its intent instead of tripping -Wcast-function-type.
template <typename Fn>
Fn ProcAddr(HMODULE mod, const char* name) {
  return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(mod, name)));
}

std::vector<LoadedPlugin> g_plugins;
// Bootstrap loads/shuts down on the lifecycle thread, but DBHook_PluginCount is
// exported and may be called from any thread; the vector needs its own lock.
std::mutex g_plugins_mutex;

// While a plugin's init runs, subscriptions it makes are attributed to that
// module so a plugin that rejects the host can be disconnected cleanly.
static thread_local HMODULE t_current_plugin = nullptr;
static std::mutex g_plugin_subs_mutex;
struct PluginSub {
  HMODULE mod;
  std::uint32_t type;
  DBH_EventFn fn;
  void* user;
};
static std::vector<PluginSub> g_plugin_subs;

// --- Host API implementation ------------------------------------------------

int ApiSubscribe(std::uint32_t type, DBH_EventFn fn, void* user) {
  if (!EventsSubscribe(type, reinterpret_cast<EventFn>(fn), user)) return 0;
  // Track only subscriptions that actually took effect; a rejected plugin's
  // cleanup then has nothing stale to unsubscribe.
  if (t_current_plugin != nullptr) {
    std::lock_guard<std::mutex> lock(g_plugin_subs_mutex);
    g_plugin_subs.push_back(PluginSub{t_current_plugin, type, fn, user});
  }
  return 1;
}

int ApiUnsubscribe(std::uint32_t type, DBH_EventFn fn, void* user) {
  const int rc = EventsUnsubscribe(type, reinterpret_cast<EventFn>(fn), user) ? 1 : 0;
  // Keep the rejected-plugin cleanup list in sync: a plugin that unsubscribes
  // itself during init must not leave a stale entry behind. The bus call runs
  // before the tracking lock is taken; LoadOne's reject path collects under the
  // lock and unsubscribes after releasing it, so both paths share one order.
  if (t_current_plugin != nullptr) {
    std::lock_guard<std::mutex> lock(g_plugin_subs_mutex);
    g_plugin_subs.erase(
        std::remove_if(g_plugin_subs.begin(), g_plugin_subs.end(),
                       [&](const PluginSub& s) {
                         return s.mod == t_current_plugin && s.type == type && s.fn == fn &&
                                s.user == user;
                       }),
        g_plugin_subs.end());
  }
  return rc;
}

std::uint64_t ApiPublishedCount(std::uint32_t type) { return EventsPublishCount(type); }
std::uint64_t ApiTotalPublished() { return EventsTotalPublished(); }

void ApiLog(int level, const char* msg) {
  const char* text = (msg != nullptr) ? msg : "(null)";
  switch (level) {
    case DBH_LOG_ERROR:
      LogError("plugin: %s", text);
      break;
    case DBH_LOG_WARN:
      LogWarn("plugin: %s", text);
      break;
    default:
      LogInfo("plugin: %s", text);
      break;
  }
}

const char* ApiSdkVersion() { return dbhsdk::version_string(); }

const char* ApiTargetLabel() { return ResolvedTargetLabel(); }

const DBH_Api g_api = {
    DBH_PLUGIN_ABI_VERSION,
    static_cast<std::uint32_t>(sizeof(DBH_Api)),
    &ApiSubscribe,
    &ApiUnsubscribe,
    &ApiPublishedCount,
    &ApiTotalPublished,
    &ApiLog,
    &ApiSdkVersion,
    &ApiTargetLabel,
    DBH_PROVIDER_SCHEMA_VERSION,
    &ProviderCapabilities,
    &ProviderFlowSnapshot,
    &ProviderControllerType,
    &ProviderLanguageInfo,
    &ProviderAudioRecent,
    &ProviderVarsRequest,
    &ProviderVarsResult,
    &ProviderVarsCancel,
    &UiSubstAddFilter,
    &UiSubstRemoveFilter,
    &UiEventsSubscribe,
    &UiEventsUnsubscribe,
    &UiEventsGetString,
    &UiEventsGetNumber,
    &SeqEventsSubscribe,
    &SeqEventsUnsubscribe,
};

std::wstring FileNameOf(const std::wstring& path) {
  const auto slash = path.find_last_of(L"\\/");
  return (slash == std::wstring::npos) ? path : path.substr(slash + 1);
}

// Register the plugin's mapped image with the crash guard before its init runs,
// so a fault in a callback it subscribes during init is already covered when the
// callback executes under GuardRun. The module stays mapped even when init
// rejects the host, so the range remains valid for the process lifetime.
void RegisterGuardedImage(HMODULE mod, const std::wstring& name) {
  const auto base = reinterpret_cast<std::uintptr_t>(mod);
  const std::size_t size = dbhsdk::ModuleImageSize(base);
  if (size == 0) {
    LogWarn("plugins: cannot determine image size for '%ls'; plugin faults stay unguarded.",
            name.c_str());
    return;
  }
  if (!GuardAddCodeRange(base, base + size)) {
    LogWarn("plugins: could not register a guard range for '%ls' (table full?); "
            "plugin faults stay unguarded.",
            name.c_str());
    return;
  }
  LogInfo("plugins: guard range '%ls' 0x%llx+0x%zx", name.c_str(),
          static_cast<unsigned long long>(base), size);
}

void LoadOne(const std::wstring& full) {
  const std::wstring name = FileNameOf(full);
  HMODULE mod = LoadLibraryW(full.c_str());
  if (mod == nullptr) {
    LogWarn("plugins: LoadLibrary('%ls') failed (err=%lu)", name.c_str(), GetLastError());
    return;
  }

  auto init = ProcAddr<DBH_PluginInitFn>(mod, DBH_PLUGIN_INIT_NAME);
  if (init == nullptr) {
    LogWarn("plugins: '%ls' has no %s export; skipped.", name.c_str(), DBH_PLUGIN_INIT_NAME);
    FreeLibrary(mod);
    return;
  }

  RegisterGuardedImage(mod, name);

  t_current_plugin = mod;
  const int rc = init(&g_api);
  t_current_plugin = nullptr;
  if (rc == 0) {
    // The plugin rejected the host. Drop any subscriptions it made before
    // returning 0 so its callbacks stop receiving events. Collect under the
    // tracking lock, then unsubscribe outside it: holding it across a bus call
    // here would invert the order used by ApiUnsubscribe.
    std::vector<PluginSub> stale;
    {
      std::lock_guard<std::mutex> lock(g_plugin_subs_mutex);
      for (auto it = g_plugin_subs.begin(); it != g_plugin_subs.end();) {
        if (it->mod == mod) {
          stale.push_back(*it);
          it = g_plugin_subs.erase(it);
        } else {
          ++it;
        }
      }
    }
    for (const PluginSub& s : stale) {
      EventsUnsubscribe(s.type, reinterpret_cast<EventFn>(s.fn), s.user);
    }
    // The module itself stays mapped: FreeLibrary could invalidate pointers the
    // plugin cached before returning 0. It is simply not tracked for shutdown.
    LogWarn("plugins: '%ls' rejected the host (init returned 0); subscriptions removed, "
            "module left loaded, not tracked.", name.c_str());
    return;
  }

  {
    std::lock_guard<std::mutex> lock(g_plugin_subs_mutex);
    g_plugin_subs.erase(
        std::remove_if(g_plugin_subs.begin(), g_plugin_subs.end(),
                       [mod](const PluginSub& s) { return s.mod == mod; }),
        g_plugin_subs.end());
  }
  auto shutdown = ProcAddr<DBH_PluginShutdownFn>(mod, DBH_PLUGIN_SHUTDOWN_NAME);
  {
    std::lock_guard<std::mutex> lock(g_plugins_mutex);
    g_plugins.push_back(LoadedPlugin{shutdown});
  }
  LogInfo("plugins: loaded '%ls'%s", name.c_str(), (shutdown != nullptr) ? "" : " (no shutdown fn)");
}

}  // namespace

bool PluginHostInit(HMODULE self) {
  wchar_t path[MAX_PATH * 2]{};
  const DWORD n = GetModuleFileNameW(self, path, static_cast<DWORD>(std::size(path)));
  if (n == 0 || n >= std::size(path)) {
    LogWarn("plugins: could not resolve the DBHook directory; none loaded.");
    return false;
  }
  std::wstring dir(path, n);
  const auto slash = dir.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return false;
  dir.resize(slash);

  const std::wstring pattern = dir + L"\\plugins\\*.dll";
  WIN32_FIND_DATAW fd{};
  HANDLE find = FindFirstFileW(pattern.c_str(), &fd);
  if (find == INVALID_HANDLE_VALUE) {
    LogInfo("plugins: no plugin folder (%ls); none loaded.", pattern.c_str());
    return true;
  }

  const std::wstring prefix = dir + L"\\plugins\\";
  std::vector<std::wstring> files;
  do {
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
    files.emplace_back(prefix + fd.cFileName);
  } while (FindNextFileW(find, &fd) != 0);
  FindClose(find);
  // Load in a deterministic order so init side effects and shutdown order are
  // reproducible across filesystems.
  std::sort(files.begin(), files.end());
  for (const std::wstring& full : files) LoadOne(full);

  {
    std::lock_guard<std::mutex> lock(g_plugins_mutex);
    LogInfo("plugins: %zu loaded.", g_plugins.size());
  }
  return true;
}

void PluginHostShutdown() {
  // Snapshot and clear under the lock, then run shutdown callbacks outside it:
  // a plugin's shutdown is arbitrary code and must not run under our mutex.
  std::vector<LoadedPlugin> plugins;
  {
    std::lock_guard<std::mutex> lock(g_plugins_mutex);
    plugins.swap(g_plugins);
  }
  for (auto it = plugins.rbegin(); it != plugins.rend(); ++it) {
    if (it->shutdown != nullptr) {
      it->shutdown();
    }
  }
}

std::size_t PluginCount() {
  std::lock_guard<std::mutex> lock(g_plugins_mutex);
  return g_plugins.size();
}

const DBH_Api* PluginApi() { return &g_api; }

}  // namespace dbh
