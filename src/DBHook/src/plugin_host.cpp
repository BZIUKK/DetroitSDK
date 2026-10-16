#include "plugin_host.h"

#include <cstddef>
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

struct LoadedPlugin {
  HMODULE module;
  DBH_PluginShutdownFn shutdown;
  std::wstring name;
};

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

  auto init = reinterpret_cast<DBH_PluginInitFn>(GetProcAddress(mod, DBH_PLUGIN_INIT_NAME));
  if (init == nullptr) {
    LogWarn("plugins: '%ls' has no %s export; skipped.", name.c_str(), DBH_PLUGIN_INIT_NAME);
    FreeLibrary(mod);
    return;
  }

  const int rc = init(&g_api);
  if (rc == 0) {
    LogWarn("plugins: '%ls' rejected the host (init returned 0).", name.c_str());
    FreeLibrary(mod);
    return;
  }

  auto shutdown =
      reinterpret_cast<DBH_PluginShutdownFn>(GetProcAddress(mod, DBH_PLUGIN_SHUTDOWN_NAME));
  g_plugins.push_back(LoadedPlugin{mod, shutdown, name});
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
