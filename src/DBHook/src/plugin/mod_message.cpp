#include "mod_message.h"

#include <string>

#include "dbh/plugin_api.h"
#include "event_bus.h"
#include "guard.h"

namespace dbh {
namespace {

struct Delivery {
  Event ev;
};

void DeliverBody(void* ctx) { EventsPublish(static_cast<Delivery*>(ctx)->ev); }

bool ValidChannel(const char* channel, std::size_t len) {
  if (channel == nullptr || len == 0 || len > DBH_MOD_MESSAGE_MAX_CHANNEL) return false;
  for (std::size_t i = 0; i < len; ++i) {
    if (channel[i] == '\0') return false;
  }
  return true;
}

}  // namespace

ModMessageResult ModMessageSend(const char* sender, std::size_t sender_len,
                                const char* channel, std::size_t channel_len,
                                const char* text, std::size_t text_len,
                                std::uint64_t frame) {
  if (!ValidChannel(channel, channel_len)) return ModMessageResult::kBadChannel;
  if (text == nullptr) text_len = 0;
  if (text_len > DBH_MOD_MESSAGE_MAX_TEXT) return ModMessageResult::kTooLong;
  if (!EventsHasSubscribers(kEventModMessage)) return ModMessageResult::kNoSubscriber;

  // Owned, NUL-terminated copies: the Lua strings stay on the stack for this
  // call, but copying keeps the contract independent of the VM's internals and
  // guarantees termination for C subscribers. Messages are rare (one per spoken
  // line), so the allocation is not on a hot path.
  const std::string sender_copy =
      (sender != nullptr) ? std::string(sender, sender_len) : std::string();
  const std::string channel_copy(channel, channel_len);
  const std::string text_copy = (text != nullptr) ? std::string(text, text_len) : std::string();

  DBH_ModMessage msg{};
  msg.struct_size = static_cast<std::uint32_t>(sizeof(DBH_ModMessage));
  msg.sender = sender_copy.c_str();
  msg.channel = channel_copy.c_str();
  msg.text = text_copy.c_str();
  msg.text_len = text_copy.size();

  Delivery d{};
  d.ev.type = kEventModMessage;
  d.ev.frame = frame;
  d.ev.data = &msg;
  // Same policy as the hook events: a faulting subscriber is abandoned and the
  // mod sees a failed send instead of the game crashing.
  if (!GuardRun(&DeliverBody, &d)) return ModMessageResult::kFaulted;
  return ModMessageResult::kDelivered;
}

const char* ModMessageResultText(ModMessageResult r) {
  switch (r) {
    case ModMessageResult::kDelivered: return "delivered";
    case ModMessageResult::kNoSubscriber: return "no plugin subscribed";
    case ModMessageResult::kBadChannel: return "channel must be 1..63 bytes without NUL";
    case ModMessageResult::kTooLong: return "text longer than 65536 bytes";
    case ModMessageResult::kFaulted: return "a plugin faulted while handling the message";
  }
  return "unknown";
}

}  // namespace dbh
