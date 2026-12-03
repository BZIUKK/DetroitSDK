#include "event_bus.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace dbh {
namespace {

struct Subscriber {
  std::uint32_t type;
  EventFn fn;
  void* user;
};

// Immutable subscriber view. Subscribe/unsubscribe build a new Snapshot and
// publish it with one atomic store; a publish only loads the current snapshot,
// so handlers are never invoked under the registry lock. The old snapshot stays
// alive until the last in-flight publish releases its shared_ptr.
struct Snapshot {
  std::size_t count;
  Subscriber subs[kEventMaxSubscribers];
};

using SnapshotPtr = std::shared_ptr<const Snapshot>;

// Writer-side lock. Only subscribe/unsubscribe/init/shutdown take it; the
// publish path is lock-free.
std::mutex g_lock;
SnapshotPtr g_snapshot = std::make_shared<const Snapshot>(Snapshot{});

std::atomic<std::uint64_t> g_counts[kEventTypeCount];
std::atomic<std::uint64_t> g_total{0};
// Per-type subscriber count, so a publish with no listeners skips even the
// snapshot load. The task event fires ~144 times per frame, so this is the hot
// case.
std::atomic<std::size_t> g_type_subs[kEventTypeCount];
// Cleared by EventsBeginShutdown so in-flight detours stop delivering during
// teardown. Subscriptions remain valid; publishes just become no-ops.
std::atomic<bool> g_publish_enabled{true};

SnapshotPtr LoadSnapshot() {
  return std::atomic_load_explicit(&g_snapshot, std::memory_order_acquire);
}

void StoreSnapshot(SnapshotPtr snapshot) {
  std::atomic_store_explicit(&g_snapshot, std::move(snapshot), std::memory_order_release);
}

std::shared_ptr<Snapshot> CopySnapshot(const SnapshotPtr& src) {
  auto next = std::make_shared<Snapshot>();
  next->count = src->count;
  for (std::size_t i = 0; i < src->count; ++i) next->subs[i] = src->subs[i];
  return next;
}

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
  StoreSnapshot(std::make_shared<const Snapshot>(Snapshot{}));
  for (auto& n : g_type_subs) n.store(0, std::memory_order_release);
  for (auto& c : g_counts) c.store(0, std::memory_order_relaxed);
  g_total.store(0, std::memory_order_relaxed);
}

void EventsShutdown() {
  g_publish_enabled.store(false, std::memory_order_release);
  std::lock_guard<std::mutex> lock(g_lock);
  StoreSnapshot(std::make_shared<const Snapshot>(Snapshot{}));
  for (auto& n : g_type_subs) n.store(0, std::memory_order_release);
}

bool EventsSubscribe(std::uint32_t type, EventFn fn, void* user) {
  if (fn == nullptr || type == kEventNone || type >= kEventTypeCount) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  const SnapshotPtr current = LoadSnapshot();
  // Idempotent: ignore a duplicate (type, fn, user).
  for (std::size_t i = 0; i < current->count; ++i) {
    if (current->subs[i].type == type && current->subs[i].fn == fn &&
        current->subs[i].user == user) {
      return true;
    }
  }
  if (current->count >= kEventMaxSubscribers) {
    return false;
  }
  auto next = CopySnapshot(current);
  next->subs[next->count++] = Subscriber{type, fn, user};
  g_type_subs[type].fetch_add(1, std::memory_order_release);
  StoreSnapshot(next);
  return true;
}

bool EventsUnsubscribe(std::uint32_t type, EventFn fn, void* user) {
  if (fn == nullptr || type == kEventNone || type >= kEventTypeCount) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  const SnapshotPtr current = LoadSnapshot();
  std::size_t index = current->count;
  for (std::size_t i = 0; i < current->count; ++i) {
    if (current->subs[i].type == type && current->subs[i].fn == fn &&
        current->subs[i].user == user) {
      index = i;
      break;
    }
  }
  if (index == current->count) return false;
  auto next = CopySnapshot(current);
  // Swap-remove so the O(n) lookup above remains the only scan.
  next->subs[index] = next->subs[--next->count];
  g_type_subs[type].fetch_sub(1, std::memory_order_release);
  StoreSnapshot(next);
  return true;
}

void EventsPublish(const Event& ev) {
  if (ev.type == kEventNone || ev.type >= kEventTypeCount) return;
  if (!g_publish_enabled.load(std::memory_order_acquire)) return;
  g_counts[ev.type].fetch_add(1, std::memory_order_relaxed);
  g_total.fetch_add(1, std::memory_order_relaxed);

  // Fast path: nobody is listening. No snapshot load, no allocation.
  if (g_type_subs[ev.type].load(std::memory_order_acquire) == 0) return;

  // The snapshot is immutable, so no lock or retry is needed. A handler may
  // subscribe/unsubscribe or publish reentrantly: changes take effect on the
  // next publish, and a handler removed during this publish still receives the
  // in-flight event because this shared_ptr keeps the snapshot alive.
  const SnapshotPtr snapshot = LoadSnapshot();
  for (std::size_t i = 0; i < snapshot->count; ++i) {
    if (snapshot->subs[i].type == ev.type) {
      snapshot->subs[i].fn(&ev, snapshot->subs[i].user);
    }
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
  return LoadSnapshot()->count;
}

}  // namespace dbh
