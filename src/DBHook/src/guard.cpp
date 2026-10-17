#include "guard.h"

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdio>

#include "dbhsdk/aob.h"
#include "log.h"

namespace dbh {
namespace {

struct TlsFrame {
  std::uintptr_t rsp;
  void* recovery;
  TlsFrame* prev;
  bool recover_foreign;
};

#if defined(__GNUC__)
thread_local TlsFrame* t_frame = nullptr;
#else
__declspec(thread) TlsFrame* t_frame = nullptr;
#endif

std::atomic<std::uint64_t> g_faults{0};
std::atomic<std::uint64_t> g_foreign_recovered{0};
std::atomic<bool> g_enabled{true};
std::uintptr_t g_self_begin = 0;
std::uintptr_t g_self_end = 0;
std::uintptr_t g_main_begin = 0;
std::uintptr_t g_main_end = 0;
PVOID g_veh = nullptr;
volatile LONG g_in_handler = 0;

// The last engine call the hooks saw. The census samples one call in sixteen, so
// it cannot answer "which call faulted", and the arguments of the faulting call
// live in the Lua heap - which the game's own minidumps do not capture (they hold
// the thread stacks and the faulting code page only). This is therefore the one
// place the crashing call can still be named after the fact. Single writer
// (whichever thread is running a hook) / single reader (this handler), bracketed
// by an odd/even sequence the reader can check.
struct LastCall {
  std::uintptr_t svc;
  std::uint32_t nargs;
  std::uint32_t frame;
  char method[48];
};
LastCall g_last_call{};
std::atomic<std::uint64_t> g_last_call_seq{0};

// Faults outside DBHook are deliberately left to propagate, but each distinct
// faulting RIP is worth one log line: the game's own handler writes a dump, and
// our line names the call that was running. A RIP is logged on first sight and
// then at every power of two, so a fault the engine raises and handles
// repeatedly cannot flood the log (stack-growth violations are filtered below).
constexpr int kMaxForeignRips = 16;
struct ForeignRip {
  std::uintptr_t rip;
  std::uint64_t count;
};
ForeignRip g_foreign_rips[kMaxForeignRips];
std::atomic<int> g_foreign_used{0};
std::atomic<std::uint64_t> g_foreign_total{0};
volatile LONG g_crash_log_busy = 0;

bool InSelf(std::uintptr_t rip) {
  return g_self_begin != 0 && rip >= g_self_begin && rip < g_self_end;
}

const char* AvKind(std::uintptr_t kind) {
  switch (kind) {
    case 0: return "read";
    case 1: return "write";
    case 8: return "execute";
    default: return "?";
  }
}

void SnapshotLastCall(LastCall& out) {
  for (int tries = 0; tries < 16; ++tries) {
    const std::uint64_t s1 = g_last_call_seq.load(std::memory_order_acquire);
    if ((s1 & 1u) != 0) continue;
    out = g_last_call;
    std::atomic_thread_fence(std::memory_order_acquire);
    const std::uint64_t s2 = g_last_call_seq.load(std::memory_order_acquire);
    if (s1 == s2) return;
  }
}

// An access violation whose faulting address sits just below the stack pointer
// is stack growth: the kernel commits the page and retries. It is not a crash
// and must not be recovered as one.
bool IsStackGrowth(const EXCEPTION_RECORD* er, std::uintptr_t rsp) {
  const std::uintptr_t addr = static_cast<std::uintptr_t>(er->ExceptionInformation[1]);
  return addr != 0 && addr < rsp && addr + 0x2000 >= rsp;
}

// A fault outside DBHook is worth recovering for an opted-in frame only when it
// is an access violation that is not stack growth; anything else (a C++
// exception the engine raises and catches on purpose, a debug break) must keep
// travelling out untouched.
bool ForeignFaultRecoverable(EXCEPTION_POINTERS* ep) {
  const EXCEPTION_RECORD* er = ep->ExceptionRecord;
  if (er->ExceptionCode != 0xC0000005 /*EXCEPTION_ACCESS_VIOLATION*/) return false;
  if (er->NumberParameters < 2) return false;
  return !IsStackGrowth(er, static_cast<std::uintptr_t>(ep->ContextRecord->Rsp));
}

void ReportForeignFault(EXCEPTION_POINTERS* ep) {
  const EXCEPTION_RECORD* er = ep->ExceptionRecord;
  if (er->ExceptionCode != 0xC0000005 /*EXCEPTION_ACCESS_VIOLATION*/) return;
  if (er->NumberParameters < 2) return;

  const std::uintptr_t rip = static_cast<std::uintptr_t>(ep->ContextRecord->Rip);
  const std::uintptr_t rsp = static_cast<std::uintptr_t>(ep->ContextRecord->Rsp);
  const std::uintptr_t kind = static_cast<std::uintptr_t>(er->ExceptionInformation[0]);
  const std::uintptr_t addr = static_cast<std::uintptr_t>(er->ExceptionInformation[1]);

  // Stack growth raises an access violation too: the faulting address sits just
  // below the stack pointer, the kernel commits the page and retries. That is
  // not a crash and must not be described as one.
  if (IsStackGrowth(er, rsp)) return;

  const std::uint64_t total = g_foreign_total.fetch_add(1, std::memory_order_relaxed) + 1;

  std::uint64_t count = 0;
  const int used = g_foreign_used.load(std::memory_order_relaxed);
  int slot = -1;
  for (int i = 0; i < used && i < kMaxForeignRips; ++i) {
    if (g_foreign_rips[i].rip == rip) {
      slot = i;
      break;
    }
  }
  if (slot >= 0) {
    count = ++g_foreign_rips[slot].count;
  } else {
    int expect = used;
    if (expect < kMaxForeignRips &&
        g_foreign_used.compare_exchange_strong(expect, expect + 1)) {
      g_foreign_rips[expect].rip = rip;
      g_foreign_rips[expect].count = 1;
      count = 1;
    }
  }
  if (count == 0 || (count & (count - 1)) != 0) return;  // 1, 2, 4, 8, ...
  // The log takes a lock, so never do it while another thread is already
  // reporting: a fault can arrive while a log line is being written.
  if (InterlockedCompareExchange(&g_crash_log_busy, 1, 0) != 0) return;

  char where[64];
  if (g_main_begin != 0 && rip >= g_main_begin && rip < g_main_end) {
    std::snprintf(where, sizeof(where), "exe+0x%llx",
                  static_cast<unsigned long long>(rip - g_main_begin));
  } else {
    std::snprintf(where, sizeof(where), "0x%llx", static_cast<unsigned long long>(rip));
  }

  LastCall c{};
  SnapshotLastCall(c);
  LogError("crash: fault 0xc0000005 %s at 0x%llx, rip=%s (0x%llx) thread=%lu; "
           "last cppcall svc=0x%llx \"%s\" nargs=%u frame=%u "
           "(this rip seen %llu, foreign faults %llu)",
           AvKind(kind), static_cast<unsigned long long>(addr), where,
           static_cast<unsigned long long>(rip),
           static_cast<unsigned long>(GetCurrentThreadId()),
           static_cast<unsigned long long>(c.svc), c.method, c.nargs, c.frame,
           static_cast<unsigned long long>(count),
           static_cast<unsigned long long>(total));
  InterlockedExchange(&g_crash_log_busy, 0);
}

LONG CALLBACK VehHandler(EXCEPTION_POINTERS* ep) {
  if (ep == nullptr || ep->ExceptionRecord == nullptr || ep->ContextRecord == nullptr) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  const DWORD code = ep->ExceptionRecord->ExceptionCode;
  // Let informational/debug exceptions pass through untouched.
  if (code == 0x40010006 /*DBG_PRINTEXCEPTION_C*/ ||
      code == 0x4001000A /*DBG_PRINTEXCEPTION_WIDE_C*/) {
    return EXCEPTION_CONTINUE_SEARCH;
  }

  const std::uintptr_t rip = static_cast<std::uintptr_t>(ep->ContextRecord->Rip);
  if (!InSelf(rip)) {
    // A mod-issued engine call runs under GuardRunRecoveringForeign(), which
    // opts the frame into catching a fault from *outside* DBHook too: pcall
    // cannot catch an access violation, so without this the game dies inside
    // the engine with no Lua error. Only an opted-in frame may do it, and only
    // for a real access violation - never stack growth, and never a C++
    // exception the engine raises and catches on purpose.
    if (ForeignFaultRecoverable(ep)) {
      for (TlsFrame* f = t_frame; f != nullptr; f = f->prev) {
        if (f->recovery == nullptr || !f->recover_foreign) continue;
        g_faults.fetch_add(1, std::memory_order_relaxed);
        g_foreign_recovered.fetch_add(1, std::memory_order_relaxed);
        if (InterlockedCompareExchange(&g_in_handler, 1, 0) == 0) {
          LogError("guard: foreign fault 0x%08lx at rip=0x%llx recovered to Lua "
                   "(rsp 0x%llx)",
                   static_cast<unsigned long>(code),
                   static_cast<unsigned long long>(rip),
                   static_cast<unsigned long long>(f->rsp));
          InterlockedExchange(&g_in_handler, 0);
        }
        ep->ContextRecord->Rsp = static_cast<DWORD64>(f->rsp);
        ep->ContextRecord->Rip =
            static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(f->recovery));
        return EXCEPTION_CONTINUE_EXECUTION;
      }
    }
    // Not ours: leave the fault to the game (which writes its own dump), but
    // name the call that was running while we still can.
    ReportForeignFault(ep);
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

  // Remember the game's own image so a faulting RIP can be printed as
  // `exe + RVA` - the form the docs and the version database use.
  HMODULE main_mod = GetModuleHandleW(nullptr);
  if (main_mod != nullptr) {
    g_main_begin = reinterpret_cast<std::uintptr_t>(main_mod);
    const std::size_t main_size = dbhsdk::ModuleImageSize(g_main_begin);
    g_main_end = (main_size != 0) ? g_main_begin + main_size : 0;
  }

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
  f.recover_foreign = false;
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

bool GuardRunRecoveringForeign(void (*body)(void*), void* ctx, bool allow_foreign) {
  if (body == nullptr) return true;
  if (!allow_foreign) return GuardRun(body, ctx);
  if (!g_enabled.load(std::memory_order_relaxed)) {
    body(ctx);
    return true;
  }

#if defined(__GNUC__)
  TlsFrame f;
  f.rsp = CurrentRsp();
  f.recovery = &&recovered;
  f.prev = t_frame;
  f.recover_foreign = true;
  t_frame = &f;

  body(ctx);

  t_frame = f.prev;
  return true;

recovered:
  t_frame = f.prev;
  return false;
#else
  // MSVC's __except already catches faults raised anywhere in the guarded
  // region, including inside an engine call the body made, so this is the same
  // shape as GuardRun() there.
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

std::uint64_t GuardRecoveredForeignCount() {
  return g_foreign_recovered.load(std::memory_order_relaxed);
}

void GuardNoteCall(std::uintptr_t svc, int nargs, std::uint32_t frame,
                   const char* method) {
  const std::uint64_t s = g_last_call_seq.load(std::memory_order_relaxed);
  g_last_call_seq.store(s + 1, std::memory_order_relaxed);  // odd: writer inside
  std::atomic_thread_fence(std::memory_order_release);
  g_last_call.svc = svc;
  g_last_call.nargs = static_cast<std::uint32_t>(nargs < 0 ? 0 : nargs);
  g_last_call.frame = frame;
  if (method != nullptr) {
    std::size_t n = 0;
    while (n < sizeof(g_last_call.method) - 1 && method[n] != '\0') {
      g_last_call.method[n] = method[n];
      ++n;
    }
    g_last_call.method[n] = '\0';
  } else {
    g_last_call.method[0] = '\0';
  }
  std::atomic_thread_fence(std::memory_order_release);
  g_last_call_seq.store(s + 2, std::memory_order_relaxed);  // even: stable again
}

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
