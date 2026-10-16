#include "hook_engine.h"

#include <windows.h>

// MinHook is a C library.
extern "C" {
#include "MinHook.h"
}

#include <cstring>
#include <string>
#include <vector>

#include "log.h"

namespace dbh {
namespace {

struct HookEntry {
  std::string name;
  unsigned bit;
  bool enabled;
  void* target;
  void* detour;
  void* original;
};

std::vector<HookEntry> g_hooks;
bool g_minhook_ready = false;
char g_last_error[128] = {0};

void SetError(const char* what, MH_STATUS st) {
  std::snprintf(g_last_error, sizeof(g_last_error), "%s (MH_STATUS=%d)", what,
                static_cast<int>(st));
}

// --- CFG plumbing (resolved dynamically so no SDK header is required) -------

typedef struct {
  ULONG_PTR Offset;
  ULONG_PTR Flags;
} CFG_CALL_TARGET_INFO_LOCAL;

constexpr ULONG_PTR CFG_CALL_TARGET_VALID_LOCAL = 0x00000001;
constexpr int kProcessControlFlowGuardPolicy = 7;  // PROCESS_MITIGATION_POLICY

typedef BOOL(WINAPI* GetProcessMitigationPolicyFn)(HANDLE, int, PVOID, SIZE_T);
typedef BOOL(WINAPI* SetProcessValidCallTargetsFn)(HANDLE, PVOID, SIZE_T, ULONG,
                                                   CFG_CALL_TARGET_INFO_LOCAL*);

struct CfgProbe {
  bool enforced = false;
  GetProcessMitigationPolicyFn get_policy = nullptr;
  SetProcessValidCallTargetsFn set_targets = nullptr;
};

CfgProbe ProbeCfg() {
  CfgProbe p;
  HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
  if (k32 == nullptr) return p;
  p.get_policy =
      reinterpret_cast<GetProcessMitigationPolicyFn>(GetProcAddress(k32, "GetProcessMitigationPolicy"));
  p.set_targets = reinterpret_cast<SetProcessValidCallTargetsFn>(
      GetProcAddress(k32, "SetProcessValidCallTargets"));

  if (p.get_policy != nullptr) {
    // PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY: bit0 = EnableControlFlowGuard.
    DWORD flags = 0;
    if (p.get_policy(GetCurrentProcess(), kProcessControlFlowGuardPolicy, &flags, sizeof(flags))) {
      p.enforced = (flags & 0x1) != 0;
    }
  }
  return p;
}

CfgProbe& Cfg() {
  static CfgProbe probe = ProbeCfg();
  return probe;
}

}  // namespace

bool HooksInit() {
  if (g_minhook_ready) return true;
  const MH_STATUS st = MH_Initialize();
  if (st != MH_OK) {
    SetError("MH_Initialize", st);
    LogError("hooks: MH_Initialize failed (%d)", static_cast<int>(st));
    return false;
  }
  g_minhook_ready = true;
  LogInfo("hooks: engine online (CFG=%s)", Cfg().enforced ? "enforced" : "off");
  return true;
}

void HooksShutdown() {
  HookRemoveAll();
  if (g_minhook_ready) {
    MH_Uninitialize();
    g_minhook_ready = false;
  }
}

bool HookInstall(const char* name, unsigned bit, void* target, void* detour, void** original) {
  if (!g_minhook_ready) {
    LogError("hooks: install('%s') before HooksInit()", name ? name : "?");
    return false;
  }
  if (target == nullptr || detour == nullptr) {
    LogError("hooks: install('%s') with null target/detour", name ? name : "?");
    return false;
  }
  LogInfo("hooks: enabling '%s' (target=0x%llx) ...", name ? name : "?",
          static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(target)));
  void* tramp = nullptr;
  const MH_STATUS st = MH_CreateHook(target, detour, &tramp);
  if (st != MH_OK) {
    SetError("MH_CreateHook", st);
    LogError("hooks: MH_CreateHook(%s) failed (%d)", name ? name : "?", static_cast<int>(st));
    return false;
  }
  // Publish the trampoline *before* enabling: a detour can run the instant the
  // hook goes live, and the assembly thunks jump through it.
  if (original != nullptr) *original = tramp;

  const MH_STATUS est = MH_EnableHook(target);
  if (est != MH_OK) {
    SetError("MH_EnableHook", est);
    LogError("hooks: MH_EnableHook(%s) failed (%d)", name ? name : "?", static_cast<int>(est));
    MH_RemoveHook(target);
    if (original != nullptr) *original = nullptr;
    return false;
  }
  g_hooks.push_back(HookEntry{name ? name : "?", bit, true, target, detour, tramp});

  if (Cfg().enforced) {
    void* addr = detour;
    CfgNoteCallTargets(&addr, 1);
  }
  return true;
}

void HookRemoveAll() {
  if (!g_minhook_ready) return;
  for (auto& h : g_hooks) {
    MH_DisableHook(h.target);
    MH_RemoveHook(h.target);
  }
  g_hooks.clear();
}

bool HookSetEnabled(unsigned bit, bool enabled) {
  for (auto& h : g_hooks) {
    if (h.bit != bit) continue;
    if (h.enabled == enabled) return true;
    const MH_STATUS st = enabled ? MH_EnableHook(h.target) : MH_DisableHook(h.target);
    if (st != MH_OK) {
      SetError(enabled ? "MH_EnableHook" : "MH_DisableHook", st);
      LogError("hooks: %s('%s') failed (%d)", enabled ? "enable" : "disable", h.name.c_str(),
               static_cast<int>(st));
      return false;
    }
    h.enabled = enabled;
    return true;
  }
  return false;
}

std::size_t HookCount() { return g_hooks.size(); }

bool CfgEnforced() { return Cfg().enforced; }

std::size_t CfgNoteCallTargets(void* const* addrs, std::size_t count) {
  if (!Cfg().enforced || Cfg().set_targets == nullptr || addrs == nullptr) return 0;

  // Group addresses by their containing page; SetProcessValidCallTargets takes
  // a region base plus page-granular offsets (the granularity is 16 bytes, but
  // one offset per page entry is sufficient for marking a function entry).
  std::size_t accepted = 0;
  SYSTEM_INFO si{};
  GetSystemInfo(&si);
  const ULONG_PTR page = si.dwPageSize ? si.dwPageSize : 0x1000;

  for (std::size_t i = 0; i < count; ++i) {
    auto addr = reinterpret_cast<ULONG_PTR>(addrs[i]);
    if (addr == 0) continue;
    const ULONG_PTR base = addr & ~(page - 1);
    CFG_CALL_TARGET_INFO_LOCAL info{};
    info.Offset = addr - base;
    info.Flags = CFG_CALL_TARGET_VALID_LOCAL;
    if (Cfg().set_targets(GetCurrentProcess(), reinterpret_cast<PVOID>(base), page, 1, &info)) {
      ++accepted;
    }
  }
  return accepted;
}

const char* LastHookError() { return g_last_error; }

}  // namespace dbh
