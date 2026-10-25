#include "plugin_host.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "dbh/plugin_api.h"
#include "dbhsdk/version.h"
#include "dbhsdk/version_db.h"
#include "event_bus.h"
#include "log.h"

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

// --- Host API implementation ------------------------------------------------

int ApiSubscribe(std::uint32_t type, DBH_EventFn fn, void* user) {
  return EventsSubscribe(type, reinterpret_cast<EventFn>(fn), user) ? 1 : 0;
}

int ApiUnsubscribe(std::uint32_t type, DBH_EventFn fn, void* user) {
  return EventsUnsubscribe(type, reinterpret_cast<EventFn>(fn), user) ? 1 : 0;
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

const char* ApiTargetLabel() {
  const dbhsdk::TargetVersion* tv = dbhsdk::KnownTargetVersion();
  return (tv != nullptr) ? tv->label : "";
}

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
};

std::wstring FileNameOf(const std::wstring& path) {
  const auto slash = path.find_last_of(L"\\/");
  return (slash == std::wstring::npos) ? path : path.substr(slash + 1);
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

  const int rc = init(&g_api);
  if (rc == 0) {
    // Do not FreeLibrary here: init may already have subscribed (or stored the
    // API pointer) before deciding to reject the host, and unloading would leave
    // dangling callbacks behind. Like every plugin, it stays mapped; a rejected
    // plugin is simply not tracked for shutdown.
    LogWarn("plugins: '%ls' rejected the host (init returned 0); left loaded, not tracked.",
            name.c_str());
    return;
  }

  auto shutdown = ProcAddr<DBH_PluginShutdownFn>(mod, DBH_PLUGIN_SHUTDOWN_NAME);
  g_plugins.push_back(LoadedPlugin{shutdown});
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
  do {
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
    LoadOne(prefix + fd.cFileName);
  } while (FindNextFileW(find, &fd) != 0);
  FindClose(find);

  LogInfo("plugins: %zu loaded.", g_plugins.size());
  return true;
}

void PluginHostShutdown() {
  for (auto it = g_plugins.rbegin(); it != g_plugins.rend(); ++it) {
    if (it->shutdown != nullptr) {
      it->shutdown();
    }
  }
  g_plugins.clear();
}

std::size_t PluginCount() { return g_plugins.size(); }

}  // namespace dbh
