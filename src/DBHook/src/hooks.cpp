#include "hooks.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "audio.h"
#include "config.h"
#include "event_bus.h"
#include "guard.h"
#include "hook_engine.h"
#include "log.h"
#include "lua_abi.h"
#include "lua_bridge.h"
#include "music_events.h"
#include "process_util.h"

// The detours. Two shapes are used:
//
//   * function-entry hooks (frame dispatcher, Luna SendEvent) are ordinary C
//     detours: they take the register arguments, run the observer, call the
//     trampoline and forward its result. Safe because both take their arguments
//     in registers and return at most a register value.
//
//   * the mid-function task-advance site and the arity-unknown GCP_SCRIPT_EVENT
//     registrar use the assembly thunks in thunks.S, which preserve the exact
//     caller frame and jump (never return) into the trampoline.
//
// Every observer publishes through the event bus inside GuardRun(), so a fault
// in DBHook (or a misbehaving subscriber) is trapped instead of taking the
// game down.

namespace dbh {
namespace {

using DispatcherFn = void* (*)(void*);
using SendEventFn = int (*)(void*);
using CppCallFn = int (*)(void*);
using LuaLoadFn = int (*)(void* L, void* reader, void* data, const char* chunkname);

void* g_dispatcher_trampoline = nullptr;
void* g_send_event_trampoline = nullptr;
void* g_cpp_call_trampoline = nullptr;
void* g_lua_load_trampoline = nullptr;

std::atomic<std::uint64_t> g_frame_count{0};
std::atomic<std::uint64_t> g_task_count{0};
std::atomic<std::uint64_t> g_script_event_count{0};
std::atomic<std::uint64_t> g_cpp_call_count{0};
// lua_load script-load trace (M2). g_lua_load_count counts every intercepted
// load; g_lua_load_logged caps the per-load log lines so a script storm cannot
// flood the log.
std::atomic<std::uint64_t> g_lua_load_count{0};
std::atomic<std::uint64_t> g_lua_load_logged{0};

// Last engine frame seen by the dispatcher detour. The per-task detour reads
// this instead of touching the scheduler, so the task path does no memory
// validation (no VirtualQuery) on the hot 144-per-frame path.
std::atomic<std::uint32_t> g_cached_frame{0};

// --- Main-thread breadcrumb -------------------------------------------------
// When the frame counter freezes, the main thread is stuck somewhere the guard
// cannot see: an engine deadlock, a GPU wait, or a mod of ours. A stack walk is
// not available (WER collects no dump for a hang), so the main thread publishes
// a one-line description of what it is doing and the watchdog reports the last
// one. Single writer (the main thread) / single reader (the watchdog): the
// writer fills the idle slot and then publishes the index, so the slot the
// reader picked is not the one being written.
enum : std::uint32_t {
  kActionNone = 0,
  kActionFrameDispatch,
  kActionTaskAdvance,
  kActionCppCall,
  kActionVarProbe,
  kActionSendEvent,
  kActionRegistrar,
};

const char* ActionName(std::uint32_t kind) {
  switch (kind) {
    case kActionNone: return "none";
    case kActionFrameDispatch: return "frame-dispatcher";
    case kActionTaskAdvance: return "task-advance";
    case kActionCppCall: return "cpp-call";
    case kActionVarProbe: return "variable-probe";
    case kActionSendEvent: return "send-event";
    case kActionRegistrar: return "script-event-registrar";
    default: return "none";
  }
}

struct MainAction {
  std::uint32_t frame;
  std::uint32_t kind;
  std::uintptr_t svc;
  char method[32];
};

MainAction g_main_action[2];
std::atomic<std::uint32_t> g_main_action_slot{0};
std::atomic<std::uint64_t> g_main_action_count{0};

void PublishMainAction(std::uint32_t kind, std::uintptr_t svc, const char* method) {
  const std::uint32_t next = g_main_action_slot.load(std::memory_order_relaxed) ^ 1u;
  MainAction& a = g_main_action[next];
  a.frame = g_cached_frame.load(std::memory_order_relaxed);
  a.kind = kind;
  a.svc = svc;
  if (method != nullptr) {
    std::size_t n = 0;
    while (n < sizeof(a.method) - 1 && method[n] != '\0') {
      a.method[n] = method[n];
      ++n;
    }
    a.method[n] = '\0';
  } else {
    a.method[0] = '\0';
  }
  g_main_action_slot.store(next, std::memory_order_release);
  g_main_action_count.fetch_add(1, std::memory_order_relaxed);
}

Event MakeEvent(std::uint32_t type, std::uint64_t frame, std::uint32_t task, void* data) {
  Event ev{};
  ev.type = type;
  ev.frame = frame;
  ev.task = task;
  ev.data = data;
  return ev;
}

void PublishBody(void* ctx) { EventsPublish(*static_cast<const Event*>(ctx)); }

// Publish with the crash guard armed; a faulting subscriber is abandoned.
void Publish(const Event& ev) {
  Event copy = ev;
  GuardRun(&PublishBody, &copy);
}

std::uint32_t FrameOf(const Runtime& rt, std::uintptr_t scheduler) {
  return ReadFrameCounter(rt, scheduler);
}

// --- CppCall argument capture ------------------------------------------------
//
// The engine's embedded Lua 5.1 has a stable ABI: `lua_State.top` is at +0x10 and
// `.base` at +0x18; a TValue is 16 bytes with its type tag at +8; a TString
// stores its length at +0x10 and its bytes at +0x18. (Confirmed from the LUA
// 5.1 `lua_tolstring` at RVA 0x6B2FE0, whose string fast-path returns
// `TString+0x18` and reads length from `TString+0x10`.)
//
// `CppCall`'s arguments are the Lua stack slots 1..(top-base)/16, shaped
// `CppCall(<service handle>, "Method", <args...>)`. We read them directly ??? no
// call back into game Lua ??? and sample 1 call in 16 so the hot path stays cheap.
//
// The census key is **(service pointer, method name, argument type pattern)**:
// argument *values* are dropped because they are per-object UUIDs and would make
// the signature space unbounded. This yields the full, bounded call surface,
// groups methods by service object, and (separately) attributes calls per
// `lua_State*`.

constexpr int kMaxCppArgs = 8;
// A varied 11-minute session produced 400 distinct signatures and overflowed the
// old cap, so the census silently dropped traffic. This table is also the
// safety oracle for "which arity does the game itself use", so it has to stay
// complete for a whole session.
constexpr int kMaxCppSigs = 2048;
constexpr unsigned kCppSampleMask = 0x0Fu;  // capture 1 call in 16

struct CppSig {
  char text[192];
  std::uint64_t count;
};
CppSig g_cpp_sigs[kMaxCppSigs];
int g_cpp_sig_count = 0;
std::uint64_t g_cpp_sig_overflow = 0;

struct StateUse {
  void* L;
  std::uint64_t count;
};
StateUse g_state_use[8];
int g_state_use_count = 0;

// Method-name-only inventory: bounded and guaranteed complete even if the
// service-keyed signature table saturates.
struct MethodUse {
  char name[56];
  std::uint64_t count;
};
MethodUse g_methods[256];
int g_method_count = 0;
std::uint64_t g_method_overflow = 0;

// Variable-name capture. For CppCall methods whose name contains "Variable",
// the first string argument is the variable *name*: stable across runs and the
// key to named reads/writes from Lua. Values are still dropped. Bounded,
// deduped, and sampled at its own (cheaper) rate.
constexpr int kMaxCppNames = 768;
constexpr unsigned kVarSampleMask = 0x03u;  // capture 1 call in 4
struct CppVarName {
  char text[192];
  std::uint64_t count;
};
CppVarName g_cpp_names[kMaxCppNames];
int g_cpp_name_count = 0;
std::uint64_t g_cpp_name_overflow = 0;

// Variable owners. The `Get/Set*Variable*` family on the script-context
// container takes `(name, owner, ...)`, and that trailing lightuserdata is a
// real game object - it is the argument that must never be guessed: passing a
// service handle where an object is expected faults the engine (see
// docs/phase3-hooks.md S18.2). So instead of inventing one, we record the owner
// the engine itself passes, keyed by (service, variable name), and hand that
// same pointer back to Lua. The pointer is captured from a call the game made,
// never synthesised.
constexpr int kMaxVarOwners = 96;
// An owner is only valid while the engine is still using it. The pointer is
// captured from a call the game made, but the *object* behind it is destroyed
// when the scene changes, and handing such a pointer back after the fact is the
// same class of mistake as fabricating one: the engine's CppCall marshaller
// takes an object argument, reads the vtable pointer at `*(owner + 8)` and calls
// through it, so a freed owner faults the game. DBH 0.6.0 did exactly that with
// an owner it had cached ~3 minutes earlier and took the session down at the
// chapter transition (docs/phase3-hooks.md S21). So a binding is only handed
// back while it is both recent enough and still structurally alive.
constexpr std::uint64_t kOwnerTtlFrames = 1800;  // ~30 s at 60 fps

struct VarOwner {
  std::uintptr_t service;
  std::uintptr_t owner;
  char name[80];
  char method[48];
  std::uint32_t hits;
  std::uint64_t last_frame;  // frame count when the engine last used it
  bool refused_logged;       // one line per binding when it stops being usable
};
VarOwner g_var_owners[kMaxVarOwners];
int g_var_owner_count = 0;
std::uint64_t g_var_owner_overflow = 0;
std::uint64_t g_var_owner_stale = 0;  // lookups refused: binding too old
std::uint64_t g_var_owner_dead = 0;   // lookups refused: owner not a live object
std::uint32_t g_var_owner_version = 0;  // bumped on every change; the bridge uses it

// The owner-liveness criterion (`FreshReadable` + `OwnerLooksLiveRaw`) lives in
// process_util so the offline probe_check test and this check share one source of
// truth for the S21 accept/reject boundary.

struct OwnerProbe {
  std::uintptr_t owner;
  bool live;
};

void OwnerProbeBody(void* ctx) {
  OwnerProbe* p = static_cast<OwnerProbe*>(ctx);
  p->live = OwnerLooksLiveRaw(p->owner);
}

// The probe reads memory we have just validated, but the object could still be
// torn down underneath us between the query and the read, so it runs inside the
// guard: a fault here has its RIP inside this module, which is exactly what
// GuardRun recovers.
bool OwnerLooksLive(std::uintptr_t owner) {
  OwnerProbe p{owner, false};
  if (!GuardRun(&OwnerProbeBody, &p)) return false;
  return p.live;
}

// The two-step usability rule - recent enough, then structurally alive - in one
// place. The boolean accessor and HookVarOwnerLookup share it; the latter needs
// stale vs dead separated for its refusal counters, hence the enum. `now` is
// passed in so a table walk reads the frame count once.
enum class OwnerState { Usable, Stale, Dead };

OwnerState ClassifyOwner(const VarOwner& e, std::uint64_t now) {
  if (e.owner == 0) return OwnerState::Dead;
  if (now > e.last_frame && (now - e.last_frame) > kOwnerTtlFrames) return OwnerState::Stale;
  if (!OwnerLooksLive(e.owner)) return OwnerState::Dead;
  return OwnerState::Usable;
}

bool OwnerUsable(const VarOwner& e) {
  return ClassifyOwner(e, HookFrameCount()) == OwnerState::Usable;
}

void RecordVarOwner(std::uintptr_t service, const char* name, std::uintptr_t owner,
                    const char* method) {
  if (name == nullptr || owner == 0) return;
  for (int i = 0; i < g_var_owner_count; ++i) {
    if (g_var_owners[i].service == service && std::strcmp(g_var_owners[i].name, name) == 0) {
      VarOwner& e = g_var_owners[i];
      if (e.owner != owner) {
        e.owner = owner;
        ++g_var_owner_version;  // a rebind is worth republishing
      }
      if (method != nullptr && std::strcmp(e.method, method) != 0) {
        std::snprintf(e.method, sizeof(e.method), "%s", method);
        ++g_var_owner_version;  // a method change is worth republishing too
      }
      ++e.hits;
      e.last_frame = HookFrameCount();
      e.refused_logged = false;
      return;
    }
  }
  if (g_var_owner_count >= kMaxVarOwners) {
    ++g_var_owner_overflow;
    return;
  }
  VarOwner& e = g_var_owners[g_var_owner_count++];
  e.service = service;
  e.owner = owner;
  std::snprintf(e.name, sizeof(e.name), "%s", name);
  std::snprintf(e.method, sizeof(e.method), "%s", (method != nullptr) ? method : "");
  e.hits = 1;
  e.last_frame = HookFrameCount();
  e.refused_logged = false;
  ++g_var_owner_version;
}

// Return-value harvest. Lua 5.1 takes a C function's results from the top of the
// stack, so after the trampoline the first result sits at `top - ret * 16` -
// which is *not* where the 0.6.0/0.6.1 harvest looked (`base + nargs * 16`): this
// engine's handler collapses the arguments instead of leaving them under the
// results, so that rule never matched and nothing was ever harvested. Logging
// what the engine's *own* read of a variable returned is ground truth for
// anything we later read ourselves.
constexpr int kMaxCppRets = 128;
struct CppRet {
  char key[160];
  char value[48];
  std::uint32_t changes;
  bool used;
};
CppRet g_cpp_rets[kMaxCppRets];
int g_cpp_ret_count = 0;
std::uint64_t g_cpp_ret_overflow = 0;

std::mutex& CppSigMutex() {
  static std::mutex m;
  return m;
}

void AppendLiteral(char* out, std::size_t cap, std::size_t& used, const char* s) {
  for (; *s != '\0' && used + 1 < cap; ++s) {
    const unsigned char c = static_cast<unsigned char>(*s);
    out[used++] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
  }
}

bool ReadTag(std::uintptr_t tv, std::uint32_t& tt) {
  return SafeReadU32(tv + lua::kTValueTypeOffset, tt);
}

// Short human name for a Lua 5.1 value tag.
const char* TagName(std::uint32_t tt) {
  switch (tt) {
    case lua::kTNil: return "nil";
    case lua::kTBool: return "bool";
    case lua::kTLightUserData: return "lud";
    case lua::kTNumber: return "num";
    case lua::kTString: return "str";
    case lua::kTTable: return "tbl";
    case lua::kTFunction: return "fn";
    case lua::kTUserData: return "ud";
    case lua::kTThread: return "thr";
    default: return "?";
  }
}

void AppendTypeTag(std::uintptr_t tv, char* out, std::size_t cap, std::size_t& used) {
  std::uint32_t tt = 0;
  if (!ReadTag(tv, tt)) {
    AppendLiteral(out, cap, used, "<err>");
    return;
  }
  char buf[16];
  std::snprintf(buf, sizeof(buf), "<%s>", TagName(tt));
  AppendLiteral(out, cap, used, buf);
}

// Copy a string TValue's bytes (up to `max`) into `out` as a NUL-terminated,
// sanitized string. Returns false when the slot is not a string.
bool ReadStringValue(std::uintptr_t tv, char* out, std::size_t max) {
  std::uint32_t tt = 0;
  if (!ReadTag(tv, tt) || tt != lua::kTString) return false;
  out[0] = '\0';
  std::uintptr_t ts = 0;
  if (!SafeReadPtr(tv, ts) || ts == 0) return true;
  std::uintptr_t len = 0;
  SafeReadPtr(ts + lua::kTStringLenOffset, len);
  const std::size_t n = len > max ? max : static_cast<std::size_t>(len);
  const void* data = reinterpret_cast<const void*>(ts + lua::kTStringDataOffset);
  if (!IsReadable(data, n) || n == 0) return true;
  const char* s = static_cast<const char*>(data);
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    out[i] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
  }
  out[n] = '\0';
  return true;
}

// Hand the guard the call we are about to make. The census samples one call in
// sixteen, so it cannot name a faulting call, and the arguments of a faulting
// call live in the Lua heap - which the game's own minidumps do not capture.
// This runs on every call: a few reads and one short copy.
void NoteCrashCall(void* L, int nargs) {
  std::uintptr_t svc = 0;
  char method[48];
  method[0] = '\0';
  if (L != nullptr) {
    const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
    std::uintptr_t base = 0;
    if (SafeReadPtr(state + lua::kBaseOffset, base) && base != 0) {
      std::uint32_t tt = 0;
      std::uintptr_t v = 0;
      if (ReadTag(base, tt) && tt == lua::kTLightUserData && SafeReadPtr(base, v)) {
        svc = v;
      }
      ReadStringValue(base + lua::kTValueSize, method, sizeof(method) - 1);
    }
  }
  GuardNoteCall(svc, nargs,
                static_cast<std::uint32_t>(g_cached_frame.load(std::memory_order_relaxed)),
                method);
}

// How many arguments the running Lua C function was given. Lua sets `top` to
// `base + nargs` when it calls a C function, so this is exact at entry and is
// what the census uses. It has to be read before the call: afterwards the
// results sit above the arguments.
int CppCallArgCount(void* L) {
  if (L == nullptr) return 0;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kTopOffset, top)) return 0;
  if (!SafeReadPtr(state + lua::kBaseOffset, base)) return 0;
  if (top <= base) return 0;
  const std::intptr_t n = static_cast<std::intptr_t>((top - base) / lua::kTValueSize);
  return (n > kMaxCppArgs) ? kMaxCppArgs : static_cast<int>(n);
}

void ProbeCppCall(void* L) {
  if (L == nullptr) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kTopOffset, top)) return;
  if (!SafeReadPtr(state + lua::kBaseOffset, base)) return;
  if (top <= base) return;

  int n = static_cast<int>((top - base) / lua::kTValueSize);
  if (n <= 0) return;
  if (n > kMaxCppArgs) n = kMaxCppArgs;

  char sig[192];
  std::size_t used = 0;

  // Arg 1: the service/object handle. Keep the pointer (as lightuserdata) so
  // methods can be grouped per service; otherwise fall back to the type tag.
  const std::uintptr_t slot0 = base;
  std::uint32_t tt0 = 0;
  std::uintptr_t svc = 0;
  if (ReadTag(slot0, tt0) && tt0 == lua::kTLightUserData) {
    std::uintptr_t p = 0;
    SafeReadPtr(slot0, p);
    svc = p;
    char b[32];
    std::snprintf(b, sizeof(b), "svc=0x%llx", static_cast<unsigned long long>(p));
    AppendLiteral(sig, sizeof(sig), used, b);
  } else {
    AppendTypeTag(slot0, sig, sizeof(sig), used);
  }

  // Arg 2: the method name. Keep the name; that is the API surface.
  char method[48] = {0};
  bool have_method = false;
  if (n >= 2) {
    AppendLiteral(sig, sizeof(sig), used, " ");
    if (ReadStringValue(base + lua::kTValueSize, method, 40)) {
      have_method = method[0] != '\0';
      AppendLiteral(sig, sizeof(sig), used, "\"");
      AppendLiteral(sig, sizeof(sig), used, method);
      AppendLiteral(sig, sizeof(sig), used, "\"");
    } else {
      AppendTypeTag(base + lua::kTValueSize, sig, sizeof(sig), used);
    }
  }

  // Args 3..n: type pattern only (values are per-object ids).
  if (n > 2) {
    AppendLiteral(sig, sizeof(sig), used, " (");
    for (int i = 2; i < n; ++i) {
      if (i != 2) AppendLiteral(sig, sizeof(sig), used, ",");
      std::uint32_t tt = 0;
      ReadTag(base + static_cast<std::uintptr_t>(i) * lua::kTValueSize, tt);
      AppendLiteral(sig, sizeof(sig), used, TagName(tt));
    }
    AppendLiteral(sig, sizeof(sig), used, ")");
  }
  sig[used < sizeof(sig) ? used : sizeof(sig) - 1] = '\0';

  PublishMainAction(kActionCppCall, svc, have_method ? method : nullptr);

  bool is_new = false;
  int index = 0;
  bool new_method = false;
  int method_index = 0;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    int found = -1;
    for (int i = 0; i < g_cpp_sig_count; ++i) {
      if (std::strcmp(g_cpp_sigs[i].text, sig) == 0) {
        found = i;
        break;
      }
    }
    if (found >= 0) {
      ++g_cpp_sigs[found].count;
    } else if (g_cpp_sig_count < kMaxCppSigs) {
      index = g_cpp_sig_count;
      std::snprintf(g_cpp_sigs[index].text, sizeof(g_cpp_sigs[index].text), "%s", sig);
      g_cpp_sigs[index].count = 1;
      ++g_cpp_sig_count;
      is_new = true;
    } else {
      ++g_cpp_sig_overflow;
    }

    if (have_method) {
      int mfound = -1;
      for (int i = 0; i < g_method_count; ++i) {
        if (std::strcmp(g_methods[i].name, method) == 0) {
          mfound = i;
          break;
        }
      }
      if (mfound >= 0) {
        ++g_methods[mfound].count;
      } else if (g_method_count < 256) {
        method_index = g_method_count;
        std::snprintf(g_methods[method_index].name, sizeof(g_methods[method_index].name), "%s",
                      method);
        g_methods[method_index].count = 1;
        ++g_method_count;
        new_method = true;
      } else {
        ++g_method_overflow;
      }
    }

    int seen = -1;
    for (int i = 0; i < g_state_use_count; ++i) {
      if (g_state_use[i].L == L) {
        seen = i;
        break;
      }
    }
    if (seen >= 0) {
      ++g_state_use[seen].count;
    } else if (g_state_use_count < 8) {
      g_state_use[g_state_use_count].L = L;
      g_state_use[g_state_use_count].count = 1;
      ++g_state_use_count;
    }
  }
  if (is_new) {
    LogInfo("cppcall[%d]: %s", index + 1, sig);
  }
  if (new_method) {
    LogInfo("cppmethod[%d]: \"%s\"", method_index + 1, method);
  }
}

// Most of what the scripts pass as a "variable name" is a compiler-minted GUID
// or engine bookkeeping (`_Luna_goCpt_<uuid>`): useless as an API, and common
// enough to swamp the bounded table (72k unique in one chapter). Keep only the
// human-readable ones, which is where the real settings live.
bool IsHexDigit(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool LooksLikeGuid(const char* s) {
  for (int i = 0; i < 8; ++i) {
    if (!IsHexDigit(s[i])) return false;
  }
  if (s[8] != '-') return false;
  for (int i = 9; i < 13; ++i) {
    if (!IsHexDigit(s[i])) return false;
  }
  return s[13] == '-';
}

// Variable-name probe: cheaper than ProbeCppCall and sampled separately. Reads
// arg 1 (the service handle), arg 2 (the method), and the first string argument
// after it - which the census patterns show is always the variable *name* in the
// Get/Set/Add/Has*Variable* forms (`(str,lud)`, `(str,num,lud)`, `(str,str,lud)`).
void ProbeVarName(void* L) {
  if (L == nullptr) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kTopOffset, top)) return;
  if (!SafeReadPtr(state + lua::kBaseOffset, base)) return;
  if (top <= base) return;

  const int n = static_cast<int>((top - base) / lua::kTValueSize);
  if (n < 3) return;

  char method[48] = {0};
  if (!ReadStringValue(base + lua::kTValueSize, method, 40)) return;
  if (method[0] == '\0') return;
  if (std::strstr(method, "Variable") == nullptr) return;

  char name[80] = {0};
  int name_index = -1;
  const int limit = (n > kMaxCppArgs) ? kMaxCppArgs : n;
  for (int i = 2; i < limit; ++i) {
    std::uint32_t tt = 0;
    const std::uintptr_t slot = base + static_cast<std::uintptr_t>(i) * lua::kTValueSize;
    if (!ReadTag(slot, tt)) break;
    if (tt != lua::kTString) continue;
    if (!ReadStringValue(slot, name, 72)) return;
    name_index = i;
    break;
  }
  if (name[0] == '\0') return;
  if (std::strncmp(name, "_Luna_", 6) == 0) return;
  if (LooksLikeGuid(name)) return;

  // Arg 1 is the service the variables live on: it says *which* container a name
  // belongs to (the script-context container, the engine service, ...), so keep
  // it in the key.
  std::uintptr_t svc = 0;
  std::uint32_t tt0 = 0;
  if (ReadTag(base, tt0) && tt0 == lua::kTLightUserData) {
    SafeReadPtr(base, svc);
  }
  PublishMainAction(kActionVarProbe, svc, method);

  // The trailing lightuserdata is the variable's *owner* object (the game object
  // the variable hangs off). It is the argument we must not guess at: passing a
  // service handle where an object is expected faults the game. Record it so the
  // real owner can be looked up from the class map instead of guessed.
  std::uintptr_t owner = 0;
  for (int i = name_index + 1; i < limit; ++i) {
    std::uint32_t tt = 0;
    const std::uintptr_t slot = base + static_cast<std::uintptr_t>(i) * lua::kTValueSize;
    if (!ReadTag(slot, tt)) break;
    if (tt != lua::kTLightUserData) continue;
    SafeReadPtr(slot, owner);
    break;
  }

  char own[32] = {0};
  if (owner != 0) {
    std::snprintf(own, sizeof(own), " owner=0x%llx",
                  static_cast<unsigned long long>(owner));
  }

  char key[192];
  if (svc != 0) {
    std::snprintf(key, sizeof(key), "svc=0x%llx \"%s\" = %s%s",
                  static_cast<unsigned long long>(svc), method, name, own);
  } else {
    std::snprintf(key, sizeof(key), "\"%s\" = %s%s", method, name, own);
  }

  int index = 0;
  bool is_new = false;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    RecordVarOwner(svc, name, owner, method);
    int found = -1;
    for (int i = 0; i < g_cpp_name_count; ++i) {
      if (std::strcmp(g_cpp_names[i].text, key) == 0) {
        found = i;
        break;
      }
    }
    if (found >= 0) {
      ++g_cpp_names[found].count;
    } else if (g_cpp_name_count < kMaxCppNames) {
      index = g_cpp_name_count;
      std::snprintf(g_cpp_names[index].text, sizeof(g_cpp_names[index].text), "%s", key);
      g_cpp_names[index].count = 1;
      ++g_cpp_name_count;
      is_new = true;
    } else {
      ++g_cpp_name_overflow;
    }
  }
  if (is_new) {
    LogInfo("cppvar[%d]: %s", index + 1, key);
  }
}

// Ground truth for the read path: after the trampoline, the arguments are still
// on the stack under the results, so the engine's *own* read of a variable can
// be logged. Whatever `DBH.GetVariable` later returns for a name can then be
// checked against what the game itself saw for it in the same frame.
constexpr int kMaxCppRetLines = 1024;
constexpr std::uint32_t kMaxCppRetChangesPerKey = 16;
int g_cpp_ret_logged = 0;

void FormatResult(std::uintptr_t res, char* out, std::size_t cap) {
  std::uint32_t tt = 0;
  if (!ReadTag(res, tt)) {
    std::snprintf(out, cap, "<?>");
    return;
  }
  if (tt == lua::kTNil) {
    std::snprintf(out, cap, "nil");
  } else if (tt == lua::kTBool) {
    std::uint32_t b = 0;
    SafeReadU32(res, b);
    std::snprintf(out, cap, "%s", (b != 0) ? "true" : "false");
  } else if (tt == lua::kTNumber) {
    std::uint32_t raw = 0;
    SafeReadU32(res, raw);
    lua::lua_Number f = 0.0f;
    std::memcpy(&f, &raw, sizeof(f));
    std::snprintf(out, cap, "%.6g", static_cast<double>(f));
  } else if (tt == lua::kTString) {
    char s[32] = {0};
    ReadStringValue(res, s, sizeof(s) - 1);
    std::snprintf(out, cap, "\"%s\"", s);
  } else if (tt == lua::kTLightUserData) {
    std::uintptr_t p = 0;
    SafeReadPtr(res, p);
    std::snprintf(out, cap, "lud 0x%llx", static_cast<unsigned long long>(p));
  } else {
    std::snprintf(out, cap, "<%s>", TagName(tt));
  }
}

int g_cpp_ret_diag = 0;    // one-shot: report the first call the harvest saw
int g_cpp_stack_diag = 0;  // bounded: the first few real stack shapes
constexpr int kMaxStackDiag = 8;

// What the harvest needs from *before* the call. The engine's handler collapses
// the Lua stack, so afterwards the argument slots may be gone or overwritten by
// results; the name has to be taken while the arguments are still the arguments.
// Captured only on sampled calls.
struct CppCallSnapshot {
  std::uintptr_t svc;
  char method[48];
  char name[80];
};

void CaptureCppArgs(void* L, int nargs, CppCallSnapshot& out) {
  out.svc = 0;
  out.method[0] = '\0';
  out.name[0] = '\0';
  if (L == nullptr || nargs < 3) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kBaseOffset, base) || base == 0) return;
  std::uint32_t tt = 0;
  if (ReadTag(base, tt) && tt == lua::kTLightUserData) {
    SafeReadPtr(base, out.svc);
  }
  ReadStringValue(base + lua::kTValueSize, out.method, sizeof(out.method) - 1);
  for (int i = 2; i < nargs && i <= kMaxCppArgs; ++i) {
    const std::uintptr_t slot = base + static_cast<std::uintptr_t>(i) * lua::kTValueSize;
    if (!ReadTag(slot, tt)) break;
    if (tt != lua::kTString) continue;
    if (!ReadStringValue(slot, out.name, sizeof(out.name) - 1)) return;
    break;
  }
}

// The harvest diagnostic used to dump the same slots twice - the `in-top` line
// was a prefix of `at/above`, because both started at base - and it logged a
// shape every time it was sampled, so the handful of allowed lines were mostly
// repeats of the same common method. It now prints each slot once, tagged with
// whether it is an argument (`^`) or a result (`*`), and skips a shape it has
// already logged. The dedup set is tiny and bounded.
constexpr int kMaxStackShapes = 32;
char g_stack_shapes[kMaxStackShapes][160];
int g_stack_shape_count = 0;

void LogStackShape(const CppCallSnapshot& snap, int nargs, int ret,
                   std::intptr_t slots, std::uintptr_t base) {
  if (g_cpp_stack_diag >= kMaxStackDiag) return;
  const int show = (nargs > 6) ? 6 : nargs;
  const int show_top = (slots > 6) ? 6 : static_cast<int>(slots);
  const int total = (show > show_top) ? show : show_top;
  const std::intptr_t first_result = slots - ret;  // index of first result, from base

  char slots_txt[240];
  std::size_t used = 0;
  slots_txt[0] = '\0';
  for (int i = 0; i < total; ++i) {
    char v[40];
    FormatResult(base + static_cast<std::uintptr_t>(i) * lua::kTValueSize, v, sizeof(v));
    // '^' marks a slot the call still has above base (an argument); '*' marks a
    // slot inside the top `ret` that Lua will take as a result.
    const char arg = (i < nargs) ? '^' : ' ';
    const char res = (first_result >= 0 && i >= first_result) ? '*' : ' ';
    const int n = std::snprintf(slots_txt + used, sizeof(slots_txt) - used, "%s[%d]%c%c=%s",
                                (used != 0) ? " " : "", i, arg, res, v);
    if (n > 0) {
      used += static_cast<std::size_t>(n);
      if (used >= sizeof(slots_txt)) used = sizeof(slots_txt) - 1;
    }
  }

  // Shape key: method, arity, result count and the rendered slots. An identical
  // shape is not logged a second time.
  char key[320];
  std::snprintf(key, sizeof(key), "%s n=%d r=%d s=%lld %s", snap.method, nargs, ret,
                static_cast<long long>(slots), slots_txt);
  for (int i = 0; i < g_stack_shape_count; ++i) {
    if (std::strcmp(g_stack_shapes[i], key) == 0) return;
  }
  if (g_stack_shape_count < kMaxStackShapes) {
    std::snprintf(g_stack_shapes[g_stack_shape_count++], sizeof(g_stack_shapes[0]), "%s", key);
  }

  const int id = ++g_cpp_stack_diag;
  LogInfo("cppstack[%d]: \"%s\" nargs=%d ret=%d slots=%lld", id, snap.method, nargs, ret,
          static_cast<long long>(slots));
  LogInfo("cppstack[%d]:   slots (^=arg *=result): %s", id,
          (slots_txt[0] != '\0') ? slots_txt : "(none)");
}

void ProbeCppReturn(void* L, int nargs, int ret, const CppCallSnapshot& snap) {
  if (L == nullptr) return;
  if (nargs < 3 || nargs > kMaxCppArgs) return;  // not a variable-call shape
  if (std::strstr(snap.method, "Variable") == nullptr) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kTopOffset, top)) return;
  if (!SafeReadPtr(state + lua::kBaseOffset, base)) return;
  if (top < base) return;

  // Lua 5.1 takes a C function's results from the *top* of the stack
  // (`luaD_poscall(L, L->top - n)`), so the results are the top `ret` slots. The
  // 0.6.2 session's one observation was nargs=3, ret=1, one slot above base: the
  // engine had collapsed the arguments, so the result is that single slot - not
  // one sitting above `nargs` untouched arguments, which is what the 0.6.0/0.6.1
  // harvest assumed and why it never harvested anything.
  const std::intptr_t slots =
      static_cast<std::intptr_t>(top - base) / static_cast<std::intptr_t>(lua::kTValueSize);
  const std::intptr_t first = slots - ret;  // index of the first result, from base
  LogStackShape(snap, nargs, ret, slots, base);
  if (g_cpp_ret_diag == 0) {
    g_cpp_ret_diag = 1;
    if (ret <= 0 || first < 0) {
      LogInfo("cppret: first call seen by the harvest has no result below top "
              "(nargs=%d ret=%d slots=%lld); nothing to harvest",
              nargs, ret, static_cast<long long>(slots));
    } else {
      LogInfo("cppret: harvesting (nargs=%d ret=%d slots=%lld first-result=%lld)",
              nargs, ret, static_cast<long long>(slots), static_cast<long long>(first));
    }
  }
  if (ret <= 0 || first < 0) return;

  const std::uintptr_t result_slot =
      base + static_cast<std::uintptr_t>(first) * lua::kTValueSize;
  const std::uintptr_t svc = snap.svc;
  const char* method = snap.method;
  const char* name = snap.name;
  if (name[0] == '\0') return;
  if (std::strncmp(name, "_Luna_", 6) == 0) return;
  if (LooksLikeGuid(name)) return;

  char value[48] = {0};
  FormatResult(result_slot, value, sizeof(value));

  char key[160];
  if (svc != 0) {
    std::snprintf(key, sizeof(key), "svc=0x%llx \"%s\" = %s",
                  static_cast<unsigned long long>(svc), method, name);
  } else {
    std::snprintf(key, sizeof(key), "\"%s\" = %s", method, name);
  }

  std::uint32_t changes = 0;
  bool log_it = false;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    int found = -1;
    for (int i = 0; i < g_cpp_ret_count; ++i) {
      if (std::strcmp(g_cpp_rets[i].key, key) == 0) {
        found = i;
        break;
      }
    }
    if (found < 0) {
      if (g_cpp_ret_count >= kMaxCppRets) {
        ++g_cpp_ret_overflow;
        return;
      }
      found = g_cpp_ret_count++;
      std::snprintf(g_cpp_rets[found].key, sizeof(g_cpp_rets[found].key), "%s", key);
      g_cpp_rets[found].value[0] = '\0';
      g_cpp_rets[found].changes = 0;
    }
    if (std::strcmp(g_cpp_rets[found].value, value) != 0) {
      std::snprintf(g_cpp_rets[found].value, sizeof(g_cpp_rets[found].value), "%s", value);
      changes = ++g_cpp_rets[found].changes;
      log_it = true;
    }
  }
  // First sight always logs; after that only the first few changes of a value, so
  // a continuously varying float cannot flood the log.
  if (log_it && g_cpp_ret_logged < kMaxCppRetLines &&
      (changes == 1 || changes <= kMaxCppRetChangesPerKey)) {
    ++g_cpp_ret_logged;
    LogInfo("cppret[%d]: %s -> %s", g_cpp_ret_logged, key, value);
  }
}

// The crash guard takes a plain `void(*)(void*)` body. This carries the engine
// call and its return value across GuardRunRecoveringForeign().
struct CppCallBody {
  CppCallFn fn;
  void* L;
  int ret;
};

void RunCppCall(void* ctx) {
  CppCallBody* c = static_cast<CppCallBody*>(ctx);
  c->ret = c->fn(c->L);
}

// --- lua_load script-load trace ---------------------------------------------
// Answers whether the shipped BigFile scripts reach the VM through the Lua
// loader at load time (fresh) or are handed to the VM from a cache/registry.
// This is ON by default: the log it writes is the primary way a mod author finds
// the name of a shipped script to edit, so it ships enabled. Set
// DBH_TRACE_SCRIPTS=0 to turn it off. The design and how to read the output are
// in docs/qdlua-tool.md S11.
constexpr std::uint64_t kLuaLoadLogCap = 8192;

// The engine also feeds lua_load short, dynamically-built expressions
// (`SCRIPT_EXPRESSION_0x...`, hundreds per boot) that never come from BigFile,
// so by default the trace logs only named (binary) chunks and skips those, and
// the shipped-script loads are not drowned out. Setting DBH_TRACE_SCRIPT_FILTER
// to a substring logs only names containing it (case-insensitive), uncapped --
// the way to watch one script, e.g. DBH_TRACE_SCRIPT_FILTER=fGestionOptions.
//
// The engine calls lua_load the luaL_loadbuffer way: reader = getS, data =
// LoadS{ const char* s; size_t size } (see dbhsdk/version_db.cpp and the
// DbhChunkReader/LoadS pair in lua_bridge.cpp). The reader has not consumed the
// buffer on entry, so reading it here is valid; a bad pointer is trapped by the
// guard around the trace.
struct LoadSView {
  const char* s;
  std::size_t size;
};

// The trace is on unless DBH_TRACE_SCRIPTS is explicitly falsy (0/false/no), so
// the shipped default is enabled and only a regression needs an env opt-out.
bool TraceScriptsEnabled() {
  // DBH_TRACE_SCRIPTS env var, else trace_scripts in DBHook.ini, else on.
  return ConfigGetBool("trace_scripts", "DBH_TRACE_SCRIPTS", true);
}

// Optional name filter for the trace (read once; empty means no filter).
const char* TraceFilter() {
  static char buf[128];
  static bool init = false;
  if (!init) {
    init = true;
    // DBH_TRACE_SCRIPT_FILTER env var, else trace_script_filter in DBHook.ini.
    ConfigGet("trace_script_filter", "DBH_TRACE_SCRIPT_FILTER", buf, sizeof(buf));
  }
  return buf;
}

char AsciiLower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool ContainsCI(const char* hay, const char* needle) {
  if (needle[0] == '\0') return true;
  for (; *hay != '\0'; ++hay) {
    const char* h = hay;
    const char* n = needle;
    while (*h != '\0' && *n != '\0' && AsciiLower(*h) == AsciiLower(*n)) {
      ++h;
      ++n;
    }
    if (*n == '\0') return true;
  }
  return false;
}

void TraceLuaLoad(void* data, const char* chunkname) {
  const LoadSView* ls = static_cast<const LoadSView*>(data);
  const char* src = ls != nullptr ? ls->s : nullptr;
  const std::size_t len = ls != nullptr ? ls->size : 0;

  char name[160];
  name[0] = '\0';
  bool binary = false;
  if (src != nullptr && len >= 16 && static_cast<unsigned char>(src[0]) == 0x1b && src[1] == 'L' &&
      src[2] == 'u' && src[3] == 'a') {
    // Standard Lua 5.1 binary chunk: 12-byte header, then a size_t-prefixed
    // source string (sizeof(size_t) == 4 for this VM). The stored length
    // includes the trailing NUL.
    binary = true;
    std::uint32_t slen = 0;
    std::memcpy(&slen, src + 12, sizeof(slen));
    if (slen > 0 && static_cast<std::size_t>(12) + 4 + slen <= len) {
      const std::size_t copy = slen < sizeof(name) - 1 ? slen : sizeof(name) - 1;
      std::memcpy(name, src + 16, copy);
      name[copy] = '\0';
    }
  } else if (chunkname != nullptr) {
    std::snprintf(name, sizeof(name), "%s", chunkname);
  }

  const char* filter = TraceFilter();
  if (filter[0] != '\0') {
    if (!ContainsCI(name, filter)) return;  // watch one script, uncapped
  } else {
    if (!binary) return;  // skip the dynamic SCRIPT_EXPRESSION_* noise
    const std::uint64_t idx = g_lua_load_logged.fetch_add(1, std::memory_order_relaxed);
    if (idx > kLuaLoadLogCap) return;
    if (idx == kLuaLoadLogCap) {
      LogInfo("scriptload: log cap (%llu) reached; further named loads counted, not logged.",
              static_cast<unsigned long long>(kLuaLoadLogCap));
      return;
    }
  }

  LogInfo("scriptload[%llu] frame=%u bytes=%zu %s \"%s\"",
          static_cast<unsigned long long>(g_lua_load_count.load(std::memory_order_relaxed)),
          g_cached_frame.load(std::memory_order_relaxed), len, binary ? "chunk" : "text", name);
}

// The guard takes a plain `void(*)(void*)`: this carries the trace arguments.
struct TraceBody {
  void* data;
  const char* chunkname;
};

void RunTrace(void* ctx) {
  TraceBody* b = static_cast<TraceBody*>(ctx);
  TraceLuaLoad(b->data, b->chunkname);
}

// ---- script substitution (M5) -------------------------------------------
//
// DBH_SCRIPT_SUBST=<chunk-name substring>=<path to .luac>[;...]
//
// At the lua_load path a matching named chunk is handed to the engine's own
// loader as replacement bytes. It is a pointer swap inside the detour frame:
// nothing is patched on disk and the archive is never touched.
constexpr int kMaxSubstRules = 4;
constexpr std::size_t kMaxSubstBytes = 64u * 1024u * 1024u;

struct SubstRule {
  char match[96];
  char path[480];
  char* data;
  std::size_t size;
  bool loaded;
  bool ok;
};

SubstRule g_subst[kMaxSubstRules];
int g_subst_count = 0;
bool g_subst_parsed = false;
std::mutex g_subst_mutex;

void ParseSubstRules() {
  if (g_subst_parsed) return;
  g_subst_parsed = true;
  char spec[2048];
  // DBH_SCRIPT_SUBST env var, else script_subst in DBHook.ini.
  if (!ConfigGet("script_subst", "DBH_SCRIPT_SUBST", spec, sizeof(spec))) return;
  char* p = spec;
  while (*p != '\0' && g_subst_count < kMaxSubstRules) {
    char* end = p;
    while (*end != '\0' && *end != ';') ++end;
    const char sep = *end;
    *end = '\0';
    char* eq = p;
    while (*eq != '\0' && *eq != '=') ++eq;
    if (*eq == '=') {
      *eq = '\0';
      const char* pattern = p;
      const char* path = eq + 1;
      if (pattern[0] != '\0' && path[0] != '\0') {
        SubstRule& r = g_subst[g_subst_count];
        std::snprintf(r.match, sizeof(r.match), "%s", pattern);
        std::snprintf(r.path, sizeof(r.path), "%s", path);
        r.data = nullptr;
        r.size = 0;
        r.loaded = false;
        r.ok = false;
        ++g_subst_count;
      }
    }
    *end = sep;
    if (sep == '\0') break;
    p = end + 1;
  }
  if (g_subst_count > 0) {
    LogInfo("subst: %d rule(s) configured (script_subst).", g_subst_count);
  }
}

bool SubstConfigured() {
  std::lock_guard<std::mutex> lock(g_subst_mutex);
  ParseSubstRules();
  return g_subst_count > 0;
}

bool LoadSubstRule(SubstRule& r) {
  if (r.loaded) return r.ok;
  r.loaded = true;
  HANDLE h = CreateFileA(r.path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    LogWarn("subst: cannot open \"%s\" (error %lu).", r.path, GetLastError());
    return false;
  }
  LARGE_INTEGER sz;
  if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 ||
      static_cast<unsigned long long>(sz.QuadPart) > kMaxSubstBytes) {
    LogWarn("subst: \"%s\" has an unsupported size.", r.path);
    CloseHandle(h);
    return false;
  }
  const std::size_t size = static_cast<std::size_t>(sz.QuadPart);
  char* buf = static_cast<char*>(std::malloc(size));
  if (buf == nullptr) {
    LogWarn("subst: out of memory for \"%s\".", r.path);
    CloseHandle(h);
    return false;
  }
  DWORD got = 0;
  const BOOL read = ReadFile(h, buf, static_cast<DWORD>(size), &got, nullptr);
  CloseHandle(h);
  if (!read || got != size) {
    LogWarn("subst: short read on \"%s\".", r.path);
    std::free(buf);
    return false;
  }
  if (size < 16 || static_cast<unsigned char>(buf[0]) != 0x1b || buf[1] != 'L' || buf[2] != 'u' ||
      buf[3] != 'a') {
    LogWarn("subst: \"%s\" is not a Lua binary chunk.", r.path);
    std::free(buf);
    return false;
  }
  r.data = buf;
  r.size = size;
  r.ok = true;
  LogInfo("subst: loaded \"%s\" (%zu bytes) for pattern \"%s\".", r.path, size, r.match);
  return true;
}

// Name of the chunk being loaded, from the binary header or the loader's name.
void DescribeChunk(const char* src, std::size_t len, const char* chunkname, char* name,
                   std::size_t cap, bool* binary) {
  name[0] = '\0';
  *binary = false;
  if (src != nullptr && len >= 16 && static_cast<unsigned char>(src[0]) == 0x1b && src[1] == 'L' &&
      src[2] == 'u' && src[3] == 'a') {
    *binary = true;
    std::uint32_t slen = 0;
    std::memcpy(&slen, src + 12, sizeof(slen));
    if (slen > 0 && static_cast<std::size_t>(12) + 4 + slen <= len) {
      const std::size_t copy = slen < cap - 1 ? slen : cap - 1;
      std::memcpy(name, src + 16, copy);
      name[copy] = '\0';
    }
  } else if (chunkname != nullptr) {
    std::snprintf(name, cap, "%s", chunkname);
  }
}

SubstRule* MatchSubstRule(const char* name) {
  std::lock_guard<std::mutex> lock(g_subst_mutex);
  ParseSubstRules();
  for (int i = 0; i < g_subst_count; ++i) {
    if (ContainsCI(name, g_subst[i].match) && LoadSubstRule(g_subst[i])) return &g_subst[i];
  }
  return nullptr;
}

}  // namespace

extern "C" {

// Trampolines consumed by thunks.S.
void* g_task_trampoline = nullptr;
void* g_registrar_trampoline = nullptr;

#if defined(__GNUC__)
void dbh_task_thunk(void);
void dbh_registrar_thunk(void);
void dbh_audio_thunk(void);
#endif

// Called from dbh_task_thunk (mid-function hook at RVA 0x5C41AF) with the
// scheduler in RDI and the pre-increment current-task dword in ECX.
void dbh_task_advance(std::uint32_t task, void* scheduler);

// Called from dbh_registrar_thunk before the GCP_SCRIPT_EVENT registrar runs.
void dbh_script_system_ready(void);

}  // extern "C"

extern "C" void* DetourFrameDispatcher(void* scheduler) {
  const Runtime& rt = GetRuntime();
  const auto sched = reinterpret_cast<std::uintptr_t>(scheduler);
  const std::uint32_t frame = FrameOf(rt, sched);
  g_cached_frame.store(frame, std::memory_order_relaxed);
  PublishMainAction(kActionFrameDispatch, 0, nullptr);

  // DBH bridge frame source: drives DBH.OnFrame once per frame, independent of
  // script activity (the VM is idle here, before the dispatcher runs tasks).
  LuaBridgeOnFrame(frame);

  Publish(MakeEvent(kEventFrameBegin, frame, ReadCurrentTask(rt, sched), scheduler));

  auto fn = reinterpret_cast<DispatcherFn>(g_dispatcher_trampoline);
  void* ret = fn(scheduler);

  Publish(MakeEvent(kEventFrameEnd, frame, ReadCurrentTask(rt, sched), scheduler));
  g_frame_count.fetch_add(1, std::memory_order_relaxed);
  return ret;
}

extern "C" int DetourSendEvent(void* L) {
  const Runtime& rt = GetRuntime();
  const std::uintptr_t sched = ResolveScheduler(rt);
  PublishMainAction(kActionSendEvent, 0, nullptr);
  Publish(MakeEvent(kEventScriptEvent, FrameOf(rt, sched), 0, L));
  g_script_event_count.fetch_add(1, std::memory_order_relaxed);

  auto fn = reinterpret_cast<SendEventFn>(g_send_event_trampoline);
  return fn(L);
}

// Native music filter. The game's sound controller posts every event through
// CppCall(soundEmitter, "PostComSoundEvent", eventUserdata, routing). Resolve
// the event's name through its Lua metatable and drop music/credits/menu-loop
// events before the engine sees them.
std::uint64_t g_music_drop_count = 0;
std::uint32_t g_music_drop_log = 0;
std::uint32_t g_post_name_log = 0;

bool NameHasCi(const char* name, const char* needle) {
  if (name == nullptr || needle == nullptr || *needle == '\0') return false;
  for (const char* p = name; *p != '\0'; ++p) {
    const char* a = p;
    const char* b = needle;
    while (*a != '\0' && *b != '\0') {
      char ca = *a;
      char cb = *b;
      if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
      if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
      if (ca != cb) break;
      ++a;
      ++b;
    }
    if (*b == '\0') return true;
  }
  return false;
}

bool IsMusicEventName(const char* name) {
  return NameHasCi(name, "music") || NameHasCi(name, "song") ||
         NameHasCi(name, "soundtrack") || NameHasCi(name, "menu_pgw_background");
}

// Stop/mute/silence transitions must still reach the engine: if a track was
// already playing before the filter was ready (or the game changes state), the
// corresponding stop event is what actually ends it. Only play/start events are
// dropped.
bool IsMusicStopName(const char* name) {
  return NameHasCi(name, "stop") || NameHasCi(name, "mute") ||
         NameHasCi(name, "silence") || NameHasCi(name, "none") ||
         NameHasCi(name, "fadeout") || NameHasCi(name, "fade_out") ||
         NameHasCi(name, "pause");
}

bool ShouldDropSoundEvent(const char* name) {
  return IsMusicEventName(name) && !IsMusicStopName(name);
}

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

void DumpBytes(std::uintptr_t p, int len, const char* tag, std::uint32_t idx) {
  for (int off = 0; off < len; off += 16) {
    std::uint32_t w[4] = {0, 0, 0, 0};
    bool ok = true;
    for (int i = 0; i < 4; ++i) {
      if (!SafeReadU32(p + static_cast<std::uintptr_t>(off + i * 4), w[i])) {
        ok = false;
        break;
      }
    }
    if (!ok) {
      LogInfo("%s[%u]: +%02x <unreadable>", tag, idx, off);
      break;
    }
    LogInfo("%s[%u]: +%02x %08x %08x %08x %08x", tag, idx, off, w[0], w[1], w[2], w[3]);
  }
}

// Returns true when the call should be dropped.
bool FilterPostComSoundEvent(void* L, int nargs) {
  // The engine's Lua state is still initializing during the first few frames;
  // do not re-enter it there. The menu music play event happens later.
  if (g_frame_count.load(std::memory_order_relaxed) < 120) return false;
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

// Luna `CppCall(service, method, ...)` ??? the Lua->C++ service bridge. This runs
// for every script-initiated engine call, so it is the primary "is script
// traffic flowing, and where" probe. We count every invocation and sample the
// stack arguments (1 in 16) to build a census of what the scripts ask of the
// engine. Counted *before* the trampoline so an entry is always observed even
// if the call-through faults.
extern "C" int DetourCppCall(void* L) {
  const std::uint64_t n = g_cpp_call_count.fetch_add(1, std::memory_order_relaxed);
  const bool sample_window = (n & kVarSampleMask) == 0;
  if ((n & kCppSampleMask) == 0) {
    ProbeCppCall(L);
  }
  if (sample_window) {
    ProbeVarName(L);
  }
  // DBH bridge: inject the namespace on the first call, then dispatch the
  // per-frame tick. Safe here because we are inside a Lua C function on the
  // Lua thread.
  LuaBridgeOnCppCall(L);
  // The argument count has to be taken *before* the call. Afterwards the engine
  // has collapsed the stack: in the 0.6.2 sessions a call that went in with three
  // arguments (svc, "Method", name) came back with a single slot above `base`,
  // holding the result. Reading `top - base` here is exactly what the census
  // does, so the two agree by construction.
  const int nargs = CppCallArgCount(L);
  // Record what we are about to call: if it faults inside the engine, the
  // guard's handler logs this name next to the dump's RIP, which is the only
  // way to identify the call (its arguments are in the Lua heap, not the dump).
  NoteCrashCall(L, nargs);
  if (AudioScriptFilterEnabled() && FilterPostComSoundEvent(L, nargs)) {
    // Drop the event before the engine's sound controller sees it. Returning 0
    // leaves no result on the stack; PostComSoundEvent's callers ignore it.
    AudioNoteScriptDrop();
    return 0;
  }
  // Same sample window as ProbeVarName, so the two ground-truth lines line up.
  // The arguments go with it: the handler may overwrite or drop their slots.
  CppCallSnapshot snap{};
  if (sample_window) {
    CaptureCppArgs(L, nargs, snap);
  }
  auto fn = reinterpret_cast<CppCallFn>(g_cpp_call_trampoline);
  // A mod-issued engine call runs under a guard frame that opts into recovering
  // a fault raised *outside* DBHook (inside the engine); the engine's own script
  // traffic is left to fault and propagate exactly as before. On recovery we
  // present the C function's result as a single nil and raise in the mod
  // environment, so the fault becomes a Lua error rather than a crash.
  CppCallBody body{fn, L, 0};
  const bool ok = GuardRunRecoveringForeign(&RunCppCall, &body, LuaBridgeInModCode());
  int ret;
  if (ok) {
    ret = body.ret;
  } else {
    ret = LuaBridgeRecoveredCppCall(L);
  }
  // Sample the *engine's own* variable reads after the call has produced them.
  // A recovered call left no genuine result, so it is not sampled.
  if (ok && sample_window) {
    ProbeCppReturn(L, nargs, ret, snap);
  }
  return ret;
}

// lua_load entry. On by default (see TraceScriptsEnabled). Counts every load and
// traces it, then runs the original loader. The trace runs under the guard so a
// fault while reading engine memory is trapped rather than crashing.
extern "C" int DetourLuaLoad(void* L, void* reader, void* data, const char* chunkname) {
  g_lua_load_count.fetch_add(1, std::memory_order_relaxed);
  TraceBody tb{data, chunkname};
  GuardRun(&RunTrace, &tb);
  auto fn = reinterpret_cast<LuaLoadFn>(g_lua_load_trampoline);

  // M5: optional substitution at the load path (DBH_SCRIPT_SUBST).
  const LoadSView* ls = static_cast<const LoadSView*>(data);
  if (ls != nullptr && ls->s != nullptr && ls->size >= 16 && ls->size <= kMaxSubstBytes) {
    char name[160];
    bool binary = false;
    DescribeChunk(ls->s, ls->size, chunkname, name, sizeof(name), &binary);
    if (name[0] != '\0') {
      SubstRule* rule = MatchSubstRule(name);
      if (rule != nullptr) {
        LoadSView repl{rule->data, rule->size};
        LogInfo("subst: \"%s\" bytes=%zu -> %zu (%s)", name, ls->size, rule->size, rule->path);
        return fn(L, reader, &repl, chunkname);
      }
    }
  }
  return fn(L, reader, data, chunkname);
}

extern "C" void dbh_task_advance(std::uint32_t task, void* scheduler) {
  // Runs on the hot path (144x per frame): use the dispatcher's cached frame
  // counter rather than re-reading (and re-validating) the scheduler.
  PublishMainAction(kActionTaskAdvance, 0, nullptr);
  Publish(MakeEvent(kEventFrameTask, g_cached_frame.load(std::memory_order_relaxed), task,
                    scheduler));
  g_task_count.fetch_add(1, std::memory_order_relaxed);
}

extern "C" void dbh_script_system_ready(void) {
  const Runtime& rt = GetRuntime();
  PublishMainAction(kActionRegistrar, 0, nullptr);
  Publish(MakeEvent(kEventScriptSystemReady, FrameOf(rt, ResolveScheduler(rt)), 0, nullptr));
}

bool InstallHooks(const Runtime& rt) {
  bool ok = true;
  LogInfo("hooks: installing detours ...");

  if (rt.frame_dispatcher != 0) {
    if (!HookInstall("frame_dispatcher", kHookFrameDispatcher,
                     reinterpret_cast<void*>(rt.frame_dispatcher),
                     reinterpret_cast<void*>(&DetourFrameDispatcher), &g_dispatcher_trampoline)) {
      LogError("hooks: frame dispatcher detour failed: %s", LastHookError());
      ok = false;
    }
  } else {
    LogWarn("hooks: no frame dispatcher anchor; frame events disabled.");
    ok = false;
  }

  if (rt.send_event != 0) {
    if (!HookInstall("send_event", kHookSendEvent, reinterpret_cast<void*>(rt.send_event),
                     reinterpret_cast<void*>(&DetourSendEvent), &g_send_event_trampoline)) {
      LogError("hooks: send-event detour failed: %s", LastHookError());
      ok = false;
    }
  } else {
    LogWarn("hooks: no send-event anchor; script events disabled.");
    ok = false;
  }

  // cpp_call is optional: a failure here costs one event source, not the hook
  // framework, so it does not fail InstallHooks.
  if (rt.cpp_call_handler != 0) {
    if (!HookInstall("cpp_call", kHookCppCall, reinterpret_cast<void*>(rt.cpp_call_handler),
                     reinterpret_cast<void*>(&DetourCppCall), &g_cpp_call_trampoline)) {
      LogWarn("hooks: optional cpp-call detour failed: %s", LastHookError());
    }
  } else {
    LogWarn("hooks: no cpp-call anchor; cpp-call counter disabled.");
  }

  // Script-load trace: on by default (it is how a mod author finds a script to
  // edit). lua_load is the engine's chunk loader; tracing it shows which shipped
  // BigFile scripts reach the VM at load time (see docs/qdlua-tool.md S11). A
  // function-entry detour, so it also works on MSVC.
  const bool trace_scripts = TraceScriptsEnabled();
  const bool subst_scripts = SubstConfigured();
  if (trace_scripts || subst_scripts) {
    if (rt.lua_load != 0) {
      if (!HookInstall("lua_load_trace", kHookLuaLoad, reinterpret_cast<void*>(rt.lua_load),
                       reinterpret_cast<void*>(&DetourLuaLoad), &g_lua_load_trampoline)) {
        LogWarn("hooks: lua_load detour failed: %s", LastHookError());
      } else {
        LogInfo("hooks: lua_load detour enabled (trace=%s, subst=%s).",
                trace_scripts ? "on" : "off", subst_scripts ? "on" : "off");
      }
    } else {
      LogWarn("hooks: lua_load detour requested but the anchor is unresolved.");
    }
  } else {
    LogInfo("hooks: script-load trace disabled (trace_scripts=0).");
  }

#if defined(__GNUC__)
  // Optional too: the task and registrar events are extras, so a failure (or an
  // unresolved anchor) only logs.
  if (rt.frame_task_advance != 0) {
    if (!HookInstall("frame_task_advance", kHookFrameTask,
                     reinterpret_cast<void*>(rt.frame_task_advance),
                     reinterpret_cast<void*>(&dbh_task_thunk), &g_task_trampoline)) {
      LogWarn("hooks: optional task-advance detour failed: %s", LastHookError());
    }
  } else {
    LogWarn("hooks: no task-advance anchor; per-task events disabled.");
  }

  if (rt.gcp_script_event_registrar != 0) {
    if (!HookInstall("gcp_script_event_registrar", kHookRegistrar,
                     reinterpret_cast<void*>(rt.gcp_script_event_registrar),
                     reinterpret_cast<void*>(&dbh_registrar_thunk), &g_registrar_trampoline)) {
      LogWarn("hooks: optional script-event registrar detour failed: %s", LastHookError());
    }
  } else {
    LogWarn("hooks: no registrar anchor; script-system-ready event disabled.");
  }

  // Native audio: the entry thunk preserves all seven arguments (the last is a
  // stack float) and returns 0 before the original for a blocked event. Optional
  // and inert until a mod enables the native filter.
  if (AudioHookRequested()) {
    if (rt.audio_post != 0) {
      if (!HookInstall("audio_post", kHookAudio, reinterpret_cast<void*>(rt.audio_post),
                       reinterpret_cast<void*>(&dbh_audio_thunk), &g_audio_trampoline)) {
        LogWarn("hooks: optional native audio detour failed: %s", LastHookError());
        AudioSetInstalled(false);
      } else {
        AudioSetInstalled(true);
      }
    } else {
      LogWarn("hooks: no native audio anchor; DBH.Audio.IsAvailable() will be false.");
      AudioSetInstalled(false);
    }
  } else {
    LogInfo("hooks: native audio hook disabled (audio_hook=0).");
    AudioSetInstalled(false);
  }
#else
  // The per-task, registrar and audio detours are assembly thunks (thunks.S)
  // built only by the GNU assembler. On MSVC they are not compiled in, so those
  // events are unavailable even though the anchors resolve.
  LogWarn("hooks: per-task, registrar and audio detours require the GNU-assembler "
          "thunks (MinGW/Clang); not installed on this toolchain.");
  AudioSetInstalled(false);
#endif

  // A fault inside the engine is left to propagate (the game writes its own
  // minidump), but the guard logs the last CppCall it saw, so the pair of
  // artifacts names the call that faulted.
  LogInfo("guard: crash breadcrumb armed - a fault outside DBHook logs the last cppcall.");

  if (ok) {
    LogInfo("hooks: %zu hook(s) installed.", HookCount());
  }
  return ok;
}

void RemoveHooks() {
  // Disable, then leave the hooks and their trampolines registered.
  //
  // MH_RemoveHook frees the trampoline. A game thread already inside a detour
  // past its entry point has not jumped through the trampoline yet, so removing
  // it out from under that thread is a use-after-free - and nulling the g_*
  // pointers first only turns the same race into a null dereference. Disabling
  // stops new entries (MinHook checks thread instruction pointers before
  // patching), while the trampolines stay valid for the life of the process.
  // This is process teardown, not hot-unplug: the DLL has to stay loaded until
  // the process exits, so an explicit FreeLibrary while the game runs is not
  // supported (call DBHook_RequestShutdown first if you must).
  HookDisableAll();
}

std::uint64_t HookFrameCount() { return g_frame_count.load(std::memory_order_relaxed); }
std::uint64_t HookTaskCount() { return g_task_count.load(std::memory_order_relaxed); }
std::uint64_t HookScriptEventCount() {
  return g_script_event_count.load(std::memory_order_relaxed);
}
std::uint64_t HookCppCallCount() { return g_cpp_call_count.load(std::memory_order_relaxed); }
std::uint64_t HookLuaLoadCount() { return g_lua_load_count.load(std::memory_order_relaxed); }

void ReportMainThreadStall(int seconds) {
  const std::uint32_t slot = g_main_action_slot.load(std::memory_order_acquire);
  const MainAction& a = g_main_action[slot];

  // Copy the method name out with a bounded loop: the watchdog may race with the
  // main thread, and `%s` on a torn buffer would run off the end.
  char method[sizeof(a.method) + 1];
  std::size_t n = 0;
  while (n < sizeof(a.method) && a.method[n] != '\0') {
    method[n] = a.method[n];
    ++n;
  }
  method[n] = '\0';

  LogWarn("frame-watch: frame counter frozen for %ds - main thread stuck. "
          "last action: %s frame=%u svc=0x%llx method=\"%s\" (breadcrumbs=%llu)",
          seconds, ActionName(a.kind), a.frame,
          static_cast<unsigned long long>(a.svc), method,
          static_cast<unsigned long long>(g_main_action_count.load(std::memory_order_relaxed)));
}

std::uint32_t HookVarOwnerCount() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return static_cast<std::uint32_t>(g_var_owner_count);
}

std::uint32_t HookVarOwnerVersion() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return g_var_owner_version;
}

std::uint64_t HookVarOwnerOverflow() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return g_var_owner_overflow;
}

std::uint64_t HookVarOwnerTtlFrames() { return kOwnerTtlFrames; }

std::uint64_t HookVarOwnerStaleCount() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return g_var_owner_stale;
}

std::uint64_t HookVarOwnerDeadCount() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return g_var_owner_dead;
}

std::uint32_t HookVarOwnerLiveCount() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  std::uint32_t n = 0;
  for (int i = 0; i < g_var_owner_count; ++i) {
    if (OwnerUsable(g_var_owners[i])) ++n;
  }
  return n;
}

// Enumerate the recorded (service, variable) -> owner bindings. The strings are
// copied into `out` while the owner lock is held, so the caller never dereferences
// live table storage that RecordVarOwner could rewrite underneath it. Only
// bindings that are still usable (recent and alive) are returned, so a published
// table never carries a pointer the engine could fault on.
bool HookVarOwnerAt(std::uint32_t index, HookVarOwnerView* out) {
  if (out == nullptr) return false;
  std::lock_guard<std::mutex> lock(CppSigMutex());
  if (index >= static_cast<std::uint32_t>(g_var_owner_count)) return false;
  const VarOwner& e = g_var_owners[index];
  if (!OwnerUsable(e)) return false;
  out->service = e.service;
  out->owner = e.owner;
  out->hits = e.hits;
  std::memcpy(out->name, e.name, sizeof(out->name));
  std::memcpy(out->method, e.method, sizeof(out->method));
  return true;
}

// Resolve the owner the engine itself used for one (service, variable) pair.
// Returns false when the binding is stale or the object no longer looks live,
// which is the whole point: the caller must not hand the engine a dead pointer.
// Only the owner pointer is copied out; nothing may be dereferenced after the
// lock is dropped, so the one-line refusal report snapshots the fields it needs
// while the lock is still held.
bool HookVarOwnerLookup(std::uintptr_t service, const char* name, std::uintptr_t* owner) {
  if (name == nullptr) return false;
  bool refused = false;
  bool refused_stale = false;
  std::uint64_t refused_age = 0;
  std::uintptr_t refused_owner = 0;
  std::uintptr_t refused_service = 0;
  char refused_name[80] = {0};
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    for (int i = 0; i < g_var_owner_count; ++i) {
      VarOwner& e = g_var_owners[i];
      if (e.service != service || std::strcmp(e.name, name) != 0) continue;

      const std::uint64_t now = HookFrameCount();
      // ClassifyOwner is the one predicate both accessors share (T16); owner == 0
      // maps to Dead there, so there is no separate early-out here.
      switch (ClassifyOwner(e, now)) {
        case OwnerState::Stale:
          ++g_var_owner_stale;
          if (!e.refused_logged) {
            e.refused_logged = true;
            refused = true;
            refused_stale = true;
            refused_age = now - e.last_frame;
            refused_owner = e.owner;
            refused_service = e.service;
            std::memcpy(refused_name, e.name, sizeof(refused_name));
          }
          break;
        case OwnerState::Dead:
          ++g_var_owner_dead;
          if (!e.refused_logged) {
            e.refused_logged = true;
            refused = true;
            refused_owner = e.owner;
            refused_service = e.service;
            std::memcpy(refused_name, e.name, sizeof(refused_name));
          }
          break;
        case OwnerState::Usable:
          if (owner != nullptr) *owner = e.owner;
          return true;
      }
      break;  // the first match decides
    }
  }
  if (refused) {
    if (refused_stale) {
      LogInfo("cppvar: owner for \"%s\" is %llu frames old (ttl %llu); read refused "
              "(svc=0x%llx)",
              refused_name, static_cast<unsigned long long>(refused_age),
              static_cast<unsigned long long>(kOwnerTtlFrames),
              static_cast<unsigned long long>(refused_service));
    } else {
      LogInfo("cppvar: owner 0x%llx for \"%s\" is no longer a live object; read refused "
              "(svc=0x%llx)",
              static_cast<unsigned long long>(refused_owner), refused_name,
              static_cast<unsigned long long>(refused_service));
    }
  }
  return false;
}

void LogCppCallCensus(int top_n) {
  // Static, not stack: the census cap is 2048 signatures (~390 KB), which is a
  // lot to put on a thread stack. Only the frame-watch thread calls this, and
  // the copy out of the live table happens under the mutex.
  static CppSig snap[kMaxCppSigs];
  StateUse states[8];
  MethodUse methods[256];
  int count = 0;
  int state_count = 0;
  int method_count = 0;
  std::uint64_t overflow = 0;
  std::uint64_t method_overflow = 0;
  int name_count = 0;
  std::uint64_t name_overflow = 0;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    count = g_cpp_sig_count;
    overflow = g_cpp_sig_overflow;
    for (int i = 0; i < count; ++i) {
      snap[i] = g_cpp_sigs[i];
    }
    state_count = g_state_use_count;
    for (int i = 0; i < state_count; ++i) {
      states[i] = g_state_use[i];
    }
    method_count = g_method_count;
    method_overflow = g_method_overflow;
    for (int i = 0; i < method_count; ++i) {
      methods[i] = g_methods[i];
    }
    name_count = g_cpp_name_count;
    name_overflow = g_cpp_name_overflow;
  }
  LogInfo("cppcall census: %d sigs (%llu overflow), %d methods (%llu overflow), "
          "%d var names (%llu overflow)",
          count, static_cast<unsigned long long>(overflow), method_count,
          static_cast<unsigned long long>(method_overflow), name_count,
          static_cast<unsigned long long>(name_overflow));
  std::sort(snap, snap + count,
            [](const CppSig& a, const CppSig& b) { return a.count > b.count; });
  for (int i = 0; i < count && i < top_n; ++i) {
    LogInfo("  cppcall top[%d]: %llu x %s", i + 1, snap[i].count, snap[i].text);
  }
  std::sort(methods, methods + method_count,
            [](const MethodUse& a, const MethodUse& b) { return a.count > b.count; });
  for (int i = 0; i < method_count && i < top_n; ++i) {
    LogInfo("  cppmethod top[%d]: %llu x %s", i + 1,
            static_cast<unsigned long long>(methods[i].count), methods[i].name);
  }
  for (int i = 0; i < state_count; ++i) {
    LogInfo("  cppcall state[%d] = 0x%llx : %llu calls", i,
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(states[i].L)),
            static_cast<unsigned long long>(states[i].count));
  }
}

void SetHookMask(unsigned mask) {
  mask &= kHookAll;
  GuardSetEnabled((mask & kHookGuard) != 0);

  // Enable/disable each bit; a requested bit with no installed hook (unresolved
  // anchor, or the MSVC thunk hooks) has nothing to switch, so warn and move on.
  const unsigned bits[] = {kHookFrameDispatcher, kHookFrameTask, kHookSendEvent,
                           kHookRegistrar,      kHookCppCall,     kHookLuaLoad,
                           kHookAudio};
  for (const unsigned bit : bits) {
    const bool want = (mask & bit) != 0;
    if (!HookSetEnabled(bit, want) && want) {
      LogWarn("hooks: mask bit 0x%x requested but no hook carries it (not installed).", bit);
    }
  }
  // Report what is enabled now, not what was requested: the guard is whatever
  // GuardSetEnabled left in place, and the hook bits come from the engine.
  const unsigned applied = HookMask();
  LogInfo("hooks: mask 0x%x requested -> 0x%x applied "
          "(guard=%u dispatcher=%u task=%u send=%u registrar=%u cpp=%u scriptload=%u audio=%u)",
          mask, applied, (applied & kHookGuard) ? 1u : 0u,
          (applied & kHookFrameDispatcher) ? 1u : 0u, (applied & kHookFrameTask) ? 1u : 0u,
          (applied & kHookSendEvent) ? 1u : 0u, (applied & kHookRegistrar) ? 1u : 0u,
          (applied & kHookCppCall) ? 1u : 0u, (applied & kHookLuaLoad) ? 1u : 0u,
          (applied & kHookAudio) ? 1u : 0u);
}

unsigned HookMask() {
  unsigned mask = HookEnabledBits();
  if (GuardEnabled()) mask |= kHookGuard;
  return mask;
}

}  // namespace dbh
