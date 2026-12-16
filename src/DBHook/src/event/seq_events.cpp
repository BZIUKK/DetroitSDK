#include "seq_events.h"

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>

#include "config.h"
#include "guard.h"
#include "log.h"

namespace dbh {
namespace {

struct Subscriber {
  DBH_SequenceEventFn fn;
  void* user;
};

std::mutex g_mutex;
Subscriber g_subs[kSeqEventsMaxSubscribers];
std::size_t g_sub_count = 0;
// Lets the detour skip everything while no plugin has subscribed.
std::atomic<std::size_t> g_sub_count_relaxed{0};

std::atomic<bool> g_installed{false};
std::atomic<bool> g_shutdown{false};
std::atomic<std::uint64_t> g_delivered{0};
std::atomic<std::uint64_t> g_unnamed{0};
std::atomic<std::uint64_t> g_sequence{0};
std::atomic<bool> g_logged_first{false};
std::atomic<bool> g_logged_unnamed{false};

// In-flight observations. Shutdown drains this before clearing the subscriber
// table and before the plugin host runs plugin shutdown callbacks.
std::mutex g_delivery_mutex;
std::condition_variable g_delivery_cv;
std::size_t g_active_deliveries = 0;

struct DeliveryScope {
  bool entered = false;
  DeliveryScope() {
    std::lock_guard<std::mutex> lock(g_delivery_mutex);
    if (!g_shutdown.load(std::memory_order_acquire)) {
      ++g_active_deliveries;
      entered = true;
    }
  }
  ~DeliveryScope() {
    if (!entered) return;
    {
      std::lock_guard<std::mutex> lock(g_delivery_mutex);
      --g_active_deliveries;
    }
    g_delivery_cv.notify_all();
  }
};

void* g_trampoline = nullptr;

template <typename T>
T Load(const void* base, std::size_t offset) {
  T v;
  std::memcpy(&v, static_cast<const std::uint8_t*>(base) + offset, sizeof(v));
  return v;
}

// holder -> +0x20 string object -> char*. Copies at most cap - 1 bytes.
bool CopyName(const void* holder, char* out, std::size_t cap) {
  out[0] = '\0';
  if (holder == nullptr) return false;
  const void* str = Load<const void*>(holder, kSeqHolderString);
  if (str == nullptr) return false;
  const char* s = Load<const char*>(str, 0);
  if (s == nullptr) return false;
  std::size_t i = 0;
  for (; i + 1 < cap && s[i] != '\0'; ++i) out[i] = s[i];
  out[i] = '\0';
  return i != 0;
}

struct ReadCall {
  const void* handle;
  DBH_SequenceEvent* ev;
  bool ok;
};

void RunRead(void* ctx) {
  auto* c = static_cast<ReadCall*>(ctx);
  c->ok = SeqEventsReadNames(c->handle, c->ev);
}

struct SubscriberCall {
  Subscriber sub;
  const DBH_SequenceEvent* ev;
};

void RunSubscriber(void* ctx) {
  auto* c = static_cast<SubscriberCall*>(ctx);
  c->sub.fn(c->ev, c->sub.user);
}

using FeedFn = void (*)(void* feed, const void* handle, const char* event_name);

constexpr std::size_t kMaxSeqEventName = 64;

struct EventNameRaw {
  const char* src;
  char name[kMaxSeqEventName];
  bool ok;
};

// The only engine read for the event name, kept pure so GuardRun recovery
// cannot leak locks or C++ state.
void ReadEventName(void* ctx) {
  auto* r = static_cast<EventNameRaw*>(ctx);
  r->ok = false;
  if (r->src == nullptr) return;
  std::size_t i = 0;
  for (; i < sizeof(r->name) - 1; ++i) {
    const char c = r->src[i];
    r->name[i] = c;
    if (c == '\0') {
      r->ok = true;
      return;
    }
  }
  r->name[sizeof(r->name) - 1] = '\0';
}

// The sequence event feed. Observe first, then run the engine's own function
// with the same arguments, always.
void DetourFeed(void* feed, const void* handle, const char* event_name) {
  if (g_sub_count_relaxed.load(std::memory_order_acquire) != 0 && SeqEventsAvailable()) {
    SeqEventsObserve(handle, event_name);
  }
  if (g_trampoline == nullptr) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
      LogError("seq_events: trampoline missing; event observer skipped.");
    }
    return;
  }
  reinterpret_cast<FeedFn>(g_trampoline)(feed, handle, event_name);
}

}  // namespace

bool SeqEventsEnabled() { return ConfigGetBool("seq_events", "DBH_SEQ_EVENTS", true); }

void SeqEventsSetInstalled(bool installed) {
  g_installed.store(installed, std::memory_order_release);
}

bool SeqEventsAvailable() {
  return !g_shutdown.load(std::memory_order_acquire) &&
         g_installed.load(std::memory_order_acquire);
}

void SeqEventsBeginShutdown() {
  g_shutdown.store(true, std::memory_order_release);
  {
    std::unique_lock<std::mutex> lock(g_delivery_mutex);
    g_delivery_cv.wait(lock, [] { return g_active_deliveries == 0; });
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sub_count = 0;
    g_sub_count_relaxed.store(0, std::memory_order_release);
    for (auto& s : g_subs) s = Subscriber{nullptr, nullptr};
  }
  g_installed.store(false, std::memory_order_release);
}

int SeqEventsSubscribe(DBH_SequenceEventFn fn, void* user) {
  if (fn == nullptr) return 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_shutdown.load(std::memory_order_acquire)) return 0;
  if (g_sub_count == kSeqEventsMaxSubscribers) return 0;
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    if (g_subs[i].fn == fn && g_subs[i].user == user) return 0;
  }
  g_subs[g_sub_count++] = Subscriber{fn, user};
  g_sub_count_relaxed.store(g_sub_count, std::memory_order_release);
  return 1;
}

int SeqEventsUnsubscribe(DBH_SequenceEventFn fn, void* user) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    if (g_subs[i].fn == fn && g_subs[i].user == user) {
      for (std::size_t j = i + 1; j < g_sub_count; ++j) g_subs[j - 1] = g_subs[j];
      --g_sub_count;
      g_sub_count_relaxed.store(g_sub_count, std::memory_order_release);
      return 1;
    }
  }
  return 0;
}

std::size_t SeqEventsSubscriberCount() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_sub_count;
}

bool SeqEventsReadNames(const void* handle, DBH_SequenceEvent* out) {
  out->names_known = 0;
  out->sequence[0] = '\0';
  out->clip[0] = '\0';
  if (handle == nullptr) return false;
  const void* record = Load<const void*>(handle, 0);
  if (record == nullptr) return false;
  // Only a resident record holds its clip object; anything else would need
  // the engine's resolver, which this observer never calls.
  if ((Load<std::uint32_t>(record, 0) & kSeqRecordResidentBit) == 0) return false;
  const void* clip = Load<const void*>(record, kSeqRecordObject);
  if (clip == nullptr) return false;
  const bool have_clip =
      CopyName(Load<const void*>(clip, kSeqClipNameHolder), out->clip, sizeof(out->clip));
  const void* seq = Load<const void*>(clip, kSeqClipSequence);
  const bool have_seq =
      seq != nullptr && CopyName(Load<const void*>(seq, kSeqSequenceNameHolder), out->sequence,
                                 sizeof(out->sequence));
  if (!have_clip || !have_seq) {
    out->sequence[0] = '\0';
    out->clip[0] = '\0';
    return false;
  }
  out->names_known = 1;
  return true;
}

SeqEventsResult SeqEventsObserve(const void* handle, const char* event_name) {
  if (handle == nullptr || event_name == nullptr || !SeqEventsAvailable()) {
    return SeqEventsResult::kIgnored;
  }
  DeliveryScope delivery;
  if (!delivery.entered) return SeqEventsResult::kIgnored;

  EventNameRaw raw{};
  raw.src = event_name;
  if (!GuardRun(&ReadEventName, &raw) || !raw.ok) return SeqEventsResult::kIgnored;
  const char* safe_name = raw.name;
  std::uint32_t kind = 0;
  if (std::strcmp(safe_name, "StartMovie") == 0) {
    kind = DBH_SEQUENCE_CLIP_START;
  } else if (std::strcmp(safe_name, "StopMovie") == 0) {
    kind = DBH_SEQUENCE_CLIP_STOP;
  } else {
    return SeqEventsResult::kIgnored;
  }

  Subscriber subs[kSeqEventsMaxSubscribers];
  std::size_t count = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    count = g_sub_count;
    for (std::size_t i = 0; i < count; ++i) subs[i] = g_subs[i];
  }
  if (count == 0) return SeqEventsResult::kIgnored;

  DBH_SequenceEvent ev{};
  ev.struct_size = static_cast<std::uint32_t>(sizeof(DBH_SequenceEvent));
  ev.kind = kind;
  ev.movie = reinterpret_cast<std::uintptr_t>(handle) - kSeqMovieHandleOffset;
  ReadCall read{handle, &ev, false};
  SeqEventsResult result = SeqEventsResult::kDelivered;
  if (!GuardRun(&RunRead, &read)) {
    ev.names_known = 0;
    ev.sequence[0] = '\0';
    ev.clip[0] = '\0';
    result = SeqEventsResult::kFaulted;
  }
  ev.sequence_number = g_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
  g_delivered.fetch_add(1, std::memory_order_relaxed);
  if (ev.names_known == 0) {
    g_unnamed.fetch_add(1, std::memory_order_relaxed);
    if (!g_logged_unnamed.exchange(true)) {
      LogInfo("seq_events: first clip event without readable names (delivered unnamed).");
    }
  } else if (!g_logged_first.exchange(true)) {
    LogInfo("seq_events: first delivery: %s %s/%s", safe_name, ev.sequence, ev.clip);
  }

  for (std::size_t i = 0; i < count; ++i) {
    SubscriberCall call{subs[i], &ev};
    if (!GuardRun(&RunSubscriber, &call)) {
      LogWarn("seq_events: a subscriber faulted; later subscribers skipped.");
      return SeqEventsResult::kFaulted;
    }
  }
  return result;
}

std::uint64_t SeqEventsDeliveredCount() { return g_delivered.load(std::memory_order_relaxed); }
std::uint64_t SeqEventsUnnamedCount() { return g_unnamed.load(std::memory_order_relaxed); }

void* SeqEventsDetour() { return reinterpret_cast<void*>(&DetourFeed); }
void** SeqEventsTrampolineSlot() { return &g_trampoline; }

}  // namespace dbh
