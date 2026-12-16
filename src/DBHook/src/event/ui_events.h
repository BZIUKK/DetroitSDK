#pragma once

#include <cstddef>
#include <cstdint>

#include "dbh/plugin_api.h"

// UI movie events: QDF_SendEvent calls of Scaleform movies, delivered to
// plugins whatever owns the movie.
//
// Every QD_UI_DATA movie registers with the engine on construction, and the
// engine builds a movie bridge for it: a Scaleform FunctionHandler holding
// numbered callback records, set on the movie as the AS3 Function members
// QDF_SendEventImpl (record 0), QDF_PlayImpl (1), and so on. ActionScript
// `QDF_SendEvent(name, data)` therefore arrives in the bridge's
// FunctionHandler::Call(const Params&), with the record as pUserData, before
// the engine routes it to the movie's owner. Natively owned movies (subtitles,
// the tutorial box, action prompts, thought-system panels) never reach Lua, so
// this is the one place their events can be seen.
//
// The detour only observes: it reads the call's arguments, offers events whose
// name matches a subscribed prefix to plugins, and always calls the original
// with the same arguments. Members of the event's data object are read on a
// plugin's request through the object's own Scaleform ObjectInterface
// (GetMember), the read the engine's handlers use; the temporary result is
// released the way the engine's own GFx::Value destructor does. See
// docs/hooks.md S7.4.
//
// The subscriber table, the recognition rules and the member reads are kept
// apart from the detour so they are testable with fake Scaleform values and
// no game process.

namespace dbh {

// Scaleform GFx::Value as this build lays it out (GFx 4 with value tracking:
// a ListNode precedes the SDK fields). 0x30 bytes; argument arrays are packed.
struct GfxValue {
  void* prev;
  void* next;
  void* iface;  // GFx::Value::ObjectInterface*, null for plain values
  std::uint32_t type;
  std::uint32_t pad;
  void* data;   // ValueUnion
  std::uintptr_t aux;
};
static_assert(sizeof(GfxValue) == 0x30, "GFx::Value layout");
static_assert(offsetof(GfxValue, iface) == 0x10, "GFx::Value layout");
static_assert(offsetof(GfxValue, type) == 0x18, "GFx::Value layout");
static_assert(offsetof(GfxValue, data) == 0x20, "GFx::Value layout");

// Scaleform FunctionHandler::Params.
struct GfxParams {
  GfxValue* ret;
  void* movie;
  GfxValue* self;
  GfxValue* args_with_this;
  GfxValue* args;
  std::uint32_t arg_count;
  std::uint32_t pad;
  void* user_data;  // the bridge's callback record; its first dword is the index
};
static_assert(offsetof(GfxParams, args) == 0x20, "FunctionHandler::Params layout");
static_assert(offsetof(GfxParams, arg_count) == 0x28, "FunctionHandler::Params layout");
static_assert(offsetof(GfxParams, user_data) == 0x30, "FunctionHandler::Params layout");

// GFx::Value::ValueType values used here (SDK GFx_Player.h).
constexpr std::uint32_t kGfxTypeMask = 0x8F;      // VTC_TypeMask
constexpr std::uint32_t kGfxManagedBit = 0x40;    // VTC_ManagedBit
constexpr std::uint32_t kGfxBoolean = 0x02;
constexpr std::uint32_t kGfxInt = 0x03;
constexpr std::uint32_t kGfxUInt = 0x04;
constexpr std::uint32_t kGfxNumber = 0x05;
constexpr std::uint32_t kGfxString = 0x06;
constexpr std::uint32_t kGfxObject = 0x08;
constexpr std::uint32_t kGfxDisplayObject = 0x0A;

// ObjectInterface virtual slots (byte offsets; SDK order, confirmed in this
// build by the bridge registration's SetMember call at +0x28).
constexpr std::size_t kIfaceObjectRelease = 0x10;
constexpr std::size_t kIfaceGetMember = 0x20;

// The callback record index of QDF_SendEventImpl on the movie bridge.
constexpr std::uint32_t kSendEventRecord = 0;

// Kill switch (`ui_events` / DBH_UI_EVENTS, default on).
bool UiEventsEnabled();

// The movie bridge's vtable address; set once before the detour is installed.
void UiEventsConfigure(std::uintptr_t movie_bridge_vtable);
void UiEventsSetInstalled(bool installed);
// Configured and installed: DBH_CAP_UI_EVENTS.
bool UiEventsAvailable();
// Stop delivering, wait for any subscriber in flight to return, and clear the
// subscriber table before the plugin host tears plugins down.
void UiEventsBeginShutdown();

// Subscriber table (process lifetime; at most kUiEventsMaxSubscribers).
constexpr std::size_t kUiEventsMaxSubscribers = 16;
int UiEventsSubscribe(const char* prefix, DBH_UiEventFn fn, void* user);
int UiEventsUnsubscribe(const char* prefix, DBH_UiEventFn fn, void* user);
std::size_t UiEventsSubscriberCount();

// Member reads for DBH_Api (valid only for the event being delivered on the
// calling thread).
int UiEventsGetString(const DBH_UiEvent* ev, const char* member, char* buf,
                      std::uint32_t capacity, std::uint32_t* out_len);
int UiEventsGetNumber(const DBH_UiEvent* ev, const char* member, double* out);

enum class UiEventsResult {
  kIgnored,    // not QDF_SendEventImpl on a movie bridge, or nothing subscribed
  kUnmatched,  // a SendEvent whose name no subscriber's prefix matches
  kDelivered,  // offered to at least one subscriber
  kFaulted,    // a subscriber faulted under the guard (later ones skipped)
};

// Inspect one FunctionHandler::Call. Never modifies `self` or `params`.
UiEventsResult UiEventsObserve(const void* self, const GfxParams* params);

std::uint64_t UiEventsSendEventCount();  // SendEvent calls seen while subscribed
std::uint64_t UiEventsDeliveredCount();  // events offered to subscribers

// Detour for ui_handler_call and its trampoline slot, for InstallHooks.
void* UiEventsDetour();
void** UiEventsTrampolineSlot();

}  // namespace dbh
