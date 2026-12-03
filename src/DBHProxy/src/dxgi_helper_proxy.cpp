// DXGI_Helper.dll proxy — Phase 2 seamless injection path.
//
// Install (see docs/history/phase2-injection.md and tools/install_proxy.ps1):
//   1. rename the original  game\DXGI_Helper.dll -> game\DXGI_Helper_orig.dll
//   2. copy this build        -> game\DXGI_Helper.dll
//   3. copy DBHook.dll        -> game\DBHook.dll
//
// The game dynamically loads "DXGI_Helper.dll" during startup (confirmed via
// Frida, phase 2). When it does, this proxy runs: it loads DBHook.dll and
// forwards the single export IsWindowsSupportHDR(unsigned int) to the renamed
// original. The real DLL is loaded lazily on first call so we never call
// LoadLibrary under the loader lock.

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <iterator>
#include <string>

namespace {

HMODULE g_self = nullptr;
std::wstring g_dir;
CRITICAL_SECTION g_lock;
volatile LONG g_lock_ready = 0;

using HdrFn = int (*)(unsigned int);

int FallbackHdr(unsigned int) { return 0; }  // used until the real DLL loads

HdrFn g_real_hdr = &FallbackHdr;
volatile LONG g_real_loaded = 0;

std::wstring ModuleDir(HMODULE m) {
  wchar_t path[MAX_PATH * 2]{};
  const DWORD n = GetModuleFileNameW(m, path, static_cast<DWORD>(std::size(path)));
  std::wstring p(path, n);
  const auto slash = p.find_last_of(L"\\/");
  if (slash != std::wstring::npos) p.resize(slash);
  return p;
}

void LogLine(const char* level, const char* fmt, ...) {
  if (g_dir.empty()) return;
  const std::wstring path = g_dir + L"\\DBHProxy.log";
  FILE* f = _wfopen(path.c_str(), L"ab");
  if (f == nullptr) return;
  SYSTEMTIME st;
  GetLocalTime(&st);
  va_list ap;
  va_start(ap, fmt);
  std::fprintf(f, "%02u:%02u:%02u.%03u [%5lu] %-5s ", st.wHour, st.wMinute,
               st.wSecond, st.wMilliseconds, GetCurrentThreadId(), level);
  std::vfprintf(f, fmt, ap);
  std::fputc('\n', f);
  va_end(ap);
  std::fclose(f);
}

void EnsureRealHelperLoaded() {
  // Serialise the whole check-and-load under g_lock. The gate is tested *inside*
  // the lock, so a second concurrent caller blocks until the first has published
  // g_real_hdr and then sees the real function instead of a transient fallback;
  // publishing before the lock is released also orders the write before any
  // later reader.
  EnterCriticalSection(&g_lock);
  if (InterlockedCompareExchange(&g_real_loaded, 1, 0) == 0) {
    const std::wstring real = g_dir + L"\\DXGI_Helper_orig.dll";
    HMODULE h = LoadLibraryExW(real.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (h == nullptr) {
      LogLine("ERROR", "could not load %ls (err=%lu); HDR check degraded",
              real.c_str(), GetLastError());
    } else {
      auto fn = reinterpret_cast<HdrFn>(GetProcAddress(h, "IsWindowsSupportHDR"));
      if (fn == nullptr) {
        LogLine("ERROR", "%ls has no IsWindowsSupportHDR export", real.c_str());
      } else {
        g_real_hdr = fn;
        LogLine("INFO", "forwarding IsWindowsSupportHDR -> %ls @ %p", real.c_str(),
                reinterpret_cast<void*>(fn));
      }
    }
  }
  LeaveCriticalSection(&g_lock);
}

DWORD WINAPI LoadDBHookThread(LPVOID) {
  const std::wstring dll = g_dir + L"\\DBHook.dll";
  HMODULE h = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (h == nullptr) {
    LogLine("ERROR", "could not load %ls (err=%lu)", dll.c_str(), GetLastError());
  } else {
    LogLine("INFO", "DXGI_Helper proxy: loaded %ls @ %p", dll.c_str(), h);
  }
  return 0;
}

void LoadDBHookAsync() {
  HANDLE t = CreateThread(nullptr, 0, &LoadDBHookThread, nullptr, 0, nullptr);
  if (t) CloseHandle(t);
}

}  // namespace

extern "C" __declspec(dllexport) int IsWindowsSupportHDR(unsigned int adapter_index) {
  EnsureRealHelperLoaded();
  return g_real_hdr(adapter_index);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = inst;
    DisableThreadLibraryCalls(inst);
    if (InterlockedCompareExchange(&g_lock_ready, 1, 0) == 0) {
      InitializeCriticalSection(&g_lock);
    }
    g_dir = ModuleDir(inst);
    LogLine("INFO", "DXGI_Helper proxy attached (pid=%lu)", GetCurrentProcessId());
    LoadDBHookAsync();  // off the loader lock
  }
  return TRUE;
}
