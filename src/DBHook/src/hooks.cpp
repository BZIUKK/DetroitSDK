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
// CppCall's arguments are the Lua stack slots 1..(top-base)/16. We read them
// directly — no call back into game Lua — and sample 1 call in 16 so the hot
// path stays cheap. Distinct argument signatures are collected (bounded) and
// logged once; the frame watch periodically prints the most frequent.

constexpr std::uintptr_t kLuaStateTopOffset = 0x10;
constexpr std::uintptr_t kLuaStateBaseOffset = 0x18;
constexpr std::uintptr_t kLuaTValueSize = 16;
constexpr std::uintptr_t kLuaTValueTypeOffset = 8;
constexpr std::uintptr_t kLuaTStringLenOffset = 0x10;
constexpr std::uintptr_t kLuaTStringDataOffset = 0x18;
constexpr std::uint32_t kLuaTString = 4u;

constexpr int kMaxCppArgs = 6;
constexpr int kMaxCppSigs = 400;
constexpr unsigned kCppSampleMask = 0x0Fu;  // capture 1 call in 16

struct CppSig {
  char text[192];
  std::uint64_t count;
};
CppSig g_cpp_sigs[kMaxCppSigs];
int g_cpp_sig_count = 0;
std::uint64_t g_cpp_sig_overflow = 0;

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

void AppendData(char* out, std::size_t cap, std::size_t& used, const char* s, std::size_t n) {
  for (std::size_t i = 0; i < n && used + 1 < cap; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    out[used++] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
  }
}

// Describe one Lua stack slot whose TValue lives at `tv`.
void DescribeArg(std::uintptr_t tv, char* out, std::size_t cap, std::size_t& used) {
  std::uint32_t tt = 0;
  if (!SafeReadU32(tv + kLuaTValueTypeOffset, tt)) {
    AppendLiteral(out, cap, used, "<unreadable>");
    return;
  }
  if (tt == kLuaTString) {
    std::uintptr_t ts = 0;
    if (SafeReadPtr(tv, ts) && ts != 0) {
      std::uintptr_t len = 0;
      SafeReadPtr(ts + kLuaTStringLenOffset, len);
      const std::size_t n = len > 40 ? 40 : static_cast<std::size_t>(len);
      AppendLiteral(out, cap, used, "\"");
      const void* data = reinterpret_cast<const void*>(ts + kLuaTStringDataOffset);
      if (IsReadable(data, n)) {
        AppendData(out, cap, used, static_cast<const char*>(data), n);
      }
      AppendLiteral(out, cap, used, "\"");
      return;
    }
    AppendLiteral(out, cap, used, "\"\"");
    return;
  }
  char buf[16];
  std::snprintf(buf, sizeof(buf), "<t%u>", tt);
  AppendLiteral(out, cap, used, buf);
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
  for (int i = 0; i < n; ++i) {
    if (i != 0) AppendLiteral(sig, sizeof(sig), used, " | ");
    DescribeArg(base + static_cast<std::uintptr_t>(i) * kLuaTValueSize, sig, sizeof(sig), used);
  }
  sig[used < sizeof(sig) ? used : sizeof(sig) - 1] = '\0';

  bool is_new = false;
  int index = 0;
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
  }
  if (is_new) {
    LogInfo("cppcall[%d]: %s", index + 1, sig);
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
  auto fn = reinterpret_cast<CppCallFn>(g_cpp_call_trampoline);
  return fn(L);
}

extern "C" void dbh_task_advance(std::uint32_t task, void* scheduler) {
  // Runs on the hot path (144x per frame): use the dispatcher's cached frame
  // counter rather than re-reading (and re-validating) the scheduler.
  Publish(MakeEvent(kEventFrameTask, g_cached_frame.load(std::memory_order_relaxed), task,
                    scheduler));
  g_task_count.fetch_add(1, std::memory_order_relaxed);
}

extern "C" void dbh_script_system_ready(void) {
  const Runtime& rt = GetRuntime();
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

void LogCppCallCensus(int top_n) {
  CppSig snap[kMaxCppSigs];
  int count = 0;
  std::uint64_t overflow = 0;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    count = g_cpp_sig_count;
    overflow = g_cpp_sig_overflow;
    for (int i = 0; i < count; ++i) {
      snap[i] = g_cpp_sigs[i];
    }
  }
  LogInfo("cppcall census: %d distinct sigs, %llu overflow", count, overflow);
  std::sort(snap, snap + count,
            [](const CppSig& a, const CppSig& b) { return a.count > b.count; });
  for (int i = 0; i < count && i < top_n; ++i) {
    LogInfo("  cppcall top[%d]: %llu x %s", i + 1, snap[i].count, snap[i].text);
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
