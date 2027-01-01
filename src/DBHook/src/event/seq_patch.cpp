// The SEQUENCE load-path patcher (see seq_patch.h for the layer story).
//
// A SEQUENCE (type id 0x10C0) is loaded from a ring-buffered stream: the
// producer fills a small ring window (capacity at stream+0x24, base at
// stream+0x18) with the entry bytes and the parser consumes them through the
// generic read primitive FUN_1405A8040(stream, dst, n), whose cursor lives at
// stream+0x28 and whose producer peer (pointer at stream+0x30) reports the fill
// level in its own +0x28. The chunk bytes therefore exist contiguously INSIDE
// THE RING before the parser consumes them.
//
// Two detours share one rule table:
//
//   1. DetourStreamRead (FUN_1405A8040, the read primitive). HOT PATH: runs for
//      every stream read in the engine, so it must stay allocation-free and
//      lock-free (a 2026-11-06 profile showed the earlier ring-scratch version
//      cost ~550-670 ns per call and serialised the loader on a mutex). It
//      patches the just-copied destination buffer only.
//
//   2. DetourSeqChunkHandler (a SEQ_CHK handler entry). Rare path: at handler
//      entry it patches whatever is already available in the ring ahead window
//      (with full commit validation).
//
// There is no compiled-in rule. The rule table starts empty (or with the
// `seq_subst` rules from DBHook.ini) and mods add to it at run time through
// `DBH.Sequence.Subst` / `DBH.Sequence.Patch`. A rule either matches a byte
// pattern anywhere in a stream, or is anchored to a logical offset inside a
// stream identified by its total size. Both verify the `from` bytes before
// writing, so a size collision cannot corrupt another resource.
//
// Every memory touch is validated for commit first (the 2026-11-04 live
// session proved that a scan without the clamp crashes the game: a fault whose
// RIP lands inside libc is outside the crash guard's recovery range). Nothing
// is written to disk: the archive stays untouched and every load of the same
// resource gets the same in-memory fix.

#include "seq_patch.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

#include <windows.h>

#include "config.h"
#include "guard.h"
#include "log.h"
#include "process_util.h"

extern "C" void DetourSeqChunkHandler(void* stream, void* target);
extern "C" void DetourStreamRead(void* stream, void* dst, unsigned n);

extern "C" void DetourSeqChunkHandler(void* stream, void* target) {
  dbh::SeqPatchDetourBody(stream, target);
}

extern "C" void DetourStreamRead(void* stream, void* dst, unsigned n) {
  dbh::SeqReadDetourBody(stream, dst, n);
}

namespace dbh {

// Trampoline slots, written by HookInstall BEFORE the hook is enabled.
void* g_seq_patch_trampoline = nullptr;
void* g_seq_read_trampoline = nullptr;

void* SeqPatchDetour() { return reinterpret_cast<void*>(&DetourSeqChunkHandler); }
void* SeqReadDetour() { return reinterpret_cast<void*>(&DetourStreamRead); }

namespace {

// --- rule model -------------------------------------------------------------
// `stream_size == 0` means a pattern rule: rewrite every run of `from` bytes in
// any stream. Otherwise it is an offset rule: rewrite the bytes at the fixed
// logical offset of a stream whose total size equals `stream_size`.
struct PatchRule {
  std::uint8_t from[kMaxSequenceRuleBytes];
  std::uint8_t to[kMaxSequenceRuleBytes];
  std::uint32_t size;
  std::uint32_t stream_size;
  std::uint32_t stream_offset;
  char owner[128];
};

// Immutable snapshot the hot read detour reads lock-free. A change builds a new
// table and publishes it with one release store. The shared_ptr keeps the old
// table alive until the last in-flight reader releases it, so rule changes free
// their memory instead of leaking one table per publish.
//
// Offset rules are indexed by stream: `streams` has one entry per stream size
// (a handful even with hundreds of rules), pointing at its run in `spans`. A
// read of any other stream costs only that short lookup, and the rules' own
// bytes are touched only when a read overlaps one.
struct OffsetSpan {
  std::uint32_t stream_size;
  std::uint32_t lo;  // [lo, hi): logical offsets the rule covers
  std::uint32_t hi;
  std::uint32_t rule;  // index into RuleTable::rules
};

struct StreamSpans {
  std::uint32_t stream_size;
  std::uint32_t first;
  std::uint32_t count;
};

struct RuleTable {
  std::size_t max_pattern_size = 0;
  std::vector<PatchRule> rules;       // in registration order
  std::vector<OffsetSpan> spans;      // grouped by stream, registration order kept
  std::vector<StreamSpans> streams;

  bool empty() const { return rules.empty(); }

  const StreamSpans* FindStream(std::uint32_t total) const {
    if (total == 0) return nullptr;
    for (const StreamSpans& st : streams) {
      if (st.stream_size == total) return &st;
    }
    return nullptr;
  }
};

using RuleTablePtr = std::shared_ptr<const RuleTable>;

// Writer-side registry. Guarded by g_registry_mutex; only queried off the hot
// path (registration, unload, stats, install logging).
std::vector<PatchRule> g_registry;
bool g_parsed_ini = false;
std::mutex g_registry_mutex;

RuleTablePtr g_table = std::make_shared<const RuleTable>();

RuleTablePtr LoadTable() {
  return std::atomic_load_explicit(&g_table, std::memory_order_acquire);
}

std::atomic<std::uint64_t> g_applied{0};

int HexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Parses a hex byte string ("9b02d3a9...", spaces allowed) into bytes. Returns
// false unless there is at least one full byte and no invalid characters.
bool ParseHexBytes(const char* p, std::vector<std::uint8_t>& out) {
  out.clear();
  int hi = -1;
  for (; *p != '\0'; ++p) {
    const int v = HexVal(*p);
    if (v < 0) {
      if (*p == ' ' || *p == '\t') continue;
      return false;
    }
    if (hi < 0) {
      hi = v;
    } else {
      try {
        out.push_back(static_cast<std::uint8_t>((hi << 4) | v));
      } catch (const std::bad_alloc&) {
        out.clear();
        return false;
      }
      hi = -1;
    }
  }
  return !out.empty() && hi < 0;
}

// Calls made outside a mod (the Lua API passes an empty owner) are attributed
// to a reserved name that no mod file can use, so they can still be cleared.
const char* NormalizeOwner(const char* owner) {
  return (owner == nullptr || owner[0] == '\0') ? "<console>" : owner;
}

bool MakeRule(const std::uint8_t* from, const std::uint8_t* to, std::size_t size,
              std::uint32_t stream_size, std::uint32_t stream_offset, const char* owner,
              PatchRule& out) {
  if (from == nullptr || to == nullptr || size == 0 || size > kMaxSequenceRuleBytes) return false;
  const char* owner_name = NormalizeOwner(owner);
  if (std::strlen(owner_name) >= sizeof(out.owner)) {
    LogWarn("seq_patch: owner name too long (max %zu); rule rejected.", sizeof(out.owner) - 1);
    return false;
  }
  out = PatchRule{};
  std::memcpy(out.from, from, size);
  std::memcpy(out.to, to, size);
  out.size = static_cast<std::uint32_t>(size);
  out.stream_size = stream_size;
  out.stream_offset = stream_offset;
  std::snprintf(out.owner, sizeof(out.owner), "%s", owner_name);
  return true;
}

// Rebuilds the immutable snapshot from g_registry. Caller holds the mutex.
// Returns false when the snapshot allocation fails; the previous table stays
// published and the caller must not keep the rule it tried to add.
bool PublishLocked() {
  std::shared_ptr<RuleTable> table;
  try {
    table = std::make_shared<RuleTable>();
    table->rules = g_registry;
    for (std::size_t i = 0; i < table->rules.size(); ++i) {
      const PatchRule& rule = table->rules[i];
      if (rule.stream_size == 0) {
        table->max_pattern_size = std::max<std::size_t>(table->max_pattern_size, rule.size);
      } else {
        table->spans.push_back({rule.stream_size, rule.stream_offset,
                                rule.stream_offset + rule.size, static_cast<std::uint32_t>(i)});
      }
    }
    // Stable: overlapping rules of one stream keep applying in the order they
    // were registered.
    std::stable_sort(table->spans.begin(), table->spans.end(),
                     [](const OffsetSpan& x, const OffsetSpan& y) {
                       return x.stream_size < y.stream_size;
                     });
    for (std::size_t i = 0; i < table->spans.size(); ++i) {
      const std::uint32_t size = table->spans[i].stream_size;
      if (table->streams.empty() || table->streams.back().stream_size != size) {
        table->streams.push_back({size, static_cast<std::uint32_t>(i), 0});
      }
      ++table->streams.back().count;
    }
  } catch (const std::bad_alloc&) {
    LogWarn("seq_patch: out of memory publishing %zu rule(s); keeping the previous table.",
            g_registry.size());
    return false;
  }
  std::atomic_store_explicit(&g_table, RuleTablePtr(table), std::memory_order_release);
  return true;
}

bool AddRuleLocked(const PatchRule& rule) {
  if (g_registry.size() >= kMaxSequenceRules) return false;
  try {
    g_registry.push_back(rule);
  } catch (const std::bad_alloc&) {
    LogWarn("seq_patch: out of memory storing rule from '%s'; refused.", rule.owner);
    return false;
  }
  if (!PublishLocked()) {
    g_registry.pop_back();
    return false;
  }
  return true;
}

// Startup rules from `seq_subst` / `DBH_SEQ_SUBST`. Semicolon-separated
// `from=to` hex byte pairs, same convention as script_subst.
void ParseIniLocked() {
  if (g_parsed_ini) return;
  g_parsed_ini = true;
  char spec[1024];
  if (!ConfigGet("seq_subst", "DBH_SEQ_SUBST", spec, sizeof(spec))) {
    PublishLocked();
    return;
  }
  int added = 0;
  char* p = spec;
  while (*p != '\0') {
    char* end = p;
    while (*end != '\0' && *end != ';') ++end;
    const char sep = *end;
    *end = '\0';
    char* eq = p;
    while (*eq != '\0' && *eq != '=') ++eq;
    if (*eq == '=') {
      *eq = '\0';
      std::vector<std::uint8_t> from;
      std::vector<std::uint8_t> to;
      PatchRule rule;
      if (ParseHexBytes(p, from) && ParseHexBytes(eq + 1, to) && from.size() == to.size() &&
          MakeRule(from.data(), to.data(), from.size(), 0, 0, "ini", rule)) {
        if (AddRuleLocked(rule)) {
          ++added;
        } else {
          LogWarn("seq_patch: seq_subst rule ignored; the rule table is full (%zu).",
                  kMaxSequenceRules);
        }
      } else {
        LogWarn("seq_patch: malformed seq_subst rule ignored (want from=to hex bytes).");
      }
    }
    *end = sep;
    if (sep == '\0') break;
    p = end + 1;
  }
  if (added > 0) {
    LogInfo("seq_patch: %d rule(s) configured (seq_subst).", added);
  }
}

void EnsureParsedLocked() {
  if (!g_parsed_ini) ParseIniLocked();
}

bool OwnerEquals(const PatchRule& rule, const char* owner) {
  // Registration rejects owner names that do not fit, so exact comparison is
  // safe and a truncated name can never strand a rule.
  return owner != nullptr && std::strcmp(rule.owner, owner) == 0;
}

}  // namespace

bool SeqPatchEnabled() {
  // Kill switch only. The rule count deliberately does not gate installation:
  // mods load after hooks, so a late rule must find the detours already live.
  return ConfigGetBool("seq_patch", "DBH_SEQ_PATCH", true);
}

std::size_t SeqPatchRuleCount() {
  std::lock_guard<std::mutex> lock(g_registry_mutex);
  EnsureParsedLocked();
  return g_registry.size();
}

std::uint64_t SeqPatchAppliedCount() { return g_applied.load(std::memory_order_relaxed); }

bool SequenceAddPattern(const std::uint8_t* from, const std::uint8_t* to, std::size_t size,
                        const char* owner) {
  PatchRule rule;
  if (!MakeRule(from, to, size, 0, 0, owner, rule)) return false;
  bool added = false;
  {
    std::lock_guard<std::mutex> lock(g_registry_mutex);
    EnsureParsedLocked();
    added = AddRuleLocked(rule);
  }
  if (!added) {
    LogWarn("seq_patch: pattern rule from '%s' refused; the rule table is full (%zu) or memory is exhausted.",
            rule.owner, kMaxSequenceRules);
    return false;
  }
  LogInfo("seq_patch: pattern rule (%u byte(s)) added by '%s'.", rule.size, rule.owner);
  return true;
}

bool SequenceAddOffset(std::uint32_t stream_size, std::uint32_t offset,
                       const std::uint8_t* from, const std::uint8_t* to, std::size_t size,
                       const char* owner) {
  if (stream_size == 0) return false;
  if (offset > stream_size || size > static_cast<std::size_t>(stream_size - offset)) return false;
  PatchRule rule;
  if (!MakeRule(from, to, size, stream_size, offset, owner, rule)) return false;
  bool added = false;
  {
    std::lock_guard<std::mutex> lock(g_registry_mutex);
    EnsureParsedLocked();
    added = AddRuleLocked(rule);
  }
  if (!added) {
    LogWarn("seq_patch: offset rule from '%s' refused; the rule table is full (%zu) or memory is exhausted.",
            rule.owner, kMaxSequenceRules);
    return false;
  }
  LogInfo("seq_patch: offset rule (%u byte(s) at 0x%x in a %u-byte stream) added by '%s'.",
          rule.size, offset, stream_size, rule.owner);
  return true;
}

std::size_t SequenceReleaseOwner(const char* owner) {
  const char* target = NormalizeOwner(owner);
  // `seq_subst` rules are process-lifetime configuration, never a mod's to
  // drop; only a mod literally named "ini" could otherwise reach them.
  if (std::strcmp(target, "ini") == 0) return 0;
  std::size_t removed = 0;
  bool no_memory = false;
  {
    std::lock_guard<std::mutex> lock(g_registry_mutex);
    EnsureParsedLocked();
    const std::size_t before = g_registry.size();
    std::vector<PatchRule> kept;
    try {
      kept.reserve(before);
      for (const PatchRule& rule : g_registry) {
        if (!OwnerEquals(rule, target)) kept.push_back(rule);
      }
    } catch (const std::bad_alloc&) {
      no_memory = true;
    }
    if (!no_memory) {
      if (kept.size() == before) return 0;
      g_registry.swap(kept);
      if (!PublishLocked()) {
        // Keep the previous registry and table consistent with each other.
        g_registry.swap(kept);
        kept.clear();
        no_memory = true;
      } else {
        removed = before - g_registry.size();
      }
    }
  }
  if (no_memory) {
    LogWarn("seq_patch: out of memory releasing rules for '%s'; none released.", target);
    return 0;
  }
  if (removed > 0) LogInfo("seq_patch: released %zu rule(s) owned by '%s'.", removed, target);
  return removed;
}

namespace {

// Patches offset rules that intersect [pos_base, pos_base+len) inside `buf`.
// `total` identifies the stream. Every byte is verified against `from` before
// it is replaced, so a different stream of the same size is left untouched.
std::size_t PatchLogicalWindow(const RuleTable* table, std::uint8_t* buf,
                               std::uint32_t pos_base, std::size_t len,
                               std::uint32_t total) {
  if (buf == nullptr || len == 0) return 0;
  const StreamSpans* const stream = table->FindStream(total);
  if (stream == nullptr) return 0;
  const std::uint64_t base = pos_base;
  const std::uint64_t end = base + len;
  std::size_t n = 0;
  for (std::uint32_t i = 0; i < stream->count; ++i) {
    const OffsetSpan& span = table->spans[stream->first + i];
    const std::uint64_t rule_lo = span.lo;
    const std::uint64_t rule_hi = span.hi;
    const std::uint64_t lo = base > rule_lo ? base : rule_lo;
    const std::uint64_t hi = end < rule_hi ? end : rule_hi;
    if (lo >= hi) continue;
    const PatchRule& r = table->rules[span.rule];
    for (std::uint64_t L = lo; L < hi; ++L) {
      std::uint8_t* p = buf + static_cast<std::size_t>(L - base);
      const std::size_t k = static_cast<std::size_t>(L - rule_lo);
      if (*p == r.from[k] && *p != r.to[k]) {
        *p = r.to[k];
        ++n;
      }
    }
  }
  return n;
}

// Patches offset rules that intersect the ring window [pos, pos+ahead). The
// ring may wrap; L % count maps a logical offset to its byte.
std::size_t CommittedRun(std::uintptr_t addr, std::size_t want);

std::size_t PatchRingOffsets(const RuleTable* table, std::uint8_t* ring,
                             std::uint32_t count, std::uint32_t total,
                             std::uint32_t pos, std::uint32_t ahead) {
  if (ring == nullptr || count == 0 || ahead == 0) return 0;
  const StreamSpans* const stream = table->FindStream(total);
  if (stream == nullptr) return 0;
  // Validate the whole ring window before writing: the header promises full
  // commit validation, and a malformed stream must not let an offset rule
  // write through a bad base. The handler path is rare, so the extra
  // VirtualQuery is affordable here.
  if (CommittedRun(reinterpret_cast<std::uintptr_t>(ring), count) < count) return 0;
  const std::uint64_t base = pos;
  const std::uint64_t end = base + ahead;
  std::size_t n = 0;
  for (std::uint32_t i = 0; i < stream->count; ++i) {
    const OffsetSpan& span = table->spans[stream->first + i];
    const std::uint64_t rule_lo = span.lo;
    const std::uint64_t rule_hi = span.hi;
    const std::uint64_t lo = base > rule_lo ? base : rule_lo;
    const std::uint64_t hi = end < rule_hi ? end : rule_hi;
    if (lo >= hi) continue;
    const PatchRule& r = table->rules[span.rule];
    for (std::uint64_t L = lo; L < hi; ++L) {
      std::uint8_t* p = ring + static_cast<std::size_t>(L % count);
      const std::size_t k = static_cast<std::size_t>(L - rule_lo);
      if (*p == r.from[k] && *p != r.to[k]) {
        *p = r.to[k];
        ++n;
      }
    }
  }
  return n;
}

// Applies every pattern rule to [data, data+size). Returns the number of
// rewrites. Lock-free: reads the immutable snapshot published by PublishLocked.
std::size_t PatchBuffer(const RuleTable* table, std::uint8_t* data, std::size_t size) {
  std::size_t n = 0;
  for (const PatchRule& r : table->rules) {
    const std::size_t m = r.size;
    if (r.stream_size != 0 || m == 0 || m > size) continue;
    std::uint8_t* p = data;
    std::uint8_t* const last = data + (size - m);
    while (p <= last) {
      std::uint8_t* hit = static_cast<std::uint8_t*>(
          std::memchr(p, r.from[0], static_cast<std::size_t>(last - p) + 1));
      if (hit == nullptr) break;
      if (std::memcmp(hit, r.from, m) == 0) {
        std::memcpy(hit, r.to, m);
        ++n;
        p = hit + m;
        continue;
      }
      p = hit + 1;
    }
  }
  return n;
}

// Number of committed, readable, non-guarded bytes starting at `addr` (the
// contiguous run from addr across consecutive region boundaries). A scan must
// stay inside this span: reading past it is exactly the 2026-11-04 crash.
std::size_t CommittedRun(std::uintptr_t addr, std::size_t want) {
  std::size_t got = 0;
  std::uintptr_t cur = addr;
  while (got < want) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) == 0) break;
    const std::uintptr_t rstart = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    const std::uintptr_t rend = rstart + mbi.RegionSize;
    if (mbi.State != MEM_COMMIT || cur < rstart || cur >= rend) break;
    if (mbi.Protect == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD) != 0) break;
    const std::size_t avail = static_cast<std::size_t>(rend - cur);
    got += avail > (want - got) ? (want - got) : avail;
    cur = rend;
  }
  return got;
}

// Rate-limited logging for seq_patch rewrites. The read detour runs millions of
// times per chapter load; logging every match would flood the log and add
// lock contention on the hot path. We log only the first few occurrences.
constexpr std::uint32_t kMaxSeqPatchLogs = 16;
std::atomic<std::uint32_t> g_seq_patch_log_count{0};

void NoteApplied(std::size_t n, const char* where, std::uintptr_t where_addr) {
  g_applied.fetch_add(n, std::memory_order_relaxed);
  const std::uint32_t count = g_seq_patch_log_count.fetch_add(1, std::memory_order_relaxed);
  if (count < kMaxSeqPatchLogs) {
    LogInfo("seq_patch: rewrote %llu byte(s) via %s (ring/stream %p).",
            static_cast<unsigned long long>(n), where,
            reinterpret_cast<const void*>(where_addr));
  } else if (count == kMaxSeqPatchLogs) {
    LogInfo("seq_patch: log limit reached (%u rewrites); further matches counted silently.",
            kMaxSeqPatchLogs);
  }
}

}  // namespace

// --- Detour 1: SEQ_CHK handler entry -----------------------------------------

namespace {

struct PatchBody {
  void* stream;
  const RuleTable* table;
  // Rewrite counts are carried out to NoteApplied() so logging (which takes the
  // log lock) never runs inside GuardRun's recoverable region.
  std::size_t fixed_offset;
  std::size_t fixed_pattern;
};

void RunHandlerPatch(void* ctx) {
  auto* b = static_cast<PatchBody*>(ctx);
  auto* s = static_cast<std::uint8_t*>(b->stream);
  if (s == nullptr || b->table->empty()) return;
  // Stream view at handler entry (decompiled layout, uint* stream): ring base
  // at +0x18, capacity +0x24, cursor +0x28, producer peer +0x30 (whose own
  // +0x28 is the fill/cursor). What the parser has available now is
  // [cursor, fill) inside the ring.
  std::uintptr_t ring = 0;
  std::uintptr_t peer = 0;
  std::uint32_t count = 0, pos = 0, fill = 0;
  if (!SafeReadPtr(reinterpret_cast<std::uintptr_t>(s) + 0x18, ring) || ring == 0) return;
  if (!SafeReadU32(reinterpret_cast<std::uintptr_t>(s) + 0x24, count) || count == 0) return;
  if (!SafeReadU32(reinterpret_cast<std::uintptr_t>(s) + 0x28, pos)) return;
  if (!SafeReadPtr(reinterpret_cast<std::uintptr_t>(s) + 0x30, peer) || peer == 0) return;
  if (!SafeReadU32(peer + 0x28, fill)) return;

  std::uint32_t total = 0;
  SafeReadU32(reinterpret_cast<std::uintptr_t>(s) + 0x00, total);

  std::uint32_t ahead = (pos < fill) ? (fill - pos) : 0;
  if (ahead > count) ahead = count;  // the ring can only expose `count` bytes
  if (ahead == 0) return;

  // Offset rules patch the bytes still ahead of the cursor, independent of any
  // contiguous pattern (the parser reads ids in 4-byte pieces).
  auto* ring_bytes = reinterpret_cast<std::uint8_t*>(ring);
  const std::size_t fixed = PatchRingOffsets(b->table, ring_bytes, count, total, pos, ahead);
  if (fixed > 0) b->fixed_offset += fixed;

  if (b->table->max_pattern_size == 0) return;
  std::size_t span = ahead < count ? ahead : count;
  // Hold the span to a committed run of the ring window.
  const std::size_t committed = CommittedRun(ring + (pos % count), span);
  if (span > committed) {
    span = committed;
    if (span == 0) return;
  }
  // No rule may straddle the ring seam here (the read detour's dst scan covers
  // seam-spanning hits); the whole window must sit in one copy buffer.
  if (pos % count + span > count) span = count - (pos % count);

  std::unique_ptr<std::uint8_t[]> scratch(new (std::nothrow) std::uint8_t[span]);
  if (!scratch) return;
  std::uint8_t* ring_win = ring_bytes + (pos % count);
  std::memcpy(scratch.get(), ring_win, span);
  const std::size_t n = PatchBuffer(b->table, scratch.get(), span);
  if (n > 0) {
    // Write back only changed bytes; this stays inside [pos, fill), which the
    // producer does not touch (it writes at ring[fill % count], behind the
    // cursor when the ring wraps).
    std::memcpy(ring_win, scratch.get(), span);
    b->fixed_pattern += n;
  }
}

}  // namespace

void SeqPatchDetourBody(void* stream, void* target) {
  const RuleTablePtr table = LoadTable();
  if (table && !table->empty()) {
    PatchBody body{stream, table.get(), 0, 0};
    GuardRun(&RunHandlerPatch, &body);
    const std::uintptr_t stream_addr = reinterpret_cast<std::uintptr_t>(stream);
    if (body.fixed_offset > 0) NoteApplied(body.fixed_offset, "handler-entry-offset", stream_addr);
    if (body.fixed_pattern > 0) NoteApplied(body.fixed_pattern, "handler-entry", stream_addr);
  }

  auto fn = reinterpret_cast<void (*)(void*, void*)>(g_seq_patch_trampoline);
  if (fn != nullptr) {
    fn(stream, target);
  } else {
    LogWarn("seq: patch detour has no trampoline; original call skipped");
  }
}

// --- Detour 2: the generic stream read primitive (FUN_1405A8040) -------------
//
// HOT PATH. This detour runs for every stream read in the engine (millions
// during a chapter load), possibly on several loader threads at once. Matching
// never takes a lock, allocates, or calls VirtualQuery:
//   * the destination buffer was just filled by the original memcpy, so it is
//     committed and readable by definition — no validation needed;
//   * the rule table is a lock-free immutable snapshot (g_table);
//   * the ring is not touched here (the handler-entry detour covers the ring
//     ahead window on the rare, non-hot path);
//   * rewrite logging happens after GuardRun, outside the recoverable region
//     (and is rate-limited), so the log lock cannot be leaked by a fault.

namespace {

struct ReadBody {
  void* stream;
  void* dst;
  unsigned n;
  std::uint32_t pos_before;
  const RuleTable* table;
  std::size_t fixed_offset;
  std::size_t fixed_pattern;
};

void RunReadPatch(void* ctx) {
  auto* b = static_cast<ReadBody*>(ctx);
  auto* s = static_cast<std::uint8_t*>(b->stream);
  if (s == nullptr || b->dst == nullptr) return;

  // Direct loads: the engine calls this primitive only with its own stream
  // object, so the layout holds. GuardRun() above still catches a bad object.
  std::uint32_t total = 0;
  std::uint32_t pos = 0;
  std::memcpy(&total, s + 0x00, sizeof(total));
  std::memcpy(&pos, s + 0x28, sizeof(pos));

  // The window this call produced: [pos_before, pos) mapped onto dst.
  std::size_t copied = 0;
  if (b->pos_before < pos) {
    const std::uint32_t delta = pos - b->pos_before;
    copied = delta <= b->n ? delta : b->n;
  }
  if (copied == 0) return;
  auto* dst = static_cast<std::uint8_t*>(b->dst);

  // Offset rules first: they work for any read granularity (the parser reads
  // condition ids 4 bytes at a time).
  const std::size_t fixed =
      PatchLogicalWindow(b->table, dst, b->pos_before, copied, total);
  if (fixed > 0) b->fixed_offset += fixed;

  // Contiguous pattern rules: only when this single read could contain one.
  if (b->table->max_pattern_size != 0 && copied >= b->table->max_pattern_size) {
    const std::size_t n = PatchBuffer(b->table, dst, copied);
    if (n > 0) b->fixed_pattern += n;
  }
}

}  // namespace

void SeqReadDetourBody(void* stream, void* dst, unsigned n) {
  auto fn = reinterpret_cast<void (*)(void*, void*, unsigned)>(g_seq_read_trampoline);
  if (fn == nullptr) {
    LogWarn("seq: read detour has no trampoline; read dropped");
    return;
  }

  const RuleTablePtr table = LoadTable();
  // Fast path: no rules, nothing to do — just call the original. This is also
  // the path a session with no SEQUENCE mods pays (~3 ns).
  if (!table || table->empty()) {
    fn(stream, dst, n);
    return;
  }
  // Nothing can match when the read is too small for a pattern rule and no
  // offset rule names this stream. The size is a direct load, like the cursor
  // below.
  std::uint32_t total = 0;
  if (stream != nullptr && !table->streams.empty()) std::memcpy(&total, stream, sizeof(total));
  const bool pattern_possible = table->max_pattern_size != 0 && n >= table->max_pattern_size;
  if (!pattern_possible && table->FindStream(total) == nullptr) {
    fn(stream, dst, n);
    return;
  }

  // Cursor before the original runs. A direct load: the original dereferences
  // the same field on entry, so an invalid object faults here exactly as it
  // would there.
  std::uint32_t pos_before = 0;
  if (stream != nullptr) {
    std::memcpy(&pos_before, static_cast<std::uint8_t*>(stream) + 0x28, sizeof(pos_before));
  }

  // Original semantics (cursor advances; dst filled up to n bytes).
  fn(stream, dst, n);

  ReadBody body{stream, dst, n, pos_before, table.get(), 0, 0};
  GuardRun(&RunReadPatch, &body);
  const std::uintptr_t stream_addr = reinterpret_cast<std::uintptr_t>(stream);
  if (body.fixed_offset > 0) NoteApplied(body.fixed_offset, "read-dst-offset", stream_addr);
  if (body.fixed_pattern > 0) NoteApplied(body.fixed_pattern, "read-dst", stream_addr);
}

}  // namespace dbh

void** dbh::SeqPatchTrampolineSlot() { return &dbh::g_seq_patch_trampoline; }
void** dbh::SeqReadTrampolineSlot() { return &dbh::g_seq_read_trampoline; }
