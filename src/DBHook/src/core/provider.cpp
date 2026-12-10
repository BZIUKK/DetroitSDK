#include "provider.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "audio.h"
#include "game_state.h"
#include "log.h"
#include "lua_bridge.h"
#include "runtime.h"
#include "seq_events.h"
#include "ui_events.h"
#include "ui_subst.h"

namespace dbh {
namespace {

std::atomic<bool> g_initialized{false};
std::atomic<std::uint64_t> g_frame{0};
std::atomic<std::uint32_t> g_pending{0};

// The language snapshot is fed by the live QDR.GameManager getters from the
// boot chunk, on the game/Lua thread. Readers copy it under the mutex.
std::mutex g_language_mu;
DBH_LanguageInfo g_language{};
bool g_language_valid = false;
std::uint32_t g_language_generation = 0;
std::atomic<bool> g_language_polled{false};
std::atomic<std::uint64_t> g_language_poll_frame{0};
std::atomic<bool> g_language_invalid_logged{false};

// Controller fallback probe (used only until the CppCall observer sees a
// SetVariableInt/AddVariableInt("iControllerType")).
std::atomic<std::int32_t> g_controller_probe{-1};
std::atomic<bool> g_controller_probe_ok{false};
std::atomic<std::uint64_t> g_last_controller_probe{0};

// --- Async variable requests -------------------------------------------------

constexpr std::uint32_t kRequestSlots = 64;
constexpr std::uint32_t kResultSlots = 64;
constexpr std::uint64_t kRequestTimeoutFrames = 600;

struct RequestSlot {
  bool used = false;
  bool in_service = false;
  std::uint32_t id = 0;
  std::uint32_t scope = 0;
  std::uint32_t type = 0;
  char name[128] = {0};
  char holder[96] = {0};
  std::uint64_t frame = 0;
};

struct ResultSlot {
  bool used = false;
  std::uint32_t id = 0;
  DBH_VarValue value{};
};

std::mutex g_vars_mu;
RequestSlot g_requests[kRequestSlots];
ResultSlot g_results[kResultSlots];
std::uint32_t g_next_request_id = 1;

void CopyField(char* dst, std::size_t cap, const char* src) {
  if (dst == nullptr || cap == 0) return;
  dst[0] = '\0';
  if (src == nullptr) return;
  std::size_t n = 0;
  for (; n + 1 < cap && src[n] != '\0'; ++n) dst[n] = src[n];
  dst[n] = '\0';
}

void StoreResultLocked(std::uint32_t id, const RequestSlot& req, std::uint32_t status,
                       const char* text) {
  ResultSlot* slot = nullptr;
  for (ResultSlot& r : g_results) {
    if (!r.used) {
      slot = &r;
      break;
    }
  }
  if (slot == nullptr) slot = &g_results[0];  // bounded: never grow the queue
  slot->used = true;
  slot->id = id;
  std::memset(&slot->value, 0, sizeof(slot->value));
  slot->value.struct_size = sizeof(DBH_VarValue);
  slot->value.type = req.type;
  slot->value.status = status;
  if (status != DBH_VAR_STATUS_OK) return;

  if (req.type == DBH_VAR_TYPE_FLOAT) {
    char* end = nullptr;
    const double v = std::strtod(text != nullptr ? text : "", &end);
    if (end == nullptr || end == text) {
      slot->value.status = DBH_VAR_STATUS_ERROR;
      return;
    }
    slot->value.float_value = v;
  } else if (req.type == DBH_VAR_TYPE_INT) {
    char* end = nullptr;
    const long long v = std::strtoll(text != nullptr ? text : "", &end, 0);
    if (end == nullptr || end == text) {
      slot->value.status = DBH_VAR_STATUS_ERROR;
      return;
    }
    slot->value.int_value = v;
  } else if (req.type == DBH_VAR_TYPE_BOOL) {
    if (text != nullptr && (std::strcmp(text, "1") == 0 || std::strcmp(text, "true") == 0)) {
      slot->value.int_value = 1;
    } else if (text != nullptr &&
               (std::strcmp(text, "0") == 0 || std::strcmp(text, "false") == 0)) {
      slot->value.int_value = 0;
    } else {
      slot->value.status = DBH_VAR_STATUS_ERROR;
    }
  } else if (req.type == DBH_VAR_TYPE_STRING) {
    CopyField(slot->value.string_value, sizeof(slot->value.string_value), text);
  } else {
    slot->value.status = DBH_VAR_STATUS_ERROR;
  }
}

void ExpireLocked(std::uint64_t frame) {
  for (RequestSlot& req : g_requests) {
    if (!req.used) continue;
    if (frame < req.frame || frame - req.frame <= kRequestTimeoutFrames) continue;
    StoreResultLocked(req.id, req, DBH_VAR_STATUS_UNAVAILABLE, "");
    req.used = false;
    req.in_service = false;
    if (g_pending.load(std::memory_order_relaxed) > 0) {
      g_pending.fetch_sub(1, std::memory_order_relaxed);
    }
  }
}

bool ControllerKnown() {
  std::int32_t ignored = 0;
  if (GameStateControllerType(&ignored)) return true;
  return g_controller_probe_ok.load(std::memory_order_relaxed);
}

bool ValidLanguageIndex(int value) { return value >= 0 && value <= 25; }

}  // namespace

void ProviderInit() {
  ProviderShutdown();
  g_initialized.store(true, std::memory_order_release);
}

void ProviderShutdown() {
  g_initialized.store(false, std::memory_order_release);
  {
    std::lock_guard<std::mutex> lock(g_vars_mu);
    for (RequestSlot& req : g_requests) req = RequestSlot{};
    for (ResultSlot& res : g_results) res = ResultSlot{};
    g_pending.store(0, std::memory_order_relaxed);
  }
  {
    std::lock_guard<std::mutex> lock(g_language_mu);
    g_language = DBH_LanguageInfo{};
    g_language_valid = false;
    g_language_generation = 0;
  }
  g_controller_probe.store(-1, std::memory_order_relaxed);
  g_controller_probe_ok.store(false, std::memory_order_relaxed);
  g_last_controller_probe.store(0, std::memory_order_relaxed);
  g_language_polled.store(false, std::memory_order_relaxed);
  g_language_poll_frame.store(0, std::memory_order_relaxed);
  g_language_invalid_logged.store(false, std::memory_order_relaxed);
}

void ProviderOnFrame(std::uint64_t frame) {
  if (!g_initialized.load(std::memory_order_acquire)) return;
  g_frame.store(frame, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(g_vars_mu);
    ExpireLocked(frame);
  }

  // Until the CppCall observer sees iControllerType, ask the Lua path for it
  // occasionally. The request is harmless when the bridge is not ready.
  if (!ControllerKnown() && LuaBridgeReady()) {
    const std::uint64_t last = g_last_controller_probe.load(std::memory_order_relaxed);
    if (frame >= last + 120) {
      g_last_controller_probe.store(frame, std::memory_order_relaxed);
      ProviderVarsRequest(DBH_VAR_SCOPE_GLOBAL, DBH_VAR_TYPE_INT, "iControllerType", nullptr);
    }
  }
}

bool ProviderLanguagePollDue() {
  if (!g_initialized.load(std::memory_order_acquire)) return false;
  if (!LuaBridgeReady()) return false;
  if (!g_language_polled.load(std::memory_order_relaxed)) return true;
  const std::uint64_t last = g_language_poll_frame.load(std::memory_order_relaxed);
  const std::uint64_t frame = g_frame.load(std::memory_order_relaxed);
  return frame >= last + 60;
}

void ProviderLanguageUpdate(int gui, int audio, int subtitle) {
  if (!g_initialized.load(std::memory_order_acquire)) return;
  const std::uint64_t frame = g_frame.load(std::memory_order_relaxed);
  g_language_polled.store(true, std::memory_order_relaxed);
  g_language_poll_frame.store(frame, std::memory_order_relaxed);

  if (!ValidLanguageIndex(gui) || !ValidLanguageIndex(audio) ||
      !ValidLanguageIndex(subtitle)) {
    // The boot chunk passes -1/-1/-1 when QDR.GameManager or one of its
    // getters is not ready yet. That is not a bad sample; keep the previous
    // snapshot (if any) and retry on the next poll.
    const bool no_data = gui == -1 && audio == -1 && subtitle == -1;
    if (!no_data && !g_language_invalid_logged.exchange(true, std::memory_order_relaxed)) {
      LogWarn("provider: language getters returned invalid indices (%d/%d/%d); "
              "language capability stays off until a valid read",
              gui, audio, subtitle);
    }
    return;
  }

  std::lock_guard<std::mutex> lock(g_language_mu);
  const bool changed = !g_language_valid || g_language.gui != gui ||
                       g_language.audio != audio || g_language.subtitle != subtitle;
  if (changed) {
    g_language.gui = gui;
    g_language.audio = audio;
    g_language.subtitle = subtitle;
    g_language_valid = true;
    ++g_language_generation;
    LogInfo("provider: language gui=%d audio=%d subtitle=%d", gui, audio, subtitle);
  }
}

bool ProviderHasPendingRequests() {
  return g_initialized.load(std::memory_order_acquire) &&
         g_pending.load(std::memory_order_relaxed) != 0;
}

std::uint32_t ProviderCapabilities() {
  if (!g_initialized.load(std::memory_order_acquire)) return 0;
  std::uint32_t caps = 0;
  const Runtime& rt = GetRuntime();
  if (rt.base != 0) caps |= DBH_CAP_FLOW;
  if (ControllerKnown()) caps |= DBH_CAP_CONTROLLER;
  if (AudioAvailable()) caps |= DBH_CAP_AUDIO;
  {
    std::lock_guard<std::mutex> lock(g_language_mu);
    if (g_language_valid) caps |= DBH_CAP_LANGUAGE;
  }
  if (LuaBridgeReady()) caps |= DBH_CAP_GAME_VARS;
  if (UiSubstAvailable()) caps |= DBH_CAP_UI_FILES;
  if (UiEventsAvailable()) caps |= DBH_CAP_UI_EVENTS;
  if (SeqEventsAvailable()) caps |= DBH_CAP_SEQUENCE_EVENTS;
  return caps;
}

int ProviderFlowSnapshot(DBH_FlowSnapshot* out) {
  if (out == nullptr) return DBH_PROVIDER_INVALID;
  if (out->struct_size != 0 && out->struct_size < sizeof(DBH_FlowSnapshot)) {
    return DBH_PROVIDER_INVALID;
  }
  FlowSnapshot flow{};
  if (!GameStateCopyFlow(&flow)) return DBH_PROVIDER_UNAVAILABLE;
  out->struct_size = sizeof(DBH_FlowSnapshot);
  out->generation = flow.generation;
  out->frame = flow.frame;
  out->scene_active = flow.scene_active ? 1u : 0u;
  out->scan = flow.scan ? 1u : 0u;
  out->paused = flow.paused ? 1u : 0u;
  out->subscene = flow.subscene;
  std::memcpy(out->chapter, flow.chapter, sizeof(out->chapter));
  std::memcpy(out->checkpoint, flow.checkpoint, sizeof(out->checkpoint));
  std::memcpy(out->scene, flow.scene, sizeof(out->scene));
  std::memcpy(out->last_event, flow.last_event, sizeof(out->last_event));
  out->chapter[sizeof(out->chapter) - 1] = '\0';
  out->checkpoint[sizeof(out->checkpoint) - 1] = '\0';
  out->scene[sizeof(out->scene) - 1] = '\0';
  out->last_event[sizeof(out->last_event) - 1] = '\0';
  return DBH_PROVIDER_OK;
}

int ProviderControllerType(std::int32_t* out) {
  if (out == nullptr) return DBH_PROVIDER_INVALID;
  std::int32_t value = 0;
  if (GameStateControllerType(&value)) {
    *out = value;
    return DBH_PROVIDER_OK;
  }
  if (g_controller_probe_ok.load(std::memory_order_relaxed)) {
    *out = g_controller_probe.load(std::memory_order_relaxed);
    return DBH_PROVIDER_OK;
  }
  return DBH_PROVIDER_UNAVAILABLE;
}

int ProviderLanguageInfo(DBH_LanguageInfo* out) {
  if (out == nullptr) return DBH_PROVIDER_INVALID;
  if (out->struct_size != 0 && out->struct_size < sizeof(DBH_LanguageInfo)) {
    return DBH_PROVIDER_INVALID;
  }
  std::lock_guard<std::mutex> lock(g_language_mu);
  if (!g_language_valid) return DBH_PROVIDER_UNAVAILABLE;
  const std::uint32_t generation = g_language_generation;
  *out = g_language;
  out->struct_size = sizeof(DBH_LanguageInfo);
  out->generation = generation;
  return DBH_PROVIDER_OK;
}

std::uint32_t ProviderAudioRecent(DBH_AudioPost* out, std::uint32_t capacity) {
  if (out == nullptr || capacity == 0) return 0;
  constexpr std::size_t kLocalCap = 64;
  if (capacity > kLocalCap) capacity = kLocalCap;
  AudioPostView views[kLocalCap];
  const std::size_t n = AudioRecentPosts(views, capacity);
  for (std::size_t i = 0; i < n; ++i) {
    out[i].hash = views[i].hash;
    out[i].com_id = views[i].com_id;
    out[i].frame = views[i].frame;
    out[i].blocked = views[i].blocked ? 1u : 0u;
    out[i].reserved = 0;
    std::memcpy(out[i].name, views[i].name, sizeof(out[i].name));
    out[i].name[sizeof(out[i].name) - 1] = '\0';
  }
  return static_cast<std::uint32_t>(n);
}

std::uint32_t ProviderVarsRequest(std::uint32_t scope, std::uint32_t type,
                                  const char* name, const char* holder) {
  if (!g_initialized.load(std::memory_order_acquire)) return 0;
  if (name == nullptr || name[0] == '\0') return 0;
  if (scope != DBH_VAR_SCOPE_OBJECT && scope != DBH_VAR_SCOPE_GLOBAL) return 0;
  if (type < DBH_VAR_TYPE_FLOAT || type > DBH_VAR_TYPE_STRING) return 0;

  std::lock_guard<std::mutex> lock(g_vars_mu);
  RequestSlot* slot = nullptr;
  for (RequestSlot& req : g_requests) {
    if (!req.used) {
      slot = &req;
      break;
    }
  }
  if (slot == nullptr) return 0;

  std::uint32_t id = g_next_request_id++;
  if (id == 0) id = g_next_request_id++;
  slot->used = true;
  slot->in_service = false;
  slot->id = id;
  slot->scope = scope;
  slot->type = type;
  CopyField(slot->name, sizeof(slot->name), name);
  CopyField(slot->holder, sizeof(slot->holder), holder);
  slot->frame = g_frame.load(std::memory_order_relaxed);
  g_pending.fetch_add(1, std::memory_order_relaxed);
  return id;
}

int ProviderVarsResult(std::uint32_t request_id, DBH_VarValue* out) {
  if (out == nullptr) return DBH_PROVIDER_INVALID;
  if (out->struct_size != 0 && out->struct_size < sizeof(DBH_VarValue)) {
    return DBH_PROVIDER_INVALID;
  }
  std::lock_guard<std::mutex> lock(g_vars_mu);
  for (const ResultSlot& res : g_results) {
    if (res.used && res.id == request_id) {
      *out = res.value;
      out->struct_size = sizeof(DBH_VarValue);
      return DBH_PROVIDER_OK;
    }
  }
  for (const RequestSlot& req : g_requests) {
    if (req.used && req.id == request_id) return DBH_PROVIDER_UNAVAILABLE;
  }
  return DBH_PROVIDER_INVALID;
}

void ProviderVarsCancel(std::uint32_t request_id) {
  std::lock_guard<std::mutex> lock(g_vars_mu);
  for (RequestSlot& req : g_requests) {
    if (req.used && req.id == request_id) {
      req = RequestSlot{};
      if (g_pending.load(std::memory_order_relaxed) > 0) {
        g_pending.fetch_sub(1, std::memory_order_relaxed);
      }
    }
  }
  for (ResultSlot& res : g_results) {
    if (res.used && res.id == request_id) res = ResultSlot{};
  }
}

bool ProviderNextRequest(PendingRequest* out) {
  if (out == nullptr) return false;
  std::lock_guard<std::mutex> lock(g_vars_mu);
  for (RequestSlot& req : g_requests) {
    if (!req.used || req.in_service) continue;
    req.in_service = true;
    out->id = req.id;
    out->scope = req.scope;
    out->type = req.type;
    CopyField(out->name, sizeof(out->name), req.name);
    CopyField(out->holder, sizeof(out->holder), req.holder);
    return true;
  }
  return false;
}

void ProviderCompleteRequest(std::uint32_t id, std::uint32_t status, const char* text) {
  std::lock_guard<std::mutex> lock(g_vars_mu);
  for (RequestSlot& req : g_requests) {
    if (!req.used || req.id != id) continue;
    StoreResultLocked(id, req, status, text);
    if (req.scope == DBH_VAR_SCOPE_GLOBAL && req.type == DBH_VAR_TYPE_INT &&
        std::strcmp(req.name, "iControllerType") == 0 && status == DBH_VAR_STATUS_OK) {
      char* end = nullptr;
      const long long v = std::strtoll(text != nullptr ? text : "", &end, 0);
      if (end != nullptr && end != text) {
        g_controller_probe.store(static_cast<std::int32_t>(v), std::memory_order_relaxed);
        g_controller_probe_ok.store(true, std::memory_order_relaxed);
      }
    }
    req = RequestSlot{};
    if (g_pending.load(std::memory_order_relaxed) > 0) {
      g_pending.fetch_sub(1, std::memory_order_relaxed);
    }
    return;
  }
}

}  // namespace dbh
