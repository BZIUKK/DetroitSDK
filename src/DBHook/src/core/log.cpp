#include "log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <atomic>

#include "config.h"

namespace dbh {
namespace {

constexpr uint32_t kRingSlots = 1024;
constexpr std::size_t kMaxText = 1024;

struct Record {
  uint16_t len;
  char text[kMaxText];
};

std::mutex g_lock;
Record g_ring[kRingSlots];
std::atomic<uint32_t> g_head{0};
std::atomic<uint32_t> g_tail{0};

FILE* g_file = nullptr;
HANDLE g_wake = nullptr;
HANDLE g_drained = nullptr;
HANDLE g_thread = nullptr;

std::atomic<bool> g_async{false};
std::atomic<bool> g_stop{false};
std::atomic<bool> g_flush_now{false};
std::atomic<int> g_level{static_cast<int>(LogLevel::Info)};
std::atomic<uint32_t> g_flush_ms{250};
std::atomic<uint64_t> g_dropped{0};
std::atomic<bool> g_writer_wedged{false};

const char* LevelTag(LogLevel level) {
  switch (level) {
    case LogLevel::Error: return "ERROR";
    case LogLevel::Warn: return "WARN";
    case LogLevel::Info: return "INFO";
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Trace: return "TRACE";
  }
  return "INFO";
}

LogLevel ParseLevel(const char* v, LogLevel def) {
  if (v == nullptr || v[0] == '\0') return def;
  switch (v[0]) {
    case 'e': case 'E': return LogLevel::Error;
    case 'w': case 'W': return LogLevel::Warn;
    case 'i': case 'I': return LogLevel::Info;
    case 'd': case 'D': return LogLevel::Debug;
    case 't': case 'T': return LogLevel::Trace;
    case 'o': case 'O': return static_cast<LogLevel>(-1);  // off
    default: break;
  }
  char* end = nullptr;
  const long n = std::strtol(v, &end, 10);
  if (end != v && n >= 0 && n <= 4) return static_cast<LogLevel>(n);
  return def;
}

void StampLine(char* line, std::size_t cap, LogLevel level, SYSTEMTIME& st) {
  GetLocalTime(&st);
  std::snprintf(line, cap, "%02u:%02u:%02u.%03u [%5lu] %-5s ",
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                static_cast<unsigned long>(GetCurrentThreadId()), LevelTag(level));
}

void WriteRecordDirect(const char* text, std::size_t len, bool flush) {
  std::lock_guard<std::mutex> lock(g_lock);
  if (g_file == nullptr) return;
  std::fwrite(text, 1, len, g_file);
  if (flush) std::fflush(g_file);
}

void Emit(LogLevel level, const char* fmt, va_list ap) {
  if (!LogEnabled(level)) return;

  char line[kMaxText];
  SYSTEMTIME st;
  StampLine(line, sizeof(line), level, st);
  const std::size_t off = std::strlen(line);

  const int body = std::vsnprintf(line + off, sizeof(line) - off, fmt, ap);
  std::size_t len = off;
  if (body > 0) len += static_cast<std::size_t>(body);
  if (len >= sizeof(line)) len = sizeof(line) - 1;
  // Callers sometimes end a format string with '\n'; the file adds exactly one.
  while (len > off && (line[len - 1] == '\n' || line[len - 1] == '\r')) --len;
  line[len++] = '\n';

  const bool important = static_cast<int>(level) <= static_cast<int>(LogLevel::Warn);

  if (g_async.load(std::memory_order_relaxed)) {
    bool queued = false;
    {
      std::lock_guard<std::mutex> lock(g_lock);
      const uint32_t head = g_head.load(std::memory_order_relaxed);
      const uint32_t tail = g_tail.load(std::memory_order_relaxed);
      if (g_file != nullptr && head - tail < kRingSlots) {
        Record& r = g_ring[head % kRingSlots];
        std::memcpy(r.text, line, len);
        r.len = static_cast<uint16_t>(len);
        g_head.store(head + 1, std::memory_order_release);
        queued = true;
      }
    }

    // Publish the flush request only after the record is visible to the writer.
    // Setting it before the enqueue lets a writer that is already draining clear
    // the flag, write this record with wrote=true, and skip the idle flush, so a
    // WARN could sit in the stdio buffer for a full timeout.
    if (queued) {
      if (important) g_flush_now.store(true, std::memory_order_relaxed);
      if (g_wake != nullptr) SetEvent(g_wake);
      return;
    }

    g_dropped.fetch_add(1, std::memory_order_relaxed);
    if (important) g_flush_now.store(true, std::memory_order_relaxed);
    if (g_wake != nullptr) SetEvent(g_wake);
    return;  // never block the caller on the disk; the writer reports the loss
  }

  WriteRecordDirect(line, len, important);
}

DWORD WINAPI WriterProc(void*) {
  std::vector<char> batch(64 * 1024);
  uint64_t reported_drops = 0;

  for (;;) {
    const bool stopping = g_stop.load(std::memory_order_acquire);
    const DWORD timeout = stopping ? 0 : g_flush_ms.load(std::memory_order_relaxed);
    if (g_wake != nullptr) WaitForSingleObject(g_wake, timeout);

    // Drain in batches so the producer lock is only held for a memcpy.
    bool wrote = false;
    for (;;) {
      std::size_t used = 0;
      {
        std::lock_guard<std::mutex> lock(g_lock);
        uint32_t tail = g_tail.load(std::memory_order_relaxed);
        const uint32_t head = g_head.load(std::memory_order_relaxed);
        while (tail != head && used + kMaxText <= batch.size()) {
          const Record& r = g_ring[tail % kRingSlots];
          std::memcpy(batch.data() + used, r.text, r.len);
          used += r.len;
          ++tail;
        }
        g_tail.store(tail, std::memory_order_release);
      }
      if (used == 0) break;
      if (g_file != nullptr) {
        std::fwrite(batch.data(), 1, used, g_file);
        wrote = true;
      }
    }

    const uint64_t dropped = g_dropped.load(std::memory_order_relaxed);
    if (dropped != reported_drops && g_file != nullptr) {
      reported_drops = dropped;
      char line[256];
      SYSTEMTIME st;
      StampLine(line, sizeof(line), LogLevel::Warn, st);
      const std::size_t base = std::strlen(line);
      std::snprintf(line + base, sizeof(line) - base, "log: dropped %llu line(s)\n",
                    static_cast<unsigned long long>(dropped));
      std::fwrite(line, 1, std::strlen(line), g_file);
      g_flush_now.store(true, std::memory_order_relaxed);
    }

    if (g_flush_now.exchange(false, std::memory_order_relaxed) || stopping) {
      if (g_file != nullptr) std::fflush(g_file);
      if (g_drained != nullptr) SetEvent(g_drained);
    } else if (!wrote && g_file != nullptr) {
      // Idle: the stdio buffer would otherwise hold the last lines until it
      // reaches 64 KiB (or a warning forces a flush), which makes a live
      // experiment look like it produced no output. Flushing once per idle
      // timeout costs one syscall every log_flush_ms and keeps the file current.
      std::fflush(g_file);
    }
    if (stopping) break;
  }

  if (g_file != nullptr) std::fflush(g_file);
  return 0;
}

}  // namespace

bool LogInit(HMODULE self) {
  if (g_writer_wedged.load(std::memory_order_acquire)) {
    // A previous writer is wedged and still owns the file. Starting a second
    // writer would race on the same FILE*; keep the existing state.
    return false;
  }
  if (g_thread != nullptr) {
    LogClose();
    if (g_thread != nullptr) {
      // LogClose could not stop the writer; it is marked wedged.
      return false;
    }
  }

  wchar_t path[MAX_PATH]{};
  const DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return false;
  std::wstring dir(path, n);
  const auto slash = dir.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return false;
  dir.resize(slash);

  const std::wstring log_path = dir + L"\\DBHook.log";

  // One file per run; truncating keeps a crash report unambiguous.
  FILE* f = _wfopen(log_path.c_str(), L"wb");
  if (f == nullptr) return false;
  std::setvbuf(f, nullptr, _IOFBF, 64 * 1024);

  {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_file != nullptr) std::fclose(g_file);
    g_file = f;
    g_head.store(0, std::memory_order_relaxed);
    g_tail.store(0, std::memory_order_relaxed);
  }
  g_dropped.store(0, std::memory_order_relaxed);

  // Apply the level before any line is emitted; ConfigGet loads the ini once.
  char level[16];
  if (ConfigGet("log_level", "DBH_LOG_LEVEL", level, sizeof(level))) {
    LogSetLevel(ParseLevel(level, LogLevel::Info));
  }
  const int flush_ms = ConfigGetInt("log_flush_ms", "DBH_LOG_FLUSH_MS", 250, 10, 5000);

  g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_drained = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_stop.store(false, std::memory_order_relaxed);
  g_async.store(false, std::memory_order_relaxed);
  if (g_wake != nullptr) {
    g_thread = CreateThread(nullptr, 0, &WriterProc, nullptr, 0, nullptr);
    g_async.store(g_thread != nullptr, std::memory_order_release);
  }
  if (!g_async.load(std::memory_order_acquire)) {
    // Thread creation failed: keep logging, buffered, on the caller's thread.
    // Close the synchronization handles now; LogClose will not see a thread and
    // would otherwise leave them allocated for the rest of the process.
    g_thread = nullptr;
    if (g_drained != nullptr) {
      CloseHandle(g_drained);
      g_drained = nullptr;
    }
    if (g_wake != nullptr) {
      CloseHandle(g_wake);
      g_wake = nullptr;
    }
  } else {
    g_flush_ms.store(static_cast<uint32_t>(flush_ms), std::memory_order_relaxed);
  }
  return true;
}

void LogClose() {
  if (g_thread != nullptr) {
    g_stop.store(true, std::memory_order_release);
    if (g_wake != nullptr) SetEvent(g_wake);
    const DWORD waited = WaitForSingleObject(g_thread, 3000);
    if (waited == WAIT_OBJECT_0) {
      CloseHandle(g_thread);
      g_thread = nullptr;
      g_writer_wedged.store(false, std::memory_order_release);
    } else {
      // Wedged writer: leave the handle and file open rather than closing a
      // handle another thread may still be writing through. Mark it so a
      // later LogInit does not start a second writer.
      g_writer_wedged.store(true, std::memory_order_release);
      return;
    }
  }

  {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_file != nullptr) {
      std::fflush(g_file);
      std::fclose(g_file);
      g_file = nullptr;
    }
    g_head.store(0, std::memory_order_relaxed);
    g_tail.store(0, std::memory_order_relaxed);
  }
  g_async.store(false, std::memory_order_relaxed);
  if (g_drained != nullptr) {
    CloseHandle(g_drained);
    g_drained = nullptr;
  }
  if (g_wake != nullptr) {
    CloseHandle(g_wake);
    g_wake = nullptr;
  }
}

void LogFlush() {
  if (!g_async.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_file != nullptr) std::fflush(g_file);
    return;
  }
  g_flush_now.store(true, std::memory_order_relaxed);
  if (g_wake != nullptr) SetEvent(g_wake);
  if (g_drained != nullptr) WaitForSingleObject(g_drained, 250);
}

void LogSetLevel(LogLevel level) {
  g_level.store(static_cast<int>(level), std::memory_order_relaxed);
}

LogLevel LogGetLevel() {
  return static_cast<LogLevel>(g_level.load(std::memory_order_relaxed));
}

bool LogEnabled(LogLevel level) {
  return static_cast<int>(level) <= g_level.load(std::memory_order_relaxed);
}

const char* LogLevelName(LogLevel level) { return LevelTag(level); }

void LogWrite(LogLevel level, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit(level, fmt, ap);
  va_end(ap);
}

void LogInfo(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit(LogLevel::Info, fmt, ap);
  va_end(ap);
}

void LogWarn(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit(LogLevel::Warn, fmt, ap);
  va_end(ap);
}

void LogError(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit(LogLevel::Error, fmt, ap);
  va_end(ap);
}

void LogDebug(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit(LogLevel::Debug, fmt, ap);
  va_end(ap);
}

void LogTrace(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit(LogLevel::Trace, fmt, ap);
  va_end(ap);
}

}  // namespace dbh
