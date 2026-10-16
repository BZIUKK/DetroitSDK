#include "guard.h"

#include <windows.h>

#include <atomic>
#include <cstddef>

#include "dbhsdk/aob.h"
#include "log.h"

namespace dbh {
namespace {

struct TlsFrame {
  std::uintptr_t rsp;
  void* recovery;
  TlsFrame* prev;
};

#if defined(__GNUC__)
thread_local TlsFrame* t_frame = nullptr;
#else
__declspec(thread) TlsFrame* t_frame = nullptr;
#endif

std::atomic<std::uint64_t> g_faults{0};
std::atomic<bool> g_enabled{true};
std::uintptr_t g_self_begin = 0;
std::uintptr_t g_self_end = 0;
PVOID g_veh = nullptr;
volatile LONG g_in_handler = 0;

bool InSelf(std::uintptr_t rip) {
  return g_self_begin != 0 && rip >= g_self_begin && rip < g_self_end;
}

LONG CALLBACK VehHandler(EXCEPTION_POINTERS* ep) {
  if (ep == nullptr || ep->ExceptionRecord == nullptr || ep->ContextRecord == nullptr) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  const std::uintptr_t rip = static_cast<std::uintptr_t>(ep->ContextRecord->Rip);
  if (!InSelf(rip)) return EXCEPTION_CONTINUE_SEARCH;

  const DWORD code = ep->ExceptionRecord->ExceptionCode;
  // Let informational/debug exceptions pass through untouched.
  if (code == 0x40010006 /*DBG_PRINTEXCEPTION_C*/ ||
      code == 0x4001000A /*DBG_PRINTEXCEPTION_WIDE_C*/) {
    return EXCEPTION_CONTINUE_SEARCH;
  }

  // Find an armed recovery frame on this thread. The innermost frame wins.
  // Count only faults we actually recover, so a fault without an armed frame
  // (which propagates) is not double-counted by the SEH fallback.
  for (TlsFrame* f = t_frame; f != nullptr; f = f->prev) {
    if (f->recovery == nullptr) continue;
    g_faults.fetch_add(1, std::memory_order_relaxed);
    if (InterlockedCompareExchange(&g_in_handler, 1, 0) == 0) {
      LogError("guard: fault 0x%08lx at rip=0x%llx recovered (rsp 0x%llx)",
               static_cast<unsigned long>(code),
               static_cast<unsigned long long>(rip),
               static_cast<unsigned long long>(f->rsp));
      InterlockedExchange(&g_in_handler, 0);
    }
    ep->ContextRecord->Rsp = static_cast<DWORD64>(f->rsp);
    ep->ContextRecord->Rip = static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(f->recovery));
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

std::uintptr_t CurrentRsp() {
#if defined(__GNUC__)
  std::uintptr_t sp = 0;
  __asm__ __volatile__("movq %%rsp, %0" : "=r"(sp));
  return sp;
#else
  return reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
#endif
}

}  // namespace

bool GuardInstall() {
  if (g_veh != nullptr) return true;

  HMODULE self = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&GuardInstall), &self)) {
    return false;
  }
  g_self_begin = reinterpret_cast<std::uintptr_t>(self);

  // Determine our module size from PE SizeOfImage so the guard covers every
  // DBHook code page (and nothing else). Shared with the version database so
  // the PE-header parsing lives in one place.
  const std::size_t size = dbhsdk::ModuleImageSize(g_self_begin);
  g_self_end = (size != 0) ? g_self_begin + size : g_self_begin + (64u << 20);

  g_veh = AddVectoredExceptionHandler(1 /* first */, &VehHandler);
  return g_veh != nullptr;
}

void GuardUninstall() {
  if (g_veh != nullptr) {
    RemoveVectoredExceptionHandler(g_veh);
    g_veh = nullptr;
  }
}

bool GuardRun(void (*body)(void*), void* ctx) {
  if (body == nullptr) return true;
  if (!g_enabled.load(std::memory_order_relaxed)) {
    body(ctx);
    return true;
  }

#if defined(__GNUC__)
  TlsFrame f;
  f.rsp = CurrentRsp();
  f.recovery = &&recovered;
  f.prev = t_frame;
  t_frame = &f;

  body(ctx);

  t_frame = f.prev;
  return true;

recovered:
  t_frame = f.prev;
  return false;
#else
  __try {
    body(ctx);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_faults.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
#endif
}

std::uint64_t GuardFaultCount() { return g_faults.load(std::memory_order_relaxed); }

void GuardSetEnabled(bool enabled) {
  if (enabled == g_enabled.load(std::memory_order_relaxed)) return;
  if (enabled) {
    GuardInstall();
  } else {
    GuardUninstall();
  }
  g_enabled.store(enabled, std::memory_order_relaxed);
}

}  // namespace dbh
