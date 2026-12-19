#include "lua_bridge.h"
#include "perf.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "audio.h"
#include "config.h"
#include "game_state.h"
#include "guard.h"
#include "hooks.h"
#include "dbh_version.h"
#include "log.h"
#include "lua_abi.h"
#include "lua_internal.h"
#include "lua_sources.h"
#include "mod_message.h"
#include "process_util.h"
#include "provider.h"
#include "runtime.h"
#include "script_trace.h"
#include "seq_patch.h"

namespace dbh {
namespace {


bool g_bound = false;
// The frame dispatcher and the CppCall path both touch the tick state. In the
// normal case they are the same thread, but the fallback path exists for a
// dispatcher on another thread, so these are atomics rather than plain fields.
std::atomic<bool> g_bootstrapped{false};
// True only once Bootstrap() has actually injected the namespace. g_bootstrapped
// is set before Bootstrap() so a failed bootstrap is not retried every call, so
// it reports "attempted", not "injected": callers that care about the namespace
// (DBHook_LuaBridgeReady) must use this instead.
std::atomic<bool> g_namespace_ok{false};
// Owner tracking is only needed by DBH.Dev.OwnerOf/GetVariable/HasVariable/
// SetVariable. Without one of those calls the periodic owner snapshot would
// spend milliseconds in VirtualQuery for a table nobody reads.
std::atomic<bool> g_owner_requested{false};
std::atomic<bool> g_owner_active{false};
std::atomic<bool> g_owner_due{false};
std::atomic<std::uint64_t> g_last_tick_frame{0};
std::atomic<int> g_in_tick{0};

// Wall-clock length of the previous frame, in ms, measured at the top of
// Tick(). Mods read it as DBH.Perf.GetFrameTimeMs() so movement is never tied
// to an assumed 60 fps. Clamped to [1 ms, 250 ms]: the lower bound keeps a
// caller from seeing 0 on a fast frame, the upper bound stops a hitch (or a
// debugger break) from teleporting an object across the level.
std::atomic<float> g_frame_ms{1000.0f / 60.0f};
std::atomic<LONGLONG> g_last_tick_qpc{0};
// Baseline for DBH.Perf.GetTimeMs(): a monotonic millisecond clock a mod can use
// for "every 2 seconds" work (timers, throttled logging, poll intervals) without
// counting frames, which change meaning with the frame rate. lua_Number is a
// 4-byte float, so after ~4.6 hours of uptime the returned value advances in
// 2 ms steps - fine for pacing, not for measurement.
std::atomic<std::uint64_t> g_boot_ms{0};

// Non-zero once any mod has registered a frame or audio callback. Tick() skips
// the load+pcall entirely while this is zero, so a session with no mods (or
// mods that only use CppCall) pays nothing per frame. Monotonic: callbacks are
// dropped per mod on reload, but the counter only has to answer "has anyone
// ever subscribed", and over-reporting just means an empty Lua loop.
std::atomic<int> g_callback_interest{0};

// The per-frame dispatch chunk is compiled once at bootstrap and anchored in
// the DBH table under a lightuserdata key that mods cannot guess. Keeping the
// raw GC pointer lets Tick push the function straight back onto the stack,
// avoiding a lua_load parse/allocation at 60 Hz. The pending slot is published
// only after the Lua side has stored the anchor, so a failed bootstrap leaves
// g_tick_fn null and Tick falls back to compiling the tiny chunk.
std::atomic<void*> g_tick_fn{nullptr};
std::atomic<void*> g_pending_tick_fn{nullptr};

// Captured at bootstrap: the VM we injected into, and the thread that owns it.
std::atomic<void*> g_main_state{nullptr};
std::atomic<DWORD> g_lua_thread{0};
// Set to 1 the first time a frame tick runs on the Lua thread; until then the
// CppCall path keeps ticking (fallback cadence).
std::atomic<int> g_frame_tick_active{0};
// Wall-clock time of the last LuaBridgeOnFrame call. The CppCall fast path only
// trusts the frame dispatcher while this is recent, so disabling the frame hook
// (or a stalled dispatcher) falls back to the CppCall cadence instead of
// freezing every OnFrame/OnPost/OnEvent callback.
std::atomic<std::uint64_t> g_last_frame_tick_ms{0};
// Set by LuaBridgeShutdown. In-flight detours can still reach the bridge after
// RemoveHooks returns, so every entry point checks this before touching Lua.
std::atomic<bool> g_bridge_shutdown{false};
std::atomic<int> g_thread_warned{0};

// Tripwire for the single-thread CppCall assumption. The guard's breadcrumb
// (LastCall) uses a single-writer odd/even seqlock, and PublishMainAction uses
// one writer slot, so both rely on CppCall running on one thread. The census
// proves several lua_States call CppCall in a session but the frame dispatch and
// captured Lua thread have matched in every observed session, so the invariant
// is unenforced. Record the first thread seen; warn once if a second appears.
std::atomic<DWORD> g_cpp_thread{0};
std::atomic<int> g_cpp_thread_warned{0};

// --- Mod execution context --------------------------------------------------
//
// Mods run in their own environment (see kModEnvSrc) but on the same VM and
// thread as the engine. Two pieces of state connect a mod's engine calls back
// to the guard:
//
//   * g_mod_depth is non-zero while a mod's chunk or one of its callbacks is on
//     the stack. The CppCall detour asks LuaBridgeInModCode() before deciding
//     whether a fault inside the engine may be recovered: a fault from the
//     engine's own script traffic must keep propagating, a fault from mod code
//     becomes a Lua error instead.
//   * g_cpp_fault is set by LuaBridgeNoteCppFault() when such a fault was
//     recovered; the mod environment's `CppCall` wrapper reads it, clears it,
//     and raises. Only this thread touches either, so no lock is needed.
//
// g_mod_depth is atomic because it's written by the Lua thread (mod callbacks)
// and read by the game thread (CppCall detour via LuaBridgeInModCode()).
std::atomic<int> g_mod_depth{0};
std::atomic<int> g_cpp_fault{0};
std::atomic<std::uint64_t> g_mod_cpp_faults{0};


// --- DBH.Log(msg, ...) — C function exposed to Lua --------------------------

int LuaDbhLog(void* L) {
  const int n = LuaGetTop(L);
  char line[512];
  std::size_t used = 0;
  for (int i = 1; i <= n && used + 1 < sizeof(line); ++i) {
    if (i > 1 && used + 1 < sizeof(line)) line[used++] = ' ';
    std::size_t len = 0;
    const char* s = (g_tolstring != nullptr) ? g_tolstring(L, i, &len) : nullptr;
    if (s != nullptr) {
      const std::size_t c = (len > 320) ? 320 : len;
      for (std::size_t k = 0; k < c && used + 1 < sizeof(line); ++k) {
        const unsigned char ch = static_cast<unsigned char>(s[k]);
        line[used++] = (ch >= 0x20 && ch < 0x7f) ? static_cast<char>(ch) : '.';
      }
    } else {
      const char* t = "<value>";
      for (; *t != '\0' && used + 1 < sizeof(line); ++t) line[used++] = *t;
    }
  }
  line[used] = '\0';
  LogInfo("[lua] %s", line);
  return 0;
}

// Synchronous drain for crash breadcrumbs: a mod logs the line it is about to
// attempt, flushes, and only then issues the engine call. Normal logging stays
// async; this is only for the risky path.
int LuaDbhLogFlush(void* /*L*/) {
  LogFlush();
  return 0;
}

// DBH.version reads the same macro as the startup banner (dbh_version.h), so
// the log and the script-visible version cannot drift apart.
int LuaDbhVersion(void* L) {
  return LuaPushString(L, DBHOOK_VERSION_STRING) ? 1 : 0;
}

// DBH.Input.IsKeyDown's native half. The Lua key map turns names into Win32
// virtual-key numbers, which arrive here as a number (lua_tolstring formats it)
// or as a raw "0x41"/"65" string. GetAsyncKeyState only observes state; it does
// not hook, consume, or alter the engine's input.
int LuaInputKeyDown(void* L) {
  const char* s = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  if (s == nullptr) return LuaPushBool(L, false) ? 1 : 0;
  char* end = nullptr;
  const long vk = std::strtol(s, &end, 0);
  if (end == s || vk <= 0 || vk > 0xFF) return LuaPushBool(L, false) ? 1 : 0;
  const SHORT state = GetAsyncKeyState(static_cast<int>(vk));
  return LuaPushBool(L, (state & 0x8000) != 0) ? 1 : 0;
}

// --- DBH.Plugins.Send's native half: modmsg(sender, channel, text) ----------
// boot.lua has already checked that channel and text are strings and supplies
// the calling mod's name. Delivery is synchronous: the strings stay on this
// Lua stack for the whole call, and ModMessageSend copies them anyway. Returns
// true, or false plus a reason the mod can log.
int LuaModMessage(void* L) {
  if (g_tolstring == nullptr) {
    LuaPushBool(L, false);
    return LuaPushString(L, "bridge not ready") ? 2 : 1;
  }
  std::size_t sender_len = 0, channel_len = 0, text_len = 0;
  const char* sender = g_tolstring(L, 1, &sender_len);
  const char* channel = g_tolstring(L, 2, &channel_len);
  const char* text = g_tolstring(L, 3, &text_len);
  if (channel == nullptr) channel_len = 0;
  const ModMessageResult r = ModMessageSend(sender, sender_len, channel, channel_len, text,
                                            text_len, HookCurrentFrame());
  if (r == ModMessageResult::kDelivered) return LuaPushBool(L, true) ? 1 : 0;
  LuaPushBool(L, false);
  return LuaPushString(L, ModMessageResultText(r)) ? 2 : 1;
}

// --- DBH.Dev.Handle(hex) / DBH.Dev.OwnerFor(serviceHex, name) ---------------
// The engine's Lua holds its service and object references as *lightuserdata*,
// and the CppCall bridge expects exactly that, so a mod cannot pass a number or
// a string where a handle is wanted. These two C functions are how a mod turns
// the addresses DBHook observed into a handle the engine will accept:
//   * Handle()   - a service address (from the census / class map);
//   * OwnerFor() - the owner object the engine itself passed for that variable,
//                  never a value we made up.

int LuaDbhHandle(void* L) {
  const char* s = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const std::uintptr_t p = ParseHex(s);
  if (p == 0) return LuaPushNil(L) ? 1 : 0;
  return LuaPushLightUserdata(L, p) ? 1 : 0;
}

// Once per (service, variable, owner), record the exact pointer a mod was given.
// The read path hands the engine a raw pointer, so if a session ever faults
// inside CppCall again, the last handout line in the log says whether it was one
// of ours and which object it was.
constexpr int kMaxHandoutLogs = 64;
struct HandoutLog {
  std::uintptr_t service;
  std::uintptr_t owner;
  char name[80];
};
HandoutLog g_handout_logs[kMaxHandoutLogs];
int g_handout_log_count = 0;

void LogOwnerHandout(std::uintptr_t service, const char* name, std::uintptr_t owner) {
  if (name == nullptr) return;
  for (int i = 0; i < g_handout_log_count; ++i) {
    if (g_handout_logs[i].service == service && g_handout_logs[i].owner == owner &&
        std::strcmp(g_handout_logs[i].name, name) == 0) {
      return;
    }
  }
  if (g_handout_log_count >= kMaxHandoutLogs) return;
  HandoutLog& h = g_handout_logs[g_handout_log_count++];
  h.service = service;
  h.owner = owner;
  std::snprintf(h.name, sizeof(h.name), "%s", name);
  LogInfo("lua_bridge: owner handout svc=0x%llx name=\"%s\" owner=0x%llx",
          static_cast<unsigned long long>(service), name,
          static_cast<unsigned long long>(owner));
}

int LuaDbhOwnerFor(void* L) {
  g_owner_requested.store(true, std::memory_order_relaxed);
  const char* svc_s = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 2, nullptr) : nullptr;
  const std::uintptr_t svc = ParseHex(svc_s);
  std::uintptr_t owner = 0;
  // HookVarOwnerLookup refuses a binding the engine has not used recently or
  // whose object no longer looks alive, so a mod can never be handed a pointer
  // the engine would fault on (docs/history/phase3-journal.md S21).
  if (svc == 0 || name == nullptr || !HookVarOwnerLookup(svc, name, &owner) ||
      owner == 0) {
    return LuaPushNil(L) ? 1 : 0;
  }
  LogOwnerHandout(svc, name, owner);
  return LuaPushLightUserdata(L, owner) ? 1 : 0;
}

// --- Mod execution-context C functions --------------------------------------
// `DBH._enter_mod` / `DBH._leave_mod` bracket a mod callback so the CppCall
// detour can tell a mod-issued engine call from the engine's own script
// traffic. `DBH._cpp_clear` / `DBH._cpp_faulted` are how the mod environment's
// `CppCall` wrapper learns that the call it just made was recovered.

int LuaDbhEnterMod(void* L) {
  (void)L;
  g_mod_depth.fetch_add(1, std::memory_order_relaxed);
  return 0;
}

int LuaDbhLeaveMod(void* L) {
  (void)L;
  int depth = g_mod_depth.load(std::memory_order_relaxed);
  if (depth > 0) g_mod_depth.fetch_sub(1, std::memory_order_relaxed);
  return 0;
}

int LuaDbhCppClear(void* L) {
  (void)L;
  g_cpp_fault.store(0, std::memory_order_relaxed);
  return 0;
}

int LuaDbhCppFaulted(void* L) {
  const int f = g_cpp_fault.load(std::memory_order_relaxed);
  return LuaPushBool(L, f != 0) ? 1 : 0;
}

// --- DBH.Audio C closures ---------------------------------------------------
// All results are strings (newline/tab separated) or nil; the boot chunk parses
// them into Lua tables. No createtable/setfield API is required, and every
// closure runs on the Lua thread, never on the audio thread.

int LuaAudioStats(void* L) { return LuaPushString(L, AudioStatsText()) ? 1 : 0; }

int LuaAudioRecent(void* L) {
  const char* arg = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const unsigned n = (arg != nullptr) ? static_cast<unsigned>(std::strtoul(arg, nullptr, 10)) : 16;
  return LuaPushString(L, AudioRecentText(n)) ? 1 : 0;
}

int LuaAudioDrain(void* L) {
  const char* arg = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const unsigned n = (arg != nullptr) ? static_cast<unsigned>(std::strtoul(arg, nullptr, 10)) : 32;
  return LuaPushString(L, AudioDrainText(n)) ? 1 : 0;
}

int LuaAudioConfig(void* L) {
  const char* cmd = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const char* arg = (g_tolstring != nullptr && LuaGetTop(L) >= 2)
                        ? g_tolstring(L, 2, nullptr)
                        : nullptr;
  const char* owner = (g_tolstring != nullptr && LuaGetTop(L) >= 3)
                          ? g_tolstring(L, 3, nullptr)
                          : nullptr;
  return LuaPushString(L, AudioConfigure(cmd, arg, owner)) ? 1 : 0;
}

int LuaAudioHash(void* L) {
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  return LuaPushString(L, AudioHashNameText(name)) ? 1 : 0;
}

// --- DBH.Game C closures ----------------------------------------------------
// Like the audio surface: return newline/tab separated text and let the boot
// chunk parse it, because this Lua build has no createtable/setfield binding.

int LuaGameState(void* L) {
  char buf[768];
  const std::size_t n = GameStateSnapshot(buf, sizeof(buf));
  return LuaPushString(L, buf, n) ? 1 : 0;
}

int LuaGameDrain(void* L) {
  const char* arg = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const unsigned n =
      (arg != nullptr) ? static_cast<unsigned>(std::strtoul(arg, nullptr, 10)) : 32;
  char buf[8192];
  const std::size_t used = GameStateDrain(buf, sizeof(buf), n);
  if (used == 0) return LuaPushNil(L) ? 1 : 0;
  return LuaPushString(L, buf, used) ? 1 : 0;
}

// --- Provider request service ----------------------------------------------
// The boot chunk asks for one pending request and replies with the result. The
// actual CppCall runs in Lua on the game thread (inside DBH._tick), so a
// worker-thread consumer of DBH_Api.vars_request never touches the engine.
// Wire format: "id<TAB>scope<TAB>type<TAB>name<TAB>holder".

int LuaProviderNext(void* L) {
  PendingRequest req{};
  if (!ProviderNextRequest(&req)) return LuaPushNil(L) ? 1 : 0;
  char buf[288];
  std::snprintf(buf, sizeof(buf), "%u\t%u\t%u\t%s\t%s", req.id, req.scope, req.type,
                req.name, req.holder);
  return LuaPushString(L, buf) ? 1 : 0;
}

int LuaProviderReply(void* L) {
  const char* id_arg = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const char* status_arg = (g_tolstring != nullptr) ? g_tolstring(L, 2, nullptr) : nullptr;
  const char* text = (g_tolstring != nullptr) ? g_tolstring(L, 3, nullptr) : nullptr;
  if (id_arg == nullptr) return 0;
  const std::uint32_t id = static_cast<std::uint32_t>(std::strtoul(id_arg, nullptr, 10));
  const std::uint32_t status =
      (status_arg != nullptr)
          ? static_cast<std::uint32_t>(std::strtoul(status_arg, nullptr, 10))
          : static_cast<std::uint32_t>(DBH_VAR_STATUS_ERROR);
  if (id != 0) ProviderCompleteRequest(id, status, text);
  return 0;
}

// Receives the three live QDR.GameManager language indices from the boot chunk.
// The boot chunk does the pcall/getter work; this only validates and stores the
// snapshot. A failed getter is passed as -1/-1/-1, which marks the poll done but
// leaves the previous valid snapshot (if any) in place.
int LuaProviderLang(void* L) {
  if (LuaGetTop(L) < 3) return 0;
  int values[3] = {-1, -1, -1};
  for (int i = 0; i < 3; ++i) {
    const char* arg = (g_tolstring != nullptr) ? g_tolstring(L, i + 1, nullptr) : nullptr;
    if (arg != nullptr) values[i] = static_cast<int>(std::strtol(arg, nullptr, 10));
  }
  ProviderLanguageUpdate(values[0], values[1], values[2]);
  return 0;
}

// Called from the Lua registration helpers below (DBH.OnFrame / DBH.Audio.OnPost)
// so the C++ tick knows a callback exists. Returns nothing useful; the Lua side
// ignores the result.
int LuaDbhInterest(void* /*L*/) {
  g_callback_interest.fetch_add(1, std::memory_order_relaxed);
  return 0;
}

// Called by the owner-aware DBH.Dev Lua helpers before they read DBH._owners. It only
// raises a flag; the next frame publishes the table. This keeps a session that
// never asks for an owner completely free of the owner liveness pass.
int LuaDbhOwnerNeed(void* /*L*/) {
  g_owner_requested.store(true, std::memory_order_relaxed);
  return 0;
}



// DBH.Perf.GetFrameTimeMs()/GetFps() native halves. Both read the delta that
// Tick() measured for the frame currently being dispatched, so every mod sees
// the same value and nobody has to guess at 60 Hz.
int LuaPerfFrameTimeMs(void* L) {
  return LuaPushNumber(L, g_frame_ms.load(std::memory_order_relaxed)) ? 1 : 0;
}

int LuaPerfFps(void* L) {
  const float frame_ms = g_frame_ms.load(std::memory_order_relaxed);
  const float fps = (frame_ms > 0.0f) ? (1000.0f / frame_ms) : 0.0f;
  return LuaPushNumber(L, fps) ? 1 : 0;
}

// DBH.Perf.GetTimeMs() -> milliseconds since the bridge initialised. Monotonic,
// independent of the frame rate: a mod that wants to poll twice a second says
// so, instead of hoping 120 frames is two seconds.
int LuaPerfTimeMs(void* L) {
  const std::uint64_t now = GetTickCount64();
  const std::uint64_t boot_ms = g_boot_ms.load(std::memory_order_relaxed);
  const float ms =
      (boot_ms == 0 || now < boot_ms) ? 0.0f : static_cast<float>(now - boot_ms);
  return LuaPushNumber(L, ms) ? 1 : 0;
}





// DBH.Input.NumLock() -> true|false. Windows reports the numeric keypad as
// navigation keys while NumLock is on and Shift is held, which changes what a
// NUMPAD bind actually receives. The async state's low bit is the toggle, so it
// works from any thread; GetKeyState's copy is per-thread and lags.
int LuaInputNumLock(void* L) {
  const SHORT s = GetAsyncKeyState(VK_NUMLOCK);
  return LuaPushBool(L, (s & 1) != 0) ? 1 : 0;
}

// --- DBH.Sequence / DBH.Scripts native halves -------------------------------

// NarrowUtf8 is defined below (mod loading); the Scripts closure needs it here.
std::string NarrowUtf8(const std::wstring& w);

const char* LuaArgText(void* L, int idx) {
  return (g_tolstring != nullptr) ? g_tolstring(L, idx, nullptr) : nullptr;
}

// Parses a hex byte string, the same syntax `seq_subst` accepts (spaces and
// tabs allowed). Returns false for a malformed or oversized rule.
bool ParseHexArg(const char* text, std::vector<std::uint8_t>& out) {
  out.clear();
  if (text == nullptr) return false;
  int hi = -1;
  for (const char* p = text; *p != '\0'; ++p) {
    int v = -1;
    if (*p >= '0' && *p <= '9') v = *p - '0';
    else if (*p >= 'a' && *p <= 'f') v = *p - 'a' + 10;
    else if (*p >= 'A' && *p <= 'F') v = *p - 'A' + 10;
    else if (*p == ' ' || *p == '\t') continue;
    else return false;
    if (hi < 0) {
      hi = v;
    } else {
      out.push_back(static_cast<std::uint8_t>((hi << 4) | v));
      hi = -1;
      if (out.size() > kMaxSequenceRuleBytes) return false;
    }
  }
  return !out.empty() && hi < 0;
}

// Lua numbers are 4-byte floats, so sizes above 2^24 lose precision. Hex
// strings ("0x54C5") are the exact fallback; plain decimals work below 2^24.
bool LuaArgU32(void* L, int idx, std::uint32_t& out) {
  const char* text = LuaArgText(L, idx);
  if (text == nullptr) return false;
  const char* p = text;
  while (*p == ' ' || *p == '\t') ++p;
  if (*p == '-') return false;
  char* end = nullptr;
  const unsigned long long v = std::strtoull(p, &end, 0);
  if (end == p) return false;
  while (*end == ' ' || *end == '\t') ++end;
  if (*end != '\0' || v > 0xFFFFFFFFull) return false;
  out = static_cast<std::uint32_t>(v);
  return true;
}

// DBH.Sequence.Subst(fromHex, toHex) -> true|false.
int LuaSequenceSubst(void* L) {
  const char* owner = LuaArgText(L, 1);
  std::vector<std::uint8_t> from;
  std::vector<std::uint8_t> to;
  if (!ParseHexArg(LuaArgText(L, 2), from) || !ParseHexArg(LuaArgText(L, 3), to) ||
      from.size() != to.size()) {
    return LuaPushBool(L, false) ? 1 : 0;
  }
  return LuaPushBool(L, SequenceAddPattern(from.data(), to.data(), from.size(), owner)) ? 1 : 0;
}

// DBH.Sequence.Patch(size, offset, fromHex, toHex) -> true|false.
int LuaSequencePatch(void* L) {
  const char* owner = LuaArgText(L, 1);
  std::uint32_t size = 0;
  std::uint32_t offset = 0;
  std::vector<std::uint8_t> from;
  std::vector<std::uint8_t> to;
  if (!LuaArgU32(L, 2, size) || !LuaArgU32(L, 3, offset) ||
      !ParseHexArg(LuaArgText(L, 4), from) || !ParseHexArg(LuaArgText(L, 5), to) ||
      from.size() != to.size()) {
    return LuaPushBool(L, false) ? 1 : 0;
  }
  return LuaPushBool(L, SequenceAddOffset(size, offset, from.data(), to.data(), from.size(),
                                          owner))
             ? 1
             : 0;
}

// DBH.Sequence.Clear() -> true|false (releases the calling mod's rules).
int LuaSequenceClear(void* L) {
  const char* owner = LuaArgText(L, 1);
  if (owner == nullptr || owner[0] == '\0') return LuaPushBool(L, false) ? 1 : 0;
  SequenceReleaseOwner(owner);
  return LuaPushBool(L, true) ? 1 : 0;
}

int LuaSequenceRules(void* L) {
  return LuaPushNumber(L, static_cast<float>(SeqPatchRuleCount())) ? 1 : 0;
}

int LuaSequenceApplied(void* L) {
  return LuaPushNumber(L, static_cast<float>(SeqPatchAppliedCount())) ? 1 : 0;
}

// DBH.Scripts.Replace(match, path) -> true|false. The path is relative to
// <game>\mods; the native side receives its absolute form so the lazy loader
// does not depend on the process working directory.
int LuaScriptsReplace(void* L) {
  const char* owner = LuaArgText(L, 1);
  const char* match = LuaArgText(L, 2);
  const std::wstring& dir = ModsDirPath();
  std::wstring leaf;
  if (owner == nullptr || match == nullptr || match[0] == '\0' || dir.empty() ||
      !ModFileName(LuaArgText(L, 3), leaf)) {
    return LuaPushBool(L, false) ? 1 : 0;
  }
  const std::string path = NarrowUtf8(dir + leaf);
  return LuaPushBool(L, ScriptsAddReplace(owner, match, path.c_str())) ? 1 : 0;
}

// --- Bootstrap / tick -------------------------------------------------------

// Compile the frame-dispatch chunk once and return (anchor key, chunk) to the
// boot chunk. The boot chunk stores the function in DBH under the private
// lightuserdata key; LuaDbhTickCommit then publishes the raw pointer for Tick.
int LuaCacheTick(void* L) {
  const int top0 = LuaGetTop(L);
  if (!LuaPushLightUserdata(L, reinterpret_cast<std::uintptr_t>(&g_tick_fn))) return 0;
  static const char kSrc[] = "if DBH and DBH._tick then DBH._tick(...) end";
  if (LoadChunk(L, kSrc, sizeof(kSrc) - 1, "=dbh_tick_fn") != 0) {
    LuaSetTop(L, top0);
    return 0;
  }
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) {
    LuaSetTop(L, top0);
    return 0;
  }
  void* fn = nullptr;
  std::memcpy(&fn, reinterpret_cast<const void*>(top - lua::kTValueSize), sizeof(fn));
  if (fn == nullptr) {
    LuaSetTop(L, top0);
    return 0;
  }
  g_pending_tick_fn.store(fn, std::memory_order_release);
  return 2;  // anchor key, compiled chunk
}

// Called by the boot chunk after DBH[key] = chunk. Until this runs g_tick_fn
// stays null, so a partially failed bootstrap never exposes an unanchored GC
// pointer to Tick.
int LuaDbhTickCommit(void* /*L*/) {
  g_tick_fn.store(g_pending_tick_fn.load(std::memory_order_acquire),
                  std::memory_order_release);
  return 0;
}

// The native surface, generated from lua_api.inc. Name lookup is the supported
// path: the boot chunk asks for each binding by name, so a typo is a clear
// bootstrap error instead of a silently wrong function. Numeric indices remain
// for the tick-cache helpers (0/-1) and for old callers.
struct LuaApiEntry {
  const char* name;
  void* fn;
};

#define X(name, fn) {#name, reinterpret_cast<void*>(&fn)},
const LuaApiEntry kLuaApi[] = {
#include "lua_api.inc"
};
#undef X

constexpr int kLuaApiCount = static_cast<int>(sizeof(kLuaApi) / sizeof(kLuaApi[0]));
static_assert(kLuaApiCount == 60, "lua_api.inc must stay in sync with boot.lua");

int LuaDbhApi(void* L) {
  // A string argument selects by name. Check the TValue type first so a number
  // is never coerced to a string in place by lua_tolstring.
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  std::uint32_t tt = 0;
  const bool arg_is_string =
      SafeReadPtr(s + lua::kBaseOffset, base) && base != 0 &&
      SafeReadU32(base + lua::kTValueTypeOffset, tt) && tt == lua::kTString;
  if (arg_is_string && g_tolstring != nullptr) {
    const char* name = g_tolstring(L, 1, nullptr);
    if (name != nullptr) {
      for (const LuaApiEntry& entry : kLuaApi) {
        if (std::strcmp(entry.name, name) == 0) {
          g_pushcclosure(L, entry.fn, 0);
          return 1;
        }
      }
    }
    return 0;
  }

  float idxf = 0.0f;
  if (!LuaArgNum(L, 1, idxf)) return 0;
  const int idx = static_cast<int>(idxf);
  if (idx == 0) {
    g_pushcclosure(L, reinterpret_cast<void*>(&LuaCacheTick), 0);
    return 1;
  }
  if (idx == -1) {
    g_pushcclosure(L, reinterpret_cast<void*>(&LuaDbhTickCommit), 0);
    return 1;
  }
  if (idx < 1 || idx > kLuaApiCount) return 0;
  g_pushcclosure(L, kLuaApi[idx - 1].fn, 0);
  return 1;
}

// Defines the DBH namespace in Lua. The single pushed C function arrives as
// `...`; it hands out the rest one at a time (see LuaDbhApi).

bool Bootstrap(void* L) {
  const int top0 = LuaGetTop(L);
  const std::size_t sz = std::strlen(kBootSrc);
  if (LoadChunk(L, kBootSrc, sz, "=dbh_boot") != 0) {
    LogError("lua_bridge: bootstrap load failed: %s", TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  g_pushcclosure(L, reinterpret_cast<void*>(&LuaDbhApi), 0);
  if (g_pcall(L, 1, 0, 0) != 0) {
    LogError("lua_bridge: bootstrap call failed: %s", TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  LuaSetTop(L, top0);
  return true;
}

void Tick(void* L, std::uint64_t frame) {
  int expected_in_tick = 0;
  if (!g_in_tick.compare_exchange_strong(expected_in_tick, 1, std::memory_order_acquire)) {
    return;
  }
  if (g_bridge_shutdown.load(std::memory_order_relaxed)) {
    g_in_tick.store(0, std::memory_order_release);
    return;
  }
  // No mod ever registered OnFrame/OnPost: skip the chunk load and the call,
  // unless a native provider request is waiting to be serviced on this thread
  // or a language poll is due.
  if (g_callback_interest.load(std::memory_order_relaxed) == 0 &&
      !ProviderHasPendingRequests() && !ProviderLanguagePollDue()) {
    g_in_tick.store(0, std::memory_order_release);
    return;
  }
  // Measure the frame before running mods, so DBH.Perf.GetFrameTimeMs() inside
  // OnFrame describes the frame that just ended. QPC costs nanoseconds and this
  // is the single place that sees every frame.
  const LONGLONG now_qpc = PerfNow();
  const LONGLONG last_qpc = g_last_tick_qpc.load(std::memory_order_relaxed);
  if (last_qpc != 0) {
    const double dt_ms =
        static_cast<double>(now_qpc - last_qpc) * 1000.0 /
        static_cast<double>(PerfFreq());
    g_frame_ms.store(
        static_cast<float>(dt_ms < 1.0 ? 1.0 : (dt_ms > 250.0 ? 250.0 : dt_ms)),
        std::memory_order_relaxed);
  }
  g_last_tick_qpc.store(now_qpc, std::memory_order_relaxed);
  const int top0 = LuaGetTop(L);
  // The loop itself lives in DBH._tick (defined once in kBootSrc). The tiny
  // dispatch chunk is compiled once at bootstrap and anchored in DBH; Tick
  // pushes the cached function and the frame number directly, so the hot path
  // performs no parse and no bytecode allocation. The lua_load fallback covers
  // a failed cache (or a tick before the cache is published) without needing
  // lua_getglobal/pushvalue, which the version DB does not carry.
  void* tick_fn = g_tick_fn.load(std::memory_order_acquire);
  bool ran = false;
  if (tick_fn != nullptr && LuaHasStackRoom(L, 2) && LuaPushFunction(L, tick_fn) &&
      LuaPushNumber(L, static_cast<float>(frame))) {
    const int rc = g_pcall(L, 1, 0, 0);
    if (rc != 0) {
      LogError("lua_bridge: DBH._tick error: %s", TopError(L));
    }
    ran = true;
  }
  if (!ran) {
    LuaSetTop(L, top0);
    char src[64];
    std::snprintf(src, sizeof(src), "if DBH and DBH._tick then DBH._tick(%llu) end",
                  static_cast<unsigned long long>(frame));
    if (LoadChunk(L, src, std::strlen(src), "=dbh_tick") == 0) {
      const int rc = g_pcall(L, 0, 0, 0);
      if (rc != 0) {
        LogError("lua_bridge: DBH._tick error: %s", TopError(L));
      }
    }
  }
  LuaSetTop(L, top0);
  g_in_tick.store(0, std::memory_order_release);
}

// --- Variable-owner table ---------------------------------------------------
// Lua cannot be handed a table of pointers (returning one from a C function
// would need the createtable/setfield half of the API, which the version DB
// does not carry), so the bindings are published the same way the namespace
// itself is: as generated Lua source. DBH.Dev.GetOwners exposes a copy as plain
// data, and DBH.Dev.Handle/OwnerFor turn the addresses into real handles.

std::uint32_t g_published_owner_version = 0;
std::uint32_t g_published_owner_live = 0;
std::uint64_t g_last_owner_publish_frame = 0;
constexpr std::uint64_t kOwnerPublishIntervalFrames = 600;  // ~10 s at 60 fps

void AppendLuaSingleQuoted(std::string& out, const char* s) {
  for (const char* p = s; p != nullptr && *p != '\0'; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    // Keep control characters out of the generated source. Bytes >= 0x80 are
    // valid UTF-8 inside a Lua string literal; dropping them used to collide
    // distinct non-ASCII mod/variable names.
    if (c < 0x20 || c == 0x7f) continue;
    if (c == '\'' || c == '\\') out.push_back('\\');
    out.push_back(static_cast<char>(c));
  }
}

bool PublishOwnerTable(void* L, const HookVarOwnerView* views, std::uint32_t live,
                       std::uint32_t version) {
  if (!g_bound || L == nullptr) return false;

  std::string src;
  src.reserve(256 + static_cast<std::size_t>(live) * 96);
  src += "if DBH then DBH._owners = {\n";
  char buf[64];
  for (std::uint32_t i = 0; i < live; ++i) {
    const HookVarOwnerView& v = views[i];
    if (v.service == 0 || v.name[0] == '\0') continue;
    std::snprintf(buf, sizeof(buf), "['0x%llx']={['",
                  static_cast<unsigned long long>(v.service));
    src += buf;
    AppendLuaSingleQuoted(src, v.name);
    src += "']={owner='0x";
    std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(v.owner));
    src += buf;
    src += "',method='";
    AppendLuaSingleQuoted(src, v.method);
    src += "',hits=";
    std::snprintf(buf, sizeof(buf), "%u", v.hits);
    src += buf;
    src += "}},\n";
  }
  std::snprintf(buf, sizeof(buf), "} DBH._owners_version = %u end\n", version);
  src += buf;

  const int top0 = LuaGetTop(L);
  if (LoadChunk(L, src.data(), src.size(), "=dbh_owners") != 0) {
    LogWarn("lua_bridge: owner table load failed: %s", TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  if (g_pcall(L, 0, 0, 0) != 0) {
    LogWarn("lua_bridge: owner table call failed: %s", TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  LuaSetTop(L, top0);
  LogInfo("lua_bridge: variable-owner table published: %u binding(s) of %u recorded, "
          "version %u, ttl %llu frames, overflow %llu, refused %llu old / %llu dead",
          live, HookVarOwnerCount(), version,
          static_cast<unsigned long long>(HookVarOwnerTtlFrames()),
          static_cast<unsigned long long>(HookVarOwnerOverflow()),
          static_cast<unsigned long long>(HookVarOwnerStaleCount()),
          static_cast<unsigned long long>(HookVarOwnerDeadCount()));
  return true;
}

// --- Mod loading ------------------------------------------------------------
//
// A mod runs in its own environment (see kModEnvSrc): reads fall through to the
// real globals, writes stay local, and its `CppCall` turns a recovered engine
// fault into a real Lua error. The guard recovers a fault inside an engine call
// (see guard.cpp / hooks.cpp), but a fault raised in pure Lua - or one the guard
// declines - still takes the game with it. So each mod is stamped into
// mods\.dbh_state immediately before it runs; if the next launch finds a stamp
// that is not "ok", that mod killed the previous session and is skipped.
// Deleting mods\.dbh_state clears the quarantine.
const wchar_t kStateFile[] = L"\\.dbh_state";

std::string ReadStateFile(const std::wstring& path) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (f == nullptr) return std::string();
  // A folder mod's name can be a full-length UTF-16 path component; UTF-8 can
  // take up to four bytes per code unit, so 512 was not enough to read it back
  // intact (the quarantine comparison then failed on the truncated name).
  char buf[4096] = {0};
  const std::size_t got = std::fread(buf, 1, sizeof(buf) - 1, f);
  std::fclose(f);
  return std::string(buf, got);
}

// Convert a wide filename to UTF-8, which is what the state file stores and what
// the Lua loader sees. Narrowing with std::string(wbegin, wend) would use the
// active code page and make a non-ASCII name fail the quarantine comparison.
std::string NarrowUtf8(const std::wstring& w) {
  if (w.empty()) return std::string();
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                                    nullptr, 0, nullptr, nullptr);
  if (n <= 0) return std::string();
  std::string s(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                      &s[0], n, nullptr, nullptr);
  return s;
}

void WriteStateFile(const std::wstring& path, const char* text) {
  FILE* f = _wfopen(path.c_str(), L"wb");
  if (f == nullptr) return;
  std::fwrite(text, 1, std::strlen(text), f);
  std::fclose(f);  // flush: the stamp has to survive a hard crash
}

// The per-mod environment wrapper. The compiled mod chunk is passed as the sole
// argument (the helper is compiled first, so the chunk sits above it). It runs
// in _G, builds a bare environment whose metatable forwards reads to the real
// globals, installs the CppCall wrapper, and runs the chunk in that environment.
// Writes by the mod land in its own table, and `_G` is shadowed to point at that
// table, so the usual `_G.x = ...` escape does not reach another mod or the
// engine. (getfenv(0)/debug can still reach the real globals; this is a
// best-effort sandbox, not a security boundary.)

bool RunLuaSource(void* L, const char* src, std::size_t len, const char* chunkname) {
  const int top0 = LuaGetTop(L);
  if (LoadChunk(L, src, len, chunkname) != 0) {
    LogWarn("lua_bridge: '%s' load failed: %s", chunkname, TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  if (g_pcall(L, 0, 0, 0) != 0) {
    LogWarn("lua_bridge: '%s' run failed: %s", chunkname, TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  LuaSetTop(L, top0);
  return true;
}

// There is no lua_pushstring in the version DB, so the mod name is handed to
// Lua as generated source. DBH._loading names the mod whose chunk is running;
// DBH.OnFrame files its callbacks under it.
bool SetLoadingMod(void* L, const std::string& name) {
  std::string src = "DBH._loading = '";
  AppendLuaSingleQuoted(src, name.c_str());
  src += "'\n";
  return RunLuaSource(L, src.data(), src.size(), "=dbh_loading");
}

bool ClearLoadingMod(void* L) {
  const char* src = "DBH._loading = nil\n";
  return RunLuaSource(L, src, std::strlen(src), "=dbh_loading");
}

// Run and drop one mod's DBH.OnUnload callbacks. A mod that patches engine
// memory registers its undo here, so the loader can still run it after the
// mod's chunk - and every function it defined - has been replaced or removed.
// The callbacks run in mod context, so a CppCall fault is recovered as a Lua
// error and reported instead of taking the session down.
bool RunModUnload(void* L, const std::string& name) {
  std::string src = "local nm = '";
  AppendLuaSingleQuoted(src, name.c_str());
  src += "'\n";
  src += "local list = DBH and DBH._unload and DBH._unload[nm]\n";
  src += "if DBH and DBH._unload then DBH._unload[nm] = nil end\n";
  src += "if not list then return end\n";
  src += "for i = 1, #list do\n";
  src += "  local ok, e = pcall(list[i])\n";
  src += "  if (not ok) and DBH and DBH.Log then\n";
  src += "    DBH.Log('DBH.OnUnload[' .. nm .. '] callback ' .. i .. ' error: ' .. tostring(e))\n";
  src += "  end\n";
  src += "end\n";
  const int top0 = LuaGetTop(L);
  if (LoadChunk(L, src.data(), src.size(), "=dbh_unload_run") != 0) {
    LogWarn("lua_bridge: OnUnload for '%s' failed to load: %s", name.c_str(), TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  g_mod_depth.fetch_add(1, std::memory_order_relaxed);
  const int rc = g_pcall(L, 0, 0, 0);
  g_mod_depth.fetch_sub(1, std::memory_order_relaxed);
  if (rc != 0) {
    LogWarn("lua_bridge: OnUnload for '%s' failed: %s", name.c_str(), TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  LuaSetTop(L, top0);
  return true;
}

// Drop a mod's callbacks from DBH._mods (unload and reload both need this), and
// its report-once error flags with them - otherwise a callback that failed
// before a reload would stay silently suppressed for the rest of the session.
bool ClearModCallbacks(void* L, const std::string& name) {
  // Teardown first: an unload callback may still want to talk to the engine,
  // and running it after the audio release could re-own a device it just gave
  // back. DBH._loading names the mod so those calls are attributed correctly.
  SetLoadingMod(L, name);
  RunModUnload(L, name);
  ClearLoadingMod(L);
  // Side effects a mod applied are not callbacks: release any audio
  // configuration it owned so unloading cannot leave the session muted.
  AudioReleaseOwner(name.c_str());
  // Likewise drop its SEQUENCE rules and script replacements, so a reload does
  // not leave stale patches behind (and a removed mod stops patching).
  SequenceReleaseOwner(name.c_str());
  ScriptsReleaseOwner(name.c_str());
  const std::string key = name + "#";
  std::string src = "if DBH then\n";
  src += "if DBH._mods then DBH._mods['";
  AppendLuaSingleQuoted(src, name.c_str());
  src += "'] = nil end\n";
  src += "if DBH.Audio and DBH.Audio._subs then DBH.Audio._subs['";
  AppendLuaSingleQuoted(src, name.c_str());
  src += "'] = nil end\n";
  src += "if DBH.Game and DBH.Game._subs then DBH.Game._subs['";
  AppendLuaSingleQuoted(src, name.c_str());
  src += "'] = nil end\n";
  src += "if DBH._errs then local p = '";
  AppendLuaSingleQuoted(src, key.c_str());
  src += "'\n";
  src += "for k in pairs(DBH._errs) do\n";
  src += "  if type(k) == 'string' and k:sub(1, #p) == p then DBH._errs[k] = nil end\n";
  src += "end end end\n";
  return RunLuaSource(L, src.data(), src.size(), "=dbh_unload");
}

// Compile and run one mod file under its own environment. `name` is the mod
// identity (callbacks, ownership); `chunk_name` is the file's display name
// relative to mods\ ("Folder/init.lua"), used in the chunk name and the log.
// A folder mod calls this once per .lua file with the same `name`.
bool RunOneMod(void* L, const std::wstring& full, const std::string& name,
               const std::string& chunk_name) {
  FILE* f = _wfopen(full.c_str(), L"rb");
  if (f == nullptr) {
    LogWarn("lua_bridge: cannot open mod '%s'", chunk_name.c_str());
    return false;
  }
  if (std::fseek(f, 0, SEEK_END) != 0) {
    std::fclose(f);
    LogWarn("lua_bridge: cannot seek mod '%s'", chunk_name.c_str());
    return false;
  }
  const long sz = std::ftell(f);
  if (sz < 0 || std::fseek(f, 0, SEEK_SET) != 0) {
    std::fclose(f);
    LogWarn("lua_bridge: cannot read size of mod '%s'", chunk_name.c_str());
    return false;
  }
  if (sz == 0) {
    std::fclose(f);
    LogWarn("lua_bridge: mod '%s' is empty", chunk_name.c_str());
    return false;
  }
  // A mod is a Lua script, not a data blob. Cap the read so a malformed or
  // hostile file cannot make the loader allocate gigabytes; long is 32-bit on
  // Windows, so a larger file would also fail the ftell check above.
  constexpr long kMaxModBytes = 16L * 1024 * 1024;
  if (sz > kMaxModBytes) {
    std::fclose(f);
    LogWarn("lua_bridge: mod '%s' is too large (%ld bytes; max %ld)", chunk_name.c_str(), sz,
            kMaxModBytes);
    return false;
  }
  std::string buf(static_cast<std::size_t>(sz), '\0');
  const std::size_t got = std::fread(&buf[0], 1, static_cast<std::size_t>(sz), f);
  std::fclose(f);
  buf.resize(got);

  const bool set_loading = SetLoadingMod(L, name);  // restored by ClearLoadingMod below
  if (!set_loading) {
    LogWarn("lua_bridge: could not mark '%s' as the loading mod; its OnFrame callbacks "
            "will be grouped under '<anonymous>'.", name.c_str());
  }
  const int top0 = LuaGetTop(L);
  bool ok = true;
  // A mod's top-level chunk must not issue a CppCall: it runs inside DBH's own
  // dispatch (bootstrap or frame tick), and the engine's Lua call wedges the
  // thread there. DBH.Game.Vars checks this flag; direct `CppCall` in a
  // top-level chunk is still the mod author's risk.
  RunLuaSource(L, "DBH._booting = true\n", std::strlen("DBH._booting = true\n"),
               "=dbh_mod_boot");
  const std::size_t env_len = std::strlen(kModEnvSrc);
  if (LoadChunk(L, kModEnvSrc, env_len, "=dbh_mod_env") != 0) {
    LogError("lua_bridge: mod env wrapper failed to load: %s", TopError(L));
    ok = false;
  } else {
    const std::string chunk = "@" + chunk_name;
    if (LoadChunk(L, buf.data(), buf.size(), chunk.c_str()) != 0) {
      LogError("lua_bridge: mod '%s' load error: %s", chunk_name.c_str(), TopError(L));
      ok = false;
    } else {
      // Stack is [env-wrapper, chunk]; run the wrapper with the chunk as arg.
      // A mod's top-level code is mod code, so the CppCall detour may recover a
      // fault it triggers.
      g_mod_depth.fetch_add(1, std::memory_order_relaxed);
      const int rc = g_pcall(L, 1, 0, 0);
      g_mod_depth.fetch_sub(1, std::memory_order_relaxed);
      if (rc != 0) {
        LogError("lua_bridge: mod '%s' run error: %s", chunk_name.c_str(), TopError(L));
        ok = false;
      } else {
        LogInfo("lua_bridge: mod '%s' loaded (%zu bytes)", chunk_name.c_str(), buf.size());
      }
    }
  }
  LuaSetTop(L, top0);
  RunLuaSource(L, "DBH._booting = nil\n", std::strlen("DBH._booting = nil\n"),
               "=dbh_mod_boot");
  ClearLoadingMod(L);
  return ok;
}

// --- Mod set scan (initial load + hot reload) -------------------------------

struct LoadedMod {
  std::string name;
  std::uint64_t mtime;
  std::uint64_t size;
};
std::vector<LoadedMod> g_loaded_mods;
std::wstring g_mod_dir;
bool g_mod_dir_ready = false;
// Hot reload is wall-clock, not frame-based: at uncapped FPS a 120-frame poll
// enumerated the mods directory several times per second and hitched the game
// thread. `mod_poll_ms=0` disables polling entirely.
std::uint64_t g_last_mod_poll_ms = 0;

std::uint32_t ModPollMs() {
  static const std::uint32_t ms =
      static_cast<std::uint32_t>(ConfigGetInt("mod_poll_ms", "DBH_MOD_POLL_MS", 1500, 0, 60000));
  return ms;
}

// A mod named in .dbh_state stays skipped on every scan, not only the bootstrap
// one. Without this the first hot-reload poll would find no entry in
// g_loaded_mods for the skipped mod, treat it as new, and load the crashing file
// ~2 s into the session. The stamp records the file it applies to, so editing
// the mod clears the skip and tries it once more.
std::string g_quarantine_name;
std::uint64_t g_quarantine_mtime = 0;
std::uint64_t g_quarantine_size = 0;
bool g_quarantine_stamped = false;

bool QuarantineMatches(const std::string& name, std::uint64_t mtime, std::uint64_t size) {
  if (g_quarantine_name.empty() || name != g_quarantine_name) return false;
  if (!g_quarantine_stamped) {
    // First sighting since the state file was read: pin the file it refers to.
    g_quarantine_mtime = mtime;
    g_quarantine_size = size;
    g_quarantine_stamped = true;
    return true;
  }
  if (mtime != g_quarantine_mtime || size != g_quarantine_size) {
    LogInfo("lua_bridge: '%s' changed since it crashed; clearing the quarantine and retrying.",
            name.c_str());
    g_quarantine_name.clear();
    g_quarantine_stamped = false;
    return false;
  }
  return true;
}

bool ResolveModDir() {
  if (g_mod_dir_ready) return true;
  wchar_t path[MAX_PATH * 2];
  const DWORD n = GetModuleFileNameW(g_self, path, static_cast<DWORD>(std::size(path)));
  if (n == 0 || n >= std::size(path)) return false;
  std::wstring dir(path, n);
  const std::size_t slash = dir.find_last_of(L'\\');
  if (slash == std::wstring::npos) return false;
  dir.resize(slash);
  g_mod_dir = dir + L"\\mods";
  g_mod_dir_ready = true;
  return true;
}

// Kill switches. mods\disabled, DBH_NO_MODS, or no_mods=1 in DBHook.ini turns
// every mod off without touching the folder. Renaming a loose mod to *.lua.off,
// or adding a sibling <Folder>.off for a folder mod, disables just that one.
bool ModsDisabled() {
  const std::wstring disabled = g_mod_dir + L"\\disabled";
  if (GetFileAttributesW(disabled.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
  return ConfigGetBool("no_mods", "DBH_NO_MODS", false);
}

// --- mod enumeration --------------------------------------------------------
//
// A loose `mods\*.lua` file is one mod, identified by its file name (exactly as
// before). A folder directly under mods\ is one mod named after the folder;
// every .lua inside it runs in lexical order under that one identity. This
// lets a mod ship helpers and data next to its entry chunk without listing them
// as separate mods.

bool EndsWithLua(const std::wstring& name) {
  if (name.size() < 4) return false;
  return _wcsicmp(name.c_str() + (name.size() - 4), L".lua") == 0;
}

std::uint64_t FileTimeToU64(const FILETIME& ft) {
  ULARGE_INTEGER v;
  v.LowPart = ft.dwLowDateTime;
  v.HighPart = ft.dwHighDateTime;
  return v.QuadPart;
}

struct ModFile {
  std::wstring full;
  std::string chunk_name;  // relative to mods\, '/' separated
};

struct Found {
  std::string name;
  std::vector<ModFile> files;
  std::uint64_t mtime = 0;
  std::uint64_t size = 0;
  bool skip = false;
};

void CollectLuaFiles(const std::wstring& dir, const std::string& rel, int depth, Found& f) {
  if (depth > 3) return;
  WIN32_FIND_DATAW fd;
  const std::wstring pattern = dir + L"\\*";
  HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    std::wstring wname(fd.cFileName);
    if (wname == L"." || wname == L"..") continue;
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
      if (depth < 3) {
        const std::string name8 = NarrowUtf8(wname);
        if (name8.empty()) continue;
        CollectLuaFiles(dir + L"\\" + wname, rel.empty() ? name8 : rel + "/" + name8,
                        depth + 1, f);
      }
      continue;
    }
    if (!EndsWithLua(wname)) continue;
    ModFile mf;
    mf.full = dir + L"\\" + wname;
    const std::string file8 = NarrowUtf8(wname);
    if (file8.empty()) continue;
    mf.chunk_name = rel.empty() ? file8 : rel + "/" + file8;
    f.files.push_back(std::move(mf));
    const std::uint64_t mt = FileTimeToU64(fd.ftLastWriteTime);
    if (mt > f.mtime) f.mtime = mt;
    ULARGE_INTEGER sz;
    sz.LowPart = fd.nFileSizeLow;
    sz.HighPart = fd.nFileSizeHigh;
    f.size += sz.QuadPart;
  } while (FindNextFileW(h, &fd) != 0);
  FindClose(h);
}

void CollectModFolder(const std::wstring& dir, Found& f) {
  CollectLuaFiles(dir, "", 1, f);
  std::sort(f.files.begin(), f.files.end(),
            [](const ModFile& a, const ModFile& b) { return a.chunk_name < b.chunk_name; });
}

// `initial` is the bootstrap scan (quarantine stamp applies, nothing loaded
// yet); every later call is the hot-reload poll, which loads new or changed
// files, unloads removed ones, and leaves quiescent ones alone.
void ScanMods(void* L, bool initial) {
  if (!ResolveModDir()) {
    if (initial) {
      LogWarn("lua_bridge: could not resolve the DBHook directory; no mods loaded.");
    }
    return;
  }

  if (ModsDisabled()) {
    if (!g_loaded_mods.empty()) {
      for (const LoadedMod& m : g_loaded_mods) ClearModCallbacks(L, m.name);
      LogInfo("lua_bridge: mods disabled (mods\\disabled or no_mods); %zu unloaded.",
              g_loaded_mods.size());
      g_loaded_mods.clear();
    } else if (initial) {
      LogInfo("lua_bridge: mods disabled (mods\\disabled or no_mods); none loaded.");
    }
    return;
  }

  const std::wstring state_path = g_mod_dir + kStateFile;
  if (initial) {
    std::string stamp = ReadStateFile(state_path);
    while (!stamp.empty() &&
           (stamp.back() == '\r' || stamp.back() == '\n' || stamp.back() == ' ')) {
      stamp.pop_back();
    }
    // The file holds "ok" when nothing is quarantined; treat it as empty so
    // `g_quarantine_name` means "a mod is quarantined" everywhere it is read.
    g_quarantine_name = (stamp == "ok") ? std::string() : stamp;
    g_quarantine_stamped = false;
  }

  std::vector<Found> found;
  WIN32_FIND_DATAW fd;
  const std::wstring pattern = g_mod_dir + L"\\*";
  HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) {
    if (initial) {
      LogInfo("lua_bridge: no mods folder (%ls); none loaded.", g_mod_dir.c_str());
    }
  } else {
    do {
      std::wstring wname(fd.cFileName);
      if (wname == L"." || wname == L"..") continue;
      Found fo;
      if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        // A folder is one mod named after the folder. `disabled` and a
        // sibling `<name>.off` keep the existing one-mod kill switch.
        if (wname == L"disabled") continue;
        const std::wstring off = g_mod_dir + L"\\" + wname + L".off";
        if (GetFileAttributesW(off.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        fo.name = NarrowUtf8(wname);
        if (fo.name.empty()) continue;
        CollectModFolder(g_mod_dir + L"\\" + wname, fo);
        if (fo.files.empty()) continue;  // no .lua inside: not a mod
      } else {
        // Loose file: unchanged identity, the file name including ".lua".
        if (!EndsWithLua(wname)) continue;
        fo.name = NarrowUtf8(wname);
        if (fo.name.empty()) continue;
        ModFile mf;
        mf.full = g_mod_dir + L"\\" + wname;
        mf.chunk_name = fo.name;
        fo.files.push_back(std::move(mf));
        fo.mtime = FileTimeToU64(fd.ftLastWriteTime);
        ULARGE_INTEGER sz;
        sz.LowPart = fd.nFileSizeLow;
        sz.HighPart = fd.nFileSizeHigh;
        fo.size = sz.QuadPart;
      }
      fo.skip = QuarantineMatches(fo.name, fo.mtime, fo.size);
      found.push_back(std::move(fo));
    } while (FindNextFileW(h, &fd) != 0);
    FindClose(h);
  }
  // FindFirstFileW order is unspecified; sorting makes load order (and so the
  // order mods register rules/callbacks) deterministic across runs.
  std::sort(found.begin(), found.end(),
            [](const Found& a, const Found& b) { return a.name < b.name; });

  // A quarantined mod that no longer exists must not keep the stamp pinned:
  // otherwise it is rewritten on every successful load, and a later mod with
  // the same name would be skipped until its file changed.
  if (!g_quarantine_name.empty()) {
    bool present = false;
    for (const Found& fo : found) {
      if (fo.name == g_quarantine_name) {
        present = true;
        break;
      }
    }
    if (!present) {
      LogInfo("lua_bridge: quarantined mod '%s' is gone; clearing the stamp.",
              g_quarantine_name.c_str());
      g_quarantine_name.clear();
      g_quarantine_mtime = 0;
      g_quarantine_size = 0;
      g_quarantine_stamped = false;
      WriteStateFile(state_path, "ok");
    }
  }

  int loaded = 0;
  int reloaded = 0;
  int unloaded = 0;
  int skipped = 0;
  std::vector<LoadedMod> now;
  bool wrote_ok = false;
  for (const Found& fo : found) {
    if (fo.skip) {
      // Only announce on the bootstrap scan: the poll runs every ~2 s and the
      // answer does not change until the file or the state file does.
      if (initial) {
        LogWarn("lua_bridge: skipping '%s': it crashed the previous session "
                "(delete mods\\.dbh_state to retry)",
                fo.name.c_str());
      }
      ++skipped;
      continue;
    }
    const LoadedMod* prev = nullptr;
    // Linear search: the mod folder holds tens of files at most, and this runs
    // once per poll interval rather than per frame.
    for (const LoadedMod& m : g_loaded_mods) {
      if (m.name == fo.name) {
        prev = &m;
        break;
      }
    }
    if (prev != nullptr && prev->mtime == fo.mtime && prev->size == fo.size) {
      now.push_back(*prev);  // unchanged
      continue;
    }
    const bool was_loaded = (prev != nullptr);
    if (was_loaded) ClearModCallbacks(L, fo.name);  // drop the old version first
    // Stamp before running, so a hard crash still quarantines this mod.
    WriteStateFile(state_path, fo.name.c_str());
    bool ok = true;
    for (const ModFile& mf : fo.files) {
      // Run every file even if one failed: a folder mod may have independent
      // entry points, and the failing file already logged its error.
      if (!RunOneMod(L, mf.full, fo.name, mf.chunk_name)) ok = false;
    }
    WriteStateFile(state_path, "ok");
    wrote_ok = true;
    // Remember the file either way: a mod that fails to load is not retried on
    // every poll, but a later change still reloads it.
    now.push_back(LoadedMod{fo.name, fo.mtime, fo.size});
    if (ok) {
      if (was_loaded) {
        ++reloaded;
        LogInfo("lua_bridge: mod '%s' reloaded.", fo.name.c_str());
      } else {
        ++loaded;
      }
    }
  }

  // "ok" proves that a mod ran to completion (a crash never reaches it), but it
  // also erases an earlier mod's crash stamp when any mod loads after a
  // quarantined file. Put the still-active quarantine back so it survives into
  // the next launch.
  if (wrote_ok && !g_quarantine_name.empty()) {
    WriteStateFile(state_path, g_quarantine_name.c_str());
  }

  for (const LoadedMod& m : g_loaded_mods) {
    bool still = false;
    for (const LoadedMod& n : now) {
      if (n.name == m.name) {
        still = true;
        break;
      }
    }
    if (!still) {
      ClearModCallbacks(L, m.name);
      ++unloaded;
    }
  }
  g_loaded_mods.swap(now);

  if (initial) {
    LogInfo("lua_bridge: scanned mods folder: %d loaded, %d quarantined.", loaded, skipped);
  } else if (unloaded > 0) {
    LogInfo("lua_bridge: mods reload: %d added, %d changed, %d removed.", loaded, reloaded,
            unloaded);
  } else if (loaded > 0 || reloaded > 0) {
    LogInfo("lua_bridge: mods reload: %d added, %d changed.", loaded, reloaded);
  }
}

void LoadMods(void* L) {
  ScanMods(L, true);
  g_last_mod_poll_ms = GetTickCount64();
}

void PollMods(void* L) { ScanMods(L, false); }

// A mod's engine call faulted and the guard recovered it. Arm the flag the mod
// environment's CppCall wrapper reads. The guard has already logged the fault;
// this line is bounded so a mod that faults every frame cannot flood the log.
constexpr std::uint64_t kMaxModFaultLogs = 16;
void LuaBridgeNoteCppFault() {
  g_cpp_fault.store(1, std::memory_order_release);
  const std::uint64_t faults =
      g_mod_cpp_faults.fetch_add(1, std::memory_order_relaxed) + 1;
  if (faults <= kMaxModFaultLogs) {
    LogError("lua_bridge: mod-issued CppCall faulted inside the engine and was "
             "recovered to a Lua error (%llu so far)",
             static_cast<unsigned long long>(faults));
  }
}

}  // namespace

void LuaBridgeInit(const Runtime& rt, HMODULE self) {
  g_self = self;
  g_boot_ms.store(GetTickCount64(), std::memory_order_relaxed);
  g_bridge_shutdown.store(false, std::memory_order_relaxed);
  g_bootstrapped.store(false, std::memory_order_relaxed);
  g_main_state.store(nullptr, std::memory_order_relaxed);
  g_lua_thread.store(0, std::memory_order_relaxed);
  g_frame_tick_active.store(0, std::memory_order_relaxed);
  g_last_frame_tick_ms.store(0, std::memory_order_relaxed);
  g_thread_warned.store(0, std::memory_order_relaxed);
  g_tolstring = reinterpret_cast<LuaTolStringFn>(rt.lua_tolstring);
  g_pushcclosure = reinterpret_cast<LuaPushCClosureFn>(rt.lua_pushcclosure);
  g_load = reinterpret_cast<LuaLoadFn>(rt.lua_load);
  g_pcall = reinterpret_cast<LuaPCallFn>(rt.lua_pcall);
  g_pushlstring = reinterpret_cast<LuaPushLStringFn>(rt.lua_pushlstring);
  g_bound = (g_tolstring != nullptr) && (g_pushcclosure != nullptr) &&
            (g_load != nullptr) && (g_pcall != nullptr);
  if (g_pushlstring == nullptr) {
    LogWarn("lua_bridge: lua_pushlstring unresolved; DBH.Audio text results will be nil.");
  }
  if (!g_bound) {
    LogWarn("lua_bridge: Lua C API incomplete; the DBH namespace will not be injected.");
  }
}

// Republish the variable-owner bindings once the game has made some variable
// calls, and again whenever the set changes. "Changes" includes bindings going
// *away*: an owner the engine has stopped using ages out of the table, and the
// published copy has to lose it too, or a mod would still be holding a handle
// the engine-side lookup now refuses. Cheap enough to check every frame and
// rebuild at most every ~10 s.
void PublishOwnersIfDue(void* L, std::uint64_t frame) {
  if (L == nullptr) return;
  if (g_owner_requested.exchange(false, std::memory_order_relaxed)) {
    g_owner_active.store(true, std::memory_order_relaxed);
    g_owner_due.store(true, std::memory_order_relaxed);
  }
  if (!g_owner_active.load(std::memory_order_relaxed) ||
      (!g_owner_due.load(std::memory_order_relaxed) &&
       frame < g_last_owner_publish_frame + kOwnerPublishIntervalFrames)) {
    return;
  }
  g_owner_due.store(false, std::memory_order_relaxed);
  g_last_owner_publish_frame = frame;
  // One snapshot; liveness is deferred to HookVarOwnerLookup, where a mod
  // actually receives a pointer. HookVarOwnerAt used to lock and classify
  // every binding a second time while building the table, and the live-count
  // check classified everything before that: with a full table that was
  // hundreds of guard frames and VirtualQuery calls on the game thread every
  // 10 s.
  HookVarOwnerView views[96];
  std::uint32_t version = 0;
  const LONGLONG owner_t0 = PerfNow();
  const std::uint32_t live = HookVarOwnerCollect(views, 96, &version);
  if ((version != g_published_owner_version || live != g_published_owner_live) &&
      PublishOwnerTable(L, views, live, version)) {
    g_published_owner_version = version;
    g_published_owner_live = live;
  }
  const std::uint64_t owner_us = PerfUs(owner_t0, PerfNow());
  HookPerfNoteOwner(owner_us);
  if (owner_us > 2000) {
    LogWarn("perf: owner publish took %llu us (%u live)",
            static_cast<unsigned long long>(owner_us), live);
  }
}

void LuaBridgeOnCppCall(void* L) {
  if (L == nullptr || !g_bound) return;
  if (g_bridge_shutdown.load(std::memory_order_relaxed)) return;
  // Steady state: the frame dispatcher drives the tick, so there is nothing to
  // do here. This is the common case (thousands of CppCalls per second). Only
  // trust it while the dispatcher is recent; disabling kHookFrameDispatcher via
  // DBHook_SetHookMask must not freeze every mod callback.
  const std::uint64_t last_frame_ms =
      g_last_frame_tick_ms.load(std::memory_order_relaxed);
  const bool frame_tick_recent =
      g_frame_tick_active.load(std::memory_order_relaxed) != 0 &&
      last_frame_ms != 0 && (GetTickCount64() - last_frame_ms) < 250;
  if (g_bootstrapped.load(std::memory_order_relaxed) && frame_tick_recent) {
    return;
  }

  // Tripwire: see g_cpp_thread. Store the first thread; warn once on a second.
  // No behaviour change - if this never fires the invariant holds; if it does,
  // GuardNoteCall's writer and PublishMainAction need per-thread hardening.
  const DWORD cpp_tid = GetCurrentThreadId();
  DWORD expected_thread = 0;
  if (!g_cpp_thread.compare_exchange_strong(expected_thread, cpp_tid,
                                            std::memory_order_relaxed)) {
    if (expected_thread != cpp_tid &&
        g_cpp_thread_warned.exchange(1, std::memory_order_relaxed) == 0) {
      LogWarn("lua_bridge: CppCall seen on a second thread %lu (first %lu); the guard "
              "breadcrumb seqlock assumes a single writer",
              static_cast<unsigned long>(cpp_tid),
              static_cast<unsigned long>(expected_thread));
    }
  }

  if (!g_bootstrapped.load(std::memory_order_relaxed)) {
    g_bootstrapped.store(true, std::memory_order_relaxed);  // set first so a failure does not retry every call
    if (Bootstrap(L)) {
      g_namespace_ok.store(true, std::memory_order_relaxed);
      g_main_state.store(L, std::memory_order_relaxed);
      g_lua_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
      LogInfo("lua_bridge: DBH namespace injected (lua_State=0x%llx, thread=%lu)",
              static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(L)),
              static_cast<unsigned long>(g_lua_thread.load(std::memory_order_relaxed)));
      LoadMods(L);
      const char* boot_done = "DBH._booting = nil\n";
      RunLuaSource(L, boot_done, std::strlen(boot_done), "=dbh_boot_done");
      g_last_tick_frame.store(HookFrameCount(), std::memory_order_relaxed);
    }
    return;
  }

  // Fallback: keep ticking from the CppCall cadence until the frame dispatcher
  // proves it can tick on the Lua thread (see LuaBridgeOnFrame). Bootstrap may
  // have partially succeeded (defined DBH.OnFrame but failed later), leaving
  // g_callback_interest non-zero while g_main_state is still null; Tick would
  // then dereference a null Lua state, so require both.
  if (!frame_tick_recent &&
      g_main_state.load(std::memory_order_relaxed) != nullptr) {
    const std::uint64_t frame = HookFrameCount();
    if (frame != g_last_tick_frame.load(std::memory_order_relaxed)) {
      g_last_tick_frame.store(frame, std::memory_order_relaxed);
      Tick(L, frame);
      // Hot reload must still run when the frame dispatcher lives on another
      // thread: this CppCall-cadence tick is then the only Lua-thread source.
      const std::uint32_t poll_ms = ModPollMs();
      if (poll_ms != 0) {
        const std::uint64_t now = GetTickCount64();
        if (now >= g_last_mod_poll_ms + poll_ms) {
          g_last_mod_poll_ms = now;
          PollMods(L);
        }
      }
      PublishOwnersIfDue(L, frame);
    }
  }
}

void LuaBridgeOnFrame(std::uint64_t frame) {
  if (!g_bootstrapped.load(std::memory_order_relaxed) ||
      g_main_state.load(std::memory_order_relaxed) == nullptr || !g_bound) {
    return;
  }
  if (g_bridge_shutdown.load(std::memory_order_relaxed)) return;

  const DWORD lua_thread = g_lua_thread.load(std::memory_order_relaxed);
  if (lua_thread != 0 && GetCurrentThreadId() != lua_thread) {
    if (g_thread_warned.exchange(1, std::memory_order_relaxed) == 0) {
      LogWarn("lua_bridge: frame dispatcher is on thread %lu but the Lua state lives "
              "on %lu; keeping the CppCall-cadence tick.",
              static_cast<unsigned long>(GetCurrentThreadId()),
              static_cast<unsigned long>(lua_thread));
    }
    return;
  }

  // The frame source is alive (even if the engine frame number has not moved
  // yet). The CppCall fast path uses this to decide whether it can trust it.
  g_last_frame_tick_ms.store(GetTickCount64(), std::memory_order_relaxed);

  int expected_tick = 0;
  if (g_frame_tick_active.compare_exchange_strong(expected_tick, 1,
                                                   std::memory_order_relaxed)) {
    LogInfo("lua_bridge: frame-event source online (thread %lu).",
            static_cast<unsigned long>(GetCurrentThreadId()));
  }

  if (frame == g_last_tick_frame.load(std::memory_order_relaxed)) return;
  g_last_tick_frame.store(frame, std::memory_order_relaxed);
  Tick(g_main_state.load(std::memory_order_relaxed), frame);

  PublishOwnersIfDue(g_main_state.load(std::memory_order_relaxed), frame);

  // Hot reload: wall-clock poll (default 1.5 s), independent of frame rate.
  const std::uint32_t poll_ms = ModPollMs();
  if (poll_ms != 0) {
    const std::uint64_t now = GetTickCount64();
    if (now >= g_last_mod_poll_ms + poll_ms) {
      g_last_mod_poll_ms = now;
      const LONGLONG poll_t0 = PerfNow();
      PollMods(g_main_state.load(std::memory_order_relaxed));
      const std::uint64_t poll_us = PerfUs(poll_t0, PerfNow());
      HookPerfNotePoll(poll_us);
      if (poll_us > 2000) {
        LogWarn("perf: mod poll took %llu us", static_cast<unsigned long long>(poll_us));
      }
    }
  }
}

bool LuaBridgeInModCode() { return g_mod_depth.load(std::memory_order_relaxed) > 0; }

bool LuaBridgeOwnerTrackingRequested() {
  return g_owner_active.load(std::memory_order_relaxed) ||
         g_owner_requested.load(std::memory_order_relaxed);
}

int LuaBridgeRecoveredCppCall(void* L) {
  LuaBridgeNoteCppFault();
  if (L == nullptr) return 0;
  LuaSetTop(L, 0);
  return LuaPushNil(L) ? 1 : 0;
}

bool LuaBridgeReady() { return g_namespace_ok.load(std::memory_order_relaxed); }

void LuaBridgeOnFrameSourceDisabled() {
  // Called by SetHookMask when the frame dispatcher hook is turned off. The
  // CppCall fast path must stop trusting a source that will no longer run.
  g_frame_tick_active.store(0, std::memory_order_relaxed);
  g_last_frame_tick_ms.store(0, std::memory_order_relaxed);
}

void LuaBridgeShutdown() {
  // No VM calls here: the game's Lua thread is still running and the VM is not
  // ours to touch from the shutdown thread. Stop reporting ready and clear the
  // state in-flight detours could still reach; the hooks are disabled by the
  // time this runs, but an already-entered detour can still call back in.
  g_bridge_shutdown.store(true, std::memory_order_release);
  g_tick_fn.store(nullptr, std::memory_order_release);
  g_pending_tick_fn.store(nullptr, std::memory_order_release);
  g_main_state.store(nullptr, std::memory_order_relaxed);
  g_bootstrapped.store(false, std::memory_order_relaxed);
  g_frame_tick_active.store(0, std::memory_order_relaxed);
  g_last_frame_tick_ms.store(0, std::memory_order_relaxed);
  g_callback_interest.store(0, std::memory_order_relaxed);
  g_owner_requested.store(false, std::memory_order_relaxed);
  g_owner_active.store(false, std::memory_order_relaxed);
  g_owner_due.store(false, std::memory_order_relaxed);
  g_last_tick_frame.store(0, std::memory_order_relaxed);
  g_lua_thread.store(0, std::memory_order_relaxed);
  g_thread_warned.store(0, std::memory_order_relaxed);
  g_namespace_ok.store(false, std::memory_order_relaxed);
}

}  // namespace dbh
