#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "dbh/plugin_api.h"
#include "guard.h"
#include "tests.h"
#include "ui_events.h"

// UI movie events with fake Scaleform values: recognising QDF_SendEventImpl on
// a movie bridge (each rule on its own), prefix subscriptions, member reads
// through a fake ObjectInterface laid out like the game's (GetMember at +0x20,
// ObjectRelease at +0x10), the release of managed results, and the rule that
// reads are only valid during delivery. No game process is involved.

namespace {

using dbh::GfxParams;
using dbh::GfxValue;

// --- Fake ObjectInterface ------------------------------------------------------
struct FakeIface {
  void* const* vtbl;
  std::map<std::string, GfxValue> members;
  int gets = 0;
  bool last_isdobj = false;
  void* last_pdata = nullptr;
  int releases = 0;
  void* last_released = nullptr;
};

bool FakeGetMember(void* iface, void* pdata, const char* name, GfxValue* out, bool isdobj) {
  auto* f = static_cast<FakeIface*>(iface);
  ++f->gets;
  f->last_isdobj = isdobj;
  f->last_pdata = pdata;
  auto it = f->members.find(name);
  if (it == f->members.end()) return false;
  *out = it->second;
  return true;
}

void FakeObjectRelease(void* iface, GfxValue* v, void* pobj) {
  auto* f = static_cast<FakeIface*>(iface);
  ++f->releases;
  f->last_released = pobj;
  (void)v;
}

void* const g_fake_vtbl[8] = {
    nullptr, nullptr, reinterpret_cast<void*>(&FakeObjectRelease), nullptr,
    reinterpret_cast<void*>(&FakeGetMember), nullptr, nullptr, nullptr};

GfxValue PlainString(const char* s) {
  GfxValue v{};
  v.type = dbh::kGfxString;
  v.data = const_cast<char*>(s);
  return v;
}

// A managed string: data points at the string node's character pointer.
GfxValue ManagedString(FakeIface* iface, const char* const* node) {
  GfxValue v{};
  v.iface = iface;
  v.type = dbh::kGfxString | dbh::kGfxManagedBit;
  v.data = const_cast<char**>(node);
  return v;
}

GfxValue Number(double n) {
  GfxValue v{};
  v.type = dbh::kGfxNumber;
  std::memcpy(&v.data, &n, sizeof(n));
  return v;
}

GfxValue Int(std::int32_t i) {
  GfxValue v{};
  v.type = dbh::kGfxInt;
  v.data = reinterpret_cast<void*>(static_cast<std::uintptr_t>(static_cast<std::uint32_t>(i)));
  return v;
}

GfxValue Bool(bool b) {
  GfxValue v{};
  v.type = dbh::kGfxBoolean;
  v.data = reinterpret_cast<void*>(static_cast<std::uintptr_t>(b ? 1 : 0));
  return v;
}

GfxValue ObjectOf(FakeIface* iface, void* obj, std::uint32_t type = dbh::kGfxObject) {
  GfxValue v{};
  v.iface = iface;
  v.type = type | dbh::kGfxManagedBit;
  v.data = obj;
  return v;
}

// --- Fake bridge ---------------------------------------------------------------------
const int g_vtable_storage[4] = {};
const std::uintptr_t kBridgeVtable = reinterpret_cast<std::uintptr_t>(&g_vtable_storage[0]);
const std::uintptr_t kOtherVtable = reinterpret_cast<std::uintptr_t>(&g_vtable_storage[2]);

struct Call {
  std::uintptr_t self_vtable = kBridgeVtable;
  std::uint32_t record[4] = {dbh::kSendEventRecord, 0, 0, 0};
  GfxValue args[2];
  GfxParams params{};

  Call(const GfxValue& name, const GfxValue& data) {
    args[0] = name;
    args[1] = data;
    params.args = args;
    params.arg_count = 2;
    params.user_data = record;
  }
  dbh::UiEventsResult Observe() { return dbh::UiEventsObserve(&self_vtable, &params); }
};

// --- Subscribers ----------------------------------------------------------------------
struct Seen {
  int calls = 0;
  std::string name;
  std::uint64_t sequence = 0;
  std::uint32_t struct_size = 0;
  const DBH_UiEvent* ev = nullptr;
  // Reads made during delivery.
  int text_rc = -9;
  std::string text;
  std::uint32_t text_len = 0;
  int num_rc = -9;
  double num = 0;
  const char* text_member = "sText";
  const char* num_member = "fValue";
  std::uint32_t capacity = 64;
};

void Observe(const DBH_UiEvent* ev, void* user) {
  auto* s = static_cast<Seen*>(user);
  ++s->calls;
  s->name = ev->name;
  s->sequence = ev->sequence;
  s->struct_size = ev->struct_size;
  s->ev = ev;
  char buf[256];
  s->text_rc = dbh::UiEventsGetString(ev, s->text_member, buf, s->capacity, &s->text_len);
  s->text = (s->text_rc == DBH_PROVIDER_OK) ? buf : "";
  s->num_rc = dbh::UiEventsGetNumber(ev, s->num_member, &s->num);
}

void Count(const DBH_UiEvent*, void* user) { ++static_cast<Seen*>(user)->calls; }

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
void FaultingSubscriber(const DBH_UiEvent*, void*) {
  const std::uintptr_t zero = 0;
  *reinterpret_cast<volatile int*>(zero) = 1;
}

std::mutex g_shutdown_mutex;
std::condition_variable g_shutdown_cv;
bool g_shutdown_entered = false;
bool g_shutdown_release = false;

void BlockingSubscriber(const DBH_UiEvent*, void*) {
  std::unique_lock<std::mutex> lock(g_shutdown_mutex);
  g_shutdown_entered = true;
  g_shutdown_cv.notify_all();
  g_shutdown_cv.wait(lock, [] { return g_shutdown_release; });
}

}  // namespace

void RunUiEventsTests() {
  using namespace dbh;
  using R = UiEventsResult;

  FakeIface iface;
  iface.vtbl = g_fake_vtbl;
  int as_object = 0;  // stands in for the AS3 object
  const char* const subtitle_node = "Put the gun down.";
  iface.members["sText"] = ManagedString(&iface, &subtitle_node);
  iface.members["fValue"] = Number(42.5);
  iface.members["iId"] = Int(-7);
  iface.members["bShown"] = Bool(true);
  iface.members["sPlain"] = PlainString("plain text");

  const char* const name_node = "DBA_UI_SUBTITLE";
  Call call(ManagedString(&iface, &name_node), ObjectOf(&iface, &as_object));

  // Table rules: null fn, empty and too long prefixes, duplicates rejected;
  // the same fn with another user or prefix is a distinct entry.
  Seen a, b;
  const std::string long_prefix(DBH_UI_EVENT_MAX_PREFIX + 1, 'X');
  const std::string max_prefix(DBH_UI_EVENT_MAX_PREFIX, 'X');
  CHECK_EQ(UiEventsSubscribe("DBA_UI_", nullptr, &a), 0);
  CHECK_EQ(UiEventsSubscribe(nullptr, &Observe, &a), 0);
  CHECK_EQ(UiEventsSubscribe("", &Observe, &a), 0);
  CHECK_EQ(UiEventsSubscribe(long_prefix.c_str(), &Observe, &a), 0);
  CHECK_EQ(UiEventsSubscribe(max_prefix.c_str(), &Observe, &a), 1);
  CHECK_EQ(UiEventsUnsubscribe(max_prefix.c_str(), &Observe, &a), 1);
  CHECK_EQ(UiEventsSubscribe("DBA_UI_", &Observe, &a), 1);
  CHECK_EQ(UiEventsSubscribe("DBA_UI_", &Observe, &a), 0);
  CHECK_EQ(UiEventsSubscribe("DBA_UI_", &Observe, &b), 1);
  CHECK_EQ(UiEventsSubscribe("DBA_MENU_", &Observe, &b), 1);
  CHECK_EQ(UiEventsSubscriberCount(), std::size_t{3});
  CHECK_EQ(UiEventsUnsubscribe("DBA_MENU_", &Observe, &b), 1);
  CHECK_EQ(UiEventsUnsubscribe("DBA_MENU_", &Observe, &b), 0);
  CHECK_EQ(UiEventsUnsubscribe("DBA_UI_", &Observe, &b), 1);
  CHECK_EQ(UiEventsSubscriberCount(), std::size_t{1});

  // Unavailable until both configured and installed: each alone decides.
  CHECK(!UiEventsAvailable());
  CHECK(call.Observe() == R::kIgnored);
  UiEventsSetInstalled(true);
  CHECK(!UiEventsAvailable());
  CHECK(call.Observe() == R::kIgnored);
  UiEventsSetInstalled(false);
  UiEventsConfigure(kBridgeVtable);
  CHECK(!UiEventsAvailable());
  CHECK(call.Observe() == R::kIgnored);
  UiEventsSetInstalled(true);
  CHECK(UiEventsAvailable());
  CHECK_EQ(a.calls, 0);

  // Recognition: every rule alone rejects a call that otherwise matches.
  call.self_vtable = kOtherVtable;  // the second bridge class shares Call
  CHECK(call.Observe() == R::kIgnored);
  call.self_vtable = kBridgeVtable;
  call.record[0] = 1;  // QDF_PlayImpl, not SendEvent
  CHECK(call.Observe() == R::kIgnored);
  call.record[0] = kSendEventRecord;
  call.params.user_data = nullptr;
  CHECK(call.Observe() == R::kIgnored);
  call.params.user_data = call.record;
  call.params.arg_count = 1;
  CHECK(call.Observe() == R::kIgnored);
  call.params.arg_count = 2;
  call.params.args = nullptr;
  CHECK(call.Observe() == R::kIgnored);
  call.params.args = call.args;
  const GfxValue name_value = call.args[0];
  call.args[0] = Int(5);  // name not a string
  CHECK(call.Observe() == R::kIgnored);
  call.args[0] = name_value;
  CHECK(UiEventsObserve(nullptr, &call.params) == R::kIgnored);
  CHECK(UiEventsObserve(&call.self_vtable, nullptr) == R::kIgnored);
  CHECK_EQ(a.calls, 0);
  CHECK_EQ(iface.gets, 0);
  CHECK_EQ(UiEventsSendEventCount(), std::uint64_t{0});

  // A recognised call: delivered with the name, a managed string member read
  // and released once, a number member read; the call itself is untouched.
  unsigned char before[sizeof(Call)];
  std::memcpy(before, &call, sizeof(Call));
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(std::memcmp(before, &call, sizeof(Call)), 0);
  CHECK_EQ(a.calls, 1);
  CHECK(a.name == "DBA_UI_SUBTITLE");
  CHECK_EQ(a.struct_size, static_cast<std::uint32_t>(sizeof(DBH_UiEvent)));
  CHECK_EQ(a.sequence, std::uint64_t{1});
  CHECK_EQ(a.text_rc, DBH_PROVIDER_OK);
  CHECK(a.text == "Put the gun down.");
  CHECK_EQ(a.text_len, static_cast<std::uint32_t>(std::strlen(subtitle_node)));
  CHECK_EQ(a.num_rc, DBH_PROVIDER_OK);
  CHECK(a.num == 42.5);
  CHECK_EQ(iface.gets, 2);
  CHECK(iface.last_pdata == &as_object);
  CHECK(!iface.last_isdobj);
  CHECK_EQ(iface.releases, 1);  // the managed string, not the number
  CHECK(iface.last_released == static_cast<const void*>(&subtitle_node));
  CHECK_EQ(UiEventsSendEventCount(), std::uint64_t{1});
  CHECK_EQ(UiEventsDeliveredCount(), std::uint64_t{1});

  // Reads after delivery are refused, and do not touch the object.
  char buf[32];
  double num = 0;
  const int gets_after = iface.gets;
  CHECK_EQ(UiEventsGetString(a.ev, "sText", buf, sizeof(buf), nullptr), DBH_PROVIDER_INVALID);
  CHECK_EQ(UiEventsGetNumber(a.ev, "fValue", &num), DBH_PROVIDER_INVALID);
  CHECK_EQ(iface.gets, gets_after);

  // Other member types and failures.
  a.text_member = "sPlain";  // unmanaged string: no release
  a.num_member = "iId";      // negative int
  const int releases_before = iface.releases;
  CHECK(call.Observe() == R::kDelivered);
  CHECK(a.text == "plain text");
  CHECK(a.num == -7.0);
  CHECK_EQ(a.sequence, std::uint64_t{2});
  CHECK_EQ(iface.releases, releases_before);

  a.text_member = "fValue";  // a number is not a string
  a.num_member = "bShown";   // boolean converts
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(a.text_rc, DBH_PROVIDER_UNAVAILABLE);
  CHECK(a.text.empty());
  CHECK_EQ(a.num_rc, DBH_PROVIDER_OK);
  CHECK(a.num == 1.0);

  a.text_member = "sMissing";
  a.num_member = "sText";  // a string is not a number, and is still released
  const int releases_mid = iface.releases;
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(a.text_rc, DBH_PROVIDER_UNAVAILABLE);
  CHECK_EQ(a.num_rc, DBH_PROVIDER_UNAVAILABLE);
  CHECK_EQ(iface.releases, releases_mid + 1);

  // Truncation keeps the full length; capacity 0 and empty names are invalid.
  a.text_member = "sText";
  a.num_member = "fValue";
  a.capacity = 4;
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(a.text_rc, DBH_PROVIDER_OK);
  CHECK(a.text == "Put");
  CHECK_EQ(a.text_len, static_cast<std::uint32_t>(std::strlen(subtitle_node)));
  a.capacity = 0;
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(a.text_rc, DBH_PROVIDER_INVALID);
  a.capacity = 64;
  a.text_member = "";
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(a.text_rc, DBH_PROVIDER_INVALID);
  a.text_member = "sText";

  // A display object as data is read with isdobj set; a data argument that is
  // not an object is never handed to GetMember.
  call.args[1] = ObjectOf(&iface, &as_object, kGfxDisplayObject);
  CHECK(call.Observe() == R::kDelivered);
  CHECK(iface.last_isdobj);
  CHECK_EQ(a.text_rc, DBH_PROVIDER_OK);
  call.args[1] = GfxValue{};  // undefined
  const int gets_before_null = iface.gets;
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(a.text_rc, DBH_PROVIDER_UNAVAILABLE);
  CHECK_EQ(a.num_rc, DBH_PROVIDER_UNAVAILABLE);
  CHECK_EQ(iface.gets, gets_before_null);
  // A managed string has an interface and data but is not an object: only
  // the type check stops it.
  call.args[1] = ManagedString(&iface, &subtitle_node);
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(a.text_rc, DBH_PROVIDER_UNAVAILABLE);
  CHECK_EQ(iface.gets, gets_before_null);
  call.args[1] = ObjectOf(&iface, &as_object);

  // An unmanaged event name is read too.
  call.args[0] = PlainString("DBA_UI_LOCATION");
  CHECK(call.Observe() == R::kDelivered);
  CHECK(a.name == "DBA_UI_LOCATION");

  // The engine's own events: counted, never offered, their data never read.
  const int calls_before = a.calls;
  const int gets_before = iface.gets;
  const std::uint64_t delivered_before = UiEventsDeliveredCount();
  call.args[0] = PlainString("UI_DATA_KILL");
  CHECK(call.Observe() == R::kUnmatched);
  call.args[0] = PlainString("DBA_U");  // shorter than the prefix
  CHECK(call.Observe() == R::kUnmatched);
  CHECK_EQ(a.calls, calls_before);
  CHECK_EQ(iface.gets, gets_before);
  CHECK_EQ(UiEventsDeliveredCount(), delivered_before);
  call.args[0] = name_value;

  // Several matching subscribers all run, in registration order.
  Seen c;
  CHECK_EQ(UiEventsSubscribe("DBA_", &Count, &c), 1);
  const int a_before = a.calls;
  CHECK(call.Observe() == R::kDelivered);
  CHECK_EQ(a.calls, a_before + 1);
  CHECK_EQ(c.calls, 1);
  CHECK_EQ(UiEventsUnsubscribe("DBA_", &Count, &c), 1);

  // With no subscriber left, a recognised call is ignored outright.
  CHECK_EQ(UiEventsUnsubscribe("DBA_UI_", &Observe, &a), 1);
  CHECK(call.Observe() == R::kIgnored);

  // A faulting subscriber is abandoned under the guard; later ones are skipped.
  const bool guard_was_enabled = GuardEnabled();
  const bool guard = GuardInstall();
  CHECK(guard);
  if (guard) {
    GuardSetEnabled(true);
    Seen after;
    CHECK_EQ(UiEventsSubscribe("DBA_UI_", &FaultingSubscriber, nullptr), 1);
    CHECK_EQ(UiEventsSubscribe("DBA_UI_", &Count, &after), 1);
    CHECK(call.Observe() == R::kFaulted);
    CHECK_EQ(after.calls, 0);
    // The delivery context was unwound: a read with a stale event is refused.
    CHECK_EQ(UiEventsGetNumber(a.ev, "fValue", &num), DBH_PROVIDER_INVALID);
    CHECK_EQ(UiEventsUnsubscribe("DBA_UI_", &FaultingSubscriber, nullptr), 1);
    CHECK_EQ(UiEventsUnsubscribe("DBA_UI_", &Count, &after), 1);
    GuardSetEnabled(guard_was_enabled);
  }

  // Table capacity.
  std::vector<Seen> many(kUiEventsMaxSubscribers + 1);
  for (std::size_t i = 0; i < kUiEventsMaxSubscribers; ++i) {
    CHECK_EQ(UiEventsSubscribe("DBA_UI_", &Count, &many[i]), 1);
  }
  CHECK_EQ(UiEventsSubscribe("DBA_UI_", &Count, &many[kUiEventsMaxSubscribers]), 0);
  for (std::size_t i = 0; i < kUiEventsMaxSubscribers; ++i) {
    CHECK_EQ(UiEventsUnsubscribe("DBA_UI_", &Count, &many[i]), 1);
  }
  CHECK_EQ(UiEventsSubscriberCount(), std::size_t{0});

  // Shutdown drains an in-flight subscriber before returning, then disables the
  // module and clears the table.
  {
    std::lock_guard<std::mutex> lock(g_shutdown_mutex);
    g_shutdown_entered = false;
    g_shutdown_release = false;
  }
  CHECK_EQ(UiEventsSubscribe("DBA_UI_", &BlockingSubscriber, nullptr), 1);
  std::atomic<int> observe_result{-1};
  std::thread publisher([&] { observe_result.store(static_cast<int>(call.Observe())); });
  {
    std::unique_lock<std::mutex> lock(g_shutdown_mutex);
    g_shutdown_cv.wait(lock, [] { return g_shutdown_entered; });
  }
  std::atomic<bool> shutdown_returned{false};
  std::thread shutdown([&] {
    UiEventsBeginShutdown();
    shutdown_returned.store(true);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(!shutdown_returned.load());
  {
    std::lock_guard<std::mutex> lock(g_shutdown_mutex);
    g_shutdown_release = true;
  }
  g_shutdown_cv.notify_all();
  publisher.join();
  shutdown.join();
  CHECK(shutdown_returned.load());
  CHECK_EQ(observe_result.load(), static_cast<int>(R::kDelivered));
  CHECK(!UiEventsAvailable());
  CHECK_EQ(UiEventsSubscriberCount(), std::size_t{0});
  CHECK_EQ(UiEventsSubscribe("DBA_", &Count, nullptr), 0);
  CHECK(call.Observe() == R::kIgnored);

  // Leave the module unavailable for any later test.
  UiEventsSetInstalled(false);
  UiEventsConfigure(0);
}
