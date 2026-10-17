#include "frame_watch.h"

#include <windows.h>

#include <atomic>
#include <cstdint>

#include "guard.h"
#include "hooks.h"
#include "log.h"
#include "runtime.h"

namespace dbh {
namespace {

HANDLE g_stop_event = nullptr;
HANDLE g_thread = nullptr;
std::atomic<std::uint32_t> g_last_frame{0};
std::atomic<std::uint32_t> g_last_task{0};
std::atomic<bool> g_have_snapshot{false};

DWORD WINAPI WatchProc(LPVOID) {
  std::uint32_t prev_frame = 0;
  std::uint64_t prev_tasks = 0;
  std::uint64_t prev_script = 0;
  std::uint64_t prev_cpp = 0;
  bool have_prev = false;
  bool announced_script = false;
  bool announced_lua = false;
  int ticks = 0;

  // Stall detection: if the frame counter stops moving the main thread is stuck.
  // Report what it was last doing, so a hang is diagnosable after the fact.
  std::uint32_t progress_frame = 0;
  int stall_ticks = 0;
  int last_stall_report = 0;

  while (WaitForSingleObject(g_stop_event, 1000) == WAIT_TIMEOUT) {
    ++ticks;
    const Runtime& rt = GetRuntime();
    const std::uintptr_t scheduler = ResolveScheduler(rt);
    if (scheduler == 0) {
      if (ticks <= 3 || ticks % 15 == 0) {
        LogWarn("frame-watch: runtime scheduler not resolvable yet (base=0x%llx)",
                static_cast<unsigned long long>(rt.base));
      }
      continue;
    }

    const std::uint32_t frame = ReadFrameCounter(rt, scheduler);
    const std::uint32_t task = ReadCurrentTask(rt, scheduler);
    const std::uint64_t tasks = HookTaskCount();
    const std::uint64_t script = HookScriptEventCount();
    const std::uint64_t cpp = HookCppCallCount();
    const std::uint64_t faults = GuardFaultCount();

    g_last_frame.store(frame);
    g_last_task.store(task);
    g_have_snapshot.store(true);

    // Report the very first script event immediately: it is the signal we are
    // hunting for during live validation.
    if (!announced_script && script > 0) {
      LogInfo("frame-watch: first script event observed (scriptEvents=%llu).",
              static_cast<unsigned long long>(script));
      announced_script = true;
    }

    // Once the Luna VM exists, log every live lua_State* exactly once: these are
    // the game's Lua 5.1 states, the handles the bridge needs.
    if (!announced_lua) {
      std::uintptr_t states[8];
      const std::size_t n = ReadLuaStates(rt, states, 8);
      if (n > 0) {
        for (std::size_t i = 0; i < n; ++i) {
          LogInfo("frame-watch: lua state[%zu] = 0x%llx", i,
                  static_cast<unsigned long long>(states[i]));
        }
        announced_lua = true;
      }
    }

    // Stall detection: report the main thread's last action if frames stop.
    if (have_prev) {
      if (frame != progress_frame) {
        progress_frame = frame;
        stall_ticks = 0;
        last_stall_report = 0;
      } else {
        ++stall_ticks;
        if (stall_ticks >= 4 && (last_stall_report == 0 || stall_ticks - last_stall_report >= 30)) {
          ReportMainThreadStall(stall_ticks);
          last_stall_report = stall_ticks;
        }
      }
    }

    if (!have_prev) {
      LogInfo("frame-watch: online. scheduler=0x%llx frame=%u curTask=%u tasks=%llu script=%llu "
              "cpp=%llu mask=0x%x",
              static_cast<unsigned long long>(scheduler), frame, task,
              static_cast<unsigned long long>(tasks), static_cast<unsigned long long>(script),
              static_cast<unsigned long long>(cpp), HookMask());
      prev_frame = frame;
      prev_tasks = tasks;
      prev_script = script;
      prev_cpp = cpp;
      progress_frame = frame;
      have_prev = true;
    } else if (ticks % 10 == 0) {
      const std::uint32_t delta = frame - prev_frame;
      const std::uint64_t dtasks = tasks - prev_tasks;
      const std::uint64_t dscript = script - prev_script;
      const std::uint64_t dcpp = cpp - prev_cpp;
      LogInfo("frame-watch: frame=%u (+%u/10s) curTask=%u tasks=%llu (+%llu/10s) "
              "script=%llu (+%llu/10s) cpp=%llu (+%llu/10s) faults=%llu mask=0x%x",
              frame, delta, task, static_cast<unsigned long long>(tasks),
              static_cast<unsigned long long>(dtasks), static_cast<unsigned long long>(script),
              static_cast<unsigned long long>(dscript), static_cast<unsigned long long>(cpp),
              static_cast<unsigned long long>(dcpp), static_cast<unsigned long long>(faults),
              HookMask());
      prev_frame = frame;
      prev_tasks = tasks;
      prev_script = script;
      prev_cpp = cpp;
    }

    // Every 30s, dump the most frequent distinct CppCall argument signatures so
    // the census is visible without waiting for shutdown.
    if (ticks % 30 == 0) {
      LogCppCallCensus(12);
    }
  }

  LogInfo("frame-watch: stopped cleanly.");
  return 0;
}

}  // namespace

bool StartFrameWatch() {
  if (g_thread != nullptr) return true;
  g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (g_stop_event == nullptr) {
    LogError("frame-watch: CreateEvent failed (err=%lu)", GetLastError());
    return false;
  }
  g_thread = CreateThread(nullptr, 0, &WatchProc, nullptr, 0, nullptr);
  if (g_thread == nullptr) {
    LogError("frame-watch: CreateThread failed (err=%lu)", GetLastError());
    CloseHandle(g_stop_event);
    g_stop_event = nullptr;
    return false;
  }
  return true;
}

void StopFrameWatch() {
  if (g_stop_event != nullptr) SetEvent(g_stop_event);
  if (g_thread != nullptr) {
    // If the worker is wedged, do not close handles it may still use: leaking
    // them at process teardown is harmless, a use-after-close is not.
    if (WaitForSingleObject(g_thread, 3000) != WAIT_OBJECT_0) {
      LogWarn("frame-watch: worker did not stop within 3 s; leaving it and its handles alone.");
      return;
    }
    CloseHandle(g_thread);
    g_thread = nullptr;
  }
  if (g_stop_event != nullptr) {
    CloseHandle(g_stop_event);
    g_stop_event = nullptr;
  }
}

FrameSnapshot LastFrameSnapshot() {
  FrameSnapshot s{};
  s.frame_counter = g_last_frame.load();
  s.current_task = g_last_task.load();
  s.valid = g_have_snapshot.load();
  return s;
}

}  // namespace dbh
