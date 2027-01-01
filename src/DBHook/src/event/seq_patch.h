// SEQUENCE resource load-path patching.
//
// A SEQUENCE (type id 0x10C0) streams from a ring-buffered producer/consumer
// pair: the producer fills a small ring window with entry bytes, the parser
// consumes them through the generic read primitive FUN_1405A8040 and the
// per-type chunk handlers registered under "SEQ_CHK" (docs/sequence-patch.md).
// Two detours share one rule table:
//
//   * DetourStreamRead — the read primitive. After the original copy, patches
//     the just-consumed bytes in dst (logical [cursor_before, cursor_before+n)),
//     so a rule hit is fixed before the parser sees it regardless of read
//     granularity (1, 4 or whole-record reads).
//   * DetourSeqChunkHandler — a SEQ_CHK handler entry; patches the verified
//     window already present in the ring ahead of the cursor (belt and braces).
//
// Rules are mod-owned: there is no compiled-in SEQUENCE rule. A mod registers
// them with `DBH.Sequence.Patch` / `DBH.Sequence.Subst` and the loader releases
// them on unload. `seq_subst` in DBHook.ini still adds startup rules.
//
// The stream-level analogue of the lua_load substitution (M5). Nothing is
// written to disk: the archive stays untouched and every load of the same
// resource gets the same in-memory fix.

#pragma once

#include <cstddef>
#include <cstdint>

#include "runtime.h"

namespace dbh {

// Maximum byte length of one rule's `from` and `to` patterns.
constexpr std::size_t kMaxSequenceRuleBytes = 256;

// Maximum number of rules, ini and all mods together.
constexpr std::size_t kMaxSequenceRules = 512;

// Install switch: `seq_patch` / `DBH_SEQ_PATCH` (default on). This is a kill
// switch for the detours themselves, not a rule switch: with the detours
// installed and no rules they cost only the trampoline call, and a mod can
// register rules later. 0 installs nothing at all.
bool SeqPatchEnabled();

// The read-primitive detour and its trampoline slot (set on install).
void* SeqReadDetour();
void** SeqReadTrampolineSlot();

// The SEQUENCE chunk handler detour (same rule table).
void* SeqPatchDetour();
void** SeqPatchTrampolineSlot();

// Condition byte rewrites seen so far (aggregated, for diagnostics).
std::uint64_t SeqPatchAppliedCount();

// Number of registered rules (ini + all mods), for the install log and stats.
std::size_t SeqPatchRuleCount();

// Rule registration. `owner` is the loading mod's name (`DBH.GetCurrentMod()`), or
// "ini" for `seq_subst`; calls outside a mod (empty owner) are owned by the
// reserved "<console>" name. Owners of 128 bytes or more are rejected so unload
// can match every rule exactly. A pattern rule rewrites every matching run of bytes in
// any stream; an offset rule rewrites only inside a stream whose total size
// equals `stream_size`, at the fixed logical `offset`. Every rewritten byte is
// checked against the corresponding `from` byte first; offset rules may span
// separate reads, so this verification is per byte rather than one atomic
// whole-run check. The stream-size + offset anchor keeps a size collision from
// selecting unrelated bytes. Returns false on an invalid rule or a full table.
bool SequenceAddPattern(const std::uint8_t* from, const std::uint8_t* to,
                        std::size_t size, const char* owner);
bool SequenceAddOffset(std::uint32_t stream_size, std::uint32_t offset,
                       const std::uint8_t* from, const std::uint8_t* to,
                       std::size_t size, const char* owner);

// Drop every rule owned by `owner` (called when a mod unloads or reloads).
// Returns the number of rules removed. Ini rules are never released here.
std::size_t SequenceReleaseOwner(const char* owner);

// Detour bodies (shared by the extern "C" shims in seq_patch.cpp).
void SeqReadDetourBody(void* stream, void* dst, unsigned n);
void SeqPatchDetourBody(void* stream, void* target);

}  // namespace dbh
