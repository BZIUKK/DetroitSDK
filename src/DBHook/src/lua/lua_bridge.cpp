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
#include "process_util.h"
#include "runtime.h"
#include "script_trace.h"
#include "seq_patch.h"

namespace dbh {
namespace {

// Lua 5.1 C API, resolved from the version DB (see version_db.h).
using LuaTolStringFn = const char* (*)(void* L, int idx, std::size_t* len);
using LuaPushCClosureFn = void (*)(void* L, void* fn, int n);
using LuaLoadFn = int (*)(void* L, void* reader, void* data, const char* chunkname);
using LuaPCallFn = int (*)(void* L, int nargs, int nresults, int errfunc);
using LuaPushLStringFn = void (*)(void* L, const char* s, std::size_t len);

LuaTolStringFn g_tolstring = nullptr;
LuaPushCClosureFn g_pushcclosure = nullptr;
LuaLoadFn g_load = nullptr;
LuaPCallFn g_pcall = nullptr;
// Optional: the DBH.Audio text API. Without it the audio wrappers return empty
// strings (IsAvailable() is false) but the rest of the namespace still works.
LuaPushLStringFn g_pushlstring = nullptr;

// The engine exposes Lua 5.1's `lua_load` (RVA 0x6B4750) — the game inlines
// `luaL_loadbuffer` at its call sites, building a `LoadS` and passing lauxlib's
// `getS` reader. We mirror that: pull the source through our own `lua_Reader`
// over a `LoadS`, exactly as `luaL_loadbuffer` would.
struct LoadS {
  const char* s;
  std::size_t size;
};

extern "C" const char* DbhChunkReader(void* L, void* ud, std::size_t* sz) {
  (void)L;
  LoadS* ls = static_cast<LoadS*>(ud);
  if (ls->size == 0) return nullptr;  // EOF
  *sz = ls->size;
  ls->size = 0;
  return ls->s;
}

// Compile `src` onto the Lua stack (pushes the chunk function), like
// luaL_loadbuffer. Returns 0 on success, else leaves an error string on top.
int LoadChunk(void* L, const char* src, std::size_t len, const char* name) {
  LoadS ls{src, len};
  return g_load(L, reinterpret_cast<void*>(&DbhChunkReader), &ls, name);
}

HMODULE g_self = nullptr;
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
// Owner tracking is only needed by DBH.OwnerOf/GetVariable/HasVariable/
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

// --- lua_State stack helpers (Lua 5.1 ABI) ---------------------------------
//
// Every helper below treats a zero `base`/`top` as "not usable": SafeReadPtr
// succeeding only means the field was readable, not that the pointer it returned
// is one. Passing a non-lua_State here is a real failure mode - a recovered fault
// once handed the bridge a value the faulting engine frame had left in rbx, and
// the resulting `*(top + 8) = 0` with top == 0 killed the process
// (docs/phase3-hooks.md 26.7).

int LuaGetTop(void* L) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base) || base == 0) return 0;
  if (top <= base) return 0;
  return static_cast<int>((top - base) / lua::kTValueSize);
}

void LuaSetTop(void* L, int idx) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base) || base == 0) return;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) =
      base + static_cast<std::uintptr_t>(idx) * lua::kTValueSize;
}

// Direct TValue pushes (LuaPushNumber/LuaPushFunction) are only safe when the
// Lua stack has room; inside a C function Lua guarantees LUA_MINSTACK slots, but
// Tick() can also run from the frame dispatcher outside a C call. The guard
// validates the stack fields before the fast path and falls back to lua_load,
// which grows the stack itself, when anything looks off.
bool LuaHasStackRoom(void* L, int n) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0, last = 0, stack = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) ||
      !SafeReadPtr(s + lua::kStackLastOffset, last) ||
      !SafeReadPtr(s + lua::kStackOffset, stack)) {
    return false;
  }
  if (top == 0 || last == 0 || stack == 0) return false;
  if (top < stack || last <= top) return false;
  if (last - stack > (std::uintptr_t{16} << 20)) return false;  // implausible stack
  return (last - top) > static_cast<std::uintptr_t>(n) * lua::kTValueSize;
}

// Hand-rolled lua_pushlightuserdata / lua_pushnil. The version DB carries only
// the four API entries DBHook needs for injection, and both of these are a
// single TValue write plus a `top` bump (the layout is pinned in lua_abi.h).
// Only ever called from inside a C function - where Lua guarantees
// LUA_MINSTACK free slots - and on the Lua thread, so no lock is involved.
bool LuaPushLightUserdata(void* L, std::uintptr_t p) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  *reinterpret_cast<std::uintptr_t*>(top) = p;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTLightUserData;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

bool LuaPushNil(void* L) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTNil;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

// Hand-rolled lua_pushboolean, same shape as LuaPushNil.
bool LuaPushBool(void* L, bool v) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  *reinterpret_cast<int*>(top) = v ? 1 : 0;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTBool;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

// lua_pushlstring, when the version entry resolved. Pushing nil on an
// unresolved anchor keeps the audio wrappers callable (they treat a non-string
// result as empty) rather than raising inside a mod callback.
bool LuaPushString(void* L, const std::string& s) {
  if (g_pushlstring == nullptr) return LuaPushNil(L);
  g_pushlstring(L, s.data(), s.size());
  return true;
}

std::uintptr_t ParseHex(const char* s) {
  if (s == nullptr) return 0;
  while (*s == ' ' || *s == '\t') ++s;
  char* end = nullptr;
  const unsigned long long v = std::strtoull(s, &end, 16);
  if (end == s) return 0;
  return static_cast<std::uintptr_t>(v);
}

// Error message currently on top of the stack (or a placeholder).
const char* TopError(void* L) {
  if (g_tolstring == nullptr) return "(no lua_tolstring)";
  const char* s = g_tolstring(L, -1, nullptr);
  return (s != nullptr) ? s : "(non-string error)";
}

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

// --- DBH.Handle(hex) / DBH.OwnerFor(serviceHex, name) -----------------------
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
  // the engine would fault on (S21).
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
  char buf[512];
  const std::size_t n = GameStateSnapshot(buf, sizeof(buf));
  return LuaPushString(L, std::string(buf, n)) ? 1 : 0;
}

int LuaGameDrain(void* L) {
  const char* arg = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const unsigned n =
      (arg != nullptr) ? static_cast<unsigned>(std::strtoul(arg, nullptr, 10)) : 32;
  char buf[8192];
  const std::size_t used = GameStateDrain(buf, sizeof(buf), n);
  return LuaPushString(L, std::string(buf, used)) ? 1 : 0;
}

// Called from the Lua registration helpers below (DBH.OnFrame / DBH.Audio.OnPost)
// so the C++ tick knows a callback exists. Returns nothing useful; the Lua side
// ignores the result.
int LuaDbhInterest(void* /*L*/) {
  g_callback_interest.fetch_add(1, std::memory_order_relaxed);
  return 0;
}

// Called by the owner-aware Lua helpers before they read DBH._owners. It only
// raises a flag; the next frame publishes the table. This keeps a session that
// never asks for an owner completely free of the owner liveness pass.
int LuaDbhOwnerNeed(void* /*L*/) {
  g_owner_requested.store(true, std::memory_order_relaxed);
  return 0;
}

// --- DBH.Mem -----------------------------------------------------------------
// The camera system is reached through Lua userdata wrappers, so a mod that
// wants to follow an engine pointer needs a read primitive. The engine's
// lua_Number is a 4-byte float (lua_abi.h), so addresses travel as lightuserdata
// values: Lua compares those by identity, and 48-bit values survive unchanged.
// Numbers are only used for small offsets, flags and floats. Every read checks
// the range first (FreshReadable, not the cached probe) so a stale or recycled
// pointer returns nil instead of faulting the game.
//
// Nothing here writes unless the mod asks: writes stay behind vtable validation
// and a fresh readability check, because the camera node is a heap object whose
// address changes between scene loads.

bool LuaArgPtr(void* L, int idx, std::uintptr_t& out) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base) || base == 0) return false;
  const std::uintptr_t slot =
      base + static_cast<std::uintptr_t>(idx - 1) * lua::kTValueSize;
  std::uint32_t tt = 0;
  if (!SafeReadU32(slot + lua::kTValueTypeOffset, tt)) return false;
  if (tt == lua::kTLightUserData || tt == lua::kTUserData) {
    std::uintptr_t p = 0;
    if (!SafeReadPtr(slot, p)) return false;
    out = p;
    return true;
  }
  if (tt == lua::kTNumber) {
    float f = 0.0f;
    std::uint32_t bits = 0;
    if (!SafeReadU32(slot, bits)) return false;
    std::memcpy(&f, &bits, sizeof(f));
    out = static_cast<std::uintptr_t>(f);
    return true;
  }
  return false;
}

bool LuaArgNum(void* L, int idx, float& out) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base) || base == 0) return false;
  const std::uintptr_t slot =
      base + static_cast<std::uintptr_t>(idx - 1) * lua::kTValueSize;
  std::uint32_t tt = 0;
  if (!SafeReadU32(slot + lua::kTValueTypeOffset, tt)) return false;
  if (tt == lua::kTNumber) {
    std::uint32_t bits = 0;
    if (!SafeReadU32(slot, bits)) return false;
    std::memcpy(&out, &bits, sizeof(out));
    return true;
  }
  // Numbers that arrived as strings ("0.5") still parse through lua_tolstring.
  if (tt == lua::kTString && g_tolstring != nullptr) {
    const char* txt = g_tolstring(L, idx, nullptr);
    if (txt == nullptr) return false;
    char* end = nullptr;
    const double v = std::strtod(txt, &end);
    if (end == txt) return false;
    out = static_cast<float>(v);
    return true;
  }
  return false;
}

// Hand-rolled lua_pushnumber for the engine's 4-byte lua_Number.
bool LuaPushNumber(void* L, float v) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  std::memcpy(reinterpret_cast<void*>(top), &v, sizeof(v));
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTNumber;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

// Hand-rolled push for a function already known to be reachable from Lua (the
// cached tick chunk). Like the other TValue helpers this is only used inside a
// C function on the Lua thread; the caller must keep the object anchored.
bool LuaPushFunction(void* L, void* fn) {
  if (fn == nullptr) return false;
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  *reinterpret_cast<void**>(top) = fn;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTFunction;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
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

// Reads `len` bytes from a validated range. False when any byte is unmapped.
bool LuaMemRead(std::uintptr_t addr, void* dst, std::size_t len) {
  if (addr == 0 || len == 0) return false;
  // ReadProcessMemory, not a VirtualQuery+memcpy pair: the query cannot pin the
  // region, so a concurrent unmap between the two would fault the game.
  SIZE_T got = 0;
  return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), dst, len,
                           &got) &&
         got == len;
}

// Writes `len` bytes into a validated readable range, lifting the page
// protection for the duration of the copy. The readability check runs first so
// a stale pointer fails here instead of faulting; only ranges the game already
// maps can be touched, and the original protection is put back afterwards.
// Preserves execute permission if the page was executable.
bool LuaMemWrite(std::uintptr_t addr, const void* src, std::size_t len) {
  if (addr == 0 || len == 0 || len > 64) return false;
  if (addr > ~std::uintptr_t{0} - len) return false;
  if (!FreshReadable(addr, len)) return false;
  const std::uintptr_t end = addr + len;
  struct PageGuard {
    void* base;
    SIZE_T size;
    DWORD prot;
  };
  PageGuard pages[4];
  int page_count = 0;
  // A short write can still straddle a page boundary (or two adjacent regions
  // with different protections). Lift and restore each chunk independently so
  // the second page's original protection is not replaced by the first's.
  for (std::uintptr_t cur = addr; cur < end;) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) != sizeof(mbi)) {
      return false;
    }
    if (mbi.State != MEM_COMMIT || mbi.RegionSize == 0) return false;
    const std::uintptr_t region_end =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (region_end <= cur) return false;
    const std::uintptr_t chunk_end = (region_end < end) ? region_end : end;
    if (page_count >= static_cast<int>(sizeof(pages) / sizeof(pages[0]))) return false;
    DWORD new_protect = PAGE_READWRITE;
    if ((mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                        PAGE_EXECUTE_WRITECOPY)) != 0) {
      new_protect = PAGE_EXECUTE_READWRITE;
    }
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(cur), chunk_end - cur, new_protect, &old)) {
      for (int i = page_count - 1; i >= 0; --i) {
        DWORD ignored = 0;
        VirtualProtect(pages[i].base, pages[i].size, pages[i].prot, &ignored);
      }
      return false;
    }
    pages[page_count++] = PageGuard{reinterpret_cast<void*>(cur), chunk_end - cur, old};
    cur = chunk_end;
  }
  // WriteProcessMemory, like the read path: a memcpy here could fault if the
  // page is unmapped between the protection change and the copy.
  SIZE_T wrote = 0;
  const bool ok = WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(addr), src, len,
                                     &wrote) &&
                  wrote == len;
  for (int i = page_count - 1; i >= 0; --i) {
    DWORD ignored = 0;
    VirtualProtect(pages[i].base, pages[i].size, pages[i].prot, &ignored);
  }
  return ok;
}

// Number of arguments the engine passed to this C closure.
int LuaArgCount(void* L) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || !SafeReadPtr(s + lua::kBaseOffset, base)) return 0;
  if (top <= base) return 0;
  const auto n = static_cast<int>((top - base) / lua::kTValueSize);
  return (n > 0) ? n : 0;
}

bool LuaPushPtrOrNil(void* L, std::uintptr_t p) {
  if (p == 0) return LuaPushNil(L);
  return LuaPushLightUserdata(L, p);
}

// DBH.Mem.Base() -> module base as lightuserdata.
int LuaMemBaseImpl(void* L) {
  const std::uintptr_t base = GetRuntime().base;
  return LuaPushPtrOrNil(L, base) ? 1 : 0;
}

// DBH.Mem.Ptr(value) -> lightuserdata for a userdata argument, nil otherwise.
// Works on both kinds: a light userdata is the pointer itself, a full userdata
// resolves to its block address (the value `tostring` prints).
int LuaMemPtr(void* L) {
  std::uintptr_t p = 0;
  if (!LuaArgPtr(L, 1, p)) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, p) ? 1 : 0;
}

// DBH.Mem.Add(ptr, bytes) -> new pointer (negative offsets allowed).
int LuaMemAdd(void* L) {
  std::uintptr_t p = 0;
  float off = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, off)) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, p + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(off)))
             ? 1
             : 0;
}

// DBH.Mem.Diff(a, b) -> a - b (small offsets only; the float return limits it).
int LuaMemDiff(void* L) {
  std::uintptr_t a = 0, b = 0;
  if (!LuaArgPtr(L, 1, a) || !LuaArgPtr(L, 2, b)) return LuaPushNil(L) ? 1 : 0;
  const auto d = static_cast<double>(static_cast<std::intptr_t>(a - b));
  return LuaPushNumber(L, static_cast<float>(d)) ? 1 : 0;
}

int LuaMemInModule(void* L) {
  std::uintptr_t p = 0;
  if (!LuaArgPtr(L, 1, p)) return LuaPushBool(L, false) ? 1 : 0;
  const Runtime& rt = GetRuntime();
  if (rt.base == 0 || rt.image_size == 0) return LuaPushBool(L, false) ? 1 : 0;
  return LuaPushBool(L, p >= rt.base && p < rt.base + rt.image_size) ? 1 : 0;
}

// DBH.Mem.Valid(ptr[, len]) -> true when [ptr, ptr+len) is committed and
// readable. Discovery code otherwise has to infer liveness from a failed read;
// asking directly keeps the intent explicit and does not depend on the first
// field being non-zero.
int LuaMemValid(void* L) {
  std::uintptr_t p = 0;
  float lenf = 1.0f;
  if (!LuaArgPtr(L, 1, p)) return LuaPushBool(L, false) ? 1 : 0;
  LuaArgNum(L, 2, lenf);
  int len = static_cast<int>(lenf);
  if (len <= 0) len = 1;
  if (len > 4096) len = 4096;
  return LuaPushBool(L, FreshReadable(p, static_cast<std::size_t>(len))) ? 1 : 0;
}

// DBH.Mem.At(rva) -> Base() + rva. Module-relative data (a dev flag, a vtable)
// is normally written as an RVA, and this keeps the addition in one place.
int LuaMemAt(void* L) {
  std::uintptr_t rva = 0;
  if (!LuaArgPtr(L, 1, rva)) return LuaPushNil(L) ? 1 : 0;
  const std::uintptr_t base = GetRuntime().base;
  if (base == 0) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, base + rva) ? 1 : 0;
}

// Shared "(ptr, offset)" pair for the *At readers. Offsets are small and arrive
// as lua_Number, so they are widened through a signed integer to allow the
// negative offsets that walking a parent pointer needs.
bool LuaArgPtrOff(void* L, std::uintptr_t& out) {
  std::uintptr_t p = 0;
  float off = 0.0f;
  if (!LuaArgPtr(L, 1, p)) return false;
  LuaArgNum(L, 2, off);
  out = p + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(off));
  return out != 0;
}

int LuaMemReadU64At(void* L) {
  std::uintptr_t p = 0;
  std::uintptr_t v = 0;
  if (!LuaArgPtrOff(L, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, v) ? 1 : 0;
}

int LuaMemReadF32At(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtrOff(L, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushNumber(L, v) ? 1 : 0;
}

// DBH.Mem.ScanQword(start, len, value[, step]) -> first address holding `value`
// inside a caller-bounded range, or nil. FindVtable walks the whole heap; a
// discovery pass usually knows roughly where to look, so this charges exactly
// the range it is given (capped at 64 MB) and skips unmapped holes instead of
// failing on them.
int LuaMemScanQword(void* L) {
  std::uintptr_t start = 0;
  std::uintptr_t target = 0;
  float lenf = 0.0f;
  float stepf = 8.0f;
  if (!LuaArgPtr(L, 1, start) || !LuaArgPtr(L, 3, target)) return LuaPushNil(L) ? 1 : 0;
  LuaArgNum(L, 2, lenf);
  LuaArgNum(L, 4, stepf);
  if (start < 0x10000 || target == 0 || lenf <= 0.0f) return LuaPushNil(L) ? 1 : 0;

  std::uintptr_t len = static_cast<std::uintptr_t>(lenf);
  const std::uintptr_t kCap = 64ull * 1024ull * 1024ull;
  if (len > kCap) len = kCap;
  if (start > ~std::uintptr_t{0} - len) return LuaPushNil(L) ? 1 : 0;
  int step = static_cast<int>(stepf);
  if (step < 1) step = 1;
  if (step > 4096) step = 4096;

  const std::uintptr_t end = start + len;
  std::uint8_t buf[4096];
  std::uintptr_t at = start;
  while (at < end) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(at), &mbi, sizeof(mbi)) != sizeof(mbi)) break;
    const std::uintptr_t region_end =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    const bool usable = mbi.State == MEM_COMMIT &&
                        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0;
    if (!usable) {
      at = (region_end > at) ? region_end : (at + 0x1000);
      continue;
    }
    const std::uintptr_t limit = (region_end < end) ? region_end : end;
    while (at < limit) {
      const std::size_t room =
          static_cast<std::size_t>(((limit - at) < sizeof(buf)) ? (limit - at) : sizeof(buf));
            // ReadProcessMemory returns false if the page is unmapped after the
      // VirtualQuery above (the query is only a hint; it cannot pin the region).
      SIZE_T got = 0;
      if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(at), buf, room,
                             &got) ||
          got != room) {
        at += room;
        continue;
      }
      // Start at the first 8-byte-aligned slot so an unaligned caller start does
      // not silently skip every aligned qword.
      for (std::size_t off = static_cast<std::size_t>((8 - (at & 7)) & 7);
           off + 8 <= room; off += static_cast<std::size_t>(step)) {
        std::uint64_t v = 0;
        std::memcpy(&v, buf + off, sizeof(v));
        if (v == static_cast<std::uint64_t>(target)) {
          return LuaPushLightUserdata(L, at + off) ? 1 : 0;
        }
      }
      at += room;
    }
    at = (region_end > at) ? region_end : (at + 0x1000);
  }
  return LuaPushNil(L) ? 1 : 0;
}

int LuaMemReadU8(void* L) {
  std::uintptr_t p = 0;
  std::uint8_t v = 0;
  if (!LuaArgPtr(L, 1, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushNumber(L, static_cast<float>(v)) ? 1 : 0;
}

int LuaMemReadU32(void* L) {
  std::uintptr_t p = 0;
  std::uint32_t v = 0;
  if (!LuaArgPtr(L, 1, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushNumber(L, static_cast<float>(v)) ? 1 : 0;
}

// 64-bit values are returned as lightuserdata so no bit is lost to the float
// lua_Number; compare against DBH.Mem.Add(DBH.Mem.Base(), rva) instead of a
// number. Zero reads as nil.
int LuaMemReadU64(void* L) {
  std::uintptr_t p = 0;
  std::uintptr_t v = 0;
  if (!LuaArgPtr(L, 1, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, v) ? 1 : 0;
}

int LuaMemReadF32(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushNumber(L, v) ? 1 : 0;
}

// DBH.Mem.ReadF32s(ptr, n) -> n floats as multiple returns, capped at 16 so the
// C function never needs more than LUA_MINSTACK (20) free slots.
int LuaMemReadF32s(void* L) {
  std::uintptr_t p = 0;
  float nf = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, nf)) return 0;
  int n = static_cast<int>(nf);
  if (n <= 0) return 0;
  if (n > 16) n = 16;
  float vals[16] = {0};
  if (!LuaMemRead(p, vals, static_cast<std::size_t>(n) * sizeof(float))) return 0;
  for (int i = 0; i < n; ++i) {
    if (!LuaPushNumber(L, vals[i])) return i;
  }
  return n;
}

// DBH.Mem.WriteU8(ptr, value) -> true|false.
int LuaMemWriteU8(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, v)) return LuaPushBool(L, false) ? 1 : 0;
  const std::uint8_t b = static_cast<std::uint8_t>(static_cast<std::uint32_t>(v));
  const bool ok = LuaMemWrite(p, &b, sizeof(b));
  if (!ok) LogWarn("[mem] WriteU8 failed at %p", reinterpret_cast<void*>(p));
  return LuaPushBool(L, ok) ? 1 : 0;
}

// DBH.Mem.WriteU32(ptr, value) -> true|false.
int LuaMemWriteU32(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, v)) return LuaPushBool(L, false) ? 1 : 0;
  const std::uint32_t d = static_cast<std::uint32_t>(v);
  const bool ok = LuaMemWrite(p, &d, sizeof(d));
  if (!ok) LogWarn("[mem] WriteU32 failed at %p", reinterpret_cast<void*>(p));
  return LuaPushBool(L, ok) ? 1 : 0;
}

// DBH.Mem.WriteF32(ptr, value) -> true|false.
int LuaMemWriteF32(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, v)) return LuaPushBool(L, false) ? 1 : 0;
  const bool ok = LuaMemWrite(p, &v, sizeof(v));
  if (!ok) LogWarn("[mem] WriteF32 failed at %p", reinterpret_cast<void*>(p));
  return LuaPushBool(L, ok) ? 1 : 0;
}

// DBH.Mem.WriteF32s(ptr, v1..v16) -> true|false. One call per matrix so a frame
// never leaves a half-written state: either the whole range is copied or the
// check fails before the first byte.
int LuaMemWriteF32s(void* L) {
  std::uintptr_t p = 0;
  if (!LuaArgPtr(L, 1, p)) return LuaPushBool(L, false) ? 1 : 0;
  int n = LuaArgCount(L) - 1;
  if (n <= 0) return LuaPushBool(L, false) ? 1 : 0;
  if (n > 16) n = 16;
  float vals[16] = {0};
  for (int i = 0; i < n; ++i) {
    if (!LuaArgNum(L, 2 + i, vals[i])) return LuaPushBool(L, false) ? 1 : 0;
  }
  const bool ok = LuaMemWrite(p, vals, static_cast<std::size_t>(n) * sizeof(float));
  if (!ok) LogWarn("[mem] WriteF32s(%d) failed at %p", n, reinterpret_cast<void*>(p));
  return LuaPushBool(L, ok) ? 1 : 0;
}

// DBH.Mem.FindVtable(address|rva, max[, hint, radius]) -> every committed
// private-heap object whose first qword is that address.
//
// The camera work needed to reach a native engine object from a Lua userdata
// wrapper whose undocumented layout can change between builds. Rather than
// guess the wrapper chain, find the object by its vtable: every engine object
// starts with a pointer into the module's read-only data, and the module is
// pinned, so `base + rva` is an exact 64-bit value that a fresh scene load
// reproduces. Only MEM_PRIVATE regions are searched: the module itself is
// MEM_IMAGE and holds relocated copies of that pointer in .data/.rdata, which
// would otherwise swamp the results with false positives.
//
// `hint`/`radius` narrow the walk to one heap neighbourhood. A hint is a
// pointer observed in the same session (a userdata payload, a field of the
// object), and the engine's own allocations cluster near each other, so a
// 256 MB window usually finds the object in well under a second. Without a
// hint the whole address space is walked with a byte budget instead.
//
// Reads go through ReadProcessMemory so a region that is freed mid-walk
// returns false instead of faulting the game. Results are returned as
// lightuserdata (multiple returns) because lua_Number is a 4-byte float.
int LuaMemFindVtable(void* L) {
  std::uintptr_t target = 0;
  float maxf = 8.0f;
  std::uintptr_t hint = 0;
  float radiusf = 0.0f;
  if (!LuaArgPtr(L, 1, target)) return 0;
  if (!LuaArgNum(L, 2, maxf)) return 0;
  LuaArgPtr(L, 3, hint);
  LuaArgNum(L, 4, radiusf);

  const Runtime& rt = GetRuntime();
  if (rt.base == 0 || rt.image_size == 0) return 0;
  // A value below the image size is an RVA, unless it already lands inside the
  // module's absolute range. Comparing against image_size keeps a heap pointer
  // that happens to sit below the module base from being mistaken for an RVA.
  if (target != 0 && target < rt.image_size &&
      !(target >= rt.base && target - rt.base < rt.image_size)) {
    target += rt.base;
  }
  if (target == 0) return 0;

  int max = static_cast<int>(maxf);
  if (max <= 0) return 0;
  if (max > 16) max = 16;

  SYSTEM_INFO si;
  GetSystemInfo(&si);
  const std::uintptr_t lo = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
  const std::uintptr_t hi = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);

  std::uintptr_t walk = lo;
  std::uintptr_t walk_end = hi;
  bool bounded = false;
  if (hint != 0 && radiusf > 0.0f) {
    const std::uintptr_t radius =
        static_cast<std::uintptr_t>(static_cast<std::intptr_t>(radiusf));
    walk = (hint > radius) ? (hint - radius) : lo;
    walk_end = (hint + radius < hi) ? (hint + radius) : hi;
    if (walk < lo) walk = lo;
    if (walk_end > hi) walk_end = hi;
    bounded = true;
  }

  // Without a hint, cap the total read so a huge working set cannot stall the
  // frame; the caller can pass a hint (or several) to search elsewhere.
  std::uint64_t budget = bounded ? 0 : (std::uint64_t{6} << 30);

  const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                         PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

  const std::size_t kChunk = 1u << 20;
  std::vector<unsigned char> buf(kChunk);

  std::uintptr_t out[16] = {0};
  int count = 0;
  const std::uint64_t started = GetTickCount64();
  std::uint64_t scanned = 0;

  while (walk < walk_end && count < max) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(walk), &mbi, sizeof(mbi)) != sizeof(mbi)) {
      walk += si.dwPageSize;
      continue;
    }
    const std::uintptr_t region_end =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    const bool usable = mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
                        (mbi.Protect & readable) != 0 &&
                        (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0;
    if (!usable) {
      walk = (region_end > walk) ? region_end : (walk + si.dwPageSize);
      continue;
    }

    for (std::uintptr_t at = walk; at < region_end && count < max;) {
      const std::size_t room =
          static_cast<std::size_t>(((region_end - at) < kChunk) ? (region_end - at) : kChunk);
      if (!bounded && scanned >= budget) break;
      SIZE_T got = 0;
      if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(at), buf.data(),
                             room, &got) ||
          got != room) {
        at += room;
        continue;
      }
      scanned += room;
      // Compare 8-byte aligned slots. The chunk start is aligned to 8 bytes by
      // rounding down; a slot that straddles the previous chunk is skipped (the
      // previous chunk already tested it).
      std::size_t off = static_cast<std::size_t>((8 - (at & 7)) & 7);
      for (; off + 8 <= room; off += 8) {
        std::uintptr_t v = 0;
        std::memcpy(&v, buf.data() + off, sizeof(v));
        if (v != target) continue;
        out[count++] = at + off;
        if (count >= max) break;
      }
      at += room;
    }
    if (!bounded && scanned >= budget) break;
    walk = (region_end > walk) ? region_end : (walk + si.dwPageSize);
  }

  LogInfo("[mem] FindVtable target=%p hint=%p radius=%.0f hits=%d scanned=%lluMB in %llums",
           reinterpret_cast<void*>(target), reinterpret_cast<void*>(hint),
           static_cast<double>(radiusf), count,
           static_cast<unsigned long long>(scanned >> 20),
           static_cast<unsigned long long>(GetTickCount64() - started));

  for (int i = 0; i < count; ++i) {
    if (!LuaPushLightUserdata(L, out[i])) return i;
  }
  return count;
}

// --- DBH.File (mods directory only) -----------------------------------------

// Mods run in a bare environment with no io library, so a player-editable
// config needs a native door. Only paths inside `<game>\mods` are reachable:
// a mod may use subdirectories (`MyMod/thing.cfg`), but every component is
// validated (no `..`, no absolute path, no drive letter, no separators inside a
// component beyond the path separators themselves), so a mod cannot read or
// write anywhere else in the install.
// Resolved once: the DLL path cannot change while the module is loaded, and a
// mod may call DBH.File from inside OnFrame. Returning a reference avoids a
// GetModuleFileNameW + string allocation per call.
const std::wstring& ModsDirPath() {
  // Resolve from the DLL, not the game executable: the mod loader (ResolveModDir)
  // uses g_self too, and DBH.File must see the same folder the loader scans even
  // when the DLL is injected from elsewhere.
  static const std::wstring path = [] {
    wchar_t dll[MAX_PATH * 2] = {0};
    const DWORD n = GetModuleFileNameW(g_self, dll, static_cast<DWORD>(std::size(dll)));
    if (n == 0 || n >= std::size(dll)) return std::wstring();
    std::wstring p(dll, n);
    const std::size_t slash = p.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return std::wstring();
    p.resize(slash + 1);
    p += L"mods\\";
    return p;
  }();
  return path;
}

// Windows reserves the DOS device names in every directory; a mod writing to
// "CON" would hit the console device, not a file under mods\.
bool IsReservedComponent(const char* s, std::size_t n) {
  static const char* const kReserved[] = {
      "CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5",
      "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5",
      "LPT6", "LPT7", "LPT8", "LPT9"};
  std::size_t stem = 0;
  while (stem < n && s[stem] != '.') ++stem;
  for (const char* r : kReserved) {
    const std::size_t rl = std::strlen(r);
    if (stem != rl) continue;
    bool same = true;
    for (std::size_t i = 0; i < rl; ++i) {
      char c = s[i];
      if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
      if (c != r[i]) {
        same = false;
        break;
      }
    }
    if (same) return true;
  }
  return false;
}

// Converts a mods-relative path to UTF-16 with '\' separators.
bool ModFileName(const char* name, std::wstring& out) {
  if (name == nullptr) return false;
  const std::size_t len = std::strlen(name);
  if (len == 0 || len > 160) return false;
  if (name[0] == '/' || name[0] == '\\') return false;             // absolute
  if (len >= 2 && name[1] == ':') return false;                    // drive letter
  std::string norm;
  norm.reserve(len);
  std::size_t comp_start = 0;
  for (std::size_t i = 0; i <= len; ++i) {
    const char c = (i < len) ? name[i] : '\0';
    if (i == len || c == '/' || c == '\\') {
      const std::size_t comp_len = i - comp_start;
      if (comp_len == 0 || comp_len > 64) return false;
      // Windows silently strips trailing dots/spaces, which would let two
      // different mod paths resolve to the same file.
      if (name[i - 1] == '.' || name[i - 1] == ' ') return false;
      if (comp_len == 1 && name[comp_start] == '.') return false;
      if (comp_len == 2 && name[comp_start] == '.' && name[comp_start + 1] == '.') return false;
      if (IsReservedComponent(name + comp_start, comp_len)) return false;
      if (!norm.empty()) norm.push_back('\\');
      for (std::size_t k = comp_start; k < i; ++k) {
        const char ch = name[k];
        if (ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' ||
            ch == '|') {
          return false;
        }
        if (static_cast<unsigned char>(ch) < 0x20) return false;
        norm.push_back(ch);
      }
      comp_start = i + 1;
    }
  }
  if (norm.empty()) return false;
  const int wlen = MultiByteToWideChar(CP_UTF8, 0, norm.data(), static_cast<int>(norm.size()),
                                       nullptr, 0);
  if (wlen <= 0) return false;
  out.assign(static_cast<std::size_t>(wlen), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, norm.data(), static_cast<int>(norm.size()), &out[0], wlen);
  return true;
}

// DBH.File.Read(name) -> string|nil. Capped so a runaway file cannot allocate
// an unbounded block on the Lua thread.
int LuaFileRead(void* L) {
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  std::wstring leaf;
  if (!ModFileName(name, leaf)) {
    LuaPushNil(L);
    return 1;
  }
  const std::wstring& dir = ModsDirPath();
  if (dir.empty()) {
    LuaPushNil(L);
    return 1;
  }
  const std::wstring path = dir + leaf;
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (f == nullptr) {
    LuaPushNil(L);
    return 1;
  }
  std::string text;
  char buf[4096];
  while (text.size() < 65536) {
    const std::size_t want = (std::min)(sizeof(buf), std::size_t{65536} - text.size());
    const std::size_t got = std::fread(buf, 1, want, f);
    if (got == 0) break;
    text.append(buf, got);
  }
  std::fclose(f);
  return LuaPushString(L, text) ? 1 : 0;
}

// DBH.File.Write(name, text) -> true|false.
int LuaFileWrite(void* L) {
  // Cap a single write at the same 16 MB the mod loader accepts, so a buggy mod
  // cannot fill the disk (or stall the Lua thread) with one call.
  constexpr std::size_t kMaxFileWrite = 16u * 1024 * 1024;
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  std::size_t len = 0;
  const char* text = (g_tolstring != nullptr) ? g_tolstring(L, 2, &len) : nullptr;
  std::wstring leaf;
  if (text == nullptr || len > kMaxFileWrite || !ModFileName(name, leaf)) {
    return LuaPushBool(L, false) ? 1 : 0;
  }
  const std::wstring& dir = ModsDirPath();
  if (dir.empty()) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring path = dir + leaf;
  FILE* f = _wfopen(path.c_str(), L"wb");
  if (f == nullptr) return LuaPushBool(L, false) ? 1 : 0;
  const std::size_t wrote = std::fwrite(text, 1, len, f);
  std::fclose(f);
  return LuaPushBool(L, wrote == len) ? 1 : 0;
}

// DBH.File.Exists(name) -> true|false. Lets a mod decide whether to write a
// template before reading, or replace a config version without a failed read.
int LuaFileExists(void* L) {
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  std::wstring leaf;
  if (!ModFileName(name, leaf)) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring& dir = ModsDirPath();
  if (dir.empty()) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring path = dir + leaf;
  return LuaPushBool(L, GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) ? 1 : 0;
}

// DBH.File.Delete(name) -> true|false. Same mods-folder-only rule as Read/Write.
int LuaFileDelete(void* L) {
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  std::wstring leaf;
  if (!ModFileName(name, leaf)) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring& dir = ModsDirPath();
  if (dir.empty()) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring path = dir + leaf;
  return LuaPushBool(L, DeleteFileW(path.c_str()) != 0) ? 1 : 0;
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

// api(i) returns the i-th native function. The bootstrap chunk uses this to
// fill a local table one slot at a time instead of relying on 52 values already
// being on the C stack: Lua only guarantees LUA_MINSTACK free slots inside a
// C function, so pushing them all before the call can overflow the stack. The
// table stays local so mods cannot reach the raw internal entry points.
// api(0) and api(-1) are the tick-cache helpers (not part of the public table).
int LuaDbhApi(void* L) {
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
  static void* const kFns[] = {
      reinterpret_cast<void*>(&LuaDbhLog),
      reinterpret_cast<void*>(&LuaDbhHandle),
      reinterpret_cast<void*>(&LuaDbhOwnerFor),
      reinterpret_cast<void*>(&LuaDbhEnterMod),
      reinterpret_cast<void*>(&LuaDbhLeaveMod),
      reinterpret_cast<void*>(&LuaDbhCppClear),
      reinterpret_cast<void*>(&LuaDbhCppFaulted),
      reinterpret_cast<void*>(&LuaAudioStats),
      reinterpret_cast<void*>(&LuaAudioRecent),
      reinterpret_cast<void*>(&LuaAudioDrain),
      reinterpret_cast<void*>(&LuaAudioConfig),
      reinterpret_cast<void*>(&LuaAudioHash),
      reinterpret_cast<void*>(&LuaDbhInterest),
      reinterpret_cast<void*>(&LuaDbhOwnerNeed),
      reinterpret_cast<void*>(&LuaGameState),
      reinterpret_cast<void*>(&LuaGameDrain),
      reinterpret_cast<void*>(&LuaInputKeyDown),
      reinterpret_cast<void*>(&LuaDbhLogFlush),
      reinterpret_cast<void*>(&LuaMemBaseImpl),
      reinterpret_cast<void*>(&LuaMemPtr),
      reinterpret_cast<void*>(&LuaMemAdd),
      reinterpret_cast<void*>(&LuaMemDiff),
      reinterpret_cast<void*>(&LuaMemInModule),
      reinterpret_cast<void*>(&LuaMemReadU8),
      reinterpret_cast<void*>(&LuaMemReadU32),
      reinterpret_cast<void*>(&LuaMemReadU64),
      reinterpret_cast<void*>(&LuaMemReadF32),
      reinterpret_cast<void*>(&LuaMemReadF32s),
      reinterpret_cast<void*>(&LuaMemFindVtable),
      reinterpret_cast<void*>(&LuaMemWriteU8),
      reinterpret_cast<void*>(&LuaMemWriteU32),
      reinterpret_cast<void*>(&LuaMemWriteF32),
      reinterpret_cast<void*>(&LuaMemWriteF32s),
      reinterpret_cast<void*>(&LuaFileRead),
      reinterpret_cast<void*>(&LuaFileWrite),
      reinterpret_cast<void*>(&LuaPerfFrameTimeMs),
      reinterpret_cast<void*>(&LuaPerfFps),
      reinterpret_cast<void*>(&LuaMemValid),
      reinterpret_cast<void*>(&LuaMemScanQword),
      reinterpret_cast<void*>(&LuaMemAt),
      reinterpret_cast<void*>(&LuaMemReadU64At),
      reinterpret_cast<void*>(&LuaMemReadF32At),
      reinterpret_cast<void*>(&LuaFileExists),
      reinterpret_cast<void*>(&LuaFileDelete),
      reinterpret_cast<void*>(&LuaInputNumLock),
      reinterpret_cast<void*>(&LuaPerfTimeMs),
      reinterpret_cast<void*>(&LuaSequenceSubst),
      reinterpret_cast<void*>(&LuaSequencePatch),
      reinterpret_cast<void*>(&LuaSequenceClear),
      reinterpret_cast<void*>(&LuaSequenceRules),
      reinterpret_cast<void*>(&LuaSequenceApplied),
      reinterpret_cast<void*>(&LuaScriptsReplace),
  };
  constexpr int kCount = static_cast<int>(sizeof(kFns) / sizeof(kFns[0]));
  if (idx < 1 || idx > kCount) return 0;
  g_pushcclosure(L, kFns[idx - 1], 0);
  return 1;
}

// Defines the DBH namespace in Lua. The single pushed C function arrives as
// `...`; it hands out the rest one at a time (see LuaDbhApi).
const char* const kBootSrc =
    "local api = ...\n"
    "local fn = {}\n"
    "for i = 1, 52 do fn[i] = api(i) end\n"
    "local log, handle, ownerfor, enter, leave, cppclear, cppfaulted,\n"
    "  astats, arecent, adrain, aconfig, ahash, interest, ownerneed,\n"
    "  gamestate, gamedrain, keydown, logflush,\n"
    "  membase, memptr, memadd, memdiff, meminmodule,\n"
    "  memu8, memu32, memu64, memf32, memf32s, memfindvt,\n"
    "  memw8, memw32, memwf32, memwf32s,\n"
    "  fileread, filewrite, frametimems, fps,\n"
    "  memvalid, memscan, memat, memu64at, memf32at,\n"
    "  fileexists, filedelete, numlock, timems,\n"
    "  seqsubst, seqpatch, seqclear, seqrules, seqapplied, scriptreplace =\n"
    "  unpack(fn, 1, 52)\n"
    "DBH = DBH or {}\n"
    "local tickcache, tickcommit = api(0), api(-1)\n"
    "local tick_key, tick_fn = tickcache()\n"
    "if tick_key and tick_fn then\n"
    "  DBH[tick_key] = tick_fn\n"
    "  tickcommit()\n"
    "end\n"
    "DBH.Log = log\n"
    "DBH.LogFlush = logflush\n"
    "DBH._keydown = keydown\n"
    "DBH.Handle = handle\n"
    "DBH.OwnerFor = ownerfor\n"
    // --- DBH.Mem (read-only; native half above) -------------------------------
    // Addresses are lightuserdata, never numbers: the engine's lua_Number is a
    // 4-byte float, so a 64-bit pointer would lose bits. Use Add(ptr, off) to
    // walk structures and ReadU64 for anything that must compare exactly.
    "DBH.Mem = DBH.Mem or {}\n"
    "local M = DBH.Mem\n"
    "M.Base, M.Ptr, M.Add, M.Diff, M.InModule =\n"
    "  membase, memptr, memadd, memdiff, meminmodule\n"
    "M.ReadU8, M.ReadU32, M.ReadU64 = memu8, memu32, memu64\n"
    "M.ReadF32, M.ReadF32s = memf32, memf32s\n"
    // FindVtable(addr, max[, hint, radius]): objects whose first qword is addr.
    // Pass Base()+rva or a plain rva (below the module base, so unambiguous).
    "M.FindVtable = memfindvt\n"
    // Writes. Only reachable through a validated pointer: every call re-checks
    // that the range is mapped before copying, so a stale object fails instead
    // of corrupting whatever took its place.
    "M.WriteU8, M.WriteU32, M.WriteF32 = memw8, memw32, memwf32\n"
    "M.WriteF32s = memwf32s\n"
    // Valid(ptr[, len]): is this range still mapped? Discovery code that walks a
    // chain of engine pointers needs this far more often than it needs a read.
    // At(rva): Base() + rva for module data named by RVA.
    // ReadU64At/ReadF32At: a read with an offset, so a structure walk is one call
    // per field instead of Add() followed by Read*().
    // ScanQword(start, len, value[, step]): first hit inside a range the mod
    // sizes itself, for finding an object without scanning the whole heap.
    "M.Valid, M.At = memvalid, memat\n"
    "M.ReadU64At, M.ReadF32At = memu64at, memf32at\n"
    "M.ScanQword = memscan\n"
    // WriteMat4(ptr, t): the 16 floats of t[1..16] in one write, for the per-frame
    // case where rebuilding the argument list through unpack is wasted work.
    "function M.WriteMat4(ptr, t)\n"
    "  if type(t) ~= 'table' then return false end\n"
    "  return memwf32s(ptr, t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8],\n"
    "    t[9], t[10], t[11], t[12], t[13], t[14], t[15], t[16])\n"
    "end\n"
    // DBH.File: flat files inside <game>\mods, for player-editable configs.
    "DBH.File = DBH.File or {}\n"
    "DBH.File.Read, DBH.File.Write = fileread, filewrite\n"
    "DBH.File.Exists, DBH.File.Delete = fileexists, filedelete\n"
    // DBH.Sequence: mod-owned SEQUENCE load-path rules. Subst() matches a byte
    // pattern in any stream; Patch() is anchored to a logical offset inside a
    // stream identified by its total size. Both verify the old bytes before
    // writing, and Clear() drops every rule the calling mod owns. Stats() is a
    // snapshot for diagnostics, not a hot path.
    "DBH.Sequence = DBH.Sequence or {}\n"
    "local Seq = DBH.Sequence\n"
    "function Seq.Subst(from, to)\n"
    "  return seqsubst(DBH._loading or '', from, to)\n"
    "end\n"
    "function Seq.Patch(size, offset, from, to)\n"
    "  return seqpatch(DBH._loading or '', size, offset, from, to)\n"
    "end\n"
    "function Seq.Clear()\n"
    "  return seqclear(DBH._loading or '')\n"
    "end\n"
    "function Seq.Stats()\n"
    "  return { rules = seqrules(), applied = seqapplied() }\n"
    "end\n"
    // DBH.Scripts: replace a named chunk at load time. The path is relative to
    // <game>\mods, so a folder mod keeps its .luac next to its .lua files. The
    // rule is owned by the calling mod and released when it unloads.
    "DBH.Scripts = DBH.Scripts or {}\n"
    "function DBH.Scripts.Replace(match, path)\n"
    "  return scriptreplace(DBH._loading or '', match, path)\n"
    "end\n"
    // DBH.Perf: read-only timing for the frame being dispatched. OnFrame runs
    // before the engine's camera/actor update, so a mod can scale movement by
    // GetFrameTimeMs()/1000 and stay frame-rate independent. GetTimeMs() is the
    // monotonic clock for everything that is expressed in seconds rather than
    // frames (poll intervals, throttled logs, timed sequences).
    "DBH.Perf = DBH.Perf or {}\n"
    "DBH.Perf.GetFrameTimeMs = frametimems\n"
    "DBH.Perf.GetFps = fps\n"
    "DBH.Perf.GetTimeMs = timems\n"
    // LogRate(key, ms, fmt, ...): log at most once per interval, keyed by a
    // string so several call sites can throttle independently. Worth its lines
    // because `frame % 120` means a different interval at every frame rate.
    "local rate_last = {}\n"
    "function DBH.LogRate(key, ms, fmt, ...)\n"
    "  if type(key) ~= 'string' or type(ms) ~= 'number' then return false end\n"
    "  local now = timems()\n"
    "  local last = rate_last[key]\n"
    "  if last ~= nil and (now - last) < ms then return false end\n"
    "  rate_last[key] = now\n"
    "  if select('#', ...) > 0 then\n"
    "    log(string.format(tostring(fmt), ...))\n"
    "  else\n"
    "    log(tostring(fmt))\n"
    "  end\n"
    "  return true\n"
    "end\n"
    // DBH.Config: player-editable `key = value` files in mods\. Load() keeps the
    // caller's defaults, coerces each value to the default's type (number,
    // boolean, string) and drops unknown keys, so a typo cannot silently change
    // behaviour. A missing file is created from the defaults with the caller's
    // header comment, which is what makes a config self-documenting.
    "DBH.Config = DBH.Config or {}\n"
    "local Cfg = DBH.Config\n"
    "local function cfg_trim(s) return (s:gsub('^%s+', ''):gsub('%s+$', '')) end\n"
    "local function cfg_sort(t)\n"
    "  local keys = {}\n"
    "  for k in pairs(t) do keys[#keys + 1] = k end\n"
    "  table.sort(keys)\n"
    "  return keys\n"
    "end\n"
    "function Cfg.Template(t)\n"
    "  local keys = cfg_sort(t)\n"
    "  local out = {}\n"
    "  for i = 1, #keys do\n"
    "    local k, v = keys[i], t[keys[i]]\n"
    "    if type(v) == 'boolean' then v = v and 'yes' or 'no' end\n"
    "    out[#out + 1] = k .. ' = ' .. tostring(v)\n"
    "  end\n"
    "  return table.concat(out, '\\n') .. '\\n'\n"
    "end\n"
    "function Cfg.Load(name, defaults, header)\n"
    "  local cfg, types = {}, {}\n"
    "  for k, v in pairs(defaults or {}) do\n"
    "    cfg[k] = v\n"
    "    types[k] = type(v)\n"
    "  end\n"
    "  local text = fileread(name)\n"
    "  if text == nil then\n"
    "    local head = header or ('# ' .. tostring(name) .. '\\n')\n"
    "    if head:sub(-1) ~= '\\n' then head = head .. '\\n' end\n"
    "    filewrite(name, head .. Cfg.Template(cfg))\n"
    "    log('DBH.Config: ' .. tostring(name) .. ' missing, wrote defaults')\n"
    "    return cfg, false, 0, 0\n"
    "  end\n"
    "  local seen, used = 0, 0\n"
    "  for line in text:gmatch('[^\\r\\n]+') do\n"
    "    local k, v = line:match('^%s*([%w_]+)%s*=%s*([^#]*)')\n"
    "    if k then\n"
    "      k = k:lower()\n"
    "      v = cfg_trim(v)\n"
    "      seen = seen + 1\n"
    "      local t = types[k]\n"
    "      if t == 'number' then\n"
    "        local n = tonumber(v)\n"
    "        if n ~= nil then cfg[k] = n used = used + 1 end\n"
    "      elseif t == 'boolean' then\n"
    "        local b = v:lower()\n"
    "        cfg[k] = (b == 'yes' or b == 'true' or b == '1' or b == 'on')\n"
    "        used = used + 1\n"
    "      elseif t == 'string' and v ~= '' then\n"
    "        cfg[k] = v\n"
    "        used = used + 1\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "  return cfg, true, used, seen\n"
    "end\n"
    "function Cfg.Save(name, t, header)\n"
    "  local head = header and (header .. '\\n') or ''\n"
    "  return filewrite(name, head .. Cfg.Template(t))\n"
    "end\n"
    "DBH._owner_need = ownerneed\n"
    "DBH._enter_mod = enter\n"
    "DBH._leave_mod = leave\n"
    "DBH._cpp_clear = cppclear\n"
    "DBH._cpp_faulted = cppfaulted\n"
    "DBH.version = '" DBHOOK_VERSION_STRING "'\n"
    "DBH._mods = DBH._mods or {}\n"
    "DBH._owners = DBH._owners or {}\n"
    "DBH._loading = nil\n"
    // --- DBH.Input ------------------------------------------------------------
    // Poll-only keyboard/mouse state, read with GetAsyncKeyState on the Lua
    // thread. Names are mapped here so the C side accepts a virtual-key number.
    // Press/release edges are sampled once per frame, so several mods can ask
    // about the same key without consuming each other's edge.
    "DBH.Input = DBH.Input or {}\n"
    "local I = DBH.Input\n"
    "local input_vk = {\n"
    "  ['BACKSPACE']=0x08, ['TAB']=0x09, ['ENTER']=0x0D, ['RETURN']=0x0D,\n"
    "  ['SHIFT']=0x10, ['CTRL']=0x11, ['CONTROL']=0x11, ['ALT']=0x12,\n"
    "  ['PAUSE']=0x13, ['CAPSLOCK']=0x14, ['ESC']=0x1B, ['ESCAPE']=0x1B,\n"
    "  ['SPACE']=0x20, ['PAGEUP']=0x21, ['PAGEDOWN']=0x22, ['END']=0x23,\n"
    "  ['HOME']=0x24, ['LEFT']=0x25, ['UP']=0x26, ['RIGHT']=0x27,\n"
    "  ['DOWN']=0x28, ['INSERT']=0x2D, ['DELETE']=0x2E,\n"
    "  ['LSHIFT']=0xA0, ['RSHIFT']=0xA1, ['LCTRL']=0xA2, ['RCTRL']=0xA3,\n"
    "  ['LALT']=0xA4, ['RALT']=0xA5, ['MOUSE1']=0x01, ['MOUSE2']=0x02,\n"
    "  ['MOUSE3']=0x04, ['MOUSE4']=0x05, ['MOUSE5']=0x06,\n"
    "}\n"
    "for i = 1, 12 do input_vk['F' .. i] = 0x6F + i end\n"
    "for i = 0, 9 do input_vk['NUMPAD' .. i] = 0x60 + i end\n"
    "local function input_vk_of(name)\n"
    "  if type(name) == 'number' then return name end\n"
    "  if type(name) ~= 'string' then return nil end\n"
    "  local u = name:upper()\n"
    "  if input_vk[u] then return input_vk[u] end\n"
    "  if #u == 1 then\n"
    "    local b = u:byte()\n"
    "    if (b >= 48 and b <= 57) or (b >= 65 and b <= 90) then return b end\n"
    "  end\n"
    "  return tonumber(u)\n"
    "end\n"
    "function I.IsKeyDown(name)\n"
    "  local v = input_vk_of(name)\n"
    "  if not v then return false end\n"
    "  return keydown(v) == true\n"
    "end\n"
    "local input_prev, input_cur, input_edge_frame = {}, {}, nil\n"
    "local function input_edge(v)\n"
    "  local f = DBH._frame or -1\n"
    "  if input_edge_frame ~= f then\n"
    "    input_prev = input_cur\n"
    "    input_cur = {}\n"
    "    input_edge_frame = f\n"
    "  end\n"
    "  if input_cur[v] == nil then input_cur[v] = keydown(v) == true end\n"
    "  return input_cur[v], input_prev[v] == true\n"
    "end\n"
    "function I.WasPressed(name)\n"
    "  local v = input_vk_of(name)\n"
    "  if not v then return false end\n"
    "  local cur, prev = input_edge(v)\n"
    "  return cur and not prev\n"
    "end\n"
    "function I.WasReleased(name)\n"
    "  local v = input_vk_of(name)\n"
    "  if not v then return false end\n"
    "  local cur, prev = input_edge(v)\n"
    "  return (not cur) and prev\n"
    "end\n"
    // With NumLock ON, Windows reports the numeric keypad as the navigation
    // cluster while Shift is held, so NUMPAD8 and UP are the same physical key.
    // Twin() names the other half; Held() accepts either. A mod that binds both
    // halves to different actions keeps that policy itself - use Twin() and
    // ignore the twin when it already belongs to another bind.
    "local input_twin = {\n"
    "  NUMPAD8 = 'UP', UP = 'NUMPAD8', NUMPAD2 = 'DOWN', DOWN = 'NUMPAD2',\n"
    "  NUMPAD4 = 'LEFT', LEFT = 'NUMPAD4', NUMPAD6 = 'RIGHT', RIGHT = 'NUMPAD6',\n"
    "  NUMPAD9 = 'PAGEUP', PAGEUP = 'NUMPAD9', NUMPAD3 = 'PAGEDOWN',\n"
    "  PAGEDOWN = 'NUMPAD3', NUMPAD7 = 'HOME', HOME = 'NUMPAD7',\n"
    "  NUMPAD1 = 'END', END = 'NUMPAD1',\n"
    "}\n"
    "function I.NumLock() return numlock() == true end\n"
    "function I.Twin(name)\n"
    "  if type(name) ~= 'string' then return nil end\n"
    "  return input_twin[name:upper()]\n"
    "end\n"
    "function I.Held(name)\n"
    "  if I.IsKeyDown(name) then return true end\n"
    "  local alt = I.Twin(name)\n"
    "  if alt ~= nil then return I.IsKeyDown(alt) end\n"
    "  return false\n"
    "end\n"
    // --- DBH.Audio -----------------------------------------------------------
    // C returns newline/tab separated text because the version DB carries no
    // lua_createtable/setfield; parsing here keeps the ABI to pushlstring only.
    // OnPost subscribers are grouped per mod (DBH._loading), so a reload drops
    // just that mod's callbacks.
    "DBH.Audio = DBH.Audio or {}\n"
    "local A = DBH.Audio\n"
    "A._subs = A._subs or {}\n"
    "local function text(f, ...)\n"
    "  local s = f(...)\n"
    "  if type(s) ~= 'string' then return '' end\n"
    "  return s\n"
    "end\n"
    "local function parse_kv(s)\n"
    "  local t = {}\n"
    "  for line in s:gmatch('[^\\n]+') do\n"
    "    local k, v = line:match('^([^=]+)=(.*)$')\n"
    "    if k then t[k] = v end\n"
    "  end\n"
    "  return t\n"
    "end\n"
    "local function parse_posts(s)\n"
    "  local out = {}\n"
    "  for line in s:gmatch('[^\\n]+') do\n"
    "    local h, id, fr, b, name = line:match('^([^\\t]+)\\t([^\\t]*)\\t([^\\t]*)\\t([^\\t]*)\\t(.*)$')\n"
    "    if h then\n"
    "      out[#out + 1] = { hash = '0x' .. h, id = tonumber(id) or 0,\n"
    "        frame = tonumber(fr) or 0, blocked = (b == '1'),\n"
    "        name = (name ~= '' and name or nil) }\n"
    "    end\n"
    "  end\n"
    "  return out\n"
    "end\n"
    "function A.GetStats()\n"
    "  local t = parse_kv(text(astats))\n"
    "  local keys = { 'available', 'enabled', 'native_filter', 'script_filter', 'muted',\n"
    "    'custom_count', 'posts', 'native_drops', 'script_drops',\n"
    "    'lookup_misses', 'drain_lost' }\n"
    "  for i = 1, #keys do t[keys[i]] = tonumber(t[keys[i]]) or 0 end\n"
    "  t.policy = t.policy or 'custom'\n"
    "  return t\n"
    "end\n"
    "function A.IsAvailable() return A.GetStats().available == 1 end\n"
    "function A.IsMusicMuted() return A.GetStats().muted == 1 end\n"
    "function A.HashName(name)\n"
    "  if type(name) ~= 'string' or name == '' then return nil, 'name required' end\n"
    "  local h = text(ahash, name)\n"
    "  if h == '' then return nil, 'hash unavailable' end\n"
    "  return h\n"
    "end\n"
    "local function cfg(cmd, value)\n"
    "  local r = text(aconfig, cmd, value, DBH._loading or '')\n"
    "  if r == 'ok' then return true end\n"
    "  if r:sub(1, 3) == 'ok ' then return r:sub(4) end\n"
    "  if r:sub(1, 6) == 'error ' then return false, r:sub(7) end\n"
    "  return false, r\n"
    "end\n"
    "function A.SetScriptFilter(v)\n"
    "  local ok, e = cfg('set_script', v and '1' or '0')\n"
    "  return ok == true, e\n"
    "end\n"
    "function A.SetNativeFilter(v)\n"
    "  local ok, e = cfg('set_native', v and '1' or '0')\n"
    "  return ok == true, e\n"
    "end\n"
    "function A.SetNativePolicy(p)\n"
    "  if type(p) ~= 'string' then return false, 'policy must be a string' end\n"
    "  local ok, e = cfg('set_policy', p)\n"
    "  return ok == true, e\n"
    "end\n"
    "function A.SetMusicMuted(v)\n"
    "  local ok, e = cfg('set_muted', v and '1' or '0')\n"
    "  return ok == true, e\n"
    "end\n"
    "function A.AddBlockedEvent(v)\n"
    "  if type(v) ~= 'string' or v == '' then return nil, 'event name or hash string required' end\n"
    "  local r = text(aconfig, 'add', v, DBH._loading or '')\n"
    "  if r:sub(1, 3) == 'ok ' then return r:sub(4) end\n"
    "  if r:sub(1, 6) == 'error ' then return nil, r:sub(7) end\n"
    "  return nil, r\n"
    "end\n"
    "function A.RemoveBlockedEvent(v)\n"
    "  if type(v) ~= 'string' or v == '' then return false, 'event name or hash string required' end\n"
    "  local r = text(aconfig, 'remove', v, DBH._loading or '')\n"
    "  if r:sub(1, 3) == 'ok ' then return true end\n"
    "  if r:sub(1, 6) == 'error ' then return false, r:sub(7) end\n"
    "  return false, r\n"
    "end\n"
    "function A.ClearBlockedEvents()\n"
    "  local r = text(aconfig, 'clear', '', DBH._loading or '')\n"
    "  if r == 'ok' then return true end\n"
    "  if r:sub(1, 6) == 'error ' then return false, r:sub(7) end\n"
    "  return false, r\n"
    "end\n"
    "function A.GetRecentPosts(n)\n"
    "  return parse_posts(text(arecent, tostring(tonumber(n) or 16)))\n"
    "end\n"
    "function A._drain(cap)\n"
    "  return parse_posts(text(adrain, tostring(cap or 32)))\n"
    "end\n"
    "function A.OnPost(fn)\n"
    "  if type(fn) ~= 'function' then return nil end\n"
    "  local name = DBH._loading\n"
    "  if type(name) ~= 'string' then name = '<anonymous>' end\n"
    "  local m = A._subs[name]\n"
    "  if not m then m = {} A._subs[name] = m end\n"
    "  m[#m + 1] = fn\n"
    "  interest()\n"
    "  return #m\n"
    "end\n"
    // Callbacks are grouped per mod name. DBH._loading is the mod whose chunk
    // is running right now, so a reload can drop just that mod's callbacks
    // (DBH._mods[name] = nil) and re-register them without touching the rest.
    "function DBH.OnFrame(fn)\n"
    "  if type(fn) ~= 'function' then return nil end\n"
    "  local name = DBH._loading\n"
    "  if type(name) ~= 'string' then name = '<anonymous>' end\n"
    "  local m = DBH._mods[name]\n"
    "  if not m then m = {} DBH._mods[name] = m end\n"
    "  m[#m + 1] = fn\n"
    "  interest()\n"
    "  return #m\n"
    "end\n"
    // DBH.OnUnload(fn): run when this mod is replaced, reloaded or removed. A mod
    // that patches engine memory cannot rely on its own top-level code running
    // again - a reload drops the chunk and everything it defined - so the undo
    // has to be registered somewhere the loader owns. Callbacks run in the mod
    // environment with the usual CppCall fault recovery, and a failure is
    // reported instead of aborting the rest.
    "DBH._unload = DBH._unload or {}\n"
    "function DBH.OnUnload(fn)\n"
    "  if type(fn) ~= 'function' then return nil end\n"
    "  local name = DBH._loading\n"
    "  if type(name) ~= 'string' then name = '<anonymous>' end\n"
    "  local m = DBH._unload[name]\n"
    "  if not m then m = {} DBH._unload[name] = m end\n"
    "  m[#m + 1] = fn\n"
    "  return #m\n"
    "end\n"
    // Reading. The engine records which object owns each variable when the game
    // itself reads or writes it; DBH._owners (republished from C++ every few
    // seconds) says which service and owner that was, and both the service and
    // the owner are handed back as handles the engine will accept.
    //
    // An owner is only in that table while the engine is still using the object
    // behind it: a scene change frees the old objects, and passing a freed owner
    // to the engine faults it (S21). So a name stops resolving when the game
    // stops touching it, and starts again when the game touches it again.
    "local GETTERS = { 'GetVariableInt', 'GetVariableBool', 'GetVariableFloat',"
    " 'GetVariableString' }\n"
    "local function getter_for(m)\n"
    "  if type(m) ~= 'string' then return nil end\n"
    "  local g = m:gsub('^Set', 'Get'):gsub('^Add', 'Get')\n"
    "  if g:match('^GetVariable') then return g end\n"
    "  return nil\n"
    "end\n"
    "function DBH.OwnerOf(name)\n"
    "  ownerneed()\n"
    "  if type(name) ~= 'string' then return nil end\n"
    "  for svcHex, vars in pairs(DBH._owners or {}) do\n"
    "    local e = vars[name]\n"
    "    if e then return svcHex, e.owner, e.method, e.hits end\n"
    "  end\n"
    "  return nil\n"
    "end\n"
    "function DBH.GetVariable(name)\n"
    "  ownerneed()\n"
    "  if type(name) ~= 'string' then return nil, 'name must be a string' end\n"
    "  for svcHex, vars in pairs(DBH._owners or {}) do\n"
    "    local e = vars[name]\n"
    "    if e then\n"
    "      local svc = DBH.Handle(svcHex)\n"
    "      local owner = DBH.OwnerFor(svcHex, name)\n"
    "      if svc and owner then\n"
    "        local order = {}\n"
    "        local first = getter_for(e.method)\n"
    "        if first then order[#order + 1] = first end\n"
    "        for i = 1, #GETTERS do order[#order + 1] = GETTERS[i] end\n"
    "        for i = 1, #order do\n"
    "          local ok, v = pcall(CppCall, svc, order[i], name, owner)\n"
    "          if ok and v ~= nil then return v, svcHex, order[i] end\n"
    "        end\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "  return nil, 'unknown variable (no live observed owner)'\n"
    "end\n"
    "function DBH.HasVariable(name)\n"
    "  ownerneed()\n"
    "  local svcHex = DBH.OwnerOf(name)\n"
    "  if not svcHex then return false end\n"
    "  local svc, owner = DBH.Handle(svcHex), DBH.OwnerFor(svcHex, name)\n"
    "  if not svc or not owner then return false end\n"
    "  local ok, v = pcall(CppCall, svc, 'HasVariable', name, owner)\n"
    "  return (ok and v) and true or false\n"
    "end\n"
    // Writing. Same observed owner and the arity the census saw the game use
    // ((str,num,lud) / (str,bool,lud) / (str,str,lud)); the setter is chosen
    // from the Lua value's type.
    "function DBH.SetVariable(name, value)\n"
    "  ownerneed()\n"
    "  local svcHex = DBH.OwnerOf(name)\n"
    "  if not svcHex then return false, 'unknown variable (no live observed owner)' end\n"
    "  local svc, owner = DBH.Handle(svcHex), DBH.OwnerFor(svcHex, name)\n"
    "  if not svc or not owner then return false, 'no handle' end\n"
    "  local t, m = type(value), nil\n"
    "  if t == 'boolean' then m = 'SetVariableBool'\n"
    "  elseif t == 'number' then\n"
    "    if value == math.floor(value) then m = 'SetVariableInt'\n"
    "    else m = 'SetVariableFloat' end\n"
    "  elseif t == 'string' then m = 'SetVariableString'\n"
    "  else return false, 'unsupported value type: ' .. t end\n"
    "  local ok, e = pcall(CppCall, svc, m, name, value, owner)\n"
    "  if ok then return true, m end\n"
    "  return false, tostring(e)\n"
    "end\n"
    // The owner-less global store (GS_GLOBAL_VARIABLES) takes just the name, and
    // only has a value once the game has added it. Its service handle is resolved
    // from the engine's own class registry (QDScript) at call time - never a
    // hardcoded absolute address, which would silently return nil for every
    // global if the image ever relocated.
    "function DBH.GlobalVariable(name)\n"
    "  local cls = QDScript and QDScript.GS_GLOBAL_VARIABLES\n"
    "  local svc = cls and cls['']\n"
    "  if not svc then return nil end\n"
    "  local ok, v = pcall(CppCall, svc, 'GetVariableInt', name)\n"
    "  if ok and v ~= nil then return v end\n"
    "  return nil\n"
    "end\n"
    // Writing the owner-less global store. The static census confirms only
    // SetVariableInt and SetVariableBool on this service: there is no float or
    // string setter, so reject those instead of silently coercing. The readback
    // is the caller's job because the store has no typed getter, and some
    // globals may be write-only.
    "function DBH.SetGlobalVariable(name, value)\n"
    "  if type(name) ~= 'string' then return false, 'name must be a string' end\n"
    "  local cls = QDScript and QDScript.GS_GLOBAL_VARIABLES\n"
    "  local svc = cls and cls['']\n"
    "  if not svc then return false, 'global store unavailable' end\n"
    "  local t, m = type(value), nil\n"
    "  if t == 'boolean' then m = 'SetVariableBool'\n"
    "  elseif t == 'number' then\n"
    "    if value ~= value or value == math.huge or value == -math.huge then\n"
    "      return false, 'unsupported value: ' .. tostring(value)\n"
    "    end\n"
    "    if value == math.floor(value) then m = 'SetVariableInt'\n"
    "    else return false, 'global store has no float setter' end\n"
    "  else return false, 'unsupported value type: ' .. t end\n"
    "  local ok, e = pcall(CppCall, svc, m, name, value)\n"
    "  if ok then return true, m end\n"
    "  return false, tostring(e)\n"
    "end\n"
    // --- DBH.Game ------------------------------------------------------------
    // Read-only lifecycle state plus GUID-keyed variable access. Lifecycle
    // events are queued by the CppCall detour (hook bit 32); chapter/checkpoint
    // identity comes from the engine's own save-path strings
    // ("Game/Chapters/..." and "Game/Checkpoints/...").
    "DBH.Game = DBH.Game or {}\n"
    "local G = DBH.Game\n"
    "G._subs = G._subs or {}\n"
    "local function game_state()\n"
    "  local t = parse_kv(text(gamestate))\n"
    "  t.chapter = (t.chapter ~= '' and t.chapter or nil)\n"
    "  t.checkpoint = (t.checkpoint ~= '' and t.checkpoint or nil)\n"
    "  t.scene_active = t.scene_active == '1'\n"
    "  t.scan = t.scan == '1'\n"
    "  t.paused = t.paused == '1'\n"
    "  t.subscene = tonumber(t.subscene) or 0\n"
    "  t.frame = tonumber(t.frame) or 0\n"
    "  t.generation = tonumber(t.generation) or 0\n"
    "  return t\n"
    "end\n"
    "function G.GetState() return game_state() end\n"
    "function G.GetChapterId() return game_state().chapter end\n"
    "function G.GetCheckpoint() return game_state().checkpoint end\n"
    // In this build GM strSceneName is the chapter label; a distinct sub-scene
    // name is a Lua chunk name and is not exposed through CppCall.
    "function G.GetSceneName() return game_state().chapter end\n"
    "function G.IsSceneActive() return game_state().scene_active end\n"
    "function G.IsScanMode() return game_state().scan end\n"
    "function G.IsPaused() return game_state().paused end\n"
    "function G._drain(cap)\n"
    "  local out = {}\n"
    "  local s = text(gamedrain, tostring(cap or 32))\n"
    "  for line in s:gmatch('[^\\n]+') do\n"
    "    local ty, fr, a, b = line:match('^([^\\t]*)\\t([^\\t]*)\\t([^\\t]*)\\t(.*)$')\n"
    "    if ty then\n"
    "      out[#out + 1] = { type = ty, frame = tonumber(fr) or 0,\n"
    "        arg = (a ~= '' and a or nil), arg2 = (b ~= '' and b or nil) }\n"
    "    end\n"
    "  end\n"
    "  return out\n"
    "end\n"
    "function G.OnEvent(fn)\n"
    "  if type(fn) ~= 'function' then return nil end\n"
    "  local name = DBH._loading\n"
    "  if type(name) ~= 'string' then name = '<anonymous>' end\n"
    "  local m = G._subs[name]\n"
    "  if not m then m = {} G._subs[name] = m end\n"
    "  m[#m + 1] = fn\n"
    "  interest()\n"
    "  return #m\n"
    "end\n"
    // --- DBH.Game.Vars -------------------------------------------------------
    // GUID-keyed access to GC_VARIABLE_CONTAINER, the service the game scripts
    // use for relationship scores. The GUIDs and holder-object names are
    // identifiers copied from the shipped relation/deviance scripts; no script
    // bodies are shipped. The container is resolved at call time because the
    // QDScript.GO_* globals do not exist yet when mods load.
    "G.Vars = G.Vars or {}\n"
    "local V = G.Vars\n"
    "V.Entries = V.Entries or {\n"
    "  ['connor_hank'] = { score='173686f9-8215-45ac-8300-3e9881b1e0f9',\n"
    "    threshold='190aa841-1a3c-4462-b0b2-73c9d554c817',\n"
    "    tier='c5624f11-7b95-4d77-ab5a-2bdf7607801a',\n"
    "    flag='f1469e5d-bc54-42db-8d8f-0cef322d98f1', holder='GO_c368f8ca69bd9565' },\n"
    "  ['connor_amanda'] = { score='33d02dc6-63e1-4df5-a43c-e3d953e01aef',\n"
    "    threshold='50cc4957-876e-44c1-80a7-c3e02a80f273',\n"
    "    tier='3178722d-d49c-46fc-aec5-7ebb7d38e299',\n"
    "    flag='cf4c1412-efc6-4b07-9046-d1d51f9eb34b', holder='GO_86de058a9b2d12c5' },\n"
    "  ['connor_deviance'] = { score='07695043-4041-4776-9e8b-150918b91ce9',\n"
    "    threshold='b0df1e8c-96f4-47c8-9cf0-2adb7c342382',\n"
    "    tier='2600c217-6bc3-4388-b36a-1f6bedda2d2c',\n"
    "    flag='60ff2629-522e-426c-9cbc-829a0263fbab', holder='GO_c44205f6fd2c91af' },\n"
    "  ['kara_alice'] = { score='87ecdb48-f64b-4f18-a90a-9e6d97e33fce',\n"
    "    threshold='fb8c83b8-2652-4bd7-ae6b-39f7552b68a5',\n"
    "    tier='569db1e3-ff95-4dd7-96df-6ea012ebd8bb',\n"
    "    flag='c7083f8c-5347-4ea2-aab6-fc6a837bc4cd', holder='GO_155349ad80e9b79f' },\n"
    "  ['kara_luther'] = { score='8633732f-b728-423f-8366-d963d14aa284',\n"
    "    threshold='ce006906-f55a-4dd7-8d42-f4a37c4bbc26',\n"
    "    tier='6bc940b5-71bc-4756-906b-0a048cd6cccc',\n"
    "    flag='35466112-2b56-4e0a-9bf3-1b8ef9620cb6', holder='GO_33accccf113d52ff' },\n"
    "  ['markus_josh'] = { score='838c1ed9-a75c-46b0-a735-120a9ca4ca92',\n"
    "    threshold='c83ddc6f-b42c-4f32-b212-744f6fec8c39',\n"
    "    tier='236c730d-aa87-4101-b7f0-1964aca5ca78',\n"
    "    flag='afea1040-3097-4ca6-b63b-8e5237104e8b', holder='GO_b6f235d10252856a' },\n"
    "  ['markus_north'] = { score='0a361a3d-4cfb-4cbd-abb1-950d8d724b0e',\n"
    "    threshold='4b6a812f-9dee-42b6-ba0b-74ce1f3d89d6',\n"
    "    tier='e15bdb40-b70b-4ffd-8453-0060f08e8fc3',\n"
    "    flag='c572baf6-b289-41fd-8ff2-9ec3450f626b', holder='GO_c342b3f33affdfd5' },\n"
    "  ['markus_simon'] = { score='eb49d44e-43ef-46be-a2e8-accff3b29528',\n"
    "    threshold='441a7c90-5791-4df9-a882-f5361e99f4fb',\n"
    "    tier='13b678b7-8fe5-4942-b444-7738f6235e41',\n"
    "    flag='d3172bce-906e-49c7-acd3-0b8b1011889e', holder='GO_cdf9039ae99e5882' },\n"
    "}\n"
    "local rel_aliases = { hank='connor_hank', amanda='connor_amanda',\n"
    "  deviance='connor_deviance', alice='kara_alice', luther='kara_luther',\n"
    "  josh='markus_josh', north='markus_north', simon='markus_simon' }\n"
    "local score_obj = 'GO_15d77ed32e94a855'\n"
    "local flag_obj = 'GO_9494ac0ff3da2456'\n"
    "local function vars_svc()\n"
    "  if type(QDScript) ~= 'table' then return nil end\n"
    "  local c = QDScript.GC_VARIABLE_CONTAINER\n"
    "  if type(c) ~= 'table' then return nil end\n"
    "  return c['']\n"
    "end\n"
    "local function vars_obj(ref)\n"
    "  if ref == nil then return nil end\n"
    "  if type(ref) ~= 'string' then return ref end\n"
    "  if type(QDScript) ~= 'table' then return nil end\n"
    "  local go = QDScript[ref]\n"
    "  if type(go) ~= 'table' then return nil end\n"
    "  return go['']\n"
    "end\n"
    "local function vars_ready()\n"
    // Engine CppCall is not safe while mods are still loading: the bridge is
    // bootstrapping inside the CppCall detour, and a mod top-level chunk that
    // calls CppCall there wedges the Lua thread (observed live: the log stops
    // and the game keeps rendering but never ticks). Fail cleanly instead.
    "  if DBH._booting then\n"
    "    if not DBH._boot_warn then\n"
    "      DBH._boot_warn = true\n"
    "      DBH.Log('DBH.Game.Vars: not available during mod load; call it from ' ..\n"
    "        'DBH.OnFrame/DBH.Game.OnEvent instead')\n"
    "    end\n"
    "    return false\n"
    "  end\n"
    "  return true\n"
    "end\n"
    "local function vars_get(guid, obj, method)\n"
    "  if not vars_ready() then return nil end\n"
    "  local svc = vars_svc()\n"
    "  if not svc or type(guid) ~= 'string' then return nil end\n"
    "  local o = vars_obj(obj)\n"
    "  if o == nil then return nil end\n"
    "  local ok, v = pcall(CppCall, svc, method, guid, o)\n"
    "  if ok then return v end\n"
    "  return nil\n"
    "end\n"
    // Setters take (guid, value, obj) while getters take (guid, obj); the
    // engine's own scripts are the reference for that asymmetry.
    "local function vars_set(guid, obj, method, value)\n"
    "  if not vars_ready() then return false, 'not available during mod load' end\n"
    "  local svc = vars_svc()\n"
    "  if not svc then return false, 'variable container unavailable' end\n"
    "  if type(guid) ~= 'string' then return false, 'guid must be a string' end\n"
    "  local o = vars_obj(obj)\n"
    "  if o == nil then return false, 'holder object unavailable' end\n"
    "  local ok, e = pcall(CppCall, svc, method, guid, value, o)\n"
    "  if ok then return true end\n"
    "  return false, tostring(e)\n"
    "end\n"
    "function V.GetFloat(guid, obj) return vars_get(guid, obj, 'GetVariableFloat') end\n"
    "function V.GetInt(guid, obj) return vars_get(guid, obj, 'GetVariableInt') end\n"
    "function V.GetBool(guid, obj) return vars_get(guid, obj, 'GetVariableBool') end\n"
    "function V.GetString(guid, obj) return vars_get(guid, obj, 'GetVariableString') end\n"
    "function V.SetFloat(guid, obj, value)\n"
    "  if type(value) ~= 'number' then return false, 'value must be a number' end\n"
    "  return vars_set(guid, obj, 'SetVariableFloat', value)\n"
    "end\n"
    "function V.SetInt(guid, obj, value)\n"
    "  if type(value) ~= 'number' then return false, 'value must be a number' end\n"
    "  return vars_set(guid, obj, 'SetVariableInt', math.floor(value))\n"
    "end\n"
    "function V.SetBool(guid, obj, value)\n"
    "  if type(value) ~= 'boolean' then return false, 'value must be a boolean' end\n"
    "  return vars_set(guid, obj, 'SetVariableBool', value)\n"
    "end\n"
    "function V.SetString(guid, obj, value)\n"
    "  if type(value) ~= 'string' then return false, 'value must be a string' end\n"
    "  return vars_set(guid, obj, 'SetVariableString', value)\n"
    "end\n"
    // Untyped convenience: typed getters are unambiguous; Get tries each type in
    // turn. A number is written as Int when it is integral, so use SetFloat for
    // relationship scores.
    "function V.Get(guid, obj)\n"
    "  local v = V.GetFloat(guid, obj)\n"
    "  if v ~= nil then return v end\n"
    "  v = V.GetInt(guid, obj)\n"
    "  if v ~= nil then return v end\n"
    "  v = V.GetBool(guid, obj)\n"
    "  if v ~= nil then return v end\n"
    "  return V.GetString(guid, obj)\n"
    "end\n"
    "function V.Set(guid, obj, value)\n"
    "  local t = type(value)\n"
    "  if t == 'boolean' then return V.SetBool(guid, obj, value) end\n"
    "  if t == 'string' then return V.SetString(guid, obj, value) end\n"
    "  if t ~= 'number' then return false, 'unsupported value type: ' .. t end\n"
    "  if value ~= value or value == math.huge or value == -math.huge then\n"
    "    return false, 'value must be finite'\n"
    "  end\n"
    "  if value == math.floor(value) then return V.SetInt(guid, obj, value) end\n"
    "  return V.SetFloat(guid, obj, value)\n"
    "end\n"
    "local function rel_entry(id)\n"
    "  if type(id) ~= 'string' then return nil end\n"
    "  return V.Entries[rel_aliases[id] or id]\n"
    "end\n"
    "function V.RelationIds()\n"
    "  local out = {}\n"
    "  for id in pairs(V.Entries) do out[#out + 1] = id end\n"
    "  table.sort(out)\n"
    "  return out\n"
    "end\n"
    "function V.GetEntry(id)\n"
    "  local e = rel_entry(id)\n"
    "  if not e then return nil end\n"
    "  local t = {}\n"
    "  for k, v in pairs(e) do t[k] = v end\n"
    "  t.id = rel_aliases[id] or id\n"
    "  return t\n"
    "end\n"
    "function V.GetRelation(id)\n"
    "  local e = rel_entry(id)\n"
    "  if not e then return nil end\n"
    "  return V.GetFloat(e.score, score_obj)\n"
    "end\n"
    "function V.SetRelation(id, value)\n"
    "  local e = rel_entry(id)\n"
    "  if not e then return false, 'unknown relation' end\n"
    "  if type(value) ~= 'number' then return false, 'value must be a number' end\n"
    "  local ok, err = V.SetFloat(e.score, score_obj, value)\n"
    "  if not ok then return false, err end\n"
    // The engine keeps the previous score in the threshold variable for its UI
    // delta; mirror that so the next script read sees a consistent pair.
    "  V.SetFloat(e.threshold, e.holder, value)\n"
    "  return true\n"
    "end\n"
    "function V.AddRelation(id, delta)\n"
    "  local cur = V.GetRelation(id)\n"
    "  if cur == nil then return false, 'relation unavailable' end\n"
    "  return V.SetRelation(id, cur + (tonumber(delta) or 0))\n"
    "end\n"
    "function V.GetRelationInfo(id)\n"
    "  local e = rel_entry(id)\n"
    "  if not e then return nil end\n"
    "  return { id = rel_aliases[id] or id,\n"
    "    score = V.GetFloat(e.score, score_obj),\n"
    "    threshold = V.GetFloat(e.threshold, e.holder),\n"
    "    tier = V.GetInt(e.tier, e.holder),\n"
    "    flag = V.GetBool(e.flag, flag_obj) }\n"
    "end\n"
    // --- DBH.Game.Camera -------------------------------------------------------
    // Two distinct objects share the options variable container:
    //   * viewport/options root (nType 4003) - the Viewport* methods;
    //   * camera director (nType 4204)      - the behavior/switch methods,
    //     reached through the shipped `opts:GetCameraDirector(1)` call.
    // The director accessor null-checks its viewport lookup; the Viewport*
    // methods do not (a missing viewport faults at +0x1F0 or +0x520). So every
    // viewport call is gated on a successful director resolve.
    "G.Camera = G.Camera or {}\n"
    "local C = G.Camera\n"
    "local CAM_VIEW_GUID = '3980c151-6b07-4f42-b70e-70c1e167a021'\n"
    "local function cam_svc()\n"
    "  if type(QDScript) ~= 'table' then return nil end\n"
    "  local c = QDScript.GC_VARIABLE_CONTAINER\n"
    "  if type(c) ~= 'table' then return nil end\n"
    "  return c['']\n"
    "end\n"
    "local function cam_root()\n"
    "  if type(QDScript) ~= 'table' then return nil end\n"
    "  local t = QDScript.GO_4d4a19cbbd3d106e\n"
    "  if type(t) ~= 'table' then return nil end\n"
    "  return t['']\n"
    "end\n"
    "local function cam_boot_guard()\n"
    "  if DBH._booting then\n"
    "    if not DBH._boot_warn then\n"
    "      DBH._boot_warn = true\n"
    "      DBH.Log('DBH.Game.Camera: not available during mod load; call it from ' ..\n"
    "        'DBH.OnFrame/DBH.Game.OnEvent instead')\n"
    "    end\n"
    "    return false\n"
    "  end\n"
    "  return true\n"
    "end\n"
    "local function cam_view()\n"
    "  local svc, root = cam_svc(), cam_root()\n"
    "  if not svc or not root then return nil end\n"
    "  local ok, ci = pcall(CppCall, svc, 'GetVariableComInstance', CAM_VIEW_GUID, root)\n"
    "  if not ok then return nil end\n"
    "  return ci\n"
    "end\n"
    "local function cam_method(ci, name)\n"
    "  if not ci then return nil end\n"
    "  local mt = getmetatable(ci)\n"
    "  if type(mt) ~= 'table' then return nil end\n"
    "  local fn = mt[name]\n"
    "  if type(fn) ~= 'function' then return nil end\n"
    "  return fn\n"
    "end\n"
    "local function cam_info(ci)\n"
    "  if not ci then return nil end\n"
    "  local out = {}\n"
    "  local keys = { 'GetName', 'GetType', 'GetID' }\n"
    "  for i = 1, #keys do\n"
    "    local fn = cam_method(ci, keys[i])\n"
    "    if fn then\n"
    "      local ok, v = pcall(fn, ci)\n"
    "      if ok then out[keys[i]] = v end\n"
    "    end\n"
    "  end\n"
    "  return out\n"
    "end\n"
    // A valid gameplay state is an identity pair, not just two non-nil
    // userdata. GetCameraDirector(1) returns a wrapper for whatever 4003
    // component is current; on the chapter-load 'GM Display' viewport that
    // wrapper has no usable name/type/id and the Viewport* handlers fault.
    "local function cam_valid(view, dir, vi, di)\n"
    "  if not view or not dir or not vi or not di then return false end\n"
    "  if vi.GetType ~= 4003 or vi.GetID ~= -1 then return false end\n"
    "  if di.GetType ~= 4204 then return false end\n"
    "  if type(di.GetName) ~= 'string' or #di.GetName == 0 then return false end\n"
    "  return true\n"
    "end\n"
    "local function cam_id(t)\n"
    "  if not t then return 'nil' end\n"
    "  return tostring(t.GetName) .. '/' .. tostring(t.GetType) .. '/' .. tostring(t.GetID)\n"
    "end\n"
    "local cam_last_sig = nil\n"
    "local function cam_log_state(view, dir, valid, vi, di)\n"
    "  local sig = type(view) .. ':' .. cam_id(vi) .. '|' .. type(dir) .. ':' ..\n"
    "    cam_id(di) .. '|' .. tostring(valid)\n"
    "  if sig == cam_last_sig then return end\n"
    "  cam_last_sig = sig\n"
    "  DBH.Log('DBH.Game.Camera: state view=' .. type(view) .. '/' .. cam_id(vi) ..\n"
    "    ' dir=' .. type(dir) .. '/' .. cam_id(di) .. ' valid=' .. tostring(valid) ..\n"
    "    ' (want view 4003/-1, dir 4204/named)')\n"
    "  if DBH.LogFlush then DBH.LogFlush() end\n"
    "end\n"
    // One resolve per frame. The cache holds the validated pair and the raw
    // identities, so IsReady() and every viewport method see the same answer.
    "local cam_frame, cam_view_ci, cam_dir_ci = nil, nil, nil\n"
    "local cam_valid_flag, cam_view_info, cam_dir_info = false, nil, nil\n"
    "local function cam_state()\n"
    "  local f = DBH._frame\n"
    "  if f ~= nil and cam_frame == f then\n"
    "    return cam_view_ci, cam_dir_ci, cam_valid_flag, cam_view_info, cam_dir_info\n"
    "  end\n"
    "  local view = cam_view()\n"
    "  local dir = nil\n"
    "  local vi, di, valid = nil, nil, false\n"
    "  if view then\n"
    "    local ok, d = pcall(function() return view:GetCameraDirector(1) end)\n"
    "    if ok then dir = d end\n"
    "    vi = cam_info(view)\n"
    "    if dir then di = cam_info(dir) end\n"
    "    valid = cam_valid(view, dir, vi, di)\n"
    "  end\n"
    "  cam_log_state(view, dir, valid, vi, di)\n"
    "  if f ~= nil then\n"
    "    cam_frame, cam_view_ci, cam_dir_ci = f, view, dir\n"
    "    cam_valid_flag, cam_view_info, cam_dir_info = valid, vi, di\n"
    "  end\n"
    "  return view, dir, valid, vi, di\n"
    "end\n"
    "function C.IsReady()\n"
    "  if not cam_boot_guard() then return false end\n"
    "  local _, _, valid = cam_state()\n"
    "  return valid\n"
    "end\n"
    "function C.GetViewportInfo()\n"
    "  if not cam_boot_guard() then return nil end\n"
    "  local _, _, _, vi = cam_state()\n"
    "  return vi\n"
    "end\n"
    "function C.GetDirectorInfo()\n"
    "  if not cam_boot_guard() then return nil end\n"
    "  local _, _, _, _, di = cam_state()\n"
    "  return di\n"
    "end\n"
    // Director methods (4204), not viewport methods.
    "function C.GetBehavior()\n"
    "  if not cam_boot_guard() then return nil end\n"
    "  local _, dir, valid = cam_state()\n"
    "  if not valid then return nil end\n"
    "  local fn = cam_method(dir, 'SwitchBehaviorGetIndex')\n"
    "  if not fn then return nil end\n"
    "  local ok, v = pcall(fn, dir)\n"
    "  if ok then return v end\n"
    "  return nil\n"
    "end\n"
    "function C.SwitchNext()\n"
    "  if not cam_boot_guard() then return false end\n"
    "  local _, dir, valid = cam_state()\n"
    "  if not valid then return false end\n"
    "  local fn = cam_method(dir, 'SwitchNextBehavior')\n"
    "  if not fn then return false end\n"
    "  return pcall(fn, dir)\n"
    "end\n"
    "function C.SwitchPrev()\n"
    "  if not cam_boot_guard() then return false end\n"
    "  local _, dir, valid = cam_state()\n"
    "  if not valid then return false end\n"
    "  local fn = cam_method(dir, 'SwitchPrevBehavior')\n"
    "  if not fn then return false end\n"
    "  return pcall(fn, dir)\n"
    "end\n"
    // Viewport reads/writes use index 1 (same shape as GetCameraDirector(1)).
    "function C.GetCamFOV()\n"
    "  if not cam_boot_guard() then return nil end\n"
    "  local view, _, valid = cam_state()\n"
    "  if not valid then return nil end\n"
    "  local fn = cam_method(view, 'ViewportGetCamFOV')\n"
    "  if not fn then return nil end\n"
    "  local ok, v = pcall(fn, view, 1)\n"
    "  if ok then return v end\n"
    "  return nil\n"
    "end\n"
    "function C.GetCameraPosition()\n"
    "  if not cam_boot_guard() then return nil end\n"
    "  local view, _, valid = cam_state()\n"
    "  if not valid then return nil end\n"
    "  local fn = cam_method(view, 'ViewportGetCameraPosition')\n"
    "  if not fn then return nil end\n"
    "  local ok, v = pcall(fn, view, 1)\n"
    "  if ok then return v end\n"
    "  return nil\n"
    "end\n"
    "function C.GetCameraBehavior()\n"
    "  if not cam_boot_guard() then return nil end\n"
    "  local view, _, valid = cam_state()\n"
    "  if not valid then return nil end\n"
    "  local fn = cam_method(view, 'ViewportGetCameraBehavior')\n"
    "  if not fn then return nil end\n"
    "  local ok, v = pcall(fn, view, 1)\n"
    "  if ok then return v end\n"
    "  return nil\n"
    "end\n"
    "function C.SetBehavior(index)\n"
    "  if not cam_boot_guard() then return false, 'not available during mod load' end\n"
    "  if type(index) ~= 'number' then return false, 'index must be number' end\n"
    "  local view, _, valid = cam_state()\n"
    "  if not valid then return false, 'camera not ready' end\n"
    "  local fn = cam_method(view, 'ViewportSetCameraBehavior')\n"
    "  if not fn then return false, 'ViewportSetCameraBehavior unavailable' end\n"
    "  local ok, e = pcall(fn, view, 1, index)\n"
    "  if not ok then return false, tostring(e) end\n"
    "  return true\n"
    "end\n"
    // Freecam is a viewport method. It is the call that crashed the timer mod at
    // exe+0x84130d when viewport 1 was absent, so it gets the same cam_state()
    // gate. IsFreeCam() reports the last successful command; IsReady() says
    // whether that report is meaningful right now. There is deliberately no
    // automatic disable on scene transitions - the mod owns that policy.
    "local freecam_on = false\n"
    "function C.IsFreeCam()\n"
    "  return freecam_on\n"
    "end\n"
    "function C.SetFreeCam(enabled)\n"
    "  if not cam_boot_guard() then return false, 'not available during mod load' end\n"
    "  if type(enabled) ~= 'boolean' then return false, 'enabled must be boolean' end\n"
    "  local view, _, valid = cam_state()\n"
    "  if not valid then return false, 'camera not ready' end\n"
    "  local method = enabled and 'ViewportMakeFreeCam' or 'ViewportDisableFreeCam'\n"
    "  local fn = cam_method(view, method)\n"
    "  if not fn then return false, method .. ' unavailable' end\n"
    "  local ok, e = pcall(fn, view, 1)\n"
    "  if not ok then return false, tostring(e) end\n"
    "  freecam_on = enabled\n"
    "  return true\n"
    "end\n"
    // Frame dispatch. Defined once here rather than rebuilt per frame: the tick
    // chunk then only has to say `DBH._tick(<frame>)`, so the loop is parsed
    // once at bootstrap instead of ~60 times a second. Every callback stays
    // isolated in its own pcall and is bracketed by _enter_mod/_leave_mod, so a
    // CppCall it issues is recognised as mod-issued (and a fault inside the
    // engine becomes a Lua error instead of a crash). A failing callback is
    // reported once per session, not once per frame.
    "local snap_mods, snap_audio, snap_game = {}, {}, {}\n"
    "local function dbh_keys(t, out)\n"
    "  local n = 0\n"
    "  for k in pairs(t) do n = n + 1; out[n] = k end\n"
    "  for i = n + 1, #out do out[i] = nil end\n"
    "  return n\n"
    "end\n"
    "function DBH._tick(f)\n"
    "  if not DBH._mods then return end\n"
    "  DBH._frame = f\n"
    "  DBH._errs = DBH._errs or {}\n"
    // Drain native audio posts before OnFrame, but only when someone subscribed:
    // the ring cursor is advanced by the drain, so an idle session pays nothing.
    "  if DBH.Audio and next(DBH.Audio._subs) ~= nil then\n"
    "    local posts = DBH.Audio._drain(32)\n"
    "    if #posts > 0 then\n"
    "      local sn = dbh_keys(DBH.Audio._subs, snap_audio)\n"
    "      for si = 1, sn do\n"
    "        local name = snap_audio[si]\n"
    "        local list = DBH.Audio._subs[name]\n"
    "        if list then\n"
    "          for i = 1, #list do\n"
    "            DBH._enter_mod()\n"
    "            local prev = DBH._loading\n"
    "            DBH._loading = name\n"
    "            for j = 1, #posts do\n"
    "              local ok, e = pcall(list[i], posts[j])\n"
    "              if not ok then\n"
    "                local k = name .. '#post#' .. i\n"
    "                if not DBH._errs[k] then\n"
    "                  DBH._errs[k] = true\n"
    "                  DBH.Log('DBH.Audio.OnPost[' .. name .. '] callback ' .. i ..\n"
    "                    ' error (reported once): ' .. tostring(e))\n"
    "                end\n"
    "              end\n"
    "            end\n"
    "            DBH._loading = prev\n"
    "            DBH._leave_mod()\n"
    "          end\n"
    "        end\n"
    "      end\n"
    "    end\n"
    "  end\n"
    // DBH.Game events are queued by the CppCall detour, so they are independent
    // of OnFrame subscribers. Dispatch them with the same per-mod isolation.
    "  if DBH.Game and next(DBH.Game._subs) ~= nil then\n"
    "    local evs = DBH.Game._drain(32)\n"
    "    if #evs > 0 then\n"
    "      local gn = dbh_keys(DBH.Game._subs, snap_game)\n"
    "      for gi = 1, gn do\n"
    "        local name = snap_game[gi]\n"
    "        local list = DBH.Game._subs[name]\n"
    "        if list then\n"
    "          for i = 1, #list do\n"
    "            DBH._enter_mod()\n"
    "            local prev = DBH._loading\n"
    "            DBH._loading = name\n"
    "            for j = 1, #evs do\n"
    "              local ok, e = pcall(list[i], evs[j])\n"
    "              if not ok then\n"
    "                local k = name .. '#game#' .. i\n"
    "                if not DBH._errs[k] then\n"
    "                  DBH._errs[k] = true\n"
    "                  DBH.Log('DBH.Game.OnEvent[' .. name .. '] callback ' .. i ..\n"
    "                    ' error (reported once): ' .. tostring(e))\n"
    "                end\n"
    "              end\n"
    "            end\n"
    "            DBH._loading = prev\n"
    "            DBH._leave_mod()\n"
    "          end\n"
    "        end\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "  local mn = dbh_keys(DBH._mods, snap_mods)\n"
    "  for mi = 1, mn do\n"
    "    local name = snap_mods[mi]\n"
    "    local list = DBH._mods[name]\n"
    "    if list then\n"
    "      for i = 1, #list do\n"
    "        DBH._enter_mod()\n"
    "        local prev = DBH._loading\n"
    "        DBH._loading = name\n"
    "        local ok, e = pcall(list[i], f)\n"
    "        DBH._loading = prev\n"
    "        DBH._leave_mod()\n"
    "        if not ok then\n"
    "          local k = name .. '#' .. i\n"
    "          if not DBH._errs[k] then\n"
    "            DBH._errs[k] = true\n"
    "            DBH.Log('DBH.OnFrame[' .. name .. '] callback ' .. i ..\n"
    "              ' error (reported once): ' .. tostring(e))\n"
    "          end\n"
    "        end\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "end\n"
    // Mods are loaded next, still inside this bootstrap. Keep the flag set
    // until LoadMods finishes so DBH.Game.Vars cannot issue a CppCall from a
    // mod's top-level chunk.
    "DBH._booting = true\n"
    "return true\n";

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
  // No mod ever registered OnFrame/OnPost: skip the chunk load and the call.
  if (g_callback_interest.load(std::memory_order_relaxed) == 0) {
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
// itself is: as generated Lua source. A mod reads DBH._owners as plain data and
// calls DBH.Handle/OwnerFor to turn the addresses into real handles.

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
const char* const kModEnvSrc =
    "local f = ...\n"
    "local env = setmetatable({}, { __index = _G })\n"
    "env._G = env\n"
    "local cppclear, cppfaulted = DBH._cpp_clear, DBH._cpp_faulted\n"
    "local real_call = _G.CppCall\n"
    // Pack with an explicit count so trailing/middle nils in a multi-return
    // survive the round-trip; `{ real_call(...) }` would collapse them.
    "local function pack(...) return { n = select('#', ...), ... } end\n"
    "env.CppCall = function(...)\n"
    "  cppclear()\n"
    "  local r = pack(real_call(...))\n"
    "  if cppfaulted() then cppclear()\n"
    "    error('DBH: CppCall faulted inside the engine', 2)\n"
    "  end\n"
    "  return unpack(r, 1, r.n)\n"
    "end\n"
    "setfenv(f, env)\n"
    "return f()\n";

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
