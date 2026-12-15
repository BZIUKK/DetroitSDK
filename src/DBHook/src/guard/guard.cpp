#include "guard.h"

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "dbhsdk/aob.h"
#include "log.h"

namespace dbh {
namespace {

// One guarded call, linked on the calling thread's list.
//
// Recovery deliberately does NOT resume inside the guarded function. That needs
// an address-taken label (`&&recovered`), and GCC 16.1.0 at -O2/-O3/-Os places
// such a label's address in the frame-arm sequence *before* the body call, so a
// recovered fault re-armed the frame and re-ran the body - observed live as an
// infinite re-fault loop, 13.4M log lines, a 1.33 GB log and a hung game
// (docs/history/phase3-journal.md S26.7). Both the original and a fall-through restructure
// were mis-placed, so the mechanism is gone entirely.
//
// Instead the handler unwinds through the saved frame pointer straight to the
// guarded function's caller and hands it the "faulted" result: [rbp+8] is that
// caller's return address and rbp+16 is the stack pointer it expects on return.
// This requires guard.cpp to be built with -fno-omit-frame-pointer, which
// GuardRun checks at run time before arming (see there).
//
// The unwound caller is entitled to see the *non-volatile* registers exactly as
// it left them, and here the ABI is no help: it only promises a callee restores
// them when it returns, and every frame between the fault and this one never
// returned - so at the fault they hold whatever the deepest faulting frame was
// using. rbp is recovered from [rbp] above; the rest - the non-volatile GPRs and,
// on Windows x64, xmm6-15 - are captured by the guard before the body runs (see
// CaptureCallerRegisters) and put back by the handler.
struct XmmPair {
  std::uintptr_t lo;
  std::uintptr_t hi;
};
static_assert(sizeof(XmmPair) == 16, "XmmPair must be one 128-bit register");

struct TlsFrame {
  std::uintptr_t* rbp;  // frame pointer of the guarded function; null = unarmed
  std::uintptr_t rsp;   // guarded frame's RSP when armed (logged only)
  TlsFrame* prev;
  bool recover_foreign;
  // Recoveries of this one guarded call. A recovery that keeps re-faulting is a
  // bug; past the cap the handler stops recovering so the fault propagates -
  // with a dump and one log line - instead of spinning and flooding the log.
  std::uint32_t recoveries;
  // The caller's non-volatile registers as they stood when the body was called:
  // rbx, rsi, rdi, r12, r13, r14, r15. A live fault at rip=...d93 lost rbx -
  // which DetourCppCall holds the lua_State in - so the recovery handed a bogus
  // pointer to the Lua bridge and the game died on a write to [0+8]
  // (docs/history/phase3-journal.md S26.7).
  std::uintptr_t nv[7];
  // The caller's non-volatile SSE registers (xmm6-15), captured for exactly the
  // same reason as nv[] above. Unlike nv[] this cannot be assumed untouched
  // between capture and the body: guard.cpp itself is built with
  // -mgeneral-regs-only, but the guarded body lives in another translation unit
  // (hooks.cpp) that is not, and the engine call it makes may freely use xmm6-15.
  // Kept as 10 lane pairs (lo, hi) because each register is 128-bit. Modelling
  // each register as one 16-byte XmmPair makes the capture asm's output operands
  // exactly match the 16-byte movups stores, rather than naming only the even
  // 8-byte lane of each register.
  alignas(16) XmmPair xmm[10];
};

#if defined(__GNUC__)
thread_local TlsFrame* t_frame = nullptr;
#else
__declspec(thread) TlsFrame* t_frame = nullptr;
#endif

// A recovery whose landing pad re-faults would otherwise spin at ~100k/s and
// grow the log without bound (observed live: 13.4M lines, 1.33 GB, and a hung
// game). Cap the recoveries of a single guarded call, and log only the first few.
constexpr std::uint32_t kMaxFrameRecoveries = 8;
constexpr std::uint32_t kMaxRecoveryLogs = 3;

std::atomic<std::uint64_t> g_faults{0};
std::atomic<bool> g_enabled{true};
std::uintptr_t g_self_begin = 0;
std::uintptr_t g_self_end = 0;
// Plugin module images (and any future code range) whose faults are recovered
// like DBHook's own while a GuardRun frame is armed. Registration happens before
// the plugin's init callback and modules are never unloaded, so a range is valid
// for the process lifetime. Readers are lock-free (the VEH runs on any thread);
// writers serialise on a tiny spinlock because registration is a startup event.
constexpr std::size_t kMaxCodeRanges = 32;
struct CodeRange {
  std::atomic<std::uintptr_t> begin{0};
  std::atomic<std::uintptr_t> end{0};
};
CodeRange g_code_ranges[kMaxCodeRanges];
std::atomic_flag g_code_range_lock = ATOMIC_FLAG_INIT;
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

bool InGuardedCode(std::uintptr_t rip) {
  if (g_self_begin != 0 && rip >= g_self_begin && rip < g_self_end) return true;
  for (const CodeRange& range : g_code_ranges) {
    const std::uintptr_t begin = range.begin.load(std::memory_order_acquire);
    if (begin == 0) continue;
    const std::uintptr_t end = range.end.load(std::memory_order_acquire);
    if (rip >= begin && rip < end) return true;
  }
  return false;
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

// A fault is recoverable (counted by the guard) only if it is a genuine access
// violation and not the kernel's stack-growth retry. MSVC's __except catches
// every exception in scope, so this filter keeps non-faults - C++ exceptions the
// engine raises on purpose, debug breaks, DBG_PRINTEXCEPTION_* - out of the
// counter so it agrees with the VEH path (see VehHandler).
bool IsRecoverableFault(EXCEPTION_POINTERS* ep) {
  const EXCEPTION_RECORD* er = ep ? ep->ExceptionRecord : nullptr;
  if (er == nullptr || er->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return false;
  if (er->NumberParameters < 2) return false;
  const std::uintptr_t rsp = static_cast<std::uintptr_t>(ep->ContextRecord ? ep->ContextRecord->Rsp : 0);
  return !IsStackGrowth(er, rsp);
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
  for (;;) {
    const int used = g_foreign_used.load(std::memory_order_acquire);
    int slot = -1;
    for (int i = 0; i < used && i < kMaxForeignRips; ++i) {
      if (g_foreign_rips[i].rip == rip) {
        slot = i;
        break;
      }
    }
    if (slot >= 0) {
      count = ++g_foreign_rips[slot].count;
      break;
    }
    if (used >= kMaxForeignRips) break;
    int expect = used;
    if (g_foreign_used.compare_exchange_weak(expect, used + 1)) {
      g_foreign_rips[used].rip = rip;
      g_foreign_rips[used].count = 1;
      count = 1;
      break;
    }
    // CAS failed: another thread inserted a slot. Retry the scan.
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

// Resume in the guarded call's caller with the "faulted" result (false), skipping
// the remainder of the guarded function and its epilogue.
//
// The unwind assumes the standard frame-pointer layout that guard.cpp's
// -fno-omit-frame-pointer guarantees: [rbp] is our caller's rbp, [rbp+8] its
// return address and rbp+16 the stack pointer it expects on return.
//
// Every non-volatile register has to be handed back as the caller left it. rbp
// comes from [rbp]; the rest were captured by CaptureCallerRegisters before the
// body ran, because the frames this unwind skips never returned and so cannot
// restore them (see the TlsFrame note).
//
// The TLS frame is unlinked here because the epilogue that normally does that is
// being skipped.
void UnwindToGuardCaller(TlsFrame* f, EXCEPTION_POINTERS* ep) {
  CONTEXT* c = ep->ContextRecord;
  c->Rax = 0;  // false: the guarded body did not complete
  c->Rbx = static_cast<DWORD64>(f->nv[0]);
  c->Rsi = static_cast<DWORD64>(f->nv[1]);
  c->Rdi = static_cast<DWORD64>(f->nv[2]);
  c->R12 = static_cast<DWORD64>(f->nv[3]);
  c->R13 = static_cast<DWORD64>(f->nv[4]);
  c->R14 = static_cast<DWORD64>(f->nv[5]);
  c->R15 = static_cast<DWORD64>(f->nv[6]);
  // xmm6-15 are callee-saved on Windows x64 too. CONTEXT stores them
  // contiguously as Xmm6..Xmm15 (M128A = 16 bytes), matching the lane pairs
  // captured in f->xmm.
  static_assert(sizeof(f->xmm) == sizeof(M128A) * 10, "xmm6-15 capture size");
  std::memcpy(&c->Xmm6, f->xmm, sizeof(f->xmm));
  c->Rbp = static_cast<DWORD64>(f->rbp[0]);
  c->Rip = static_cast<DWORD64>(f->rbp[1]);
  c->Rsp = static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(f->rbp + 2));
  t_frame = f->prev;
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
  if (!InGuardedCode(rip)) {
    // A mod-issued engine call runs under GuardRunRecoveringForeign(), which
    // opts the frame into catching a fault from *outside* DBHook too: pcall
    // cannot catch an access violation, so without this the game dies inside
    // the engine with no Lua error. Only an opted-in frame may do it, and only
    // for a real access violation - never stack growth, and never a C++
    // exception the engine raises and catches on purpose.
    if (ForeignFaultRecoverable(ep)) {
      for (TlsFrame* f = t_frame; f != nullptr; f = f->prev) {
        if (f->rbp == nullptr || !f->recover_foreign) continue;
        // A recovery that re-faults is a bug; stop recovering past the cap and
        // let the fault propagate rather than spin and flood the log.
        if (f->recoveries >= kMaxFrameRecoveries) break;
        ++f->recoveries;
        g_faults.fetch_add(1, std::memory_order_relaxed);
        if (f->recoveries <= kMaxRecoveryLogs &&
            InterlockedCompareExchange(&g_in_handler, 1, 0) == 0) {
          LogError("guard: foreign fault 0x%08lx at rip=0x%llx recovered to Lua "
                   "(rsp 0x%llx, attempt %u)",
                   static_cast<unsigned long>(code),
                   static_cast<unsigned long long>(rip),
                   static_cast<unsigned long long>(f->rsp),
                   static_cast<unsigned>(f->recoveries));
          InterlockedExchange(&g_in_handler, 0);
        }
        UnwindToGuardCaller(f, ep);
        return EXCEPTION_CONTINUE_EXECUTION;
      }
    }
    // Not ours: leave the fault to the game (which writes its own dump), but
    // name the call that was running while we still can.
    ReportForeignFault(ep);
    return EXCEPTION_CONTINUE_SEARCH;
  }

  // Find an armed recovery frame on this thread. Only recover genuine AVs.
  if (!IsRecoverableFault(ep)) return EXCEPTION_CONTINUE_SEARCH;
  // Find an armed recovery frame on this thread. The innermost frame wins.
  // Count only faults we actually recover, so a fault without an armed frame
  // (which propagates) is not double-counted by the SEH fallback.
  for (TlsFrame* f = t_frame; f != nullptr; f = f->prev) {
    if (f->rbp == nullptr) continue;
    if (f->recoveries >= kMaxFrameRecoveries) break;
    ++f->recoveries;
    g_faults.fetch_add(1, std::memory_order_relaxed);
    if (f->recoveries <= kMaxRecoveryLogs &&
        InterlockedCompareExchange(&g_in_handler, 1, 0) == 0) {
      LogError("guard: fault 0x%08lx at rip=0x%llx recovered (rsp 0x%llx, "
               "attempt %u)",
               static_cast<unsigned long>(code),
               static_cast<unsigned long long>(rip),
               static_cast<unsigned long long>(f->rsp),
               static_cast<unsigned>(f->recoveries));
      InterlockedExchange(&g_in_handler, 0);
    }
    UnwindToGuardCaller(f, ep);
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
  // MSVC: _AddressOfReturnAddress() returns the address of the return address
  // slot on the stack, which is exactly the current RSP on function entry.
  // This value is only used for diagnostic logging (f.rsp in TlsFrame); the
  // actual unwind computes RSP from the frame pointer chain (rbp + 16).
  return reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
#endif
}

// Capture the caller's non-volatile registers (GPRs and xmm6-15) into the armed
// frame, before the body runs.
//
// The GPR half is sound only because guard.cpp is built with -ffixed-rbx/rsi/rdi/
// r12/r13/r14/r15 (see CMakeLists.txt): the guarded function never writes those
// registers and, needing none of them, does not save them either - so at this
// point they still hold the values the guarded function's *caller* had when it
// called in, which is exactly what the caller is entitled to see again.
//
// The xmm half is captured explicitly because the body is external (hooks.cpp)
// and is not built with -mgeneral-regs-only: guard.cpp's own codegen leaves
// xmm6-15 alone, so the values read here are still the caller's, and the guard
// puts them back if the body faults (see GuardRun / UnwindToGuardCaller). The
// 128-bit stores use movups (unaligned) so no assembler-time alignment of the
// destination is assumed; TlsFrame::xmm is alignas(16) regardless.
void CaptureCallerRegisters(TlsFrame& f) {
#if defined(__GNUC__)
  __asm__ __volatile__(
      "movq %%rbx, %0\n\t"
      "movq %%rsi, %1\n\t"
      "movq %%rdi, %2\n\t"
      "movq %%r12, %3\n\t"
      "movq %%r13, %4\n\t"
      "movq %%r14, %5\n\t"
      "movq %%r15, %6\n\t"
      "movups %%xmm6, %7\n\t"
      "movups %%xmm7, %8\n\t"
      "movups %%xmm8, %9\n\t"
      "movups %%xmm9, %10\n\t"
      "movups %%xmm10, %11\n\t"
      "movups %%xmm11, %12\n\t"
      "movups %%xmm12, %13\n\t"
      "movups %%xmm13, %14\n\t"
      "movups %%xmm14, %15\n\t"
      "movups %%xmm15, %16"
      : "=m"(f.nv[0]), "=m"(f.nv[1]), "=m"(f.nv[2]), "=m"(f.nv[3]),
        "=m"(f.nv[4]), "=m"(f.nv[5]), "=m"(f.nv[6]),
        "=m"(f.xmm[0]), "=m"(f.xmm[1]), "=m"(f.xmm[2]), "=m"(f.xmm[3]),
        "=m"(f.xmm[4]), "=m"(f.xmm[5]), "=m"(f.xmm[6]), "=m"(f.xmm[7]),
        "=m"(f.xmm[8]), "=m"(f.xmm[9]));
#else
  (void)f;
#endif
}

}  // namespace

bool GuardCoversAddress(std::uintptr_t rip) { return InGuardedCode(rip); }

bool GuardAddCodeRange(std::uintptr_t begin, std::uintptr_t end) {
  if (begin == 0 || end <= begin) return false;
  while (g_code_range_lock.test_and_set(std::memory_order_acquire)) {
    // Registration happens at startup, one writer at a time.
  }
  bool ok = false;
  for (CodeRange& range : g_code_ranges) {
    const std::uintptr_t existing = range.begin.load(std::memory_order_relaxed);
    if (existing == begin) {
      ok = range.end.load(std::memory_order_relaxed) == end;
      break;
    }
    if (existing == 0) {
      // Publish the end before the begin: a reader that sees a non-zero begin
      // with acquire ordering also sees the matching end.
      range.end.store(end, std::memory_order_relaxed);
      range.begin.store(begin, std::memory_order_release);
      ok = true;
      break;
    }
  }
  g_code_range_lock.clear(std::memory_order_release);
  return ok;
}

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
  if (size == 0) {
    // Do not guess a window: an oversized one would cover engine code and
    // misclassify engine faults as DBHook faults, while a small one would leave
    // our own code unguarded. Without a trustworthy range, recovery is unsafe.
    LogError("guard: cannot determine the DBHook image size; crash guard not installed.");
    return false;
  }
  g_self_end = g_self_begin + size;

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

#if defined(__GNUC__)
// Emitted once if the frame-pointer layout that recovery unwinds through is not
// actually in effect (see GuardRun).
void GuardWarnNoFramePointer() {
  static std::atomic<bool> warned{false};
  bool expected = false;
  if (warned.compare_exchange_strong(expected, true)) {
    LogError("guard: frame-pointer layout unavailable; fault recovery disabled "
             "(guard.cpp must be built with -fno-omit-frame-pointer)");
  }
}
#endif

bool GuardRun(void (*body)(void*), void* ctx) {
  if (body == nullptr) return true;
  if (!g_enabled.load(std::memory_order_relaxed)) {
    body(ctx);
    return true;
  }

#if defined(__GNUC__)
  // Recovery unwinds through f.rbp (see the TlsFrame note); it never resumes
  // inside this function.
  TlsFrame f;
  f.rsp = CurrentRsp();
  f.rbp = reinterpret_cast<std::uintptr_t*>(__builtin_frame_address(0));
  // The unwind reads [rbp+8] and rbp+16, so the frame-pointer layout must really
  // hold. This file is built with -fno-omit-frame-pointer; verify that here and
  // disarm rather than corrupt the stack if the flag is ever dropped.
  if (f.rbp == nullptr ||
      f.rbp[1] != reinterpret_cast<std::uintptr_t>(__builtin_return_address(0))) {
    GuardWarnNoFramePointer();
    f.rbp = nullptr;
  }
  f.prev = t_frame;
  f.recover_foreign = false;
  f.recoveries = 0;
  t_frame = &f;
  // Take the caller's non-volatile registers while they are still the caller's;
  // an unwind out of this frame has to give them back (see TlsFrame).
  CaptureCallerRegisters(f);

  body(ctx);

  t_frame = f.prev;
  return true;
#else
  // MSVC's __except catches *everything* in scope, not just access violations:
  // a stack-growth AV (the kernel commits and retries) and a C++ exception the
  // engine raises on purpose both land here. The VEH path filters them out
  // (see VehHandler) so they never reach the recovery logic, and the fault
  // counter must agree: count only a genuine, recoverable AV.
  __try {
    body(ctx);
    return true;
  } __except (IsRecoverableFault(GetExceptionInformation())) {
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
  // Same shape as GuardRun() above; recovery unwinds through f.rbp.
  TlsFrame f;
  f.rsp = CurrentRsp();
  f.rbp = reinterpret_cast<std::uintptr_t*>(__builtin_frame_address(0));
  if (f.rbp == nullptr ||
      f.rbp[1] != reinterpret_cast<std::uintptr_t>(__builtin_return_address(0))) {
    GuardWarnNoFramePointer();
    f.rbp = nullptr;
  }
  f.prev = t_frame;
  f.recover_foreign = true;
  f.recoveries = 0;
  t_frame = &f;
  // Same as GuardRun: capture before the body can clobber anything.
  CaptureCallerRegisters(f);

  body(ctx);

  t_frame = f.prev;
  return true;
#else
  // MSVC's __except already catches faults raised anywhere in the guarded
  // region, including inside an engine call the body made, so this is the same
  // shape as GuardRun() there.
  __try {
    body(ctx);
    return true;
  } __except (IsRecoverableFault(GetExceptionInformation())) {
    g_faults.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
#endif
}

std::uint64_t GuardFaultCount() { return g_faults.load(std::memory_order_relaxed); }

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

bool GuardEnabled() { return g_enabled.load(std::memory_order_relaxed); }

void GuardSetEnabled(bool enabled) {
  if (enabled == g_enabled.load(std::memory_order_relaxed)) return;
  if (enabled) {
    // Record what actually happened: GuardInstall can refuse (no image size), and
    // GuardEnabled()/HookMask() must not claim a guard that is not installed.
    g_enabled.store(GuardInstall(), std::memory_order_relaxed);
    return;
  }
  GuardUninstall();
  g_enabled.store(false, std::memory_order_relaxed);
}

}  // namespace dbh
