#include "log.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace dbh {
namespace {

CRITICAL_SECTION g_lock;
bool g_lock_ready = false;
FILE* g_file = nullptr;
std::wstring g_path;

void EnsureLock() {
  if (!g_lock_ready) {
    InitializeCriticalSection(&g_lock);
    g_lock_ready = true;
  }
}

void Emit(const char* level, const char* fmt, va_list ap) {
  if (g_file == nullptr) return;

  SYSTEMTIME st;
  GetLocalTime(&st);

  char body[2048];
  std::vsnprintf(body, sizeof(body), fmt, ap);

  EnterCriticalSection(&g_lock);
  std::fprintf(g_file, "%02u:%02u:%02u.%03u [%5lu] %-5s %s\n",
               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               GetCurrentThreadId(), level, body);
  std::fflush(g_file);
  LeaveCriticalSection(&g_lock);
}

}  // namespace

bool LogInit(HMODULE self) {
  EnsureLock();

  wchar_t path[MAX_PATH]{};
  const DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return false;
  std::wstring dir(path, n);
  const auto slash = dir.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return false;
  dir.resize(slash);

  g_path = dir + L"\\DBHook.log";

  FILE* f = _wfopen(g_path.c_str(), L"ab");
  if (f == nullptr) {
    g_path.clear();
    return false;
  }
  g_file = f;
  return true;
}

void LogClose() {
  if (!g_lock_ready) return;
  EnterCriticalSection(&g_lock);
  if (g_file != nullptr) {
    std::fclose(g_file);
    g_file = nullptr;
  }
  LeaveCriticalSection(&g_lock);
}

void LogInfo(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit("INFO", fmt, ap);
  va_end(ap);
}

void LogWarn(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit("WARN", fmt, ap);
  va_end(ap);
}

void LogError(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  Emit("ERROR", fmt, ap);
  va_end(ap);
}

}  // namespace dbh
