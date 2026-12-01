// DBHPluginFaultTest — opt-in native plugin used to verify the crash guard.
//
// This is deliberately not shipped with DBHook. It subscribes to the frame event
// and raises one real access violation after a short warm-up, inside the plugin
// callback. The host publishes events under GuardRun(), so the fault should be
// logged and recovered without taking the game down. The next callback logs
// "survived" to prove control returned to the host and the event stream kept
// running.
//
// Build with -DDBH_BUILD_FAULT_TEST_PLUGIN=ON and copy the DLL into the game's
// plugins\ directory for a live test.

#include <dbh/plugin_api.h>

#include <cstdint>
#include <cstdio>

namespace {

const DBH_Api* g_api = nullptr;
std::uint64_t g_frames = 0;
bool g_faulted = false;
bool g_survival_logged = false;

void OnFrameBegin(const DBH_Event*, void*) {
  ++g_frames;

  if (g_faulted) {
    if (!g_survival_logged) {
      char buf[96];
      std::snprintf(buf, sizeof(buf), "fault-test: survived after fault (frame %llu)",
                    static_cast<unsigned long long>(g_frames));
      g_api->log(DBH_LOG_INFO, buf);
      g_survival_logged = true;
    }
    return;
  }

  // Warm up first so the load, ABI check and subscription are already proven
  // before the fault. 120 frames is roughly two seconds at 60 FPS.
  if (g_frames < 120) return;

  g_api->log(DBH_LOG_WARN, "fault-test: faulting now");
  g_faulted = true;
  const std::uintptr_t zero = 0;
  *reinterpret_cast<volatile int*>(zero) = 1;
}

}  // namespace

extern "C" __declspec(dllexport) int DBH_PluginInit(const DBH_Api* api) {
  if (api == nullptr || api->abi_version != DBH_PLUGIN_ABI_VERSION ||
      api->struct_size < sizeof(DBH_Api)) {
    return 0;
  }
  g_api = api;
  g_frames = 0;
  g_faulted = false;
  g_survival_logged = false;

  char buf[160];
  std::snprintf(buf, sizeof(buf), "fault-test: online (host sdk %s, target '%s')",
                api->sdk_version(), api->target_label());
  api->log(DBH_LOG_INFO, buf);

  return api->subscribe(DBH_EVENT_FRAME_BEGIN, &OnFrameBegin, nullptr) ? 1 : 0;
}

extern "C" __declspec(dllexport) void DBH_PluginShutdown(void) {
  if (g_api != nullptr) {
    g_api->log(DBH_LOG_INFO, "fault-test: offline");
  }
}
