#include "event_bus.h"

#include <windows.h>

#include <atomic>
#include <mutex>

namespace dbh {
namespace {

struct Subscriber {
  std::uint32_t type;
  EventFn fn;
  void* user;
};

CRITICAL_SECTION g_lock;
std::once_flag g_lock_once;
bool g_lock_ready = false;
Subscriber g_subs[kEventMaxSubscribers];
std::size_t g_sub_count = 0;

std::atomic<std::uint64_t> g_counts[kEventTypeCount];
std::atomic<std::uint64_t> g_total{0};

// Explicit, thread-safe one-time init (D1): lazy `InitializeCriticalSection`
// guarded by a plain bool was not itself safe. `std::call_once` makes the
// "initialized before any publish" invariant explicit, which matters now that
// the Lua bridge can publish from the Lua thread.
void EnsureLock() {
  std::call_once(g_lock_once, [] {
    InitializeCriticalSection(&g_lock);
    g_lock_ready = true;
  });
}

}  // namespace

void EventsInit() { EnsureLock(); }

void EventsShutdown() {
  if (!g_lock_ready) return;
  EnterCriticalSection(&g_lock);
  g_sub_count = 0;
  LeaveCriticalSection(&g_lock);
}

bool EventsSubscribe(std::uint32_t type, EventFn fn, void* user) {
  if (fn == nullptr || type == kEventNone || type >= kEventTypeCount) return false;
  EnsureLock();
  EnterCriticalSection(&g_lock);
  // Idempotent: ignore a duplicate (type, fn, user).
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    if (g_subs[i].type == type && g_subs[i].fn == fn && g_subs[i].user == user) {
      LeaveCriticalSection(&g_lock);
      return true;
    }
  }
  if (g_sub_count >= kEventMaxSubscribers) {
    LeaveCriticalSection(&g_lock);
    return false;
  }
  g_subs[g_sub_count++] = Subscriber{type, fn, user};
  LeaveCriticalSection(&g_lock);
  return true;
}

bool EventsUnsubscribe(std::uint32_t type, EventFn fn, void* user) {
  if (fn == nullptr) return false;
  EnsureLock();
  bool removed = false;
  EnterCriticalSection(&g_lock);
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    if (g_subs[i].type == type && g_subs[i].fn == fn && g_subs[i].user == user) {
      g_subs[i] = g_subs[g_sub_count - 1];
      --g_sub_count;
      removed = true;
      break;
    }
  }
  LeaveCriticalSection(&g_lock);
  return removed;
}

void EventsPublish(const Event& ev) {
  if (ev.type == kEventNone || ev.type >= kEventTypeCount) return;
  g_counts[ev.type].fetch_add(1, std::memory_order_relaxed);
  g_total.fetch_add(1, std::memory_order_relaxed);

  // Snapshot the matching subscribers under the lock, then invoke outside it.
  Subscriber local[kEventMaxSubscribers];
  std::size_t n = 0;
  EnsureLock();
  EnterCriticalSection(&g_lock);
  for (std::size_t i = 0; i < g_sub_count && n < kEventMaxSubscribers; ++i) {
    if (g_subs[i].type == ev.type) local[n++] = g_subs[i];
  }
  LeaveCriticalSection(&g_lock);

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
  EnsureLock();
  EnterCriticalSection(&g_lock);
  const std::size_t n = g_sub_count;
  LeaveCriticalSection(&g_lock);
  return n;
}

}  // namespace dbh
