#include "ui_events.h"

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>

#include "config.h"
#include "guard.h"
#include "log.h"

namespace dbh {
namespace {

struct Subscriber {
  char prefix[DBH_UI_EVENT_MAX_PREFIX + 1];
  std::size_t prefix_len;
  DBH_UiEventFn fn;
  void* user;
};

std::mutex g_mutex;
Subscriber g_subs[kUiEventsMaxSubscribers];
std::size_t g_sub_count = 0;
// Lets the detour skip everything while no plugin has subscribed.
std::atomic<std::size_t> g_sub_count_relaxed{0};

std::atomic<std::uintptr_t> g_bridge_vtable{0};
std::atomic<bool> g_installed{false};
std::atomic<bool> g_shutdown{false};

// In-flight deliveries. Shutdown drains this before clearing the subscriber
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

std::atomic<std::uint64_t> g_send_events{0};
std::atomic<std::uint64_t> g_delivered{0};
std::atomic<std::uint64_t> g_sequence{0};

// Event names already logged on first delivery (diagnostics; bounded).
constexpr std::size_t kMaxLoggedNames = 64;
constexpr std::size_t kLoggedNameLen = 64;
char g_logged[kMaxLoggedNames][kLoggedNameLen];
std::size_t g_logged_count = 0;

void* g_trampoline = nullptr;

// The event being delivered on this thread, for the member reads.
struct Delivery {
  const DBH_UiEvent* ev;
  const GfxValue* data;
  Delivery* prev;
};
thread_local Delivery* t_delivery = nullptr;

const char* StringOf(const GfxValue& v) {
  if ((v.type & kGfxTypeMask) != kGfxString || v.data == nullptr) return nullptr;
  if ((v.type & kGfxManagedBit) != 0) return *static_cast<const char* const*>(v.data);
  return static_cast<const char*>(v.data);
}

using GetMemberFn = bool (*)(void* iface, void* pdata, const char* name, GfxValue* out,
                             bool isdobj);
using ObjectReleaseFn = void (*)(void* iface, GfxValue* val, void* pobj);

void* Slot(void* iface, std::size_t offset) {
  void* const* vtbl = *static_cast<void* const* const*>(iface);
  return vtbl[offset / sizeof(void*)];
}

// GetMember on the event's data object into `out` (initialised here). The
// caller must ReleaseValue(out) afterwards.
bool ReadMember(const GfxValue& obj, const char* member, GfxValue* out) {
  std::memset(out, 0, sizeof(*out));
  const std::uint32_t t = obj.type & kGfxTypeMask;
  if ((t != kGfxObject && t != kGfxDisplayObject) || obj.iface == nullptr ||
      obj.data == nullptr) {
    return false;
  }
  auto get = reinterpret_cast<GetMemberFn>(Slot(obj.iface, kIfaceGetMember));
  return get(obj.iface, obj.data, member, out, t == kGfxDisplayObject);
}

// What the engine's GFx::Value destructor does: release a managed value
// (string or object reference) through its own interface.
void ReleaseValue(GfxValue* v) {
  if ((v->type & kGfxManagedBit) != 0 && v->iface != nullptr) {
    auto rel = reinterpret_cast<ObjectReleaseFn>(Slot(v->iface, kIfaceObjectRelease));
    rel(v->iface, v, v->data);
  }
  std::memset(v, 0, sizeof(*v));
}

const Delivery* CurrentDelivery(const DBH_UiEvent* ev) {
  for (Delivery* d = t_delivery; d != nullptr; d = d->prev) {
    if (d->ev == ev) return d;
  }
  return nullptr;
}

bool ValidPrefix(const char* prefix, std::size_t* len) {
  if (prefix == nullptr) return false;
  const std::size_t n = ::strnlen(prefix, DBH_UI_EVENT_MAX_PREFIX + 1);
  if (n == 0 || n > DBH_UI_EVENT_MAX_PREFIX) return false;
  *len = n;
  return true;
}

void NoteFirstDelivery(const char* name) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (std::size_t i = 0; i < g_logged_count; ++i) {
    if (std::strncmp(g_logged[i], name, kLoggedNameLen - 1) == 0) return;
  }
  if (g_logged_count == kMaxLoggedNames) return;
  std::strncpy(g_logged[g_logged_count], name, kLoggedNameLen - 1);
  g_logged[g_logged_count][kLoggedNameLen - 1] = '\0';
  ++g_logged_count;
  LogInfo("ui_events: first delivery of \"%s\"", name);
}

struct SubscriberCall {
  Subscriber sub;
  const DBH_UiEvent* ev;
};

void RunSubscriber(void* ctx) {
  auto* c = static_cast<SubscriberCall*>(ctx);
  c->sub.fn(c->ev, c->sub.user);
}

using HandlerCallFn = void (*)(void* self, const void* params);

constexpr std::size_t kMaxUiEventName = 512;

struct ObserveRaw {
  const void* self;
  const GfxParams* params;
  std::uintptr_t bridge_vtable;
  const GfxValue* data;
  char name[kMaxUiEventName];
  bool ok;
};

// The only engine reads under the guard: all of these are plain POD operations
// with no locks, logging or destructors, so recovery can abandon the body
// without leaking state. UiEventsObserve does the locking, delivery and logs
// outside this frame.
void ReadObserveRaw(void* ctx) {
  auto* r = static_cast<ObserveRaw*>(ctx);
  r->ok = false;
  if (r->self == nullptr || r->params == nullptr) return;
  if (*static_cast<const std::uintptr_t*>(r->self) != r->bridge_vtable) return;
  const GfxParams* p = r->params;
  if (p->user_data == nullptr ||
      *static_cast<const std::uint32_t*>(p->user_data) != kSendEventRecord) {
    return;
  }
  if (p->arg_count != 2 || p->args == nullptr) return;
  const char* name = StringOf(p->args[0]);
  if (name == nullptr) return;
  std::size_t i = 0;
  for (; i < sizeof(r->name); ++i) {
    const char c = name[i];
    if (c == '\0') break;
    r->name[i] = c;
  }
  if (i == sizeof(r->name)) return;  // no terminator within the bound
  r->name[i] = '\0';
  r->data = &p->args[1];
  r->ok = true;
}

// FunctionHandler::Call(const Params&) of the movie bridge (and of a second
// bridge class that shares it). Observe first, then run the engine's own handler
// with the same arguments, always.
void DetourHandlerCall(void* self, const void* params) {
  if (g_sub_count_relaxed.load(std::memory_order_acquire) != 0 && UiEventsAvailable()) {
    UiEventsObserve(self, static_cast<const GfxParams*>(params));
  }
  if (g_trampoline == nullptr) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
      LogError("ui_events: trampoline missing; event observer skipped.");
    }
    return;
  }
  reinterpret_cast<HandlerCallFn>(g_trampoline)(self, params);
}

}  // namespace

bool UiEventsEnabled() { return ConfigGetBool("ui_events", "DBH_UI_EVENTS", true); }

void UiEventsConfigure(std::uintptr_t movie_bridge_vtable) {
  g_bridge_vtable.store(movie_bridge_vtable, std::memory_order_release);
}

void UiEventsSetInstalled(bool installed) {
  g_installed.store(installed, std::memory_order_release);
}

bool UiEventsAvailable() {
  return !g_shutdown.load(std::memory_order_acquire) &&
         g_bridge_vtable.load(std::memory_order_acquire) != 0 &&
         g_installed.load(std::memory_order_acquire);
}

void UiEventsBeginShutdown() {
  g_shutdown.store(true, std::memory_order_release);
  {
    std::unique_lock<std::mutex> lock(g_delivery_mutex);
    g_delivery_cv.wait(lock, [] { return g_active_deliveries == 0; });
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sub_count = 0;
    g_sub_count_relaxed.store(0, std::memory_order_release);
    for (auto& s : g_subs) s = Subscriber{};
  }
  g_installed.store(false, std::memory_order_release);
}

int UiEventsSubscribe(const char* prefix, DBH_UiEventFn fn, void* user) {
  std::size_t len = 0;
  if (fn == nullptr || !ValidPrefix(prefix, &len)) return 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_shutdown.load(std::memory_order_acquire)) return 0;
  if (g_sub_count == kUiEventsMaxSubscribers) return 0;
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    const Subscriber& s = g_subs[i];
    if (s.fn == fn && s.user == user && s.prefix_len == len &&
        std::memcmp(s.prefix, prefix, len) == 0) {
      return 0;
    }
  }
  Subscriber& s = g_subs[g_sub_count++];
  std::memcpy(s.prefix, prefix, len);
  s.prefix[len] = '\0';
  s.prefix_len = len;
  s.fn = fn;
  s.user = user;
  g_sub_count_relaxed.store(g_sub_count, std::memory_order_release);
  return 1;
}

int UiEventsUnsubscribe(const char* prefix, DBH_UiEventFn fn, void* user) {
  std::size_t len = 0;
  if (!ValidPrefix(prefix, &len)) return 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  for (std::size_t i = 0; i < g_sub_count; ++i) {
    const Subscriber& s = g_subs[i];
    if (s.fn == fn && s.user == user && s.prefix_len == len &&
        std::memcmp(s.prefix, prefix, len) == 0) {
      for (std::size_t j = i + 1; j < g_sub_count; ++j) g_subs[j - 1] = g_subs[j];
      --g_sub_count;
      g_sub_count_relaxed.store(g_sub_count, std::memory_order_release);
      return 1;
    }
  }
  return 0;
}

std::size_t UiEventsSubscriberCount() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_sub_count;
}

UiEventsResult UiEventsObserve(const void* self, const GfxParams* params) {
  if (self == nullptr || params == nullptr || !UiEventsAvailable()) {
    return UiEventsResult::kIgnored;
  }
  ObserveRaw raw{};
  raw.self = self;
  raw.params = params;
  raw.bridge_vtable = g_bridge_vtable.load(std::memory_order_acquire);
  // A malformed engine object is abandoned inside this guard; the detour still
  // forwards the original call afterwards. The observer's own locking, state
  // and logging stay outside the guard frame so recovery cannot leak them.
  if (!GuardRun(&ReadObserveRaw, &raw) || !raw.ok) return UiEventsResult::kIgnored;

  DeliveryScope delivery;
  if (!delivery.entered) return UiEventsResult::kIgnored;

  const std::string name(raw.name);
  Subscriber matched[kUiEventsMaxSubscribers];
  std::size_t count = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_sub_count == 0) return UiEventsResult::kIgnored;
    for (std::size_t i = 0; i < g_sub_count; ++i) {
      if (std::strncmp(name.c_str(), g_subs[i].prefix, g_subs[i].prefix_len) == 0) {
        matched[count++] = g_subs[i];
      }
    }
  }
  g_send_events.fetch_add(1, std::memory_order_relaxed);
  if (count == 0) return UiEventsResult::kUnmatched;

  DBH_UiEvent ev{};
  ev.struct_size = static_cast<std::uint32_t>(sizeof(DBH_UiEvent));
  ev.name = name.c_str();
  ev.sequence = g_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
  g_delivered.fetch_add(1, std::memory_order_relaxed);
  NoteFirstDelivery(name.c_str());

  Delivery d{&ev, raw.data, t_delivery};
  t_delivery = &d;
  UiEventsResult result = UiEventsResult::kDelivered;
  for (std::size_t i = 0; i < count; ++i) {
    SubscriberCall call{matched[i], &ev};
    if (!GuardRun(&RunSubscriber, &call)) {
      result = UiEventsResult::kFaulted;
      break;
    }
  }
  t_delivery = d.prev;
  if (result == UiEventsResult::kFaulted) {
    LogWarn("ui_events: a subscriber faulted on \"%s\"; later subscribers skipped.",
            name.c_str());
  }
  return result;
}

int UiEventsGetString(const DBH_UiEvent* ev, const char* member, char* buf,
                      std::uint32_t capacity, std::uint32_t* out_len) {
  if (ev == nullptr || member == nullptr || member[0] == '\0' || buf == nullptr ||
      capacity == 0) {
    return DBH_PROVIDER_INVALID;
  }
  const Delivery* d = CurrentDelivery(ev);
  if (d == nullptr) return DBH_PROVIDER_INVALID;
  buf[0] = '\0';
  if (out_len != nullptr) *out_len = 0;
  GfxValue v;
  if (!ReadMember(*d->data, member, &v)) {
    ReleaseValue(&v);
    return DBH_PROVIDER_UNAVAILABLE;
  }
  const char* s = StringOf(v);
  int rc = DBH_PROVIDER_UNAVAILABLE;
  if (s != nullptr) {
    const std::size_t n = std::strlen(s);
    const std::size_t copy = (n < capacity - 1) ? n : capacity - 1;
    std::memcpy(buf, s, copy);
    buf[copy] = '\0';
    if (out_len != nullptr) *out_len = static_cast<std::uint32_t>(n);
    rc = DBH_PROVIDER_OK;
  }
  ReleaseValue(&v);
  return rc;
}

int UiEventsGetNumber(const DBH_UiEvent* ev, const char* member, double* out) {
  if (ev == nullptr || member == nullptr || member[0] == '\0' || out == nullptr) {
    return DBH_PROVIDER_INVALID;
  }
  const Delivery* d = CurrentDelivery(ev);
  if (d == nullptr) return DBH_PROVIDER_INVALID;
  GfxValue v;
  if (!ReadMember(*d->data, member, &v)) {
    ReleaseValue(&v);
    return DBH_PROVIDER_UNAVAILABLE;
  }
  int rc = DBH_PROVIDER_OK;
  const auto bits = reinterpret_cast<std::uintptr_t>(v.data);
  switch (v.type & kGfxTypeMask) {
    case kGfxInt:
      *out = static_cast<double>(static_cast<std::int32_t>(static_cast<std::uint32_t>(bits)));
      break;
    case kGfxUInt:
      *out = static_cast<double>(static_cast<std::uint32_t>(bits));
      break;
    case kGfxBoolean:
      *out = (static_cast<std::uint8_t>(bits) != 0) ? 1.0 : 0.0;
      break;
    case kGfxNumber: {
      double n = 0.0;
      static_assert(sizeof(n) == sizeof(bits), "x64 ValueUnion");
      std::memcpy(&n, &bits, sizeof(n));
      *out = n;
      break;
    }
    default:
      rc = DBH_PROVIDER_UNAVAILABLE;
      break;
  }
  ReleaseValue(&v);
  return rc;
}

std::uint64_t UiEventsSendEventCount() { return g_send_events.load(std::memory_order_relaxed); }
std::uint64_t UiEventsDeliveredCount() { return g_delivered.load(std::memory_order_relaxed); }

void* UiEventsDetour() { return reinterpret_cast<void*>(&DetourHandlerCall); }
void** UiEventsTrampolineSlot() { return &g_trampoline; }

}  // namespace dbh
