#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Native audio post filter (DBH.Audio).
//
// The game posts every sound event through FUN_1406AECA0 (engine vtable +0xA8),
// whose second argument is the event's 32-bit FNV-1 hash. A DBHook entry thunk
// (thunks.S) calls `dbh_audio_on_post` and returns 0 before the original runs
// when the hash is blocked, which is exactly the verified inner +0x50 drop.
//
// The audio thread path is deliberately tiny: atomics, a binary search of a
// published blocklist, and a fixed-size lock-free ring. It never calls Lua,
// allocates, or takes a lock. The Lua bridge drains the ring from DBH._tick.
//
// All other functions here are called on the Lua thread (or during bootstrap)
// and may allocate.

namespace dbh {

// `audio_hook` / DBH_AUDIO_HOOK, default true. A kill switch for the entry
// thunk; the script filter remains independent.
bool AudioHookRequested();

// Set once the thunk is installed. IsAvailable() in Lua reflects this.
void AudioSetInstalled(bool installed);
bool AudioAvailable();

// The script-path filter, called from the CppCall detour only while
// AudioScriptFilterEnabled(). Reads the Lua arguments, so it must run on the
// Lua thread before the engine's handler sees them.
bool AudioFilterScriptCall(void* L, int nargs);
bool AudioScriptFilterEnabled();
void AudioNoteScriptDrop();
std::uint64_t AudioScriptDropCount();

std::uint64_t AudioPostCount();
std::uint64_t AudioNativeDropCount();

// FNV-1 (not FNV-1a) over the ASCII-lowercased name. "Music_Play_Hostage" ->
// 0x7F759221. Returns 0 for an empty name.
std::uint32_t AudioHashName(const char* name);
std::string AudioHashNameText(const char* name);

// Lua-facing configuration. `cmd` is one of:
//   set_script  "0"/"1"
//   set_native  "0"/"1"
//   set_policy  "custom" | "music-play" | "all-music"
//   set_muted   "0"/"1"  (true enables both filters + music-play policy)
//   add         name | 0xHASH
//   remove      name | 0xHASH
//   clear       ignored
// `owner` is the mod whose chunk or callback issued the call (empty when
// non-mod code calls it). Named owners are remembered; releasing the last one
// resets the whole configuration.
// Returns "ok ..." or "error ...".
std::string AudioConfigure(const char* cmd, const char* arg, const char* owner);

// Drop `name` from the audio owner set. When the last owner is released the
// filters, policy, mute flag and custom blocklist are reset to their startup
// baseline (all off). Called when a mod is unloaded or reloaded, so a mod can
// never leave the session muted after it is gone.
void AudioReleaseOwner(const char* name);

// Lines of `key=value` for DBH.Audio.GetStats().
std::string AudioStatsText();

// Tab-separated post lines (`hash<TAB>id<TAB>frame<TAB>blocked<TAB>name`) for
// GetRecentPosts() (newest first) and OnPost dispatch (oldest first, advances an
// internal cursor). Both read the ring on the Lua thread only.
std::string AudioRecentText(unsigned count);
std::string AudioDrainText(unsigned cap);

// Structured copy for the native provider ABI. Newest first, no allocation,
// safe from any thread (the ring is lock-free). Returns the number copied;
// `capacity` is capped at the ring size.
struct AudioPostView {
  std::uint32_t hash;
  std::uint32_t com_id;
  std::uint64_t frame;
  bool blocked;
  char name[64];
};
std::size_t AudioRecentPosts(AudioPostView* out, std::size_t capacity);

}  // namespace dbh

extern "C" {
// Entry point from dbh_audio_thunk. Returns true when the post must be dropped.
bool dbh_audio_on_post(std::uint32_t hash);
// Trampoline pointer filled by HookInstall; the thunk jumps through it.
extern void* g_audio_trampoline;
}
