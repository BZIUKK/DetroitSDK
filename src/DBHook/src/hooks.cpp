#include "hooks.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "event_bus.h"
#include "guard.h"
#include "hook_engine.h"
#include "log.h"
#include "lua_abi.h"
#include "lua_bridge.h"
#include "process_util.h"

// The Phase 3 detours. Two shapes are used:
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

void* g_dispatcher_trampoline = nullptr;
void* g_send_event_trampoline = nullptr;
void* g_cpp_call_trampoline = nullptr;

std::atomic<std::uint64_t> g_frame_count{0};
std::atomic<std::uint64_t> g_task_count{0};
std::atomic<std::uint64_t> g_script_event_count{0};
std::atomic<std::uint64_t> g_cpp_call_count{0};
std::atomic<unsigned> g_hook_mask{kHookAll};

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
// `CppCall(<service handle>, "Method", <args...>)`. We read them directly — no
// call back into game Lua — and sample 1 call in 16 so the hot path stays cheap.
//
// The census key is **(service pointer, method name, argument type pattern)**:
// argument *values* are dropped because they are per-object UUIDs and would make
// the signature space unbounded. This yields the full, bounded call surface,
// groups methods by service object, and (separately) attributes calls per
// `lua_State*`.

constexpr std::uintptr_t kLuaStateTopOffset = lua::kTopOffset;
constexpr std::uintptr_t kLuaStateBaseOffset = lua::kBaseOffset;
constexpr std::uintptr_t kLuaTValueSize = lua::kTValueSize;
constexpr std::uintptr_t kLuaTValueTypeOffset = lua::kTValueTypeOffset;
constexpr std::uintptr_t kLuaTStringLenOffset = lua::kTStringLenOffset;
constexpr std::uintptr_t kLuaTStringDataOffset = lua::kTStringDataOffset;
constexpr std::uint32_t kLuaTString = lua::kTString;
constexpr std::uint32_t kLuaTLightUserData = lua::kTLightUserData;

constexpr int kMaxCppArgs = 8;
constexpr int kMaxCppSigs = 400;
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
  return SafeReadU32(tv + kLuaTValueTypeOffset, tt);
}

// Short human name for a Lua 5.1 value tag.
const char* TagName(std::uint32_t tt) {
  switch (tt) {
    case 0: return "nil";
    case 1: return "bool";
    case 2: return "lud";
    case 3: return "num";
    case 4: return "str";
    case 5: return "tbl";
    case 6: return "fn";
    case 7: return "ud";
    case 8: return "thr";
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
  if (!ReadTag(tv, tt) || tt != kLuaTString) return false;
  out[0] = '\0';
  std::uintptr_t ts = 0;
  if (!SafeReadPtr(tv, ts) || ts == 0) return true;
  std::uintptr_t len = 0;
  SafeReadPtr(ts + kLuaTStringLenOffset, len);
  const std::size_t n = len > max ? max : static_cast<std::size_t>(len);
  const void* data = reinterpret_cast<const void*>(ts + kLuaTStringDataOffset);
  if (!IsReadable(data, n) || n == 0) return true;
  const char* s = static_cast<const char*>(data);
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    out[i] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
  }
  out[n] = '\0';
  return true;
}

void ProbeCppCall(void* L) {
  if (L == nullptr) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + kLuaStateTopOffset, top)) return;
  if (!SafeReadPtr(state + kLuaStateBaseOffset, base)) return;
  if (top <= base) return;

  int n = static_cast<int>((top - base) / kLuaTValueSize);
  if (n <= 0) return;
  if (n > kMaxCppArgs) n = kMaxCppArgs;

  char sig[192];
  std::size_t used = 0;

  // Arg 1: the service/object handle. Keep the pointer (as lightuserdata) so
  // methods can be grouped per service; otherwise fall back to the type tag.
  const std::uintptr_t slot0 = base;
  std::uint32_t tt0 = 0;
  std::uintptr_t svc = 0;
  if (ReadTag(slot0, tt0) && tt0 == kLuaTLightUserData) {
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
    if (ReadStringValue(base + kLuaTValueSize, method, 40)) {
      have_method = method[0] != '\0';
      AppendLiteral(sig, sizeof(sig), used, "\"");
      AppendLiteral(sig, sizeof(sig), used, method);
      AppendLiteral(sig, sizeof(sig), used, "\"");
    } else {
      AppendTypeTag(base + kLuaTValueSize, sig, sizeof(sig), used);
    }
  }

  // Args 3..n: type pattern only (values are per-object ids).
  if (n > 2) {
    AppendLiteral(sig, sizeof(sig), used, " (");
    for (int i = 2; i < n; ++i) {
      if (i != 2) AppendLiteral(sig, sizeof(sig), used, ",");
      std::uint32_t tt = 0;
      ReadTag(base + static_cast<std::uintptr_t>(i) * kLuaTValueSize, tt);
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
  if (!SafeReadPtr(state + kLuaStateTopOffset, top)) return;
  if (!SafeReadPtr(state + kLuaStateBaseOffset, base)) return;
  if (top <= base) return;

  const int n = static_cast<int>((top - base) / kLuaTValueSize);
  if (n < 3) return;

  char method[48] = {0};
  if (!ReadStringValue(base + kLuaTValueSize, method, 40)) return;
  if (method[0] == '\0') return;
  if (std::strstr(method, "Variable") == nullptr) return;

  char name[80] = {0};
  int name_index = -1;
  const int limit = (n > kMaxCppArgs) ? kMaxCppArgs : n;
  for (int i = 2; i < limit; ++i) {
    std::uint32_t tt = 0;
    const std::uintptr_t slot = base + static_cast<std::uintptr_t>(i) * kLuaTValueSize;
    if (!ReadTag(slot, tt)) break;
    if (tt != kLuaTString) continue;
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
  if (ReadTag(base, tt0) && tt0 == kLuaTLightUserData) {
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
    const std::uintptr_t slot = base + static_cast<std::uintptr_t>(i) * kLuaTValueSize;
    if (!ReadTag(slot, tt)) break;
    if (tt != kLuaTLightUserData) continue;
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

}  // namespace

extern "C" {

// Trampolines consumed by thunks.S.
void* g_task_trampoline = nullptr;
void* g_registrar_trampoline = nullptr;

#if defined(__GNUC__)
void dbh_task_thunk(void);
void dbh_registrar_thunk(void);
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

// Luna `CppCall(service, method, ...)` — the Lua->C++ service bridge. This runs
// for every script-initiated engine call, so it is the primary "is script
// traffic flowing, and where" probe. We count every invocation and sample the
// stack arguments (1 in 16) to build a census of what the scripts ask of the
// engine. Counted *before* the trampoline so an entry is always observed even
// if the call-through faults.
extern "C" int DetourCppCall(void* L) {
  const std::uint64_t n = g_cpp_call_count.fetch_add(1, std::memory_order_relaxed);
  if ((n & kCppSampleMask) == 0) {
    ProbeCppCall(L);
  }
  if ((n & kVarSampleMask) == 0) {
    ProbeVarName(L);
  }
  // DBH bridge: inject the namespace on the first call, then dispatch the
  // per-frame tick. Safe here because we are inside a Lua C function on the
  // Lua thread.
  LuaBridgeOnCppCall(L);
  auto fn = reinterpret_cast<CppCallFn>(g_cpp_call_trampoline);
  return fn(L);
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

  if (rt.cpp_call_handler != 0) {
    if (!HookInstall("cpp_call", kHookCppCall, reinterpret_cast<void*>(rt.cpp_call_handler),
                     reinterpret_cast<void*>(&DetourCppCall), &g_cpp_call_trampoline)) {
      LogError("hooks: cpp-call detour failed: %s", LastHookError());
      ok = false;
    }
  } else {
    LogWarn("hooks: no cpp-call anchor; cpp-call counter disabled.");
  }

#if defined(__GNUC__)
  if (rt.frame_task_advance != 0) {
    if (!HookInstall("frame_task_advance", kHookFrameTask,
                     reinterpret_cast<void*>(rt.frame_task_advance),
                     reinterpret_cast<void*>(&dbh_task_thunk), &g_task_trampoline)) {
      LogError("hooks: task-advance detour failed: %s", LastHookError());
      ok = false;
    }
  } else {
    LogWarn("hooks: no task-advance anchor; per-task events disabled.");
  }

  if (rt.gcp_script_event_registrar != 0) {
    if (!HookInstall("gcp_script_event_registrar", kHookRegistrar,
                     reinterpret_cast<void*>(rt.gcp_script_event_registrar),
                     reinterpret_cast<void*>(&dbh_registrar_thunk), &g_registrar_trampoline)) {
      LogError("hooks: script-event registrar detour failed: %s", LastHookError());
      ok = false;
    }
  } else {
    LogWarn("hooks: no registrar anchor; script-system-ready event disabled.");
  }
#else
  // The per-task and registrar detours are assembly thunks (thunks.S) built
  // only by the GNU assembler. On MSVC they are not compiled in, so those two
  // events are unavailable even though the anchors resolve.
  LogWarn("hooks: per-task and registrar detours require the GNU-assembler thunks "
          "(MinGW/Clang); not installed on this toolchain.");
#endif

  if (ok) {
    LogInfo("hooks: %zu hook(s) installed.", HookCount());
  }
  return ok;
}

void RemoveHooks() {
  HookRemoveAll();
  g_dispatcher_trampoline = nullptr;
  g_send_event_trampoline = nullptr;
  g_cpp_call_trampoline = nullptr;
  g_task_trampoline = nullptr;
  g_registrar_trampoline = nullptr;
}

std::uint64_t HookFrameCount() { return g_frame_count.load(std::memory_order_relaxed); }
std::uint64_t HookTaskCount() { return g_task_count.load(std::memory_order_relaxed); }
std::uint64_t HookScriptEventCount() {
  return g_script_event_count.load(std::memory_order_relaxed);
}
std::uint64_t HookCppCallCount() { return g_cpp_call_count.load(std::memory_order_relaxed); }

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

void LogCppCallCensus(int top_n) {
  CppSig snap[kMaxCppSigs];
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
  HookSetEnabled(kHookFrameDispatcher, (mask & kHookFrameDispatcher) != 0);
  HookSetEnabled(kHookFrameTask, (mask & kHookFrameTask) != 0);
  HookSetEnabled(kHookSendEvent, (mask & kHookSendEvent) != 0);
  HookSetEnabled(kHookRegistrar, (mask & kHookRegistrar) != 0);
  HookSetEnabled(kHookCppCall, (mask & kHookCppCall) != 0);
  g_hook_mask.store(mask, std::memory_order_relaxed);
  LogInfo("hooks: mask set to 0x%x (guard=%u dispatcher=%u task=%u send=%u registrar=%u cpp=%u)",
          mask, (mask & kHookGuard) ? 1u : 0u, (mask & kHookFrameDispatcher) ? 1u : 0u,
          (mask & kHookFrameTask) ? 1u : 0u, (mask & kHookSendEvent) ? 1u : 0u,
          (mask & kHookRegistrar) ? 1u : 0u, (mask & kHookCppCall) ? 1u : 0u);
}

unsigned HookMask() { return g_hook_mask.load(std::memory_order_relaxed); }

}  // namespace dbh
