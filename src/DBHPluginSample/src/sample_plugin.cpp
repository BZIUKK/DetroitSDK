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
std::uint64_t g_script_events = 0;

// Connor's deviance is the one relationship score the demo exposes. Reading it
// through the provider queue is the cheapest live end-to-end test of
// DBH_Api.vars_request: this plugin queues the request, DBH._tick services it on
// the game thread, and the result is copied back without this thread touching
// the engine. The score lives on the shared relationship holder.
constexpr char kDevianceGuid[] = "07695043-4041-4776-9e8b-150918b91ce9";
constexpr char kDevianceHolder[] = "GO_15d77ed32e94a855";
std::uint32_t g_dev_request = 0;
std::uint64_t g_dev_next_frame = 0;
double g_dev_last = 0.0;
bool g_dev_have = false;
bool g_dev_warned = false;

void LogSummary() {
  char buf[192];
  std::snprintf(buf, sizeof(buf),
                "sample: frames=%llu scriptEvents=%llu frameEvents=%llu",
                static_cast<unsigned long long>(g_frames),
                static_cast<unsigned long long>(g_script_events),
                static_cast<unsigned long long>(g_api->published_count(DBH_EVENT_FRAME_BEGIN)));
  g_api->log(DBH_LOG_INFO, buf);
}

// Read the provider surface once in a while. Every call is a copy of state the
// host already observed; none of them calls the engine. Providers report
// unavailable explicitly, so the sample prints that instead of guessing.
void LogProviders() {
  if (g_api->provider_schema_version != DBH_PROVIDER_SCHEMA_VERSION) return;
  const std::uint32_t caps = g_api->capabilities();

  DBH_FlowSnapshot flow{};
  flow.struct_size = sizeof(flow);
  char flow_text[256];
  if (g_api->flow_snapshot(&flow) == DBH_PROVIDER_OK) {
    std::snprintf(flow_text, sizeof(flow_text),
                  "flow scene='%s' chapter='%s' active=%u paused=%u frame=%llu gen=%u",
                  flow.scene, flow.chapter, flow.scene_active, flow.paused,
                  static_cast<unsigned long long>(flow.frame), flow.generation);
  } else {
    std::snprintf(flow_text, sizeof(flow_text), "flow unavailable");
  }

  DBH_LanguageInfo lang{};
  lang.struct_size = sizeof(lang);
  char lang_text[128];
  if (g_api->language_info(&lang) == DBH_PROVIDER_OK) {
    std::snprintf(lang_text, sizeof(lang_text), "language gui=%d audio=%d subtitle=%d",
                  lang.gui, lang.audio, lang.subtitle);
  } else {
    std::snprintf(lang_text, sizeof(lang_text), "language unavailable");
  }

  std::int32_t controller = -1;
  char controller_text[64];
  if (g_api->controller_type(&controller) == DBH_PROVIDER_OK) {
    std::snprintf(controller_text, sizeof(controller_text), "controller=%d", controller);
  } else {
    std::snprintf(controller_text, sizeof(controller_text), "controller unavailable");
  }

  DBH_AudioPost posts[4];
  const std::uint32_t post_count = g_api->audio_recent(posts, 4);
  char audio_text[160];
  if (post_count > 0 && posts[0].name[0] != '\0') {
    std::snprintf(audio_text, sizeof(audio_text), "audio recent=%u %s", post_count,
                  posts[0].name);
  } else {
    std::snprintf(audio_text, sizeof(audio_text), "audio recent=%u", post_count);
  }

  char buf[640];
  std::snprintf(buf, sizeof(buf), "sample: caps=0x%X %s %s %s %s", caps, flow_text,
                controller_text, lang_text, audio_text);
  g_api->log(DBH_LOG_INFO, buf);
}

// Queue a deviance read through the async provider queue and log the result.
// The request is re-issued every five seconds so a change after the chapter
// starts shows up; a failed request is retried without spamming the log.
void PollDeviance(std::uint64_t frame) {
  if (g_api == nullptr || g_api->provider_schema_version != DBH_PROVIDER_SCHEMA_VERSION) {
    return;
  }
  if ((g_api->capabilities() & DBH_CAP_GAME_VARS) == 0) return;

  if (g_dev_request != 0) {
    DBH_VarValue value{};
    value.struct_size = sizeof(value);
    const int ready = g_api->vars_result(g_dev_request, &value);
    if (ready == DBH_PROVIDER_OK) {
      if (value.status == DBH_VAR_STATUS_OK) {
        if (!g_dev_have || value.float_value != g_dev_last) {
          char buf[96];
          std::snprintf(buf, sizeof(buf), "sample: deviance=%.3f (provider queue)",
                        value.float_value);
          g_api->log(DBH_LOG_INFO, buf);
          g_dev_last = value.float_value;
          g_dev_have = true;
        }
      } else if (!g_dev_warned) {
        g_dev_warned = true;
        char buf[80];
        std::snprintf(buf, sizeof(buf), "sample: deviance unavailable (status %u)",
                      value.status);
        g_api->log(DBH_LOG_INFO, buf);
      }
      g_api->vars_cancel(g_dev_request);
      g_dev_request = 0;
      g_dev_next_frame = frame + 300;
    } else if (ready == DBH_PROVIDER_INVALID) {
      g_dev_request = 0;
      g_dev_next_frame = frame + 300;
    }
    return;
  }

  if (frame < g_dev_next_frame) return;
  g_dev_request = g_api->vars_request(DBH_VAR_SCOPE_OBJECT, DBH_VAR_TYPE_FLOAT,
                                      kDevianceGuid, kDevianceHolder);
  if (g_dev_request == 0) g_dev_next_frame = frame + 60;
}

void OnFrameBegin(const DBH_Event* ev, void*) {
  ++g_frames;
  PollDeviance(ev->frame);
  if (g_frames == 1) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "sample: first frame (engine frame=%llu)",
                  static_cast<unsigned long long>(ev->frame));
    g_api->log(DBH_LOG_INFO, buf);
    LogProviders();
  } else if (g_frames % 600 == 0) {
    LogSummary();
    LogProviders();
  }
}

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
  g_dev_request = 0;
  g_dev_next_frame = 0;
  g_dev_last = 0.0;
  g_dev_have = false;
  g_dev_warned = false;

  char buf[160];
  std::snprintf(buf, sizeof(buf), "sample: online (host sdk %s, target '%s')", api->sdk_version(),
                api->target_label());
  api->log(DBH_LOG_INFO, buf);

  api->subscribe(DBH_EVENT_FRAME_BEGIN, &OnFrameBegin, nullptr);
  // Deliberately not subscribing to DBH_EVENT_FRAME_TASK: it publishes 144
  // times per frame, and every subscriber call is wrapped in a guard frame.
  // The sample only needs one heartbeat per frame.
  api->subscribe(DBH_EVENT_SCRIPT_EVENT, &OnScriptEvent, nullptr);
  api->subscribe(DBH_EVENT_SCRIPT_SYSTEM_READY, &OnScriptSystemReady, nullptr);
  return 1;
}

extern "C" __declspec(dllexport) void DBH_PluginShutdown(void) {
  if (g_api != nullptr) {
    if (g_dev_request != 0 && g_api->vars_cancel != nullptr) {
      g_api->vars_cancel(g_dev_request);
      g_dev_request = 0;
    }
    LogSummary();
    g_api->log(DBH_LOG_INFO, "sample: offline");
  }
}
