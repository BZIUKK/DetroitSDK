#pragma once

#include <windows.h>

namespace dbh {

// File logger for DBHook. Writes to DBHook.log next to the DLL.
//
// Lines are queued into a fixed-size ring and drained by one writer thread, so
// a log call on the game thread costs a memcpy and never waits on the disk.
// WARN and ERROR force a flush so an abrupt crash still leaves the reason; the
// queue is also drained on every idle tick (log_flush_ms) and at shutdown.
//
// Levels: a call below the configured level returns before formatting its
// arguments, so a disabled category costs one branch. `log_level` in DBHook.ini
// (or DBH_LOG_LEVEL) selects the cut-off; the default is `info`.

enum class LogLevel : int {
  Error = 0,
  Warn = 1,
  Info = 2,
  Debug = 3,
  Trace = 4,
};

// Opens DBHook.log next to `self`, applies `log_level`/`log_flush_ms` from the
// ini, and starts the writer thread. Returns false if the file could not be
// opened (logging then becomes a no-op). Safe to call once; a second call
// replaces the previous file.
bool LogInit(HMODULE self);

// Drains and closes the file. Joins the writer with a bounded wait.
void LogClose();

// Best-effort synchronous drain; used before reporting a fault and at shutdown.
void LogFlush();

void LogSetLevel(LogLevel level);
LogLevel LogGetLevel();
bool LogEnabled(LogLevel level);
const char* LogLevelName(LogLevel level);

void LogWrite(LogLevel level, const char* fmt, ...);
void LogInfo(const char* fmt, ...);
void LogWarn(const char* fmt, ...);
void LogError(const char* fmt, ...);
void LogDebug(const char* fmt, ...);
void LogTrace(const char* fmt, ...);

}  // namespace dbh
