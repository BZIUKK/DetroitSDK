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

std::atomic<std::uint64_t> g_counts[kEventTypeCount];
std::atomic<std::uint64_t> g_total{0};

}  // namespace

void EventsShutdown() {
  std::lock_guard<std::mutex> lock(g_lock);
  g_sub_count = 0;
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
  return true;
}

bool EventsUnsubscribe(std::uint32_t type, EventFn fn, void* user) {
  if (fn == nullptr) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  bool removed = false;
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    if (g_subs[i].type == type && g_subs[i].fn == fn && g_subs[i].user == user) {
      g_subs[i] = g_subs[g_sub_count - 1];
      --g_sub_count;
      removed = true;
      break;
    }
  }
  return removed;
}

void EventsPublish(const Event& ev) {
  if (ev.type == kEventNone || ev.type >= kEventTypeCount) return;
  g_counts[ev.type].fetch_add(1, std::memory_order_relaxed);
  g_total.fetch_add(1, std::memory_order_relaxed);

  // Snapshot the matching subscribers under the lock, then invoke outside it.
  // Consequence: a handler that unsubscribes during a publish still receives
  // that in-flight event, and a handler added during one waits for the next.
  Subscriber local[kEventMaxSubscribers];
  std::size_t n = 0;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    for (std::size_t i = 0; i < g_sub_count && n < kEventMaxSubscribers; ++i) {
      if (g_subs[i].type == ev.type) local[n++] = g_subs[i];
    }
  }

  for (std::size_t i = 0; i < n; ++i) {
    local[i].fn(&ev, local[i].user);
  }
}

std::uint64_t EventsPublishCount(std::uint32_t type) {
  if (type >= kEventTypeCount) return 0;
  return g_counts[type].load(std::memory_order_relaxed);
}

std::uint64_t EventsTotalPublished() {
  return g_total.load(std::memory_order_relaxed);
}

std::size_t EventsSubscriberCount() {
  std::lock_guard<std::mutex> lock(g_lock);
  return g_sub_count;
}

}  // namespace dbh
