#include "log.h"

#include <cstdio>
#include <mutex>
#include <string>

namespace dbh {
namespace {

// std::mutex now that the module uses it everywhere else; std::call_once was
// only needed to make a lazily initialized CRITICAL_SECTION safe.
std::mutex g_lock;
FILE* g_file = nullptr;

void Emit(const char* level, const char* fmt, va_list ap) {
  SYSTEMTIME st;
  GetLocalTime(&st);

  char body[2048];
  std::vsnprintf(body, sizeof(body), fmt, ap);

  // Check g_file inside the lock: LogClose can run concurrently, and the old
  // check-then-use let fprintf see a null file after the check passed.
  std::lock_guard<std::mutex> lock(g_lock);
  if (g_file != nullptr) {
    std::fprintf(g_file, "%02u:%02u:%02u.%03u [%5lu] %-5s %s\n",
                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                 GetCurrentThreadId(), level, body);
    std::fflush(g_file);
  }
}

}  // namespace

bool LogInit(HMODULE self) {
  wchar_t path[MAX_PATH]{};
  const DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return false;
  std::wstring dir(path, n);
  const auto slash = dir.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return false;
  dir.resize(slash);

  const std::wstring log_path = dir + L"\\DBHook.log";

  // Truncate on every startup: DBHook.log is one file per run, not an
  // append-only history (the old "ab" made successive runs pile up in one file).
  FILE* f = _wfopen(log_path.c_str(), L"wb");
  if (f == nullptr) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  // Bootstrap calls this once, but closing a previous handle makes a re-init
  // (or a retry) leak-free.
  if (g_file != nullptr) std::fclose(g_file);
  g_file = f;
  return true;
}

void LogClose() {
  std::lock_guard<std::mutex> lock(g_lock);
  if (g_file != nullptr) {
    std::fclose(g_file);
    g_file = nullptr;
  }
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
