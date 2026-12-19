// CppCall diagnostics: the API-surface census, the variable-owner table and the
// crash breadcrumb. Split out of hooks.cpp because none of it is on the hot path
// any more: the census is gated by `log_cppcalls=1`, and the breadcrumb is a
// couple of stores behind `crash_diag` (on by default, no I/O).

#include "cppcall_diag.h"

#include "cppcall_internal.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "config.h"
#include "guard.h"
#include "hooks.h"
#include "log.h"
#include "lua_abi.h"
#include "process_util.h"

namespace dbh {

// --- Diagnostic gates -------------------------------------------------------
// CppCall census/var/return harvesting is expensive (string reads, mutexes,
// linear scans) and exists to discover the API surface, not to run for players.
// It is off unless `log_cppcalls=1`, and every probe below checks this first.
bool CppDiagEnabled() {
  static const bool enabled = ConfigGetBool("log_cppcalls", "DBH_LOG_CPPCALLS", false);
  return enabled;
}

// The crash breadcrumb is a handful of plain stores and one cached load; it is
// what lets a hang report name the cppcall the main thread is stuck in, so it
// stays on unless `crash_diag=0`.
bool CrashDiagEnabled() {
  static const bool enabled = ConfigGetBool("crash_diag", "DBH_CRASH_DIAG", true);
  return enabled;
}

// Shared by the census tables and the variable-owner table: both are edited from
// the same sampled call, and the owner recorder is invoked by the census probe.
std::mutex& CppSigMutex() {
  static std::mutex m;
  return m;
}

namespace {

// --- Main-thread breadcrumb -------------------------------------------------
// When the frame counter freezes, the main thread is stuck somewhere the guard
// cannot see: an engine deadlock, a GPU wait, or a mod of ours. A stack walk is
// not available (WER collects no dump for a hang), so the main thread publishes
// a one-line description of what it is doing and the watchdog reports the last
// one. Single writer (the main thread) / single reader (the watchdog): the
// writer fills the idle slot and then publishes the index, so the slot the
// reader picked is not the one being written.

const char* ActionName(std::uint32_t kind) {
  switch (kind) {
    case kActionNone: return "none";
    case kActionFrameDispatch: return "frame-dispatcher";
    case kActionTaskAdvance: return "task-advance";
    case kActionCppCall: return "cpp-call";
    case kActionVarProbe: return "variable-probe";
    case kActionSendEvent: return "send-event";
    case kActionRegistrar: return "script-event-registrar";
    default: return "none";
  }
}

struct MainAction {
  std::uint32_t frame;
  std::uint32_t kind;
  std::uintptr_t svc;
  char method[32];
};

MainAction g_main_action[2];
std::atomic<std::uint32_t> g_main_action_slot{0};
std::atomic<std::uint64_t> g_main_action_count{0};

void PublishMainActionImpl(std::uint32_t kind, std::uintptr_t svc, const char* method) {
  if (!CrashDiagEnabled()) return;
  const std::uint32_t next = g_main_action_slot.load(std::memory_order_relaxed) ^ 1u;
  MainAction& a = g_main_action[next];
  a.frame = HookCurrentFrame();
  a.kind = kind;
  a.svc = svc;
  if (method != nullptr) {
    std::size_t n = 0;
    while (n < sizeof(a.method) - 1 && method[n] != '\0') {
      a.method[n] = method[n];
      ++n;
    }
    a.method[n] = '\0';
  } else {
    a.method[0] = '\0';
  }
  g_main_action_slot.store(next, std::memory_order_release);
  g_main_action_count.fetch_add(1, std::memory_order_relaxed);
}

// --- CppCall argument capture ------------------------------------------------
//
// The engine's embedded Lua 5.1 has a stable ABI: `lua_State.top` is at +0x10 and
// `.base` at +0x18; a TValue is 16 bytes with its type tag at +8; a TString
// stores its length at +0x10 and its bytes at +0x18. (Confirmed from the LUA
// 5.1 `lua_tolstring` at RVA 0x6B2FE0, whose string fast-path returns
// `TString+0x18` and reads length from `TString+0x10`.)
//
// `CppCall`'s arguments are the Lua stack slots 1..(top-base)/16, shaped
// `CppCall(<service handle>, "Method", <args...>)`. We read them directly, with
// no call back into game Lua, and sample 1 call in 16 so the hot path stays
// cheap.
//
// The census key is **(service pointer, method name, argument type pattern)**:
// argument *values* are dropped because they are per-object UUIDs and would make
// the signature space unbounded. This yields the full, bounded call surface,
// groups methods by service object, and (separately) attributes calls per
// `lua_State*`.

constexpr int kMaxCppArgs = 8;
// A varied 11-minute session produced 400 distinct signatures and overflowed the
// old cap, so the census silently dropped traffic. This table is also the
// safety oracle for "which arity does the game itself use", so it has to stay
// complete for a whole session.
constexpr int kMaxCppSigs = 2048;

struct CppSig {
  char text[192];
  std::uint64_t count;
};
// Allocated on the first diagnostic probe, not at load time. The census is off
// for normal play, and these four tables account for roughly 600 KB of BSS.
std::vector<CppSig> g_cpp_sigs;
int g_cpp_sig_count = 0;
std::uint64_t g_cpp_sig_overflow = 0;

struct StateUse {
  void* L;
  std::uint64_t count;
};
StateUse g_state_use[8];
int g_state_use_count = 0;

// Method-name-only inventory: bounded and guaranteed complete even if the
// service-keyed signature table saturates.
struct MethodUse {
  char name[56];
  std::uint64_t count;
};
constexpr int kMaxCppMethods = 256;
std::vector<MethodUse> g_methods;
int g_method_count = 0;
std::uint64_t g_method_overflow = 0;

// Variable-name capture. For CppCall methods whose name contains "Variable",
// the first string argument is the variable *name*: stable across runs and the
// key to named reads/writes from Lua. Values are still dropped. Bounded,
// deduped, and sampled at its own (cheaper) rate.
constexpr int kMaxCppNames = 768;
struct CppVarName {
  char text[192];
  std::uint64_t count;
};
std::vector<CppVarName> g_cpp_names;
int g_cpp_name_count = 0;
std::uint64_t g_cpp_name_overflow = 0;

#ifndef NDEBUG
// Return-value harvest. Lua 5.1 takes a C function's results from the top of the
// stack, so after the trampoline the first result sits at `top - ret * 16` -
// which is *not* where the 0.6.0/0.6.1 harvest looked (`base + nargs * 16`): this
// engine's handler collapses the arguments instead of leaving them under the
// results, so that rule never matched and nothing was ever harvested. Logging
// what the engine's *own* read of a variable returned is ground truth for
// anything we later read ourselves.
constexpr int kMaxCppRets = 128;
struct CppRet {
  char key[160];
  char value[48];
  std::uint32_t changes;
  bool used;
};
std::vector<CppRet> g_cpp_rets;
int g_cpp_ret_count = 0;
std::uint64_t g_cpp_ret_overflow = 0;
#endif  // NDEBUG

// Call under CppSigMutex before touching any census table. The empty vector is
// the "not allocated yet" sentinel; all four vectors are sized together so a
// partially initialized census cannot be observed.
void EnsureCensusTables() {
  if (!g_cpp_sigs.empty()) return;
  g_cpp_sigs.resize(kMaxCppSigs);
  g_cpp_names.resize(kMaxCppNames);
  g_methods.resize(kMaxCppMethods);
#ifndef NDEBUG
  g_cpp_rets.resize(kMaxCppRets);
#endif
}

void AppendLiteral(char* out, std::size_t cap, std::size_t& used, const char* s) {
  for (; *s != '\0' && used + 1 < cap; ++s) {
    const unsigned char c = static_cast<unsigned char>(*s);
    out[used++] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
  }
}

bool DiagReadTag(std::uintptr_t tv, std::uint32_t& tt) {
  return SafeReadU32(tv + lua::kTValueTypeOffset, tt);
}

// Short human name for a Lua 5.1 value tag.
const char* TagName(std::uint32_t tt) {
  switch (tt) {
    case lua::kTNil: return "nil";
    case lua::kTBool: return "bool";
    case lua::kTLightUserData: return "lud";
    case lua::kTNumber: return "num";
    case lua::kTString: return "str";
    case lua::kTTable: return "tbl";
    case lua::kTFunction: return "fn";
    case lua::kTUserData: return "ud";
    case lua::kTThread: return "thr";
    default: return "?";
  }
}

void AppendTypeTag(std::uintptr_t tv, char* out, std::size_t cap, std::size_t& used) {
  std::uint32_t tt = 0;
  if (!DiagReadTag(tv, tt)) {
    AppendLiteral(out, cap, used, "<err>");
    return;
  }
  char buf[16];
  std::snprintf(buf, sizeof(buf), "<%s>", TagName(tt));
  AppendLiteral(out, cap, used, buf);
}

// Copy a string TValue's bytes (up to `max`) into `out` as a NUL-terminated,
// sanitized string. `out` must have room for `max` bytes plus the terminator.
// Returns false when the slot is not a string or the arguments are invalid.
bool DiagReadStringValue(std::uintptr_t tv, char* out, std::size_t max) {
  if (out == nullptr || max == 0) return false;
  std::uint32_t tt = 0;
  if (!DiagReadTag(tv, tt) || tt != lua::kTString) return false;
  out[0] = '\0';
  std::uintptr_t ts = 0;
  if (!SafeReadPtr(tv, ts) || ts == 0) return true;
  std::uintptr_t len = 0;
  if (!SafeReadPtr(ts + lua::kTStringLenOffset, len)) return false;
  const std::size_t n = len > max ? max : static_cast<std::size_t>(len);
  const void* data = reinterpret_cast<const void*>(ts + lua::kTStringDataOffset);
  if (!IsReadable(data, n) || n == 0) return true;
  const char* s = static_cast<const char*>(data);
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    out[i] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
  }
  out[n] = '\0';
  return true;
}

// Hand the guard the call we are about to make. The census samples one call in
// sixteen, so it cannot name a faulting call, and the arguments of a faulting
// call live in the Lua heap - which the game's own minidumps do not capture.
//
// Reading the method name is not free (two validated pointer reads plus the
// string bytes), so the engine's own traffic only includes it on a sampled call
// or when the census is enabled; a mod-issued call always gets the full
// breadcrumb. The service handle is passed in from CppCallArgCount(), which has
// already validated `base`.
void DiagNoteCrashCall(void* L, int nargs, std::uintptr_t svc, bool include_method) {
  char method[48];
  method[0] = '\0';
  if (include_method && L != nullptr) {
    const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
    std::uintptr_t base = 0;
    if (SafeReadPtr(state + lua::kBaseOffset, base) && base != 0) {
      DiagReadStringValue(base + lua::kTValueSize, method, sizeof(method) - 1);
    }
  }
  GuardNoteCall(svc, nargs, HookCurrentFrame(), method);
}

// How many arguments the running Lua C function was given. Lua sets `top` to
// `base + nargs` when it calls a C function, so this is exact at entry and is
// what the census uses. It has to be read before the call: afterwards the
// results sit above the arguments. The same validated read yields the service
// handle for the crash breadcrumb.
int DiagArgCount(void* L, std::uintptr_t* svc_out) {
  if (svc_out != nullptr) *svc_out = 0;
  if (L == nullptr) return 0;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kTopOffset, top)) return 0;
  if (!SafeReadPtr(state + lua::kBaseOffset, base)) return 0;
  if (top <= base) return 0;
  if (svc_out != nullptr) {
    std::uint32_t tt = 0;
    std::uintptr_t v = 0;
    if (DiagReadTag(base, tt) && tt == lua::kTLightUserData && SafeReadPtr(base, v)) {
      *svc_out = v;
    }
  }
  const std::intptr_t n = static_cast<std::intptr_t>((top - base) / lua::kTValueSize);
  return (n > kMaxCppArgs) ? kMaxCppArgs : static_cast<int>(n);
}

void DiagProbeCppCall(void* L) {
  if (L == nullptr) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kTopOffset, top)) return;
  if (!SafeReadPtr(state + lua::kBaseOffset, base)) return;
  if (top <= base) return;

  int n = static_cast<int>((top - base) / lua::kTValueSize);
  if (n <= 0) return;
  if (n > kMaxCppArgs) n = kMaxCppArgs;

  char sig[192];
  std::size_t used = 0;

  // Arg 1: the service/object handle. Keep the pointer (as lightuserdata) so
  // methods can be grouped per service; otherwise fall back to the type tag.
  const std::uintptr_t slot0 = base;
  std::uint32_t tt0 = 0;
  std::uintptr_t svc = 0;
  if (DiagReadTag(slot0, tt0) && tt0 == lua::kTLightUserData) {
    std::uintptr_t p = 0;
    SafeReadPtr(slot0, p);
    svc = p;
    char b[32];
    std::snprintf(b, sizeof(b), "svc=0x%llx", static_cast<unsigned long long>(p));
    AppendLiteral(sig, sizeof(sig), used, b);
  } else {
    AppendTypeTag(slot0, sig, sizeof(sig), used);
  }

  // Arg 2: the method name. Keep the name; that is the API surface.
  char method[48] = {0};
  bool have_method = false;
  if (n >= 2) {
    AppendLiteral(sig, sizeof(sig), used, " ");
    if (DiagReadStringValue(base + lua::kTValueSize, method, 40)) {
      have_method = method[0] != '\0';
      AppendLiteral(sig, sizeof(sig), used, "\"");
      AppendLiteral(sig, sizeof(sig), used, method);
      AppendLiteral(sig, sizeof(sig), used, "\"");
    } else {
      AppendTypeTag(base + lua::kTValueSize, sig, sizeof(sig), used);
    }
  }

  // Args 3..n: type pattern only (values are per-object ids).
  if (n > 2) {
    AppendLiteral(sig, sizeof(sig), used, " (");
    for (int i = 2; i < n; ++i) {
      if (i != 2) AppendLiteral(sig, sizeof(sig), used, ",");
      std::uint32_t tt = 0;
      DiagReadTag(base + static_cast<std::uintptr_t>(i) * lua::kTValueSize, tt);
      AppendLiteral(sig, sizeof(sig), used, TagName(tt));
    }
    AppendLiteral(sig, sizeof(sig), used, ")");
  }
  sig[used < sizeof(sig) ? used : sizeof(sig) - 1] = '\0';

  PublishMainAction(kActionCppCall, svc, have_method ? method : nullptr);

  bool is_new = false;
  int index = 0;
  bool new_method = false;
  int method_index = 0;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    EnsureCensusTables();
    int found = -1;
    for (int i = 0; i < g_cpp_sig_count; ++i) {
      if (std::strcmp(g_cpp_sigs[i].text, sig) == 0) {
        found = i;
        break;
      }
    }
    if (found >= 0) {
      ++g_cpp_sigs[found].count;
    } else if (g_cpp_sig_count < kMaxCppSigs) {
      index = g_cpp_sig_count;
      std::snprintf(g_cpp_sigs[index].text, sizeof(g_cpp_sigs[index].text), "%s", sig);
      g_cpp_sigs[index].count = 1;
      ++g_cpp_sig_count;
      is_new = true;
    } else {
      ++g_cpp_sig_overflow;
    }

    if (have_method) {
      int mfound = -1;
      for (int i = 0; i < g_method_count; ++i) {
        if (std::strcmp(g_methods[i].name, method) == 0) {
          mfound = i;
          break;
        }
      }
      if (mfound >= 0) {
        ++g_methods[mfound].count;
      } else if (g_method_count < kMaxCppMethods) {
        method_index = g_method_count;
        std::snprintf(g_methods[method_index].name, sizeof(g_methods[method_index].name), "%s",
                      method);
        g_methods[method_index].count = 1;
        ++g_method_count;
        new_method = true;
      } else {
        ++g_method_overflow;
      }
    }

    int seen = -1;
    for (int i = 0; i < g_state_use_count; ++i) {
      if (g_state_use[i].L == L) {
        seen = i;
        break;
      }
    }
    if (seen >= 0) {
      ++g_state_use[seen].count;
    } else if (g_state_use_count < 8) {
      g_state_use[g_state_use_count].L = L;
      g_state_use[g_state_use_count].count = 1;
      ++g_state_use_count;
    }
  }
  if (is_new) {
    LogInfo("cppcall[%d]: %s", index + 1, sig);
  }
  if (new_method) {
    LogInfo("cppmethod[%d]: \"%s\"", method_index + 1, method);
  }
}

// Most of what the scripts pass as a "variable name" is a compiler-minted GUID
// or engine bookkeeping (`_Luna_goCpt_<uuid>`): useless as an API, and common
// enough to swamp the bounded table (72k unique in one chapter). Keep only the
// human-readable ones, which is where the real settings live.
bool IsHexDigit(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool LooksLikeGuid(const char* s) {
  if (s == nullptr) return false;
  // Do not read past the terminator: probe rows can carry a short name, and a
  // caller is allowed to pass a snapshot with uninitialized trailing bytes.
  std::size_t n = 0;
  while (n < 14 && s[n] != '\0') ++n;
  if (n < 14) return false;
  for (int i = 0; i < 8; ++i) {
    if (!IsHexDigit(s[i])) return false;
  }
  if (s[8] != '-') return false;
  for (int i = 9; i < 13; ++i) {
    if (!IsHexDigit(s[i])) return false;
  }
  return s[13] == '-';
}

// Variable-name probe: cheaper than ProbeCppCall and sampled separately. Reads
// arg 1 (the service handle), arg 2 (the method), and the first string argument
// after it - which the census patterns show is always the variable *name* in the
// Get/Set/Add/Has*Variable* forms (`(str,lud)`, `(str,num,lud)`, `(str,str,lud)`).
void DiagProbeVarName(void* L) {
  if (L == nullptr) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kTopOffset, top)) return;
  if (!SafeReadPtr(state + lua::kBaseOffset, base)) return;
  if (top <= base) return;

  const int n = static_cast<int>((top - base) / lua::kTValueSize);
  if (n < 3) return;

  char method[48] = {0};
  if (!DiagReadStringValue(base + lua::kTValueSize, method, 40)) return;
  if (method[0] == '\0') return;
  if (std::strstr(method, "Variable") == nullptr) return;

  char name[80] = {0};
  int name_index = -1;
  const int limit = (n > kMaxCppArgs) ? kMaxCppArgs : n;
  for (int i = 2; i < limit; ++i) {
    std::uint32_t tt = 0;
    const std::uintptr_t slot = base + static_cast<std::uintptr_t>(i) * lua::kTValueSize;
    if (!DiagReadTag(slot, tt)) break;
    if (tt != lua::kTString) continue;
    if (!DiagReadStringValue(slot, name, 72)) return;
    name_index = i;
    break;
  }
  if (name[0] == '\0') return;
  if (std::strncmp(name, "_Luna_", 6) == 0) return;
  if (LooksLikeGuid(name)) return;

  // Arg 1 is the service the variables live on: it says *which* container a name
  // belongs to (the script-context container, the engine service, ...), so keep
  // it in the key.
  std::uintptr_t svc = 0;
  std::uint32_t tt0 = 0;
  if (DiagReadTag(base, tt0) && tt0 == lua::kTLightUserData) {
    SafeReadPtr(base, svc);
  }
  PublishMainAction(kActionVarProbe, svc, method);

  // The trailing lightuserdata is the variable's *owner* object (the game object
  // the variable hangs off). It is the argument we must not guess at: passing a
  // service handle where an object is expected faults the game. Record it so the
  // real owner can be looked up from the class map instead of guessed.
  std::uintptr_t owner = 0;
  for (int i = name_index + 1; i < limit; ++i) {
    std::uint32_t tt = 0;
    const std::uintptr_t slot = base + static_cast<std::uintptr_t>(i) * lua::kTValueSize;
    if (!DiagReadTag(slot, tt)) break;
    if (tt != lua::kTLightUserData) continue;
    SafeReadPtr(slot, owner);
    break;
  }

  // Owner recording is the only part of this probe that must run for players:
  // DBH.Dev.OwnerOf / GetVariable read that table. The census key, the 768-entry
  // linear scan and the discovery log are development-only, so keep them behind
  // the same gate as the rest of the census. This is the difference between a
  // few field updates and formatting a 192-byte key plus a full table scan on
  // every sampled variable call.
  if (!CppDiagEnabled()) {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    RecordVarOwner(svc, name, owner, method);
    return;
  }

  char own[32] = {0};
  if (owner != 0) {
    std::snprintf(own, sizeof(own), " owner=0x%llx",
                  static_cast<unsigned long long>(owner));
  }

  char key[192];
  if (svc != 0) {
    std::snprintf(key, sizeof(key), "svc=0x%llx \"%s\" = %s%s",
                  static_cast<unsigned long long>(svc), method, name, own);
  } else {
    std::snprintf(key, sizeof(key), "\"%s\" = %s%s", method, name, own);
  }

  int index = 0;
  bool is_new = false;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    EnsureCensusTables();
    RecordVarOwner(svc, name, owner, method);
    int found = -1;
    for (int i = 0; i < g_cpp_name_count; ++i) {
      if (std::strcmp(g_cpp_names[i].text, key) == 0) {
        found = i;
        break;
      }
    }
    if (found >= 0) {
      ++g_cpp_names[found].count;
    } else if (g_cpp_name_count < kMaxCppNames) {
      index = g_cpp_name_count;
      std::snprintf(g_cpp_names[index].text, sizeof(g_cpp_names[index].text), "%s", key);
      g_cpp_names[index].count = 1;
      ++g_cpp_name_count;
      is_new = true;
    } else {
      ++g_cpp_name_overflow;
    }
  }
  if (is_new) {
    LogInfo("cppvar[%d]: %s", index + 1, key);
  }
}

#ifndef NDEBUG
// Ground truth for the read path: after the trampoline, the arguments are still
// on the stack under the results, so the engine's *own* read of a variable can
// be logged. Whatever `DBH.Dev.GetVariable` later returns for a name can then be
// checked against what the game itself saw for it in the same frame.
constexpr int kMaxCppRetLines = 1024;
constexpr std::uint32_t kMaxCppRetChangesPerKey = 16;
int g_cpp_ret_logged = 0;

void FormatResult(std::uintptr_t res, char* out, std::size_t cap) {
  std::uint32_t tt = 0;
  if (!DiagReadTag(res, tt)) {
    std::snprintf(out, cap, "<?>");
    return;
  }
  if (tt == lua::kTNil) {
    std::snprintf(out, cap, "nil");
  } else if (tt == lua::kTBool) {
    std::uint32_t b = 0;
    SafeReadU32(res, b);
    std::snprintf(out, cap, "%s", (b != 0) ? "true" : "false");
  } else if (tt == lua::kTNumber) {
    std::uint32_t raw = 0;
    SafeReadU32(res, raw);
    lua::lua_Number f = 0.0f;
    std::memcpy(&f, &raw, sizeof(f));
    std::snprintf(out, cap, "%.6g", static_cast<double>(f));
  } else if (tt == lua::kTString) {
    char s[32] = {0};
    DiagReadStringValue(res, s, sizeof(s) - 1);
    std::snprintf(out, cap, "\"%s\"", s);
  } else if (tt == lua::kTLightUserData) {
    std::uintptr_t p = 0;
    SafeReadPtr(res, p);
    std::snprintf(out, cap, "lud 0x%llx", static_cast<unsigned long long>(p));
  } else {
    std::snprintf(out, cap, "<%s>", TagName(tt));
  }
}
#endif  // NDEBUG

#ifndef NDEBUG
int g_cpp_ret_diag = 0;    // one-shot: report the first call the harvest saw
int g_cpp_stack_diag = 0;  // bounded: the first few real stack shapes
constexpr int kMaxStackDiag = 8;
constexpr int kMaxStackShapes = 32;
char g_stack_shapes[kMaxStackShapes][160];
int g_stack_shape_count = 0;
#else
// In release builds, these diagnostics are compiled out.
constexpr int kMaxStackShapes = 0;
constexpr int kMaxStackDiag = 0;
#endif


void DiagCaptureCppArgs(void* L, int nargs, CppCallSnapshot& out) {
  out = CppCallSnapshot{};
  if (L == nullptr || nargs < 3) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kBaseOffset, base) || base == 0) return;
  std::uint32_t tt = 0;
  if (DiagReadTag(base, tt) && tt == lua::kTLightUserData) {
    SafeReadPtr(base, out.svc);
  }
  DiagReadStringValue(base + lua::kTValueSize, out.method, sizeof(out.method) - 1);
  for (int i = 2; i < nargs && i <= kMaxCppArgs; ++i) {
    const std::uintptr_t slot = base + static_cast<std::uintptr_t>(i) * lua::kTValueSize;
    if (!DiagReadTag(slot, tt)) break;
    if (tt != lua::kTString) continue;
    if (!DiagReadStringValue(slot, out.name, sizeof(out.name) - 1)) return;
    break;
  }
}

// The harvest diagnostic used to dump the same slots twice - the `in-top` line
// was a prefix of `at/above`, because both started at base - and it logged a
// shape every time it was sampled, so the handful of allowed lines were mostly
// repeats of the same common method. It now prints each slot once, tagged with
// whether it is an argument (`^`) or a result (`*`), and skips a shape it has
// already logged. The dedup set is tiny and bounded.

#ifndef NDEBUG
void LogStackShape(const CppCallSnapshot& snap, int nargs, int ret,
                   std::intptr_t slots, std::uintptr_t base) {
  if (g_cpp_stack_diag >= kMaxStackDiag) return;
  const int show = (nargs > 6) ? 6 : nargs;
  const int show_top = (slots > 6) ? 6 : static_cast<int>(slots);
  const int total = (show > show_top) ? show : show_top;
  const std::intptr_t first_result = slots - ret;  // index of first result, from base

  char slots_txt[240];
  std::size_t used = 0;
  slots_txt[0] = '\0';
  for (int i = 0; i < total; ++i) {
    char v[40];
    FormatResult(base + static_cast<std::uintptr_t>(i) * lua::kTValueSize, v, sizeof(v));
    // '^' marks a slot the call still has above base (an argument); '*' marks a
    // slot inside the top `ret` that Lua will take as a result.
    const char arg = (i < nargs) ? '^' : ' ';
    const char res = (first_result >= 0 && i >= first_result) ? '*' : ' ';
    const int n = std::snprintf(slots_txt + used, sizeof(slots_txt) - used, "%s[%d]%c%c=%s",
                                (used != 0) ? " " : "", i, arg, res, v);
    if (n > 0) {
      used += static_cast<std::size_t>(n);
      if (used >= sizeof(slots_txt)) used = sizeof(slots_txt) - 1;
    }
  }

  // Shape key: method, arity, result count and the rendered slots. An identical
  // shape is not logged a second time.
  char key[320];
  std::snprintf(key, sizeof(key), "%s n=%d r=%d s=%lld %s", snap.method, nargs, ret,
                static_cast<long long>(slots), slots_txt);
  for (int i = 0; i < g_stack_shape_count; ++i) {
    if (std::strcmp(g_stack_shapes[i], key) == 0) return;
  }
  if (g_stack_shape_count < kMaxStackShapes) {
    std::snprintf(g_stack_shapes[g_stack_shape_count++], sizeof(g_stack_shapes[0]), "%s", key);
  }

  const int id = ++g_cpp_stack_diag;
  LogInfo("cppstack[%d]: \"%s\" nargs=%d ret=%d slots=%lld", id, snap.method, nargs, ret,
          static_cast<long long>(slots));
  LogInfo("cppstack[%d]:   slots (^=arg *=result): %s", id,
          (slots_txt[0] != '\0') ? slots_txt : "(none)");
}
#endif  // NDEBUG
 
#ifndef NDEBUG
void DiagProbeCppReturn(void* L, int nargs, int ret, const CppCallSnapshot& snap) {
  if (L == nullptr) return;
  if (nargs < 3 || nargs > kMaxCppArgs) return;  // not a variable-call shape
  if (std::strstr(snap.method, "Variable") == nullptr) return;
  const std::uintptr_t state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kTopOffset, top)) return;
  if (!SafeReadPtr(state + lua::kBaseOffset, base)) return;
  if (top < base) return;

  // Lua 5.1 takes a C function's results from the *top* of the stack
  // (`luaD_poscall(L, L->top - n)`), so the results are the top `ret` slots. The
  // 0.6.2 session's one observation was nargs=3, ret=1, one slot above base: the
  // engine had collapsed the arguments, so the result is that single slot - not
  // one sitting above `nargs` untouched arguments, which is what the 0.6.0/0.6.1
  // harvest assumed and why it never harvested anything.
  const std::intptr_t slots =
      static_cast<std::intptr_t>(top - base) / static_cast<std::intptr_t>(lua::kTValueSize);
  const std::intptr_t first = slots - ret;  // index of the first result, from base
  LogStackShape(snap, nargs, ret, slots, base);
  if (g_cpp_ret_diag == 0) {
    g_cpp_ret_diag = 1;
    if (ret <= 0 || first < 0) {
      LogInfo("cppret: first call seen by the harvest has no result below top "
              "(nargs=%d ret=%d slots=%lld); nothing to harvest",
              nargs, ret, static_cast<long long>(slots));
    } else {
      LogInfo("cppret: harvesting (nargs=%d ret=%d slots=%lld first-result=%lld)",
              nargs, ret, static_cast<long long>(slots), static_cast<long long>(first));
    }
  }
  if (ret <= 0 || first < 0) return;

  const std::uintptr_t result_slot =
      base + static_cast<std::uintptr_t>(first) * lua::kTValueSize;
  const std::uintptr_t svc = snap.svc;
  const char* method = snap.method;
  const char* name = snap.name;
  if (name[0] == '\0') return;
  if (std::strncmp(name, "_Luna_", 6) == 0) return;
  if (LooksLikeGuid(name)) return;

  char value[48] = {0};
  FormatResult(result_slot, value, sizeof(value));

  char key[160];
  if (svc != 0) {
    std::snprintf(key, sizeof(key), "svc=0x%llx \"%s\" = %s",
                  static_cast<unsigned long long>(svc), method, name);
  } else {
    std::snprintf(key, sizeof(key), "\"%s\" = %s", method, name);
  }

  std::uint32_t changes = 0;
  bool log_it = false;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    EnsureCensusTables();
    int found = -1;
    for (int i = 0; i < g_cpp_ret_count; ++i) {
      if (std::strcmp(g_cpp_rets[i].key, key) == 0) {
        found = i;
        break;
      }
    }
    if (found < 0) {
      if (g_cpp_ret_count >= kMaxCppRets) {
        ++g_cpp_ret_overflow;
        return;
      }
      found = g_cpp_ret_count++;
      std::snprintf(g_cpp_rets[found].key, sizeof(g_cpp_rets[found].key), "%s", key);
      g_cpp_rets[found].value[0] = '\0';
      g_cpp_rets[found].changes = 0;
    }
    if (std::strcmp(g_cpp_rets[found].value, value) != 0) {
      std::snprintf(g_cpp_rets[found].value, sizeof(g_cpp_rets[found].value), "%s", value);
      changes = ++g_cpp_rets[found].changes;
      log_it = true;
    }
  }
  // First sight always logs; after that only the first few changes of a value, so
  // a continuously varying float cannot flood the log.
  if (log_it && g_cpp_ret_logged < kMaxCppRetLines &&
      (changes == 1 || changes <= kMaxCppRetChangesPerKey)) {
    ++g_cpp_ret_logged;
    LogInfo("cppret[%d]: %s -> %s", g_cpp_ret_logged, key, value);
  }
}
#else
// Release build: no-op stub for the one-shot harvest diagnostic.
void DiagProbeCppReturn(void* /*L*/, int /*nargs*/, int /*ret*/,
                        const CppCallSnapshot& /*snap*/) {}
#endif  // NDEBUG

// The crash guard takes a plain `void(*)(void*)` body. This carries the engine
// call and its return value across GuardRunRecoveringForeign().
}  // namespace

// Public entry points. The implementations stay in the anonymous namespace so
// their tables keep internal linkage.
void PublishMainAction(std::uint32_t kind, std::uintptr_t svc, const char* method) {
  PublishMainActionImpl(kind, svc, method);
}

int CppCallArgCount(void* L, std::uintptr_t* svc) { return DiagArgCount(L, svc); }
void NoteCrashCall(void* L, int nargs, std::uintptr_t svc, bool include_method) {
  DiagNoteCrashCall(L, nargs, svc, include_method);
}
void ProbeCppCall(void* L) { DiagProbeCppCall(L); }
void ProbeVarName(void* L) { DiagProbeVarName(L); }
void CaptureCppArgs(void* L, int nargs, CppCallSnapshot& out) {
  DiagCaptureCppArgs(L, nargs, out);
}
void ProbeCppReturn(void* L, int nargs, int ret, const CppCallSnapshot& snap) {
  DiagProbeCppReturn(L, nargs, ret, snap);
}
bool ReadTag(std::uintptr_t tv, std::uint32_t& tt) { return DiagReadTag(tv, tt); }
bool ReadStringValue(std::uintptr_t tv, char* out, std::size_t max) {
  return DiagReadStringValue(tv, out, max);
}

// Called by the frame watchdog when the engine frame counter has not moved for

// several seconds. Reads the breadcrumb the main thread published last.
void ReportMainThreadStall(int seconds) {
  const std::uint32_t slot = g_main_action_slot.load(std::memory_order_acquire);
  const MainAction& a = g_main_action[slot];

  // Copy the method name out with a bounded loop: the watchdog may race with the
  // main thread, and `%s` on a torn buffer would run off the end.
  char method[sizeof(a.method) + 1];
  std::size_t n = 0;
  while (n < sizeof(a.method) && a.method[n] != '\0') {
    method[n] = a.method[n];
    ++n;
  }
  method[n] = '\0';

  LogWarn("frame-watch: frame counter frozen for %ds - main thread stuck. "
          "last action: %s frame=%u svc=0x%llx method=\"%s\" (breadcrumbs=%llu)",
          seconds, ActionName(a.kind), a.frame,
          static_cast<unsigned long long>(a.svc), method,
          static_cast<unsigned long long>(g_main_action_count.load(std::memory_order_relaxed)));
}

void LogCppCallCensus(int top_n) {
  if (!CppDiagEnabled()) return;
  // Heap, not static BSS: the census cap is 2048 signatures (~390 KB), and the
  // table is only needed when log_cppcalls=1. Only the frame-watch thread calls
  // this, and the copy out of the live table happens under the mutex.
  std::vector<CppSig> snap;
  StateUse states[8];
  MethodUse methods[kMaxCppMethods];
  int count = 0;
  int state_count = 0;
  int method_count = 0;
  std::uint64_t overflow = 0;
  std::uint64_t method_overflow = 0;
  int name_count = 0;
  std::uint64_t name_overflow = 0;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    EnsureCensusTables();
    count = g_cpp_sig_count;
    overflow = g_cpp_sig_overflow;
    snap.assign(g_cpp_sigs.begin(), g_cpp_sigs.begin() + count);
    state_count = g_state_use_count;
    for (int i = 0; i < state_count; ++i) {
      states[i] = g_state_use[i];
    }
    method_count = g_method_count;
    method_overflow = g_method_overflow;
    for (int i = 0; i < method_count; ++i) {
      methods[i] = g_methods[i];
    }
    name_count = g_cpp_name_count;
    name_overflow = g_cpp_name_overflow;
  }
  LogInfo("cppcall census: %d sigs (%llu overflow), %d methods (%llu overflow), "
          "%d var names (%llu overflow)",
          count, static_cast<unsigned long long>(overflow), method_count,
          static_cast<unsigned long long>(method_overflow), name_count,
          static_cast<unsigned long long>(name_overflow));
  std::sort(snap.begin(), snap.end(),
            [](const CppSig& a, const CppSig& b) { return a.count > b.count; });
  for (int i = 0; i < count && i < top_n; ++i) {
    LogInfo("  cppcall top[%d]: %llu x %s", i + 1, snap[i].count, snap[i].text);
  }
  std::sort(methods, methods + method_count,
            [](const MethodUse& a, const MethodUse& b) { return a.count > b.count; });
  for (int i = 0; i < method_count && i < top_n; ++i) {
    LogInfo("  cppmethod top[%d]: %llu x %s", i + 1,
            static_cast<unsigned long long>(methods[i].count), methods[i].name);
  }
  for (int i = 0; i < state_count; ++i) {
    LogInfo("  cppcall state[%d] = 0x%llx : %llu calls", i,
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(states[i].L)),
            static_cast<unsigned long long>(states[i].count));
  }
}


}  // namespace dbh
