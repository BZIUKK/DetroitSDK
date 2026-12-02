#include "hook_engine.h"

#include <windows.h>

// MinHook is a C library.
extern "C" {
#include "MinHook.h"
}

#include <cstdio>
#include <mutex>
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
};

// Guards g_hooks and g_minhook_ready. Install runs on the bootstrap thread,
// SetHookMask/HookCount can arrive on any thread through the exported control
// surface, and shutdown disables everything - all three touch the vector.
std::mutex g_hook_mutex;
std::vector<HookEntry> g_hooks;
bool g_minhook_ready = false;
// Thread-local so LastHookError() can be read by the caller that just failed
// without taking g_hook_mutex (the string is written under the lock).
thread_local char g_last_error[128] = {0};

void SetError(const char* what, MH_STATUS st) {
  std::snprintf(g_last_error, sizeof(g_last_error), "%s (MH_STATUS=%d)", what,
                static_cast<int>(st));
}

void SetErrorText(const char* what) {
  std::snprintf(g_last_error, sizeof(g_last_error), "%s", what);
}

// GetProcAddress returns FARPROC; converting straight to a typed function
// pointer trips -Wcast-function-type. Going through void* states the intent
// and is supported by MSVC and MinGW on Windows.
template <typename Fn>
Fn ProcAddr(HMODULE mod, const char* name) {
  return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(mod, name)));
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
  p.get_policy = ProcAddr<GetProcessMitigationPolicyFn>(k32, "GetProcessMitigationPolicy");
  p.set_targets = ProcAddr<SetProcessValidCallTargetsFn>(k32, "SetProcessValidCallTargets");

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

// Caller holds g_hook_mutex. Kept in one place so HooksShutdown and
// HookDisableAll cannot drift on whether a registered hook is also enabled.
void DisableAllLocked() {
  for (auto& h : g_hooks) {
    if (!h.enabled) continue;
    const MH_STATUS st = MH_DisableHook(h.target);
    if (st != MH_OK) {
      SetError("MH_DisableHook", st);
      LogWarn("hooks: disable('%s') during teardown failed (%d); leaving it installed.",
              h.name.c_str(), static_cast<int>(st));
    } else {
      h.enabled = false;
    }
  }
}

}  // namespace

bool HooksInit() {
  std::lock_guard<std::mutex> lock(g_hook_mutex);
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
  // Hooks are deliberately left registered when any were installed: MinHook
  // owns trampolines the thunks may still jump through (see HookDisableAll and
  // hooks.cpp RemoveHooks). Uninitializing would free them under a live thread.
  // Disable them first so "shutdown" cannot leave live detours behind if a
  // caller forgot the separate RemoveHooks() step.
  std::lock_guard<std::mutex> lock(g_hook_mutex);
  const std::size_t count = g_hooks.size();
  if (count != 0) {
    DisableAllLocked();
    LogInfo("hooks: disabled and left %zu hook(s) registered for process teardown.", count);
    return;
  }
  if (g_minhook_ready) {
    MH_Uninitialize();
    g_minhook_ready = false;
  }
}

bool HookInstall(const char* name, unsigned bit, void* target, void* detour, void** original) {
  std::lock_guard<std::mutex> lock(g_hook_mutex);
  g_last_error[0] = '\0';
  if (!g_minhook_ready) {
    SetErrorText("not initialized");
    LogError("hooks: install('%s') before HooksInit()", name ? name : "?");
    return false;
  }
  if (target == nullptr || detour == nullptr) {
    SetErrorText("null target/detour");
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

  // Record the hook as disabled first, then register its detour with CFG before
  // it can be entered. Previously the entry was added after enable and CFG was
  // registered after enable, so a hook could run (or be counted by HookCount)
  // before its bookkeeping was consistent.
  g_hooks.push_back(HookEntry{name ? name : "?", bit, false, target});
  if (Cfg().enforced) {
    void* addr = detour;
    CfgNoteCallTargets(&addr, 1);
  }

  const MH_STATUS est = MH_EnableHook(target);
  if (est != MH_OK) {
    SetError("MH_EnableHook", est);
    LogError("hooks: MH_EnableHook(%s) failed (%d)", name ? name : "?", static_cast<int>(est));
    g_hooks.pop_back();
    const MH_STATUS rst = MH_RemoveHook(target);
    if (rst != MH_OK) {
      LogWarn("hooks: MH_RemoveHook(%s) after enable failure returned %d",
              name ? name : "?", static_cast<int>(rst));
    }
    if (original != nullptr) *original = nullptr;
    return false;
  }
  g_hooks.back().enabled = true;
  return true;
}

void HookDisableAll() {
  std::lock_guard<std::mutex> lock(g_hook_mutex);
  if (!g_minhook_ready) return;
  DisableAllLocked();
}

bool HookSetEnabled(unsigned bit, bool enabled) {
  std::lock_guard<std::mutex> lock(g_hook_mutex);
  // A bit may be shared by more than one hook (both SEQUENCE detours carry
  // kHookSeqPatch). Toggle every carrier so the bit's state is uniform, and roll
  // back the carriers already toggled if a later one fails. Without the rollback
  // HookMask() reports the bit as applied while only half of it is live.
  bool any = false;
  bool all_ok = true;
  std::vector<HookEntry*> changed;
  changed.reserve(g_hooks.size());
  for (auto& h : g_hooks) {
    if (h.bit != bit) continue;
    any = true;
    if (h.enabled == enabled) continue;
    const MH_STATUS st = enabled ? MH_EnableHook(h.target) : MH_DisableHook(h.target);
    if (st != MH_OK) {
      SetError(enabled ? "MH_EnableHook" : "MH_DisableHook", st);
      LogError("hooks: %s('%s') failed (%d)", enabled ? "enable" : "disable", h.name.c_str(),
               static_cast<int>(st));
      all_ok = false;
      break;
    }
    h.enabled = enabled;
    changed.push_back(&h);
  }
  if (!all_ok) {
    for (auto it = changed.rbegin(); it != changed.rend(); ++it) {
      HookEntry* h = *it;
      const MH_STATUS st = enabled ? MH_DisableHook(h->target) : MH_EnableHook(h->target);
      if (st == MH_OK) {
        h->enabled = !enabled;
      } else {
        SetError(enabled ? "MH_DisableHook" : "MH_EnableHook", st);
        LogError("hooks: rollback('%s') failed (%d); hook bit 0x%x is partially applied.",
                 h->name.c_str(), static_cast<int>(st), bit);
      }
    }
    return false;
  }
  return any;
}

std::size_t HookCount() {
  std::lock_guard<std::mutex> lock(g_hook_mutex);
  return g_hooks.size();
}

unsigned HookEnabledBits() {
  std::lock_guard<std::mutex> lock(g_hook_mutex);
  unsigned bits = 0;
  for (const HookEntry& h : g_hooks) {
    if (h.enabled) bits |= h.bit;
  }
  return bits;
}

bool CfgEnforced() { return Cfg().enforced; }

std::size_t CfgNoteCallTargets(void* const* addrs, std::size_t count) {
  const CfgProbe& cfg = Cfg();
  if (!cfg.enforced || cfg.set_targets == nullptr || addrs == nullptr) return 0;

  // Mark each address on its containing page. SetProcessValidCallTargets takes a
  // region base plus page-granular offsets; one entry per call is sufficient for
  // a function entry, and the callers currently pass a single address at a time.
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
    if (cfg.set_targets(GetCurrentProcess(), reinterpret_cast<PVOID>(base), page, 1, &info)) {
      ++accepted;
    }
  }
  return accepted;
}

const char* LastHookError() { return g_last_error; }

}  // namespace dbh
