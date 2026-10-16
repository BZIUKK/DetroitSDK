#include "hooks.h"

#include <atomic>
#include <cstdint>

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
// traffic flowing, and where" probe. We only count invocations for now;
// decoding the (service, method) strings needs a verified lua_tolstring and is
// the next Phase 4 step. Counted *before* the trampoline so an entry is always
// observed even if the call-through faults.
extern "C" int DetourCppCall(void* L) {
  g_cpp_call_count.fetch_add(1, std::memory_order_relaxed);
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
