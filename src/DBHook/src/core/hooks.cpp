#include "hooks.h"

#include <windows.h>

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
#include "game_state.h"
#include "guard.h"
#include "hook_engine.h"
#include "log.h"
#include "lua_abi.h"
#include "lua_bridge.h"
#include "perf.h"
#include "process_util.h"
#include "provider.h"
#include "script_trace.h"
#include "seq_events.h"
#include "seq_patch.h"
#include "ui_events.h"
#include "ui_subst.h"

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
// Event publication is wrapped in GuardRun(), so a fault in DBHook (or a
// misbehaving subscriber) is trapped instead of taking the game down. The rest
// of a detour body is not automatically guarded; only the mod-issued CppCall
// path opts into foreign-code recovery.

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

// --- Lightweight frame-time evidence ---------------------------------------
// One QPC pair per frame and a 600-frame ring (about 10 s at 60 fps), enabled
// only by `perf_log=1`. It is deliberately small: the point is to diagnose
// multi-frame stutters, not to run a profiler during normal play. The summary
// is emitted once per ring, so an enabled session costs one log line every
// ~10 s and no per-frame allocation.
struct FramePerf {
  LONGLONG freq = 0;
  LONGLONG last = 0;
  LONGLONG lua_begin = 0;
  std::uint32_t samples[600]{};
  std::uint32_t count = 0;
  std::uint64_t slow17 = 0;
  std::uint64_t slow33 = 0;
  std::uint64_t slow50 = 0;
  std::uint64_t lua_us = 0;
  std::uint64_t lua_max_us = 0;
  std::uint64_t lua_last_us = 0;
  // Written by HookPerfNoteOwner/HookPerfNotePoll, which run on the Lua thread,
  // and reset by FramePerfBegin on the frame thread. Atomic so `perf_log=1`
  // does not introduce a data race when those threads differ.
  std::atomic<std::uint64_t> owner_last_us{0};
  std::atomic<std::uint64_t> poll_last_us{0};
  std::uint64_t prev_cpp = 0;
  std::uint64_t prev_cpp_frame = 0;
  std::uint64_t prev_tasks = 0;
  std::uint64_t prev_audio = 0;
};
FramePerf g_frame_perf;
// Throttles the per-slow-frame warning so a sustained stutter does not force a
// log flush every frame.
std::uint64_t g_last_slow_log_ms = 0;

bool PerfEnabled() {
  static const bool enabled = ConfigGetBool("perf_log", "DBH_PERF_LOG", false);
  return enabled;
}

void FramePerfLog() {
  if (g_frame_perf.count == 0) return;
  std::uint32_t sorted[600];
  const std::uint32_t n = g_frame_perf.count;
  std::memcpy(sorted, g_frame_perf.samples, sizeof(std::uint32_t) * n);
  std::sort(sorted, sorted + n);
  const std::uint32_t p50 = sorted[(n - 1) * 50 / 100];
  const std::uint32_t p95 = sorted[(n - 1) * 95 / 100];
  const std::uint32_t p99 = sorted[(n - 1) * 99 / 100];
  const std::uint32_t pmax = sorted[n - 1];
  const std::uint64_t cpp = g_cpp_call_count.load(std::memory_order_relaxed);
  const std::uint64_t tasks = g_task_count.load(std::memory_order_relaxed);
  const std::uint64_t audio = AudioPostCount();
  LogInfo("perf: frames=%u p50=%u p95=%u p99=%u max=%u us; >16.7ms=%llu >33ms=%llu "
          ">50ms=%llu; cpp=+%llu tasks=+%llu audio=+%llu; lua avg=%llu us max=%llu us",
          n, p50, p95, p99, pmax,
          static_cast<unsigned long long>(g_frame_perf.slow17),
          static_cast<unsigned long long>(g_frame_perf.slow33),
          static_cast<unsigned long long>(g_frame_perf.slow50),
          static_cast<unsigned long long>(cpp - g_frame_perf.prev_cpp),
          static_cast<unsigned long long>(tasks - g_frame_perf.prev_tasks),
          static_cast<unsigned long long>(audio - g_frame_perf.prev_audio),
          static_cast<unsigned long long>(g_frame_perf.lua_us / n),
          static_cast<unsigned long long>(g_frame_perf.lua_max_us));
  g_frame_perf.prev_cpp = cpp;
  g_frame_perf.prev_tasks = tasks;
  g_frame_perf.prev_audio = audio;
  g_frame_perf.count = 0;
  g_frame_perf.slow17 = 0;
  g_frame_perf.slow33 = 0;
  g_frame_perf.slow50 = 0;
  g_frame_perf.lua_us = 0;
  g_frame_perf.lua_max_us = 0;
}

void FramePerfBegin(std::uint32_t frame) {
  if (!PerfEnabled()) return;
  if (g_frame_perf.freq == 0) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_frame_perf.freq = f.QuadPart;
    g_frame_perf.prev_cpp = g_cpp_call_count.load(std::memory_order_relaxed);
    g_frame_perf.prev_cpp_frame = g_frame_perf.prev_cpp;
    g_frame_perf.prev_tasks = g_task_count.load(std::memory_order_relaxed);
    g_frame_perf.prev_audio = AudioPostCount();
  }
  const LONGLONG now = PerfNow();
  if (g_frame_perf.last != 0) {
    std::uint64_t us = PerfUs(g_frame_perf.last, now);
    if (us > 1000000) us = 1000000;  // clamped: loading screens are not stutter
    const std::uint64_t cpp_now = g_cpp_call_count.load(std::memory_order_relaxed);
    if (us >= 33000) {
      // Rate-limit: LogWarn flushes the async log, so an unthrottled warning
      // would turn a 20 fps stutter into ~20 disk flushes per second.
      const std::uint64_t now_ms = GetTickCount64();
      if (now_ms - g_last_slow_log_ms >= 5000) {
        g_last_slow_log_ms = now_ms;
        LogWarn("perf: slow frame %u: %llu us; lua=%llu us owner=%llu us poll=%llu us cpp=+%llu",
                frame, static_cast<unsigned long long>(us),
                static_cast<unsigned long long>(g_frame_perf.lua_last_us),
                static_cast<unsigned long long>(
                    g_frame_perf.owner_last_us.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(
                    g_frame_perf.poll_last_us.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(cpp_now - g_frame_perf.prev_cpp_frame));
      }
    }
    g_frame_perf.prev_cpp_frame = cpp_now;
    g_frame_perf.samples[g_frame_perf.count++] = static_cast<std::uint32_t>(us);
    if (us >= 16667) ++g_frame_perf.slow17;
    if (us >= 33000) ++g_frame_perf.slow33;
    if (us >= 50000) ++g_frame_perf.slow50;
    if (g_frame_perf.count == 600) FramePerfLog();
  }
  g_frame_perf.last = now;
  g_frame_perf.lua_begin = now;
  g_frame_perf.owner_last_us.store(0, std::memory_order_relaxed);
  g_frame_perf.poll_last_us.store(0, std::memory_order_relaxed);
}

void FramePerfLuaEnd() {
  if (!PerfEnabled()) return;
  const std::uint64_t us = PerfUs(g_frame_perf.lua_begin, PerfNow());
  g_frame_perf.lua_us += us;
  g_frame_perf.lua_last_us = us;
  if (us > g_frame_perf.lua_max_us) g_frame_perf.lua_max_us = us;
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
  FramePerfBegin(frame);
  g_cached_frame.store(frame, std::memory_order_relaxed);
  PublishMainAction(kActionFrameDispatch, 0, nullptr);

  // Native provider refresh: queue controller/language work before the Lua tick
  // so a request created here can be serviced in the same frame.
  ProviderOnFrame(frame);
  // DBH bridge frame source: drives DBH.OnFrame once per frame, independent of
  // script activity (the VM is idle here, before the dispatcher runs tasks).
  LuaBridgeOnFrame(frame);
  FramePerfLuaEnd();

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
  // Owner tracking is not a diagnostic, but it is only needed once a mod asks
  // for an owner: DBH.OwnerOf/GetVariable set the request flag, then this probe
  // runs at a lower rate. A session that never reads owners skips it entirely.
  const bool owner_window = (n & kOwnerSampleMask) == 0;
  const bool in_mod = LuaBridgeInModCode();
  if (diag && (n & kCppSampleMask) == 0) {
    ProbeCppCall(L);
  }
  if (owner_window && LuaBridgeOwnerTrackingRequested()) {
    ProbeVarName(L);
  }
  // DBH bridge: inject the namespace on the first call, then dispatch the
  // per-frame tick. Safe here because we are inside a Lua C function on the
  // Lua thread. This is a single atomic check once the frame source is live.
  LuaBridgeOnCppCall(L);
  // The argument count has to be taken *before* the call. Afterwards the engine
  // has collapsed the stack. DBH.Game observes the same arguments (lifecycle
  // method names and the save-path strings), so this is no longer conditional on
  // diagnostics.
  std::uintptr_t svc = 0;
  const int nargs = CppCallArgCount(L, &svc);
  // Record what we are about to call: if it faults inside the engine, the
  // guard's handler logs this name next to the dump's RIP, which is the only
  // way to identify the call (its arguments are in the Lua heap, not the dump).
  // The method string costs two validated pointer reads plus a copy, so keep it
  // for mod-issued calls, diagnostics, and a 1-in-16 sample of engine traffic;
  // the service/frame/arity fields are always cheap.
  if (crash_diag) {
    NoteCrashCall(L, nargs, svc,
                  diag || in_mod || ((n & kCppSampleMask) == 0));
  }
  if (script_filter && AudioFilterScriptCall(L, nargs)) {
    // Drop the event before the engine's sound controller sees it. Returning 0
    // leaves no result on the stack; PostComSoundEvent's callers ignore it.
    AudioNoteScriptDrop();
    return 0;
  }
  // Read-only DBH.Game state: lifecycle methods plus the save-path strings the
  // engine writes. Must run before the trampoline, while the arguments are still
  // the arguments.
  GameStateObserve(L, nargs, g_cached_frame.load(std::memory_order_relaxed));
#ifndef NDEBUG
  // The return harvest is compiled out in release, so the argument copy that
  // feeds it is dead work there; keep it for the debug diagnostic only.
  // This is the census 1-in-4 window, not the owner probe's separate 1-in-8
  // window above.
  const bool sample_window = diag && (n & kVarSampleMask) == 0;
  // The arguments go with it: the handler may overwrite or drop their slots.
  CppCallSnapshot snap{};
  if (sample_window) {
    CaptureCppArgs(L, nargs, snap);
  }
#endif
  auto fn = reinterpret_cast<CppCallFn>(g_cpp_call_trampoline);

  // Fast path: the engine's own script traffic is not our code. There is
  // nothing to recover inside DBHook and a fault in the engine must propagate
  // exactly as it would without the hook, so do not pay for a TLS frame and the
  // 17-register capture on every call. Mod-issued calls keep the full foreign
  // recovery; diagnostics/filters keep the guard so their extra reads stay
  // contained.
  if (!in_mod && !diag && !script_filter) {
    return fn(L);
  }

  // A mod-issued engine call runs under a guard frame that opts into recovering
  // a fault raised *outside* DBHook (inside the engine); the engine's own script
  // traffic is left to fault and propagate exactly as before. On recovery we
  // present the C function's result as a single nil and raise in the mod
  // environment, so the fault becomes a Lua error rather than a crash.
  CppCallBody body{fn, L, 0};
  const bool ok = GuardRunRecoveringForeign(&RunCppCall, &body, in_mod);
  int ret;
  if (ok) {
    ret = body.ret;
  } else {
    ret = LuaBridgeRecoveredCppCall(L);
  }
#ifndef NDEBUG
  // Sample the *engine's own* variable reads after the call has produced them.
  // A recovered call left no genuine result, so it is not sampled.
  if (ok && sample_window) {
    ProbeCppReturn(L, nargs, ret, snap);
  }
#endif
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

// UI_MENU_RESOURCE file substitution (optional, plain function-entry detour,
// MSVC-safe). Installed whenever its anchors resolve and the kill switch allows
// it: plugins register filters after hooks install, and the detour holds a file
// offered before plugins load (UiSubstAwaitPlugins). Bootstrap calls this before
// it hashes the executable, because the engine may load its boot movies in the
// meantime; InstallHooks calls it again for a build the early check did not
// recognise. Only the first successful call with resolved anchors does
// anything; a failed install resets the flag so the normal hook pass can retry.
bool InstallUiSubstHook(const Runtime& rt) {
  static bool attempted = false;  // bootstrap thread only
  if (attempted) return UiSubstAvailable();
  if (!UiSubstEnabled() || rt.ui_file_add == 0 || rt.engine_alloc == 0 ||
      rt.engine_free == 0 || rt.engine_allocator == 0) {
    return false;
  }
  attempted = true;
  UiSubstEngine engine;
  engine.alloc = reinterpret_cast<UiEngineAllocFn>(rt.engine_alloc);
  engine.free = reinterpret_cast<UiEngineFreeFn>(rt.engine_free);
  engine.allocator_global = reinterpret_cast<void* const*>(rt.engine_allocator);
  UiSubstConfigure(engine);
  // Marked installed first: the detour only holds a file while it is available,
  // and a file can arrive the moment the hook goes live.
  UiSubstSetInstalled(true);
  if (!HookInstall("ui_subst", kHookUiSubst, reinterpret_cast<void*>(rt.ui_file_add),
                   UiSubstDetour(), UiSubstTrampolineSlot())) {
    UiSubstSetInstalled(false);
    attempted = false;  // let the normal InstallHooks pass retry
    LogWarn("hooks: optional ui_subst detour failed: %s", LastHookError());
    return false;
  }
  LogInfo("hooks: ui_subst detour enabled (%zu filter(s)).", UiSubstFilterCount());
  return true;
}

void DropUiSubstHook() {
  UiSubstSetInstalled(false);
  HookSetEnabled(kHookUiSubst, false);
  // Deliberately leave the one-shot install flag set. The disabled hook entry
  // remains registered in the engine; installing a second address for this bit
  // would make a later hook_mask change enable both the early (wrong) target
  // and the confirmed one. A hash mismatch therefore leaves UI substitution off
  // for the session, which is the safe outcome.
}

bool InstallHooks(const Runtime& rt) {
  bool ok = true;
  LogInfo("hooks: installing detours ...");

  // First, unless Bootstrap already installed it: the engine loads its boot
  // movies while the other hooks go in.
  if (!UiSubstEnabled()) {
    LogInfo("hooks: ui_subst disabled (ui_subst=0).");
  } else if (rt.ui_file_add == 0 || rt.engine_alloc == 0 || rt.engine_free == 0 ||
             rt.engine_allocator == 0) {
    LogInfo("hooks: ui_subst anchors not located for this build; UI file substitution "
            "unavailable.");
  } else {
    InstallUiSubstHook(rt);
  }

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

  // Script-load trace: off by default; it is the opt-in way a mod author finds a
  // script to edit. lua_load is the engine's chunk loader; tracing it shows which
  // shipped BigFile scripts reach the VM at load time (see docs/qdlua-tool.md
  // S11). A function-entry detour, so it also works on MSVC.
  //
  // The detour is also the carrying path for `DBH.Scripts.Replace`, so it must
  // be installed while mods can run even when tracing/substitution are off: a
  // mod registers its replacement after hooks are installed.
  const bool trace_scripts = TraceScriptsEnabled();
  const bool subst_scripts = SubstConfigured();
  const bool mods_enabled = !ConfigGetBool("no_mods", "DBH_NO_MODS", false);
  if (trace_scripts || subst_scripts || mods_enabled) {
    if (rt.lua_load != 0) {
      if (!HookInstall("lua_load_trace", kHookLuaLoad, reinterpret_cast<void*>(rt.lua_load),
                       ScriptTraceDetour(), ScriptTraceTrampolineSlot())) {
        LogWarn("hooks: lua_load detour failed: %s", LastHookError());
      } else {
        LogInfo("hooks: lua_load detour enabled (trace=%s, subst=%s, mods=%s).",
                trace_scripts ? "on" : "off", subst_scripts ? "on" : "off",
                mods_enabled ? "on" : "off");
      }
    } else {
      LogWarn("hooks: lua_load detour requested but the anchor is unresolved.");
    }
  } else {
    LogInfo("hooks: script-load trace disabled (trace_scripts=0, no_mods=1).");
  }

  // SEQUENCE load-path patching (optional, like the audio hook). Two detours
  // share one mod-owned rule table: the generic ring-stream read primitive
  // (FUN_1405A8040) patches ring bytes ahead of the parser cursor — the
  // deterministic path — and the chunk handler entry stays as redundancy.
  // Both are MSVC-safe plain function-entry detours.
  //
  // Install whenever the kill switch allows it, even with zero rules: mods load
  // after hooks, so a rule registered later must find the detours already live.
  // With no rules the read detour is just a trampoline call (~3 ns).
  if (SeqPatchEnabled()) {
    if (rt.stream_read != 0) {
      if (!HookInstall("seq_read_patch", kHookSeqPatch,
                       reinterpret_cast<void*>(rt.stream_read), SeqReadDetour(),
                       SeqReadTrampolineSlot())) {
        LogWarn("hooks: optional seq_read_patch detour failed: %s", LastHookError());
      } else {
        LogInfo("hooks: seq_read_patch detour enabled (%zu rule(s)).", SeqPatchRuleCount());
      }
    } else {
      LogWarn("hooks: no stream_read anchor; SEQUENCE read-ahead patching unavailable.");
    }
    if (rt.seq_chunk_handler != 0) {
      if (!HookInstall("seq_patch", kHookSeqPatch,
                       reinterpret_cast<void*>(rt.seq_chunk_handler), SeqPatchDetour(),
                       SeqPatchTrampolineSlot())) {
        LogWarn("hooks: optional seq_patch detour failed: %s", LastHookError());
      } else {
        LogInfo("hooks: seq_patch detour enabled (backup).");
      }
    }
  } else {
    LogInfo("hooks: seq_patch disabled (seq_patch=0).");
  }

  // UI movie events (optional, plain function-entry detour on a __thiscall
  // that is an ordinary two-argument x64 call). Observes only; plugins
  // subscribe after hooks install.
  if (UiEventsEnabled()) {
    if (rt.ui_handler_call != 0 && rt.ui_movie_bridge_vtable != 0) {
      UiEventsConfigure(rt.ui_movie_bridge_vtable);
      if (!HookInstall("ui_events", kHookUiEvents, reinterpret_cast<void*>(rt.ui_handler_call),
                       UiEventsDetour(), UiEventsTrampolineSlot())) {
        LogWarn("hooks: optional ui_events detour failed: %s", LastHookError());
        UiEventsSetInstalled(false);
      } else {
        UiEventsSetInstalled(true);
        LogInfo("hooks: ui_events detour enabled (%zu subscriber(s)).",
                UiEventsSubscriberCount());
      }
    } else {
      LogInfo("hooks: ui_events anchors not located for this build; UI movie events "
              "unavailable.");
    }
  } else {
    LogInfo("hooks: ui_events disabled (ui_events=0).");
  }

  // Sequence clip events (optional, plain function-entry detour on an ordinary
  // three-argument x64 call). Observes only; plugins subscribe after hooks
  // install.
  if (SeqEventsEnabled()) {
    if (rt.seq_event_feed != 0) {
      if (!HookInstall("seq_events", kHookSeqEvents, reinterpret_cast<void*>(rt.seq_event_feed),
                       SeqEventsDetour(), SeqEventsTrampolineSlot())) {
        LogWarn("hooks: optional seq_events detour failed: %s", LastHookError());
        SeqEventsSetInstalled(false);
      } else {
        SeqEventsSetInstalled(true);
        LogInfo("hooks: seq_events detour enabled (%zu subscriber(s)).",
                SeqEventsSubscriberCount());
      }
    } else {
      LogInfo("hooks: seq_events anchor not located for this build; sequence clip events "
              "unavailable.");
    }
  } else {
    LogInfo("hooks: seq_events disabled (seq_events=0).");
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
                           kHookAudio,          kHookSeqPatch,    kHookUiSubst,
                           kHookUiEvents,       kHookSeqEvents};
  for (const unsigned bit : bits) {
    const bool want = (mask & bit) != 0;
    if (!HookSetEnabled(bit, want) && want) {
      LogWarn("hooks: mask bit 0x%x requested but no hook carries it (not installed).", bit);
    }
  }
  // Report what is enabled now, not what was requested: the guard is whatever
  // GuardSetEnabled left in place, and the hook bits come from the engine.
  const unsigned applied = HookMask();
  if ((applied & kHookFrameDispatcher) == 0) {
    // No frame source any more: let the Lua bridge fall back to the CppCall
    // cadence instead of trusting a tick that will never arrive.
    LuaBridgeOnFrameSourceDisabled();
  }
  LogInfo("hooks: mask 0x%x requested -> 0x%x applied "
          "(guard=%u dispatcher=%u task=%u send=%u registrar=%u cpp=%u scriptload=%u audio=%u "
          "seqpatch=%u uisubst=%u uievents=%u seqevents=%u)",
          mask, applied, (applied & kHookGuard) ? 1u : 0u,
          (applied & kHookFrameDispatcher) ? 1u : 0u, (applied & kHookFrameTask) ? 1u : 0u,
          (applied & kHookSendEvent) ? 1u : 0u, (applied & kHookRegistrar) ? 1u : 0u,
          (applied & kHookCppCall) ? 1u : 0u, (applied & kHookLuaLoad) ? 1u : 0u,
          (applied & kHookAudio) ? 1u : 0u, (applied & kHookSeqPatch) ? 1u : 0u,
          (applied & kHookUiSubst) ? 1u : 0u, (applied & kHookUiEvents) ? 1u : 0u,
          (applied & kHookSeqEvents) ? 1u : 0u);
}

unsigned HookMask() {
  unsigned mask = HookEnabledBits();
  if (GuardEnabled()) mask |= kHookGuard;
  return mask;
}

void HookPerfNoteOwner(std::uint64_t us) {
  if (PerfEnabled()) g_frame_perf.owner_last_us.store(us, std::memory_order_relaxed);
}
void HookPerfNotePoll(std::uint64_t us) {
  if (PerfEnabled()) g_frame_perf.poll_last_us.store(us, std::memory_order_relaxed);
}

}  // namespace dbh
