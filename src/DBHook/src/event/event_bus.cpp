#include "event_bus.h"

#include <atomic>
#include <mutex>

namespace dbh {
namespace {

struct Subscriber {
  std::uint32_t type;
  EventFn fn;
  void* user;
};

// std::mutex is already linked through the rest of the module (hooks.cpp,
// lua_bridge.cpp); a CRITICAL_SECTION plus hand-rolled one-time init added a
// second locking idiom for no gain.
std::mutex g_lock;
Subscriber g_subs[kEventMaxSubscribers];
std::size_t g_sub_count = 0;
// Version counter for the subscriber list. Incremented on every subscribe/unsubscribe.
// Used by EventsPublish to detect concurrent modifications and retry the snapshot.
std::atomic<std::uint64_t> g_sub_version{0};

std::atomic<std::uint64_t> g_counts[kEventTypeCount];
std::atomic<std::uint64_t> g_total{0};
// Per-type subscriber count, so a publish with no listeners skips both the
// registry lock and the (much more expensive) guard frame around it. The task
// event fires ~144 times per frame, so this is the hot case.
std::atomic<std::size_t> g_type_subs[kEventTypeCount];
// Cleared by EventsBeginShutdown so in-flight detours stop delivering during
// teardown. Subscriptions remain valid; publishes just become no-ops.
std::atomic<bool> g_publish_enabled{true};

}  // namespace

void EventsBeginShutdown() {
  g_publish_enabled.store(false, std::memory_order_release);
}

void EventsInit() {
  // Reset to a pristine, publishing state. The process starts this way via the
  // zero-initialised globals; tests and a future in-process re-init call this
  // explicitly so a previous EventsShutdown() cannot leave the bus silent.
  g_publish_enabled.store(true, std::memory_order_release);
  std::lock_guard<std::mutex> lock(g_lock);
  g_sub_count = 0;
  for (auto& n : g_type_subs) n.store(0, std::memory_order_release);
  for (auto& c : g_counts) c.store(0, std::memory_order_relaxed);
  g_total.store(0, std::memory_order_relaxed);
  g_sub_version.fetch_add(1, std::memory_order_release);
}

void EventsShutdown() {
  g_publish_enabled.store(false, std::memory_order_release);
  std::lock_guard<std::mutex> lock(g_lock);
  g_sub_count = 0;
  for (auto& n : g_type_subs) n.store(0, std::memory_order_release);
}

bool EventsSubscribe(std::uint32_t type, EventFn fn, void* user) {
  if (fn == nullptr || type == kEventNone || type >= kEventTypeCount) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  // Idempotent: ignore a duplicate (type, fn, user).
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    if (g_subs[i].type == type && g_subs[i].fn == fn && g_subs[i].user == user) {
      return true;
    }
  }
  if (g_sub_count >= kEventMaxSubscribers) {
    return false;
  }
  g_subs[g_sub_count++] = Subscriber{type, fn, user};
  g_type_subs[type].fetch_add(1, std::memory_order_release);
  g_sub_version.fetch_add(1, std::memory_order_release);
  return true;
}

bool EventsUnsubscribe(std::uint32_t type, EventFn fn, void* user) {
  if (fn == nullptr) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  bool removed = false;
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    if (g_subs[i].type == type && g_subs[i].fn == fn && g_subs[i].user == user) {
      if (i != g_sub_count - 1) g_subs[i] = g_subs[g_sub_count - 1];
      --g_sub_count;
      g_type_subs[type].fetch_sub(1, std::memory_order_release);
      g_sub_version.fetch_add(1, std::memory_order_release);
      removed = true;
      break;
    }
  }
  return removed;
}

void EventsPublish(const Event& ev) {
  if (ev.type == kEventNone || ev.type >= kEventTypeCount) return;
  if (!g_publish_enabled.load(std::memory_order_acquire)) return;
  g_counts[ev.type].fetch_add(1, std::memory_order_relaxed);
  g_total.fetch_add(1, std::memory_order_relaxed);

  // Fast path: nobody is listening. No lock, no snapshot, no allocation.
  if (g_type_subs[ev.type].load(std::memory_order_acquire) == 0) return;

  // Snapshot the matching subscribers under the lock, then invoke outside it.
  // Use version counter to detect concurrent modifications and retry.
  // Consequence: a handler that unsubscribes during a publish still receives
  // that in-flight event, and a handler added during one waits for the next.
  Subscriber local[kEventMaxSubscribers];
  std::size_t n = 0;

  for (int attempt = 0; attempt < 3; ++attempt) {
    const std::uint64_t version_before = g_sub_version.load(std::memory_order_acquire);
    {
      std::lock_guard<std::mutex> lock(g_lock);
      for (std::size_t i = 0; i < g_sub_count && n < kEventMaxSubscribers; ++i) {
        if (g_subs[i].type == ev.type) local[n++] = g_subs[i];
      }
    }
    const std::uint64_t version_after = g_sub_version.load(std::memory_order_acquire);
    if (version_before == version_after) break;  // No concurrent modification
    n = 0;  // Retry the snapshot
  }

  for (std::size_t i = 0; i < n; ++i) {
    local[i].fn(&ev, local[i].user);
  }
}

std::uint64_t EventsPublishCount(std::uint32_t type) {
  if (type >= kEventTypeCount) return 0;
  return g_counts[type].load(std::memory_order_relaxed);
}

bool EventsHasSubscribers(std::uint32_t type) {
  if (type >= kEventTypeCount) return false;
  return g_type_subs[type].load(std::memory_order_acquire) != 0;
}

std::uint64_t EventsTotalPublished() {
  return g_total.load(std::memory_order_relaxed);
}

std::size_t EventsSubscriberCount() {
  std::lock_guard<std::mutex> lock(g_lock);
  return g_sub_count;
}

}  // namespace dbh
