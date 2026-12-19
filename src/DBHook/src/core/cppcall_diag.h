#pragma once

#include <cstddef>
#include <cstdint>

namespace dbh {

// Main-thread breadcrumb kinds. Published by the detours, reported by the
// frame-watch watchdog when the frame counter stops moving.
enum MainActionKind : std::uint32_t {
  kActionNone = 0,
  kActionFrameDispatch,
  kActionTaskAdvance,
  kActionCppCall,
  kActionVarProbe,
  kActionSendEvent,
  kActionRegistrar,
};

// What the return harvest needs from *before* the call. The engine's handler
// collapses the Lua stack, so afterwards the argument slots may be gone or
// overwritten by results; the name has to be taken while the arguments are
// still the arguments. Captured only on sampled calls.
struct CppCallSnapshot {
  std::uintptr_t svc;
  char method[48];
  char name[80];
};

// Sampling windows for the census: one signature sample in 16 calls, one
// variable sample in 4. Owner tracking backs DBH.Dev.OwnerOf / DBH.Dev.GetVariable and
// runs even when the census is off, at a lower rate.
constexpr unsigned kCppSampleMask = 0x0Fu;
constexpr unsigned kVarSampleMask = 0x03u;
constexpr unsigned kOwnerSampleMask = 0x07u;

// CppCall census/var/return harvesting exists to discover the engine's API
// surface, not to run for players. Off unless `log_cppcalls=1`.
bool CppDiagEnabled();

// Variable-owner recording: the lookup table behind DBH.Dev.OwnerOf/GetVariable.
// Always on; sampled at kOwnerSampleMask.
void ProbeVarName(void* L);

// Breadcrumb for hang reports: a handful of plain stores, on unless
// `crash_diag=0`.
bool CrashDiagEnabled();

void PublishMainAction(std::uint32_t kind, std::uintptr_t svc, const char* method);

// Per-call diagnostics. The census/return probes are no-ops unless
// CppDiagEnabled() is true; NoteCrashCall, ReadStringValue and ProbeVarName run
// on their own schedules (crash breadcrumb, owner table, audio filter).
//
// `CppCallArgCount` also returns the service handle from argument 1 so the
// breadcrumb does not have to validate and read the same Lua stack slots a
// second time. `NoteCrashCall` takes that value directly; `include_method`
// controls the comparatively expensive string read/copy.
int CppCallArgCount(void* L, std::uintptr_t* svc);
void NoteCrashCall(void* L, int nargs, std::uintptr_t svc, bool include_method);
void ProbeCppCall(void* L);
// Fills every field, so a caller may pass an uninitialized snapshot.
void CaptureCppArgs(void* L, int nargs, CppCallSnapshot& out);
void ProbeCppReturn(void* L, int nargs, int ret, const CppCallSnapshot& snap);
bool ReadTag(std::uintptr_t tv, std::uint32_t& tt);
// `max` is the number of bytes copied; `out` must have room for max + 1.
bool ReadStringValue(std::uintptr_t tv, char* out, std::size_t max);
void LogCppCallCensus(int top_n);

}  // namespace dbh
