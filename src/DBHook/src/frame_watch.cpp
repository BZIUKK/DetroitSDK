#include "frame_watch.h"

#include <windows.h>

#include <atomic>
#include <cstdint>

#include "guard.h"
#include "hooks.h"
#include "log.h"
#include "process_util.h"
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
  bool have_prev = false;
  bool announced_script = false;
  int ticks = 0;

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
    const std::uint64_t faults = GuardFaultCount();

    g_last_frame.store(frame);
    g_last_task.store(task);
    g_have_snapshot.store(true);

    // Report the very first script event immediately: it is the signal we are
    // hunting for during Phase 3 live validation.
    if (!announced_script && script > 0) {
      LogInfo("frame-watch: first script event observed (scriptEvents=%llu).",
              static_cast<unsigned long long>(script));
      announced_script = true;
    }

    if (!have_prev) {
      LogInfo("frame-watch: online. scheduler=0x%llx frame=%u curTask=%u tasks=%llu script=%llu "
              "mask=0x%x",
              static_cast<unsigned long long>(scheduler), frame, task,
              static_cast<unsigned long long>(tasks), static_cast<unsigned long long>(script),
              HookMask());
      prev_frame = frame;
      prev_tasks = tasks;
      prev_script = script;
      have_prev = true;
    } else if (ticks % 10 == 0) {
      const std::uint32_t delta = frame - prev_frame;
      const std::uint64_t dtasks = tasks - prev_tasks;
      const std::uint64_t dscript = script - prev_script;
      LogInfo("frame-watch: frame=%u (+%u/10s) curTask=%u tasks=%llu (+%llu/10s) "
              "script=%llu (+%llu/10s) faults=%llu mask=0x%x",
              frame, delta, task, static_cast<unsigned long long>(tasks),
              static_cast<unsigned long long>(dtasks), static_cast<unsigned long long>(script),
              static_cast<unsigned long long>(dscript), static_cast<unsigned long long>(faults),
              HookMask());
      prev_frame = frame;
      prev_tasks = tasks;
      prev_script = script;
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
    WaitForSingleObject(g_thread, 3000);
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
