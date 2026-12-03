// DBHLauncher.exe — Phase 2 injector for DBHook.dll.
//
// Modes:
//   DBHLauncher                       inject DBHook.dll into the running game
//   DBHLauncher --name <exe>          ... into the first process with that image name
//   DBHLauncher --pid <n>             ... into a specific pid
//   DBHLauncher --wait <seconds>      wait for the game to appear, then inject
//   DBHLauncher --launch [game.exe]   start the game suspended, inject, resume
//   DBHLauncher --shutdown <pid>      ask an injected DBHook to stop cleanly
//   DBHLauncher --list                list processes matching the game image
//   DBHLauncher --dll <path>          use a specific DBHook.dll
//
// x64 only (the game is x64). Attach mode is the reliable path for the Steam
// build because its DRM re-launches the process; see docs/history/phase2-injection.md.

#include <windows.h>
#include <tlhelp32.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace {

const wchar_t* kDefaultImage = L"DetroitBecomeHuman.exe";
const char* kShutdownExport = "DBHook_RequestShutdown";

struct Options {
  std::wstring image = kDefaultImage;
  std::wstring dll;
  std::wstring launch;
  DWORD pid = 0;
  int wait_seconds = 0;
  bool do_launch = false;
  bool do_shutdown = false;
  bool do_hookmask = false;
  bool do_list = false;
  bool have_pid = false;
  unsigned hook_mask = 0;
};

std::wstring ExeDirectory() {
  wchar_t path[MAX_PATH * 2]{};
  const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  std::wstring p(path, n);
  const auto slash = p.find_last_of(L"\\/");
  if (slash != std::wstring::npos) p.resize(slash);
  return p;
}

void Log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(stdout, fmt, ap);
  std::fputc('\n', stdout);
  va_end(ap);
  std::fflush(stdout);
}

bool EnableDebugPrivilege() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY,
                        &token)) {
    return false;
  }
  LUID luid{};
  bool ok = false;
  if (LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid)) {
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ok = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr) != 0 &&
         GetLastError() == ERROR_SUCCESS;
  }
  CloseHandle(token);
  return ok;
}

DWORD FindProcessByName(const std::wstring& image) {
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return 0;
  PROCESSENTRY32W pe{};
  pe.dwSize = sizeof(pe);
  DWORD found = 0;
  if (Process32FirstW(snap, &pe)) {
    do {
      if (_wcsicmp(pe.szExeFile, image.c_str()) == 0) {
        found = pe.th32ProcessID;
        break;
      }
    } while (Process32NextW(snap, &pe));
  }
  CloseHandle(snap);
  return found;
}

void ListProcesses(const std::wstring& image) {
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return;
  PROCESSENTRY32W pe{};
  pe.dwSize = sizeof(pe);
  if (Process32FirstW(snap, &pe)) {
    do {
      if (image.empty() || _wcsicmp(pe.szExeFile, image.c_str()) == 0) {
        Log("  pid=%-6lu %ls", pe.th32ProcessID, pe.szExeFile);
      }
    } while (Process32NextW(snap, &pe));
  }
  CloseHandle(snap);
}

bool FindRemoteModuleBase(HANDLE proc, DWORD pid, const wchar_t* name,
                          std::uintptr_t& base) {
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
  if (snap == INVALID_HANDLE_VALUE) return false;
  MODULEENTRY32W me{};
  me.dwSize = sizeof(me);
  bool ok = false;
  if (Module32FirstW(snap, &me)) {
    do {
      if (_wcsicmp(me.szModule, name) == 0) {
        base = reinterpret_cast<std::uintptr_t>(me.modBaseAddr);
        ok = true;
        break;
      }
    } while (Module32NextW(snap, &me));
  }
  CloseHandle(snap);
  return ok;
}

// Parses the export RVA of `name` out of a PE file (no load required).
std::uint32_t PeExportRva(const std::wstring& path, const char* name) {
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return 0;
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0 ||
      size.QuadPart > 0x40000000LL /* 1 GiB cap: only PE headers/section table are parsed */) {
    CloseHandle(f);
    return 0;
  }
  // Reject a nonsensical/negative size before the vector is built (a huge value
  // would throw length_error/bad_alloc uncaught). The cap also keeps the file
  // under 4 GiB, so the DWORD length ReadFile takes cannot truncate.
  std::vector<char> buf(static_cast<std::size_t>(size.QuadPart));
  DWORD read = 0;
  const BOOL ok = ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr);
  CloseHandle(f);
  if (!ok || read < 0x40) return 0;
  // Parse only the bytes actually read, never the zero-filled tail of `buf`.
  buf.resize(read);

  // Every header read below is bounds-checked against the file buffer: this is a
  // dev-only tool, but a malformed or truncated DLL must not read out of range.
  auto in_bounds = [&](std::size_t o, std::size_t n) {
    return o <= buf.size() && n <= buf.size() - o;
  };
  auto u16 = [&](std::size_t o) -> std::uint16_t {
    std::uint16_t v = 0;
    if (in_bounds(o, sizeof(v))) std::memcpy(&v, buf.data() + o, sizeof(v));
    return v;
  };
  auto u32 = [&](std::size_t o) -> std::uint32_t {
    std::uint32_t v = 0;
    if (in_bounds(o, sizeof(v))) std::memcpy(&v, buf.data() + o, sizeof(v));
    return v;
  };
  const std::size_t e = u32(0x3C);
  if (!in_bounds(e, 24) || std::memcmp(buf.data() + e, "PE\0\0", 4) != 0) return 0;
  const std::size_t opt = e + 24;
  const bool pe32p = u16(opt) == 0x20B;
  const std::size_t dd = opt + (pe32p ? 0x70 : 0x60);
  if (!in_bounds(dd, 4)) return 0;
  const std::uint32_t exp_rva = u32(dd);
  if (exp_rva == 0) return 0;
  const std::size_t nsec = u16(e + 6);
  const std::size_t optsize = u16(e + 20);
  const std::size_t sec = opt + optsize;
  if (!in_bounds(sec, 0) || nsec > (buf.size() - sec) / 40) return 0;

  auto r2o = [&](std::uint32_t rva) -> std::size_t {
    for (std::size_t i = 0; i < nsec; ++i) {
      const std::size_t b = sec + 40 * i;
      const std::uint32_t va = u32(b + 12);
      const std::uint32_t vs = u32(b + 8);
      const std::uint32_t rp = u32(b + 20);
      const std::uint32_t rs = u32(b + 16);
      if (va <= rva && rva < va + (vs > rs ? vs : rs)) return rp + (rva - va);
    }
    return static_cast<std::size_t>(-1);
  };

  const std::size_t eo = r2o(exp_rva);
  if (eo == static_cast<std::size_t>(-1) || !in_bounds(eo, 40)) return 0;
  const std::uint32_t nnam = u32(eo + 24);
  const std::size_t anam = r2o(u32(eo + 32));
  const std::size_t aord = r2o(u32(eo + 36));
  const std::size_t afun = r2o(u32(eo + 28));
  if (anam == static_cast<std::size_t>(-1) || aord == static_cast<std::size_t>(-1) ||
      afun == static_cast<std::size_t>(-1)) {
    return 0;
  }
  for (std::uint32_t i = 0; i < nnam; ++i) {
    const std::size_t no = r2o(u32(anam + 4 * i));
    if (no == static_cast<std::size_t>(-1) || no >= buf.size()) continue;
    if (std::strcmp(buf.data() + no, name) == 0) {
      const std::uint16_t ord = u16(aord + 2 * i);
      if (!in_bounds(afun + 4 * static_cast<std::size_t>(ord), 4)) return 0;
      return u32(afun + 4 * ord);
    }
  }
  return 0;
}

bool RemoteCallExport(DWORD pid, const std::wstring& dll, const char* export_name,
                      const char* label, void* arg = nullptr) {
  HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                                PROCESS_VM_READ,
                            FALSE, pid);
  if (proc == nullptr) {
    Log("[!] OpenProcess(%lu) failed: %lu", pid, GetLastError());
    return false;
  }

  const std::uint32_t rva = PeExportRva(dll, export_name);
  if (rva == 0) {
    Log("[!] export '%s' not found in %ls", export_name, dll.c_str());
    CloseHandle(proc);
    return false;
  }
  std::uintptr_t remote_base = 0;
  if (!FindRemoteModuleBase(proc, pid, dll.c_str() + dll.find_last_of(L"\\/") + 1,
                            remote_base)) {
    Log("[!] %ls is not loaded in pid %lu", dll.c_str(), pid);
    CloseHandle(proc);
    return false;
  }

  const std::uintptr_t remote_fn = remote_base + rva;
  Log("[*] %s: %ls!%s @ 0x%llx", label,
      dll.c_str() + dll.find_last_of(L"\\/") + 1, export_name,
      static_cast<unsigned long long>(remote_fn));
  HANDLE th = CreateRemoteThread(proc, nullptr, 0,
                                 reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_fn), arg, 0,
                                 nullptr);
  if (th == nullptr) {
    Log("[!] CreateRemoteThread failed: %lu", GetLastError());
    CloseHandle(proc);
    return false;
  }
  WaitForSingleObject(th, 10000);
  CloseHandle(th);
  CloseHandle(proc);
  return true;
}

bool InjectDll(DWORD pid, const std::wstring& dll) {
  HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                                PROCESS_VM_READ,
                            FALSE, pid);
  if (proc == nullptr) {
    Log("[!] OpenProcess(%lu) failed: %lu", pid, GetLastError());
    return false;
  }

  const std::size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
  void* remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE,
                                PAGE_READWRITE);
  if (remote == nullptr) {
    Log("[!] VirtualAllocEx failed: %lu", GetLastError());
    CloseHandle(proc);
    return false;
  }
  if (!WriteProcessMemory(proc, remote, dll.c_str(), bytes, nullptr)) {
    Log("[!] WriteProcessMemory failed: %lu", GetLastError());
    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    return false;
  }

  // Resolve the remote address of LoadLibraryW (kernel32 base differs per pid).
  HMODULE local_k32 = GetModuleHandleW(L"kernel32.dll");
  auto local_ll = reinterpret_cast<std::uintptr_t>(
      GetProcAddress(local_k32, "LoadLibraryW"));
  std::uintptr_t remote_k32 = 0;
  if (!FindRemoteModuleBase(proc, pid, L"kernel32.dll", remote_k32)) {
    Log("[!] could not locate kernel32.dll in pid %lu", pid);
    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    return false;
  }
  const std::uintptr_t remote_loadlibrary =
      remote_k32 + (local_ll - reinterpret_cast<std::uintptr_t>(local_k32));

  Log("[*] injecting %ls into pid %lu ...", dll.c_str(), pid);
  HANDLE th = CreateRemoteThread(
      proc, nullptr, 0,
      reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_loadlibrary), remote, 0,
      nullptr);
  bool ok = false;
  if (th == nullptr) {
    Log("[!] CreateRemoteThread failed: %lu", GetLastError());
  } else {
    const DWORD wr = WaitForSingleObject(th, 20000);
    DWORD code = 0;
    GetExitCodeThread(th, &code);
    CloseHandle(th);
    if (wr != WAIT_OBJECT_0) {
      Log("[!] remote thread did not finish (wait=%lu)", wr);
    } else if (code == 0) {
      Log("[!] LoadLibraryW returned NULL in target (DLL failed to load).");
    } else {
      Log("[+] DBHook loaded at remote HMODULE 0x%lx", code);
      ok = true;
    }
  }

  VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
  CloseHandle(proc);
  return ok;
}

bool PathIsAbsolute(const std::wstring& p) {
  return p.size() > 2 && (p[1] == L':' || (p[0] == L'\\' && p[1] == L'\\'));
}

void PrintUsage() {
  Log("DBHLauncher — inject DBHook.dll into Detroit: Become Human (x64).");
  Log("");
  Log("  DBHLauncher                    inject into the running game");
  Log("  DBHLauncher --name <exe>       choose the image name (default %ls)",
      kDefaultImage);
  Log("  DBHLauncher --pid <n>          inject into a specific pid");
  Log("  DBHLauncher --wait <seconds>   wait for the game, then inject");
  Log("  DBHLauncher --launch <game>    start the game suspended, inject, resume");
  Log("  DBHLauncher --dll <path>       DBHook.dll to inject (default: next to this exe)");
  Log("  DBHLauncher --shutdown <pid>   ask DBHook in <pid> to stop cleanly");
  Log("  DBHLauncher --pid <n> --hookmask <m>   set detour mask (0x3F=all, 0=none)");
  Log("  DBHLauncher --list             list matching processes");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  Options opt;
  bool debug_priv = false;

  for (int i = 1; i < argc; ++i) {
    const std::wstring a = argv[i];
    auto next = [&](std::wstring& out) {
      if (i + 1 < argc) out = argv[++i];
    };
    if (a == L"--name") {
      next(opt.image);
    } else if (a == L"--dll") {
      next(opt.dll);
    } else if (a == L"--pid") {
      std::wstring v;
      next(v);
      opt.pid = wcstoul(v.c_str(), nullptr, 10);
      opt.have_pid = opt.pid != 0;
    } else if (a == L"--wait") {
      std::wstring v;
      next(v);
      opt.wait_seconds = static_cast<int>(wcstoul(v.c_str(), nullptr, 10));
    } else if (a == L"--launch") {
      opt.do_launch = true;
      // --launch may be followed by a path or by another option.
      if (i + 1 < argc && argv[i + 1][0] != L'-') opt.launch = argv[++i];
    } else if (a == L"--shutdown") {
      opt.do_shutdown = true;
      std::wstring v;
      next(v);
      opt.pid = wcstoul(v.c_str(), nullptr, 10);
      opt.have_pid = opt.pid != 0;
    } else if (a == L"--hookmask") {
      opt.do_hookmask = true;
      std::wstring v;
      next(v);
      opt.hook_mask = static_cast<unsigned>(wcstoul(v.c_str(), nullptr, 0));
    } else if (a == L"--list") {
      opt.do_list = true;
    } else if (a == L"--debug-priv") {
      debug_priv = true;
    } else if (a == L"-h" || a == L"--help") {
      PrintUsage();
      return 0;
    } else {
      Log("[!] unknown argument: %ls", a.c_str());
      PrintUsage();
      return 2;
    }
  }

  if (opt.dll.empty()) opt.dll = ExeDirectory() + L"\\DBHook.dll";
  if (!PathIsAbsolute(opt.dll)) opt.dll = ExeDirectory() + L"\\" + opt.dll;

  if (debug_priv) {
    Log("[*] SeDebugPrivilege: %s", EnableDebugPrivilege() ? "enabled" : "unavailable");
  }

  if (opt.do_list) {
    Log("[*] processes:");
    ListProcesses(L"");
    return 0;
  }

  if (opt.do_shutdown) {
    if (!opt.have_pid) {
      Log("[!] --shutdown needs a pid");
      return 2;
    }
    return RemoteCallExport(opt.pid, opt.dll, kShutdownExport, "shutdown") ? 0
                                                                           : 1;
  }

  if (opt.do_hookmask) {
    if (!opt.have_pid) {
      Log("[!] --hookmask needs a --pid");
      return 2;
    }
    void* arg = reinterpret_cast<void*>(static_cast<std::uintptr_t>(opt.hook_mask));
    return RemoteCallExport(opt.pid, opt.dll, "DBHook_SetHookMask", "hookmask", arg) ? 0 : 1;
  }

  if (opt.do_launch) {
    std::wstring game = opt.launch;
    if (game.empty()) {
      Log("[!] --launch needs the game executable path");
      return 2;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + game + L"\"";
    std::vector<wchar_t> cmdline(cmd.begin(), cmd.end());
    cmdline.push_back(0);
    if (!CreateProcessW(game.c_str(), cmdline.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
      Log("[!] CreateProcessW failed: %lu", GetLastError());
      return 1;
    }
    const bool ok = InjectDll(pi.dwProcessId, opt.dll);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Log(ok ? "[+] launched and injected." : "[!] launch-injection failed.");
    return ok ? 0 : 1;
  }

  DWORD pid = opt.pid;
  if (!opt.have_pid) {
    pid = FindProcessByName(opt.image);
    if (pid == 0 && opt.wait_seconds > 0) {
      Log("[*] waiting up to %d s for %ls ...", opt.wait_seconds, opt.image.c_str());
      for (int s = 0; s < opt.wait_seconds && pid == 0; ++s) {
        Sleep(1000);
        pid = FindProcessByName(opt.image);
      }
    }
  }
  if (pid == 0) {
    Log("[!] %ls is not running. Launch it (e.g. from Steam) then re-run, or use --wait/--list.",
        opt.image.c_str());
    return 1;
  }

  Log("[*] target pid %lu", pid);
  return InjectDll(pid, opt.dll) ? 0 : 1;
}
