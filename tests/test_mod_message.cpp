#include <cstdint>
#include <cstring>
#include <string>

#include "check.h"
#include "dbh/plugin_api.h"
#include "event_bus.h"
#include "guard.h"
#include "mod_message.h"
#include "tests.h"

namespace {

// What a subscriber saw, copied inside the callback as the contract requires.
struct Seen {
  int calls = 0;
  std::uint32_t type = 0;
  std::uint64_t frame = 0;
  std::uint32_t struct_size = 0;
  std::string sender, channel, text;
  bool text_terminated = false;
};

void Record(const DBH_Event* ev, void* user) {
  Seen* s = static_cast<Seen*>(user);
  const auto* m = static_cast<const DBH_ModMessage*>(ev->data);
  ++s->calls;
  s->type = ev->type;
  s->frame = ev->frame;
  s->struct_size = m->struct_size;
  s->sender = m->sender;
  s->channel = m->channel;
  s->text.assign(m->text, static_cast<std::size_t>(m->text_len));
  s->text_terminated = m->text[m->text_len] == '\0';
}

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
void FaultingSubscriber(const DBH_Event*, void*) {
  const std::uintptr_t zero = 0;
  *reinterpret_cast<volatile int*>(zero) = 1;
}

dbh::EventFn AsEventFn(DBH_EventFn fn) { return reinterpret_cast<dbh::EventFn>(fn); }

dbh::ModMessageResult Send(const char* channel, const std::string& text,
                           const char* sender = "mymod") {
  return dbh::ModMessageSend(sender, sender ? std::strlen(sender) : 0, channel,
                             channel ? std::strlen(channel) : 0, text.data(), text.size(), 42);
}

}  // namespace

void RunModMessageTests() {
  using namespace dbh;
  using R = ModMessageResult;
  EventsInit();

  // The C and C++ event numbers agree, and the new type is inside the range the
  // bus accepts.
  CHECK_EQ(static_cast<std::uint32_t>(DBH_EVENT_MOD_MESSAGE),
           static_cast<std::uint32_t>(kEventModMessage));
  CHECK(kEventModMessage < kEventTypeCount);

  // Valid, but nobody listens: reported, not silently dropped as delivered.
  CHECK(Send("speech", "hello") == R::kNoSubscriber);

  Seen seen;
  CHECK(EventsSubscribe(kEventModMessage, AsEventFn(&Record), &seen));

  CHECK(Send("speech", "hello") == R::kDelivered);
  CHECK_EQ(seen.calls, 1);
  CHECK_EQ(seen.type, static_cast<std::uint32_t>(DBH_EVENT_MOD_MESSAGE));
  CHECK_EQ(seen.frame, 42u);
  CHECK_EQ(seen.struct_size, static_cast<std::uint32_t>(sizeof(DBH_ModMessage)));
  CHECK(seen.sender == "mymod");
  CHECK(seen.channel == "speech");
  CHECK(seen.text == "hello");
  CHECK(seen.text_terminated);

  // Embedded NULs and non-ASCII bytes pass through unchanged, with the length.
  const std::string binary("a\0b\xC3\xA9", 5);
  CHECK(Send("speech", binary) == R::kDelivered);
  CHECK(seen.text == binary);
  CHECK(seen.text_terminated);

  // A caller buffer that is NOT terminated is still delivered terminated.
  const char unterminated[3] = {'x', 'y', 'z'};
  CHECK(ModMessageSend("m", 1, "speech", 6, unterminated, 2, 0) == R::kDelivered);
  CHECK(seen.text == "xy");
  CHECK(seen.text_terminated);

  // Empty text is valid; a null sender is published as "".
  CHECK(Send("speech", "", nullptr) == R::kDelivered);
  CHECK(seen.text.empty());
  CHECK(seen.sender.empty());

  // Channel bounds: 63 bytes accepted, 64 rejected, empty and NUL rejected.
  const int before = seen.calls;
  CHECK(Send(std::string(DBH_MOD_MESSAGE_MAX_CHANNEL, 'c').c_str(), "t") == R::kDelivered);
  CHECK(Send(std::string(DBH_MOD_MESSAGE_MAX_CHANNEL + 1, 'c').c_str(), "t") == R::kBadChannel);
  CHECK(Send("", "t") == R::kBadChannel);
  CHECK(Send(nullptr, "t") == R::kBadChannel);
  CHECK(ModMessageSend("m", 1, "sp\0ech", 6, "t", 1, 0) == R::kBadChannel);

  // Text bounds: exactly the maximum is accepted, one more byte is rejected.
  CHECK(Send("speech", std::string(DBH_MOD_MESSAGE_MAX_TEXT, 't')) == R::kDelivered);
  CHECK(Send("speech", std::string(DBH_MOD_MESSAGE_MAX_TEXT + 1, 't')) == R::kTooLong);
  // Rejected sends never reach the subscriber.
  CHECK_EQ(seen.calls, before + 2);

  // A faulting plugin is abandoned under the guard and reported to the mod.
  // Leave the guard exactly as found: other tests depend on its state.
  const bool guard_was_enabled = GuardEnabled();
  const bool guard = GuardInstall();
  CHECK(guard);
  if (guard) {
    GuardSetEnabled(true);
    CHECK(GuardEnabled());
    CHECK(EventsSubscribe(kEventModMessage, AsEventFn(&FaultingSubscriber), nullptr));
    CHECK(Send("speech", "boom") == R::kFaulted);
    CHECK(EventsUnsubscribe(kEventModMessage, AsEventFn(&FaultingSubscriber), nullptr));
    // The bus still works for a well-behaved subscriber after the fault.
    const int after_fault = seen.calls;
    CHECK(Send("speech", "after") == R::kDelivered);
    CHECK_EQ(seen.calls, after_fault + 1);
    GuardSetEnabled(guard_was_enabled);
  }

  // Every failure has a reason the mod can log.
  for (R r : {R::kNoSubscriber, R::kBadChannel, R::kTooLong, R::kFaulted}) {
    const char* why = ModMessageResultText(r);
    CHECK(why != nullptr && std::strlen(why) > 0);
  }

  CHECK(EventsUnsubscribe(kEventModMessage, AsEventFn(&Record), &seen));
  EventsInit();
}
