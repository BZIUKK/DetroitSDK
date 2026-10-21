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
#include "cppcall_diag.h"
#include "event_bus.h"
#include "guard.h"
#include "hook_engine.h"
#include "log.h"
#include "lua_abi.h"
#include "lua_bridge.h"
#include "process_util.h"
#include "script_trace.h"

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

std::atomic<std::uint64_t> g_frame_count{0};
std::atomic<std::uint64_t> g_task_count{0};
std::atomic<std::uint64_t> g_script_event_count{0};
std::atomic<std::uint64_t> g_cpp_call_count{0};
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

// Publish with the crash guard armed; a faulting subscriber is abandoned. With
// no subscriber for this type there is nothing to guard, so the fast path skips
// both the copy and the guard frame (the per-task event fires 140x a frame).
void Publish(const Event& ev) {
  if (!EventsHasSubscribers(ev.type)) {
    EventsPublish(ev);
    return;
  }
  GuardRun(&PublishBody, const_cast<Event*>(&ev));
}

std::uint32_t FrameOf(const Runtime& rt, std::uintptr_t scheduler) {
  return ReadFrameCounter(rt, scheduler);
}

struct CppCallBody {
  CppCallFn fn;
  void* L;
  int ret;
};

void RunCppCall(void* ctx) {
  CppCallBody* c = static_cast<CppCallBody*>(ctx);
  c->ret = c->fn(c->L);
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

  // The task slot cannot advance until the dispatcher runs, so one read serves
  // both edges.
  const std::uint32_t task = ReadCurrentTask(rt, sched);
  Publish(MakeEvent(kEventFrameBegin, frame, task, scheduler));

  auto fn = reinterpret_cast<DispatcherFn>(g_dispatcher_trampoline);
  void* ret = fn(scheduler);

  Publish(MakeEvent(kEventFrameEnd, frame, task, scheduler));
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

// Luna `CppCall(service, method, ...)` - the Lua->C++ service bridge. This runs
// for every script-initiated engine call, so it is the primary "is script
// traffic flowing, and where" probe. We count every invocation and sample the
// stack arguments (1 in 16) to build a census of what the scripts ask of the
// engine. Counted *before* the trampoline so an entry is always observed even
// if the call-through faults.
extern "C" int DetourCppCall(void* L) {
  const std::uint64_t n = g_cpp_call_count.fetch_add(1, std::memory_order_relaxed);
  const bool diag = CppDiagEnabled();
  const bool crash_diag = CrashDiagEnabled();
  const bool script_filter = AudioScriptFilterEnabled();
  const bool sample_window = diag && (n & kVarSampleMask) == 0;
  // Owner tracking is not a diagnostic: DBH.OwnerOf and DBH.GetVariable read the
  // table it fills, so it keeps running with log_cppcalls=0 at a lower rate.
  const bool owner_window = (n & kOwnerSampleMask) == 0;
  if (diag && (n & kCppSampleMask) == 0) {
    ProbeCppCall(L);
  }
  if (owner_window) {
    ProbeVarName(L);
  }
  // DBH bridge: inject the namespace on the first call, then dispatch the
  // per-frame tick. Safe here because we are inside a Lua C function on the
  // Lua thread. This is a single atomic check once the frame source is live.
  LuaBridgeOnCppCall(L);
  // The argument count has to be taken *before* the call. Afterwards the engine
  // has collapsed the stack. Only take it when something below actually reads
  // it: it costs two validated reads on the hottest path in the DLL.
  const bool need_nargs = diag || crash_diag || script_filter;
  const int nargs = need_nargs ? CppCallArgCount(L) : 0;
  // Record what we are about to call: if it faults inside the engine, the
  // guard's handler logs this name next to the dump's RIP, which is the only
  // way to identify the call (its arguments are in the Lua heap, not the dump).
  if (crash_diag) {
    NoteCrashCall(L, nargs);
  }
  if (script_filter && AudioFilterScriptCall(L, nargs)) {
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

// Mid-function task-advance hook (called from thunks.S). Publishes the task
// event and caches nothing else; the trace lives in script_trace.cpp.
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
                       ScriptTraceDetour(), ScriptTraceTrampolineSlot())) {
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
std::uint64_t HookLuaLoadCount() { return ScriptTraceLoadCount(); }

// Last engine frame seen by the dispatcher detour. Exported as
// DBHook_GetFrameCounter, so it stays valid with `frame_watch=0`.
std::uint32_t HookCurrentFrame() { return g_cached_frame.load(std::memory_order_relaxed); }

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
