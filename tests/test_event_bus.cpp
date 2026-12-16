#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>

#include "check.h"
#include "event_bus.h"
#include "guard.h"
#include "tests.h"

namespace {

int g_calls = 0;
std::uint64_t g_last_frame = 0;
bool g_unsubscribed = false;

void CountHandler(const dbh::Event* ev, void* /*user*/) {
  ++g_calls;
  g_last_frame = ev->frame;
}

// Unsubscribes itself on the first delivery. EventsPublish invokes a published
// immutable snapshot, so this must not deadlock and the in-flight publish must
// still complete.
void SelfUnsubscribe(const dbh::Event* /*ev*/, void* /*user*/) {
  ++g_calls;
  if (g_unsubscribed) return;
  g_unsubscribed = true;
  dbh::EventsUnsubscribe(dbh::kEventFrameBegin, &SelfUnsubscribe, nullptr);
}

int g_late_calls = 0;
bool g_late_subscribed = false;

void LateHandler(const dbh::Event* /*ev*/, void* /*user*/) { ++g_late_calls; }

// Subscribes a new handler while a publish is in progress. The current
// immutable snapshot must not include it; the next publish must.
void SubscribeDuringPublish(const dbh::Event* /*ev*/, void* /*user*/) {
  ++g_calls;
  if (g_late_subscribed) return;
  g_late_subscribed = true;
  dbh::EventsSubscribe(dbh::kEventFrameBegin, &LateHandler, nullptr);
}

dbh::Event MakeEvent(std::uint32_t type, std::uint64_t frame) {
  dbh::Event ev{};
  ev.type = type;
  ev.frame = frame;
  return ev;
}

int g_fault_calls = 0;
int g_after_fault_calls = 0;

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
void FaultingHandler(const dbh::Event*, void*) {
  ++g_fault_calls;
  const std::uintptr_t zero = 0;
  *reinterpret_cast<volatile int*>(zero) = 1;
}

void AfterFaultHandler(const dbh::Event*, void*) { ++g_after_fault_calls; }

std::mutex g_block_mutex;
std::condition_variable g_block_cv;
bool g_block_entered = false;
bool g_block_release = false;

void BlockingHandler(const dbh::Event*, void*) {
  std::unique_lock<std::mutex> lock(g_block_mutex);
  g_block_entered = true;
  g_block_cv.notify_all();
  g_block_cv.wait(lock, [] { return g_block_release; });
}

}  // namespace

void RunEventBusTests() {
  using namespace dbh;

  EventsInit();
  CHECK_EQ(EventsSubscriberCount(), std::size_t{0});
  CHECK(!EventsHasSubscribers(kEventFrameBegin));

  CHECK(EventsSubscribe(kEventFrameBegin, &CountHandler, nullptr));
  CHECK(EventsHasSubscribers(kEventFrameBegin));
  CHECK_EQ(EventsSubscriberCount(), std::size_t{1});

  // A duplicate (type, fn, user) is idempotent, not a second subscription.
  CHECK(EventsSubscribe(kEventFrameBegin, &CountHandler, nullptr));
  CHECK_EQ(EventsSubscriberCount(), std::size_t{1});

  g_calls = 0;
  g_last_frame = 0;
  EventsPublish(MakeEvent(kEventFrameBegin, 42));
  CHECK_EQ(g_calls, 1);
  CHECK_EQ(g_last_frame, std::uint64_t{42});
  CHECK_EQ(EventsPublishCount(kEventFrameBegin), std::uint64_t{1});

  // A different type must not reach this subscriber.
  EventsPublish(MakeEvent(kEventFrameEnd, 43));
  CHECK_EQ(g_calls, 1);

  CHECK(EventsUnsubscribe(kEventFrameBegin, &CountHandler, nullptr));
  CHECK(!EventsHasSubscribers(kEventFrameBegin));
  CHECK_EQ(EventsSubscriberCount(), std::size_t{0});
  CHECK(!EventsUnsubscribe(kEventFrameBegin, &CountHandler, nullptr));

  EventsPublish(MakeEvent(kEventFrameBegin, 44));
  CHECK_EQ(g_calls, 1);

  // Invalid types/functions are rejected.
  CHECK(!EventsSubscribe(kEventNone, &CountHandler, nullptr));
  CHECK(!EventsSubscribe(kEventTypeCount, &CountHandler, nullptr));
  CHECK(!EventsSubscribe(kEventFrameBegin, nullptr, nullptr));
  CHECK(!EventsUnsubscribe(kEventNone, &CountHandler, nullptr));
  CHECK(!EventsUnsubscribe(kEventTypeCount, &CountHandler, nullptr));
  CHECK(!EventsUnsubscribe(kEventFrameBegin, nullptr, nullptr));

  // The fixed table has a hard cap and refuses the next subscriber.
  EventsInit();
  for (std::size_t i = 0; i < kEventMaxSubscribers; ++i) {
    CHECK(EventsSubscribe(kEventFrameBegin, &CountHandler, reinterpret_cast<void*>(i + 1)));
  }
  CHECK_EQ(EventsSubscriberCount(), kEventMaxSubscribers);
  CHECK(!EventsSubscribe(kEventFrameBegin, &CountHandler, reinterpret_cast<void*>(0x7FFF)));

  // Reentrant unsubscribe from inside a handler.
  EventsInit();
  g_calls = 0;
  g_unsubscribed = false;
  CHECK(EventsSubscribe(kEventFrameBegin, &SelfUnsubscribe, nullptr));
  EventsPublish(MakeEvent(kEventFrameBegin, 1));
  CHECK_EQ(g_calls, 1);
  CHECK_EQ(EventsSubscriberCount(), std::size_t{0});
  EventsPublish(MakeEvent(kEventFrameBegin, 2));
  CHECK_EQ(g_calls, 1);

  // Reentrant subscribe takes effect on the next publish, not the current one.
  EventsInit();
  g_calls = 0;
  g_late_calls = 0;
  g_late_subscribed = false;
  CHECK(EventsSubscribe(kEventFrameBegin, &SubscribeDuringPublish, nullptr));
  EventsPublish(MakeEvent(kEventFrameBegin, 3));
  CHECK_EQ(g_calls, 1);
  CHECK_EQ(g_late_calls, 0);
  EventsPublish(MakeEvent(kEventFrameBegin, 4));
  CHECK_EQ(g_calls, 2);
  CHECK_EQ(g_late_calls, 1);

  // After shutdown starts, publishes are dropped even though subscriptions
  // still exist; EventsShutdown then clears the table.
  EventsInit();
  CHECK(EventsSubscribe(kEventFrameBegin, &CountHandler, nullptr));
  EventsBeginShutdown();
  g_calls = 0;
  EventsPublish(MakeEvent(kEventFrameBegin, 3));
  CHECK_EQ(g_calls, 0);
  CHECK_EQ(EventsSubscriberCount(), std::size_t{1});
  EventsShutdown();
  CHECK_EQ(EventsSubscriberCount(), std::size_t{0});

  // A faulting subscriber is abandoned under the guard; the bus reports failure
  // and later subscribers are skipped.
  EventsInit();
  const bool guard_was_enabled = GuardEnabled();
  const bool guard = GuardInstall();
  CHECK(guard);
  if (guard) {
    GuardSetEnabled(true);
    g_fault_calls = 0;
    g_after_fault_calls = 0;
    CHECK(EventsSubscribe(kEventFrameBegin, &FaultingHandler, nullptr));
    CHECK(EventsSubscribe(kEventFrameBegin, &AfterFaultHandler, nullptr));
    CHECK(!EventsPublish(MakeEvent(kEventFrameBegin, 1)));
    CHECK_EQ(g_fault_calls, 1);
    CHECK_EQ(g_after_fault_calls, 0);
    EventsShutdown();
    GuardSetEnabled(guard_was_enabled);
  }

  // Shutdown waits for a subscriber already in flight, so the plugin host
  // cannot tear a plugin down under a running callback.
  EventsInit();
  {
    std::lock_guard<std::mutex> lock(g_block_mutex);
    g_block_entered = false;
    g_block_release = false;
  }
  CHECK(EventsSubscribe(kEventFrameBegin, &BlockingHandler, nullptr));
  std::thread publisher([] { EventsPublish(MakeEvent(kEventFrameBegin, 5)); });
  {
    std::unique_lock<std::mutex> lock(g_block_mutex);
    g_block_cv.wait(lock, [] { return g_block_entered; });
  }
  std::atomic<bool> shutdown_returned{false};
  std::thread shutdown([&] {
    EventsBeginShutdown();
    shutdown_returned.store(true);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(!shutdown_returned.load());
  {
    std::lock_guard<std::mutex> lock(g_block_mutex);
    g_block_release = true;
  }
  g_block_cv.notify_all();
  publisher.join();
  shutdown.join();
  CHECK(shutdown_returned.load());
  EventsShutdown();
  CHECK_EQ(EventsSubscriberCount(), std::size_t{0});

  // Leave the bus usable for anything that runs after this suite.
  EventsInit();
}
