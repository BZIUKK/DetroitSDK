#pragma once

#include <windows.h>

#include <cstdarg>

// File logger for DBHook. Writes to DBHook.log next to the DLL. Thread-safe;
// every line is flushed so a crash still leaves a usable trace.

namespace dbh {

// Opens DBHook.log next to `self`. Safe to call once; returns false if the
// directory/log could not be opened (logging then becomes a no-op).
bool LogInit(HMODULE self);

void LogClose();

void LogInfo(const char* fmt, ...);
void LogWarn(const char* fmt, ...);
void LogError(const char* fmt, ...);

}  // namespace dbh
