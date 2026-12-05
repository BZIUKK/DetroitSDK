#include "audio.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "audio_events.h"
#include "config.h"
#include "cppcall_diag.h"
#include "hooks.h"
#include "log.h"
#include "lua_abi.h"
#include "music_events.h"
#include "process_util.h"

namespace dbh {
namespace {

// --- Event / policy data -----------------------------------------------------

constexpr std::uint32_t kFnvOffset = 0x811C9DC5u;
constexpr std::uint32_t kFnvPrime = 0x01000193u;

constexpr std::uint32_t Fnv1LowerConst(const char* name) {
  if (name == nullptr) return 0;
  std::uint32_t h = kFnvOffset;
  for (const char* p = name; *p != '\0'; ++p) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
    h = (h * kFnvPrime) ^ c;
  }
  return h;
}

static_assert(Fnv1LowerConst("Music_Play_Hostage") == 0x7F759221u,
              "FNV-1 audio hash changed");
static_assert(Fnv1LowerConst("music_play_hostage") == 0x7F759221u,
              "FNV-1 audio hash must lowercase");
static_assert(Fnv1LowerConst("Music_Set_State_None") == 0xDD2F9A3Au,
              "FNV-1 audio hash changed");
static_assert(Fnv1LowerConst("Play_DT_MENU_PGW_BACKGROUND_LP") == 0x9AB9D121u,
              "FNV-1 audio hash changed");

const AudioEventInfo* FindAudioEvent(std::uint32_t hash) {
  std::size_t lo = 0;
  std::size_t hi = kAudioEventCount;
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2;
    if (kAudioEvents[mid].hash < hash) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return (lo < kAudioEventCount && kAudioEvents[lo].hash == hash) ? &kAudioEvents[lo] : nullptr;
}

bool BinarySearchHashes(const std::uint32_t* values, std::size_t count, std::uint32_t hash) {
  std::size_t lo = 0;
  std::size_t hi = count;
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2;
    if (values[mid] < hash) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo < count && values[lo] == hash;
}

// --- Published custom blocklist ---------------------------------------------
//
// The audio thread reads hashes through a seqlock while the Lua thread rewrites
// the list. Names are only ever read on the Lua thread, so they are plain.

constexpr std::size_t kMaxBlockedEvents = 1024;
constexpr std::size_t kBlockedNameCap = 64;

struct BlockedEntry {
  std::uint32_t hash = 0;
  char name[kBlockedNameCap] = {0};
};

struct Blocklist {
  std::atomic<std::uint32_t> seq{0};
  std::atomic<std::uint32_t> count{0};
  std::atomic<std::uint32_t> hashes[kMaxBlockedEvents];
  char names[kMaxBlockedEvents][kBlockedNameCap];
};

Blocklist g_blocked;
std::mutex g_blocked_write;  // writer only (Lua thread, plus safety)
std::vector<BlockedEntry> g_custom;  // authoritative, sorted by hash
// Mods that have configured audio this session. The whole configuration is
// owned by the set: when the last owner is released (mod removed or reloaded)
// the filters, policy and blocklist return to the startup baseline.
std::vector<std::string> g_audio_owners;

std::atomic<bool> g_installed{false};
std::atomic<bool> g_native_filter{false};
// Script-path music filtering is a mod-only opt-in: by default DBHook leaves
// the engine's own CppCall("PostComSoundEvent") traffic alone. A mod enables it
// explicitly through DBH.Audio.SetScriptFilter(true). SetMusicMuted(true)
// prefers the native post hook and only falls back to this filter when the
// native hook is unavailable (see set_muted below).
std::atomic<bool> g_script_filter{false};
std::atomic<bool> g_muted{false};
std::atomic<int> g_policy{0};  // 0 custom, 1 music-play, 2 all-music

std::atomic<std::uint64_t> g_posts{0};
std::atomic<std::uint64_t> g_native_drops{0};
std::atomic<std::uint64_t> g_script_drops{0};
std::atomic<std::uint64_t> g_lookup_misses{0};
std::atomic<std::uint64_t> g_drain_lost{0};

// --- Lock-free post ring ----------------------------------------------------

constexpr std::uint32_t kRingSlots = 256;
constexpr std::uint32_t kRingMask = kRingSlots - 1;

struct RingSlot {
  std::atomic<std::uint32_t> seq{0};
  std::atomic<std::uint32_t> ticket{0};
  std::atomic<std::uint32_t> hash{0};
  std::atomic<std::uint32_t> frame{0};
  std::atomic<std::uint32_t> blocked{0};
};

RingSlot g_ring[kRingSlots];
std::atomic<std::uint32_t> g_ring_head{0};
std::atomic<std::uint32_t> g_drain_ticket{0};

struct RingRecord {
  std::uint32_t hash = 0;
  std::uint32_t frame = 0;
  bool blocked = false;
};

void RingPush(std::uint32_t hash, std::uint32_t frame, bool blocked) {
  const std::uint32_t ticket = g_ring_head.fetch_add(1, std::memory_order_relaxed);
  RingSlot& slot = g_ring[ticket & kRingMask];
  const std::uint32_t seq = slot.seq.load(std::memory_order_relaxed);
  slot.seq.store(seq + 1, std::memory_order_relaxed);  // odd: write in progress
  std::atomic_thread_fence(std::memory_order_release);
  slot.ticket.store(ticket, std::memory_order_relaxed);
  slot.hash.store(hash, std::memory_order_relaxed);
  slot.frame.store(frame, std::memory_order_relaxed);
  slot.blocked.store(blocked ? 1u : 0u, std::memory_order_relaxed);
  slot.seq.store(seq + 2, std::memory_order_release);
}

bool RingRead(std::uint32_t ticket, RingRecord* out) {
  const RingSlot& slot = g_ring[ticket & kRingMask];
  const std::uint32_t s1 = slot.seq.load(std::memory_order_acquire);
  if ((s1 & 1u) != 0 || s1 == 0) return false;
  if (slot.ticket.load(std::memory_order_relaxed) != ticket) return false;
  out->hash = slot.hash.load(std::memory_order_relaxed);
  out->frame = slot.frame.load(std::memory_order_relaxed);
  out->blocked = slot.blocked.load(std::memory_order_relaxed) != 0;
  const std::uint32_t s2 = slot.seq.load(std::memory_order_acquire);
  return s1 == s2;
}

// --- Hash / parsing helpers -------------------------------------------------

bool IsHex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool ParseHex32(const char* s, std::uint32_t* out) {
  if (s == nullptr || out == nullptr) return false;
  while (*s == ' ' || *s == '\t') ++s;
  if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
  if (*s == '\0') return false;
  std::size_t digits = 0;
  for (const char* p = s; *p != '\0'; ++p) {
    if (!IsHex(*p)) return false;
    ++digits;
    if (digits > 8) return false;
  }
  *out = static_cast<std::uint32_t>(std::strtoul(s, nullptr, 16));
  return true;
}

void CopyName(char* out, std::size_t cap, const char* name) {
  if (out == nullptr || cap == 0) return;
  out[0] = '\0';
  if (name == nullptr) return;
  std::size_t n = 0;
  for (const char* p = name; *p != '\0' && n + 1 < cap; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    out[n++] = (c >= 0x20 && c < 0x7f && c != '\t') ? static_cast<char>(c) : '?';
  }
  out[n] = '\0';
}

// Accepts an event name or an 8-digit hex hash (with or without 0x).
bool ParseEventValue(const char* s, std::uint32_t* hash, char* name, std::size_t name_cap) {
  if (s == nullptr || hash == nullptr) return false;
  while (*s == ' ' || *s == '\t') ++s;
  if (*s == '\0') return false;

  const char* p = s;
  if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
    if (ParseHex32(p, hash)) {
      if (name != nullptr && name_cap > 0) name[0] = '\0';
      return true;
    }
    return false;
  }
  // Bare 8 hex characters are a hash; anything else is a name (even if it
  // happens to be short and hex-looking).
  std::size_t len = 0;
  bool all_hex = true;
  for (const char* q = p; *q != '\0'; ++q, ++len) {
    if (!IsHex(*q)) all_hex = false;
  }
  if (len == 8 && all_hex) {
    if (ParseHex32(p, hash)) {
      if (name != nullptr && name_cap > 0) name[0] = '\0';
      return true;
    }
  }
  *hash = AudioHashName(p);
  if (*hash == 0) return false;
  if (name != nullptr) CopyName(name, name_cap, p);
  return true;
}

// --- Blocklist publication / reads ------------------------------------------

void PublishBlockedLocked() {
  const std::uint32_t s = g_blocked.seq.load(std::memory_order_relaxed);
  g_blocked.seq.store(s + 1, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);

  const std::uint32_t n = static_cast<std::uint32_t>(g_custom.size());
  for (std::uint32_t i = 0; i < n; ++i) {
    g_blocked.hashes[i].store(g_custom[i].hash, std::memory_order_relaxed);
    CopyName(g_blocked.names[i], kBlockedNameCap, g_custom[i].name);
  }
  // Use release to ensure hashes are visible before count is published.
  // The reader loads count with acquire to synchronize with this store.
  g_blocked.count.store(n, std::memory_order_release);

  g_blocked.seq.store(s + 2, std::memory_order_release);
}

// The owner set is touched only on the Lua thread (mod load, callbacks and
// reload), like the rest of the configuration surface.
void NoteAudioOwner(const char* owner) {
  if (owner == nullptr || *owner == '\0') return;
  for (const std::string& existing : g_audio_owners) {
    if (existing == owner) return;
  }
  g_audio_owners.emplace_back(owner);
}

bool BlocklistContains(std::uint32_t hash) {
  for (int attempt = 0; attempt < 4; ++attempt) {
    const std::uint32_t s1 = g_blocked.seq.load(std::memory_order_acquire);
    if ((s1 & 1u) != 0) continue;
    // Use acquire to synchronize with the release store in PublishBlockedLocked.
    const std::uint32_t count = g_blocked.count.load(std::memory_order_acquire);
    std::size_t lo = 0;
    std::size_t hi = count;
    while (lo < hi) {
      const std::size_t mid = lo + (hi - lo) / 2;
      if (g_blocked.hashes[mid].load(std::memory_order_relaxed) < hash) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    const bool found = lo < count &&
                       g_blocked.hashes[lo].load(std::memory_order_relaxed) == hash;
    const std::uint32_t s2 = g_blocked.seq.load(std::memory_order_acquire);
    if (s1 == s2) return found;
  }
  g_lookup_misses.fetch_add(1, std::memory_order_relaxed);
  return false;
}

bool BlocklistName(std::uint32_t hash, char* out, std::size_t cap) {
  if (out == nullptr || cap == 0) return false;
  out[0] = '\0';
  std::lock_guard<std::mutex> lock(g_blocked_write);
  const auto it = std::lower_bound(
      g_custom.begin(), g_custom.end(), hash,
      [](const BlockedEntry& e, std::uint32_t h) { return e.hash < h; });
  if (it == g_custom.end() || it->hash != hash || it->name[0] == '\0') return false;
  std::snprintf(out, cap, "%s", it->name);
  return true;
}

bool PolicyContains(std::uint32_t hash) {
  const int policy = g_policy.load(std::memory_order_relaxed);
  if (policy == 1) return BinarySearchHashes(kMusicPlayHashes, kMusicPlayHashCount, hash);
  if (policy == 2) return FindAudioEvent(hash) != nullptr;
  return false;
}

const char* PolicyName() {
  switch (g_policy.load(std::memory_order_relaxed)) {
    case 1: return "music-play";
    case 2: return "all-music";
    default: return "custom";
  }
}

// --- Formatting -------------------------------------------------------------

void AppendPostLine(std::string& out, const RingRecord& r) {
  const AudioEventInfo* info = FindAudioEvent(r.hash);
  std::uint32_t id = 0;
  char custom[kBlockedNameCap];
  const char* name = "";
  if (info != nullptr) {
    id = info->com_id;
    name = info->name;
  } else if (BlocklistName(r.hash, custom, sizeof(custom))) {
    name = custom;
  }
  char header[96];
  std::snprintf(header, sizeof(header), "%08X\t%u\t%u\t%u\t", r.hash, id, r.frame,
                r.blocked ? 1u : 0u);
  out += header;
  out += name;
  out += '\n';
}

std::uint32_t ClampCount(unsigned value, std::uint32_t def) {
  if (value == 0) return def;
  if (value > kRingSlots) return kRingSlots;
  return value;
}

}  // namespace

std::uint32_t AudioHashName(const char* name) {
  if (name == nullptr || *name == '\0') return 0;
  return Fnv1LowerConst(name);
}

std::string AudioHashNameText(const char* name) {
  const std::uint32_t hash = AudioHashName(name);
  if (hash == 0) return std::string();
  char buf[16];
  std::snprintf(buf, sizeof(buf), "0x%08X", hash);
  return std::string(buf);
}

bool AudioHookRequested() {
  return ConfigGetBool("audio_hook", "DBH_AUDIO_HOOK", true);
}

void AudioSetInstalled(bool installed) {
  // The script-path filter is mod-only; it starts off and is never read from
  // the startup config.
  const bool was = g_installed.exchange(installed, std::memory_order_release);
  if (was != installed) {
    if (installed) {
      LogInfo("audio: native post hook installed (%zu music-ish events, %zu music-play; "
              "custom list starts empty).",
              kAudioEventCount, kMusicPlayHashCount);
    } else {
      LogWarn("audio: native post hook not installed; DBH.Audio.IsAvailable() is false.");
    }
    LogInfo("audio: script music filter is mod-only (%s at startup).",
            AudioScriptFilterEnabled() ? "on" : "off");
  }
}

bool AudioAvailable() { return g_installed.load(std::memory_order_acquire); }

bool AudioScriptFilterEnabled() {
  return g_script_filter.load(std::memory_order_relaxed);
}

void AudioNoteScriptDrop() {
  g_script_drops.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t AudioScriptDropCount() {
  return g_script_drops.load(std::memory_order_relaxed);
}

std::uint64_t AudioPostCount() { return g_posts.load(std::memory_order_relaxed); }
std::uint64_t AudioNativeDropCount() {
  return g_native_drops.load(std::memory_order_relaxed);
}

std::string AudioConfigure(const char* cmd, const char* arg, const char* owner) {
  if (cmd == nullptr) return "error missing command";
  const std::string command(cmd);
  const char* value = (arg != nullptr) ? arg : "";

  if (command == "set_script" || command == "set_native") {
    const bool on = !(value[0] == '0' || value[0] == 'f' || value[0] == 'F' ||
                      value[0] == 'n' || value[0] == 'N' || value[0] == '\0');
    if (command == "set_script") {
      g_script_filter.store(on, std::memory_order_release);
      LogInfo("audio: script filter %s", on ? "on" : "off");
    } else {
      g_native_filter.store(on, std::memory_order_release);
      LogInfo("audio: native filter %s (policy=%s)", on ? "on" : "off", PolicyName());
    }
    {
      std::lock_guard<std::mutex> lock(g_blocked_write);
      NoteAudioOwner(owner);
    }
    return "ok";
  }

  if (command == "set_policy") {
    if (std::strcmp(value, "custom") == 0) {
      g_policy.store(0, std::memory_order_release);
    } else if (std::strcmp(value, "music-play") == 0) {
      g_policy.store(1, std::memory_order_release);
    } else if (std::strcmp(value, "all-music") == 0) {
      g_policy.store(2, std::memory_order_release);
    } else {
      return "error policy must be custom, music-play, or all-music";
    }
    {
      std::lock_guard<std::mutex> lock(g_blocked_write);
      NoteAudioOwner(owner);
    }
    LogInfo("audio: native policy = %s", PolicyName());
    return "ok";
  }

  if (command == "set_muted") {
    const bool muted = !(value[0] == '0' || value[0] == 'f' || value[0] == 'F' ||
                         value[0] == 'n' || value[0] == 'N' || value[0] == '\0');
    g_muted.store(muted, std::memory_order_release);
    if (muted) {
      // The native post hook sees both native score posts and the script
      // PostComSoundEvent path, so it is the complete mute on its own. Only fall
      // back to the script-path filter when the native hook is unavailable: that
      // filter runs on *every* CppCall (method string read + guard frame), which
      // is far too expensive for a default-on mod.
      const bool native = g_installed.load(std::memory_order_acquire);
      g_native_filter.store(true, std::memory_order_release);
      g_script_filter.store(!native, std::memory_order_release);
      g_policy.store(1, std::memory_order_release);
    } else {
      g_native_filter.store(false, std::memory_order_release);
      g_policy.store(0, std::memory_order_release);
      g_script_filter.store(false, std::memory_order_release);
    }
    {
      std::lock_guard<std::mutex> lock(g_blocked_write);
      NoteAudioOwner(owner);
    }
    LogInfo("audio: music muted=%s (native=%s script=%s policy=%s)", muted ? "1" : "0",
            g_native_filter.load() ? "on" : "off", g_script_filter.load() ? "on" : "off",
            PolicyName());
    return muted ? "ok 1" : "ok 0";
  }

  if (command == "add" || command == "remove") {
    std::uint32_t hash = 0;
    char name[kBlockedNameCap] = {0};
    if (!ParseEventValue(value, &hash, name, sizeof(name))) {
      return "error expected an event name or 8-digit hash";
    }
    char hex[16];
    std::snprintf(hex, sizeof(hex), "0x%08X", hash);

    std::lock_guard<std::mutex> lock(g_blocked_write);
    const auto it = std::lower_bound(
        g_custom.begin(), g_custom.end(), hash,
        [](const BlockedEntry& e, std::uint32_t h) { return e.hash < h; });
    if (command == "add") {
      if (it != g_custom.end() && it->hash == hash) {
        CopyName(it->name, kBlockedNameCap, name);
      } else {
        if (g_custom.size() >= kMaxBlockedEvents) {
          return "error blocklist is full (1024)";
        }
        BlockedEntry e;
        e.hash = hash;
        CopyName(e.name, kBlockedNameCap, name);
        g_custom.insert(it, e);
      }
      PublishBlockedLocked();
      NoteAudioOwner(owner);
      LogInfo("audio: block %s (%s); %zu entr%s", hex,
              (name[0] != '\0') ? name : "unnamed", g_custom.size(),
              g_custom.size() == 1 ? "y" : "ies");
      return std::string("ok ") + hex;
    }

    if (it == g_custom.end() || it->hash != hash) {
      return std::string("error not blocked: ") + hex;
    }
    g_custom.erase(it);
    PublishBlockedLocked();
    NoteAudioOwner(owner);
    LogInfo("audio: unblock %s; %zu entries remain", hex, g_custom.size());
    return std::string("ok ") + hex;
  }

  if (command == "clear") {
    std::lock_guard<std::mutex> lock(g_blocked_write);
    g_custom.clear();
    PublishBlockedLocked();
    NoteAudioOwner(owner);
    LogInfo("audio: custom blocklist cleared");
    return "ok";
  }

  return "error unknown command";
}

void AudioReleaseOwner(const char* name) {
  if (name == nullptr || *name == '\0') return;
  std::size_t remaining = 0;
  bool reset = false;
  {
    std::lock_guard<std::mutex> lock(g_blocked_write);
    const auto it = std::find(g_audio_owners.begin(), g_audio_owners.end(), name);
    if (it == g_audio_owners.end()) return;  // this mod never configured audio
    g_audio_owners.erase(it);
    remaining = g_audio_owners.size();
    if (remaining == 0) {
      g_custom.clear();
      PublishBlockedLocked();
      reset = true;
    }
  }
  if (!reset) {
    LogInfo("audio: released mod '%s'; %zu audio owner(s) remain.", name, remaining);
    return;
  }
  g_muted.store(false, std::memory_order_release);
  g_native_filter.store(false, std::memory_order_release);
  g_script_filter.store(false, std::memory_order_release);
  g_policy.store(0, std::memory_order_release);
  LogInfo("audio: released mod '%s'; no audio owners left, filters/policy/blocklist reset.", name);
}

std::string AudioStatsText() {
  std::string out;
  char buf[160];
  const std::uint32_t custom = g_blocked.count.load(std::memory_order_relaxed);
  const bool enabled = (HookMask() & kHookAudio) != 0;
  const auto add = [&](const char* key, const char* value) {
    out += key;
    out += '=';
    out += value;
    out += '\n';
  };
  add("available", AudioAvailable() ? "1" : "0");
  add("enabled", enabled ? "1" : "0");
  add("native_filter", g_native_filter.load() ? "1" : "0");
  add("script_filter", g_script_filter.load() ? "1" : "0");
  add("muted", g_muted.load() ? "1" : "0");
  add("policy", PolicyName());
  std::string owners;
  for (const std::string& o : g_audio_owners) {
    if (!owners.empty()) owners += ',';
    owners += o;
  }
  add("owner", owners.c_str());
  std::snprintf(buf, sizeof(buf), "%u", custom);
  add("custom_count", buf);
  std::snprintf(buf, sizeof(buf), "%llu",
                static_cast<unsigned long long>(g_posts.load(std::memory_order_relaxed)));
  add("posts", buf);
  std::snprintf(buf, sizeof(buf), "%llu",
                static_cast<unsigned long long>(g_native_drops.load(std::memory_order_relaxed)));
  add("native_drops", buf);
  std::snprintf(buf, sizeof(buf), "%llu",
                static_cast<unsigned long long>(g_script_drops.load(std::memory_order_relaxed)));
  add("script_drops", buf);
  std::snprintf(buf, sizeof(buf), "%llu",
                static_cast<unsigned long long>(g_lookup_misses.load(std::memory_order_relaxed)));
  add("lookup_misses", buf);
  std::snprintf(buf, sizeof(buf), "%llu",
                static_cast<unsigned long long>(g_drain_lost.load(std::memory_order_relaxed)));
  add("drain_lost", buf);

  const std::uint32_t head = g_ring_head.load(std::memory_order_acquire);
  RingRecord latest;
  if (head != 0 && RingRead(head - 1, &latest)) {
    std::snprintf(buf, sizeof(buf), "%08X", latest.hash);
    add("last_hash", buf);
    const AudioEventInfo* info = FindAudioEvent(latest.hash);
    char custom_name[kBlockedNameCap];
    const char* name = (info != nullptr) ? info->name : "";
    if (info == nullptr && BlocklistName(latest.hash, custom_name, sizeof(custom_name))) {
      name = custom_name;
    }
    add("last_name", name);
  } else {
    add("last_hash", "");
    add("last_name", "");
  }
  return out;
}

std::string AudioRecentText(unsigned count) {
  const std::uint32_t n = ClampCount(count, 16);
  const std::uint32_t head = g_ring_head.load(std::memory_order_acquire);
  std::string out;
  if (head == 0) return out;
  const std::uint32_t available = (head < kRingSlots) ? head : kRingSlots;
  const std::uint32_t take = (n < available) ? n : available;
  out.reserve(static_cast<std::size_t>(take) * 96);
  for (std::uint32_t i = 0; i < take; ++i) {
    RingRecord r;
    if (RingRead(head - 1 - i, &r)) AppendPostLine(out, r);
  }
  return out;
}

std::size_t AudioRecentPosts(AudioPostView* out, std::size_t capacity) {
  if (out == nullptr || capacity == 0) return 0;
  if (capacity > kRingSlots) capacity = kRingSlots;
  const std::uint32_t head = g_ring_head.load(std::memory_order_acquire);
  if (head == 0) return 0;
  const std::uint32_t available = (head < kRingSlots) ? head : kRingSlots;
  const std::size_t take = (capacity < available) ? capacity : available;
  std::size_t written = 0;
  for (std::size_t i = 0; i < take; ++i) {
    RingRecord r;
    if (!RingRead(head - 1 - static_cast<std::uint32_t>(i), &r)) continue;
    AudioPostView& view = out[written];
    view.hash = r.hash;
    view.com_id = 0;
    view.frame = r.frame;
    view.blocked = r.blocked;
    view.name[0] = '\0';
    const AudioEventInfo* info = FindAudioEvent(r.hash);
    if (info != nullptr) {
      view.com_id = info->com_id;
      CopyName(view.name, sizeof(view.name), info->name);
    } else {
      char custom[kBlockedNameCap];
      if (BlocklistName(r.hash, custom, sizeof(custom))) {
        CopyName(view.name, sizeof(view.name), custom);
      }
    }
    ++written;
  }
  return written;
}

std::string AudioDrainText(unsigned cap) {
  const std::uint32_t n = ClampCount(cap, 32);
  const std::uint32_t head = g_ring_head.load(std::memory_order_acquire);
  std::uint32_t cursor = g_drain_ticket.load(std::memory_order_relaxed);
  if (cursor == 0) {
    cursor = (head > kRingSlots) ? head - kRingSlots : 0;
  }
  if (head - cursor > kRingSlots) {
    const std::uint32_t lost = head - kRingSlots - cursor;
    g_drain_lost.fetch_add(lost, std::memory_order_relaxed);
    cursor = head - kRingSlots;
  }
  const std::uint32_t end = (head - cursor > n) ? cursor + n : head;
  std::string out;
  out.reserve(static_cast<std::size_t>(end - cursor) * 96);
  for (std::uint32_t ticket = cursor; ticket < end; ++ticket) {
    RingRecord r;
    if (RingRead(ticket, &r)) AppendPostLine(out, r);
  }
  g_drain_ticket.store(end, std::memory_order_release);
  return out;
}

namespace {

std::uint64_t g_music_drop_count = 0;
std::uint32_t g_music_drop_log = 0;



bool IsMusicEventId(std::uint32_t id) {
  std::size_t lo = 0;
  std::size_t hi = kMusicEventIdCount;
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2;
    if (kMusicEventIds[mid] < id) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo < kMusicEventIdCount && kMusicEventIds[lo] == id;
}

std::uint32_t g_post_obj_log = 0;

// Returns true when the call should be dropped.
bool FilterPostComSoundEvent(void* L, int nargs) {
  // The engine's Lua state is still initializing during the first few frames;
  // do not re-enter it there. The menu music play event happens later.
  if (HookFrameCount() < 120) return false;
  if (L == nullptr || nargs < 3) return false;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kBaseOffset, base) || base == 0) return false;
  char method[48];
  if (!ReadStringValue(base + lua::kTValueSize, method, sizeof(method) - 1)) return false;
  if (std::strcmp(method, "PostComSoundEvent") != 0) return false;

  const std::uintptr_t a3_slot = base + 2 * lua::kTValueSize;
  std::uint32_t tt3 = 0;
  ReadTag(a3_slot, tt3);
  if (tt3 != lua::kTUserData) return false;

  // Do not call back into the game's Lua VM here: re-entering lua_load/pcall
  // from the CppCall hook faults inside the engine. The event userdata points
  // at a ComSoundEvent; its id is a plain u32 at +0x08, and +0x04 carries the
  // COM_SOUND_EVENT type tag (0x3FF). Read that directly.
  std::uintptr_t ud = 0;
  if (!SafeReadPtr(a3_slot, ud) || ud == 0) return false;
  std::uintptr_t ev = 0;
  if (!SafeReadPtr(ud + 0x30, ev) || ev == 0) return false;
  std::uint32_t type = 0, id = 0, hash = 0;
  if (!SafeReadU32(ev + 0x04, type) || type != 0x03FFu) return false;
  if (!SafeReadU32(ev + 0x08, id) || id == 0) return false;
  SafeReadU32(ev + 0x00, hash);

  if (!IsMusicEventId(id)) {
    if (g_post_obj_log < 8) {
      ++g_post_obj_log;
      LogInfo("music filter: kept id=%u hash=%08x", id, hash);
    }
    return false;
  }
  ++g_music_drop_count;
  if (g_music_drop_log < 64 || (g_music_drop_count % 100) == 0) {
    ++g_music_drop_log;
    LogInfo("music filter: dropped id=%u hash=%08x (%llu total)", id, hash,
            static_cast<unsigned long long>(g_music_drop_count));
  }
  return true;
}

// Luna `CppCall(service, method, ...)`, the Lua->C++ service bridge. This runs
// for every script-initiated engine call, so it is the primary "is script
// traffic flowing, and where" probe. We count every invocation and sample the
// stack arguments (1 in 16) to build a census of what the scripts ask of the
// engine. Counted *before* the trampoline so an entry is always observed even
// if the call-through faults.

}  // namespace

// Detour-facing entry point. The CppCall detour only calls this while the
// script filter is enabled, so the string read it needs happens in one place.
bool AudioFilterScriptCall(void* L, int nargs) {
  return FilterPostComSoundEvent(L, nargs);
}

}  // namespace dbh

extern "C" {
void* g_audio_trampoline = nullptr;
}

extern "C" bool dbh_audio_on_post(std::uint32_t hash) {
  using namespace dbh;
  g_posts.fetch_add(1, std::memory_order_relaxed);
  // Use acquire to synchronize with release stores in AudioConfigure.
  // This ensures we see the latest filter state and blocklist.
  bool drop = false;
  if (g_native_filter.load(std::memory_order_acquire)) {
    drop = BlocklistContains(hash) || PolicyContains(hash);
  }
  if (drop) g_native_drops.fetch_add(1, std::memory_order_relaxed);
  RingPush(hash, static_cast<std::uint32_t>(HookFrameCount()), drop);
  return drop;
}
