#pragma once

#include <cstddef>
#include <cstdint>

#include "dbh/plugin_api.h"

// Sequence clip events: the engine starting and stopping the clips ("movies")
// of cinematic sequences, delivered to plugins with the sequence and clip
// names.
//
// Every cutscene, scripted scene and ambient loop is a named SEQUENCE whose
// clips start and stop. StartMovie and StopMovie both report the clip to one
// engine function, the sequence event feed (demo FUN_140715de0), as
// (feed, &movie->clip_handle, "StartMovie" | "StopMovie"). The feed formats a
// line for the Twitch integration and returns at once while that is off; it
// is called on every start and stop either way, which makes its entry the one
// place every clip passes through.
//
// The detour only observes: it reads the clip's names from the clip resource
// with plain loads, offers them to subscribers, and always calls the original
// with the same arguments. It never calls into the engine. The handle points
// to a resource record; when the record's resident bit (bit 29 of its first
// dword) is set, the clip object is at record + 0x30, the pointer StartMovie
// itself dereferences. A record without that bit would need the engine's
// resource resolver, so such an event is delivered with `names_known` 0
// instead. See docs/hooks.md S7.6.
//
// The subscriber table and the name reads are kept apart from the detour so
// they are testable with fake records and no game process.

namespace dbh {

// Layout of the clip resource as the feed reads it (demo build).
constexpr std::uint32_t kSeqRecordResidentBit = 1u << 29;  // record dword 0
constexpr std::size_t kSeqRecordObject = 0x30;      // record -> clip object
constexpr std::size_t kSeqClipNameHolder = 0x10;    // clip -> holder of the clip name
constexpr std::size_t kSeqClipSequence = 0x1B8;     // clip -> sequence instance
constexpr std::size_t kSeqSequenceNameHolder = 0x10;  // sequence -> holder of its name
constexpr std::size_t kSeqHolderString = 0x20;      // holder -> string object; *string = char*
// StartMovie / StopMovie pass movie + 0xD0 as the handle.
constexpr std::size_t kSeqMovieHandleOffset = 0xD0;

// Kill switch (`seq_events` / DBH_SEQ_EVENTS, default on).
bool SeqEventsEnabled();

void SeqEventsSetInstalled(bool installed);
// Installed: DBH_CAP_SEQUENCE_EVENTS.
bool SeqEventsAvailable();
// Stop delivering, wait for any subscriber in flight to return, and clear the
// subscriber table before the plugin host tears plugins down.
void SeqEventsBeginShutdown();

// Subscriber table (process lifetime; at most kSeqEventsMaxSubscribers).
constexpr std::size_t kSeqEventsMaxSubscribers = 16;
int SeqEventsSubscribe(DBH_SequenceEventFn fn, void* user);
int SeqEventsUnsubscribe(DBH_SequenceEventFn fn, void* user);
std::size_t SeqEventsSubscriberCount();

// Read the sequence and clip names of the clip `handle` refers to into `out`
// (sequence and clip fields, names_known). Plain loads only; a fault is the
// caller's to guard. Returns true when both names were read.
bool SeqEventsReadNames(const void* handle, DBH_SequenceEvent* out);

enum class SeqEventsResult {
  kIgnored,    // not a StartMovie / StopMovie, or nothing subscribed
  kDelivered,  // offered to every subscriber
  kFaulted,    // reading the names or a subscriber faulted under the guard
};

// Inspect one feed call. Never writes through `handle` or `event_name`.
SeqEventsResult SeqEventsObserve(const void* handle, const char* event_name);

std::uint64_t SeqEventsDeliveredCount();  // events offered to subscribers
std::uint64_t SeqEventsUnnamedCount();    // of those, delivered with names_known 0

// Detour for seq_event_feed and its trampoline slot, for InstallHooks.
void* SeqEventsDetour();
void** SeqEventsTrampolineSlot();

}  // namespace dbh
