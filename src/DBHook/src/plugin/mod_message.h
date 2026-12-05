#pragma once

#include <cstddef>
#include <cstdint>

// Lua mod -> native plugin messages (DBH.Plugins.Send, DBH_EVENT_MOD_MESSAGE).
//
// Kept apart from the Lua bridge so validation and delivery are testable
// without a VM: the bridge only extracts the three strings and calls this.

namespace dbh {

enum class ModMessageResult {
  kDelivered,     // at least one subscriber received it
  kNoSubscriber,  // valid, but no plugin is subscribed to the event
  kBadChannel,    // channel empty, too long, or contains a NUL
  kTooLong,       // text longer than DBH_MOD_MESSAGE_MAX_TEXT
  kFaulted,       // a subscriber faulted; the guard abandoned delivery
};

// Validate and publish one message synchronously on the calling thread, under
// the crash guard. `sender` may be null (published as ""). `text` may contain
// embedded NULs; it is copied, so the caller's buffers need not be terminated.
ModMessageResult ModMessageSend(const char* sender, std::size_t sender_len,
                                const char* channel, std::size_t channel_len,
                                const char* text, std::size_t text_len,
                                std::uint64_t frame);

// Short reason for a non-delivered result, for the Lua error value.
const char* ModMessageResultText(ModMessageResult r);

}  // namespace dbh
