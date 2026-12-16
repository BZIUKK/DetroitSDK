#pragma once

#include <cstddef>
#include <cstdint>

// A tiny, allocation-free publish/subscribe bus used by the hook framework.
// Hooks publish typed events from game threads; plugins subscribe through the
// stable C ABI in plugin_api.h.
//
// Publishing never holds the registry lock while invoking handlers, so a
// handler may subscribe/unsubscribe or publish reentrantly. The subscriber
// table is fixed-capacity (kEventMaxSubscribers). Handlers receive a pointer to
// the event that is valid only for the duration of that call; copy anything
// you need to keep.

namespace dbh {

enum EventType : std::uint32_t {
  kEventNone = 0,
  kEventFrameBegin = 1,        // one per dispatcher pass; data = scheduler
  kEventFrameEnd = 2,          // one per dispatcher pass; data = scheduler
  kEventFrameTask = 3,         // one per FP task slot; task = slot index
  kEventScriptEvent = 4,       // one per Luna SendEvent; data = lua_State*
  kEventScriptSystemReady = 5, // GCP_SCRIPT_EVENT registrar ran
  kEventModMessage = 6,        // DBH.Plugins.Send; data = const DBH_ModMessage*
  kEventTypeCount = 7,
};

// The value passed to every handler. Kept POD and ABI-stable.
struct Event {
  std::uint32_t type;       // EventType
  std::uint32_t task;       // FP task/slot index (kEventFrameTask)
  std::uint64_t frame;      // engine frame counter (0 when unknown)
  void* data;               // event-specific pointer (scheduler, lua_State*, ...)
};

using EventFn = void (*)(const Event* ev, void* user);

constexpr std::size_t kEventMaxSubscribers = 64;

void EventsShutdown();

// Reset the bus to a pristine, publishing state (no subscribers, zero counters).
// The process starts this way; tests call it so each case begins from a known
// state and a previous EventsShutdown() does not leave publishing disabled.
void EventsInit();

// Stop delivering events while teardown is in progress. Called after the hooks
// are removed but before the plugin host shuts down; waits for any subscriber
// already in flight to return, so an in-flight detour cannot reach a plugin
// whose shutdown callback has run.
void EventsBeginShutdown();

// Subscribe/unsubscribe `fn` for `type`. Returns false on bad input or a full
// table. Subscriptions are process-wide and may be added from any thread.
bool EventsSubscribe(std::uint32_t type, EventFn fn, void* user);
bool EventsUnsubscribe(std::uint32_t type, EventFn fn, void* user);

// Publish to every subscriber of ev.type. Safe from any thread. Returns false
// when a subscriber faulted under the guard (later subscribers are skipped).
bool EventsPublish(const Event& ev);

// True when at least one subscriber is registered for `type`. Lets a hot
// producer skip building the event and arming the guard when nobody listens.
bool EventsHasSubscribers(std::uint32_t type);

// Diagnostics.
std::uint64_t EventsPublishCount(std::uint32_t type);
std::uint64_t EventsTotalPublished();
std::size_t EventsSubscriberCount();

}  // namespace dbh
