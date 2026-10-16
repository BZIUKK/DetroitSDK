// DBHPluginSample — a minimal native plugin for DBHook.
//
// It subscribes to the per-frame and per-script-event streams and logs a
// throttled summary through the host log. It is the Phase 3 proof that the
// plugin ABI, event bus and hook chain work end to end without the plugin
// knowing a single engine address.

#include <dbh/plugin_api.h>

#include <cstdint>
#include <cstdio>

namespace {

const DBH_Api* g_api = nullptr;

std::uint64_t g_frames = 0;
std::uint64_t g_tasks = 0;
std::uint64_t g_script_events = 0;

void LogSummary() {
  char buf[192];
  std::snprintf(buf, sizeof(buf),
                "sample: frames=%llu tasks=%llu scriptEvents=%llu frameEvents=%llu",
                static_cast<unsigned long long>(g_frames),
                static_cast<unsigned long long>(g_tasks),
                static_cast<unsigned long long>(g_script_events),
                static_cast<unsigned long long>(g_api->published_count(DBH_EVENT_FRAME_BEGIN)));
  g_api->log(DBH_LOG_INFO, buf);
}

void OnFrameBegin(const DBH_Event* ev, void*) {
  ++g_frames;
  if (g_frames == 1) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "sample: first frame (engine frame=%llu)",
                  static_cast<unsigned long long>(ev->frame));
    g_api->log(DBH_LOG_INFO, buf);
  } else if (g_frames % 600 == 0) {
    LogSummary();
  }
}

void OnFrameTask(const DBH_Event*, void*) { ++g_tasks; }

void OnScriptEvent(const DBH_Event* ev, void*) {
  ++g_script_events;
  if (g_script_events <= 5 || g_script_events % 200 == 0) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "sample: script event #%llu (lua_State=%p, engine frame=%llu)",
                  static_cast<unsigned long long>(g_script_events), ev->data,
                  static_cast<unsigned long long>(ev->frame));
    g_api->log(DBH_LOG_INFO, buf);
  }
}

void OnScriptSystemReady(const DBH_Event*, void*) {
  g_api->log(DBH_LOG_INFO, "sample: script-event system ready");
}

}  // namespace

extern "C" __declspec(dllexport) int DBH_PluginInit(const DBH_Api* api) {
  if (api == nullptr || api->abi_version != DBH_PLUGIN_ABI_VERSION ||
      api->struct_size < sizeof(DBH_Api)) {
    return 0;
  }
  g_api = api;

  char buf[160];
  std::snprintf(buf, sizeof(buf), "sample: online (host sdk %s, target '%s')", api->sdk_version(),
                api->target_label());
  api->log(DBH_LOG_INFO, buf);

  api->subscribe(DBH_EVENT_FRAME_BEGIN, &OnFrameBegin, nullptr);
  api->subscribe(DBH_EVENT_FRAME_TASK, &OnFrameTask, nullptr);
  api->subscribe(DBH_EVENT_SCRIPT_EVENT, &OnScriptEvent, nullptr);
  api->subscribe(DBH_EVENT_SCRIPT_SYSTEM_READY, &OnScriptSystemReady, nullptr);
  return 1;
}

extern "C" __declspec(dllexport) void DBH_PluginShutdown(void) {
  if (g_api != nullptr) {
    LogSummary();
    g_api->log(DBH_LOG_INFO, "sample: offline");
  }
}
