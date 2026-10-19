#pragma once

#include "runtime.h"

// Read-only reconnaissance for the pending DBH_BIGFILE_SUBST resource-override
// hook.
//
// The BigFile archive cannot be rewritten (every entry is stored with
// padded_size == 0 and there is no writer), so an override has to happen on the
// load path: the engine streams a resource's bytes out of a chunk file through
// one generic reader. These detours only *observe* that path - they never
// change a byte - so a live run can pin the exact reader that carries a given
// resource (typeID/fileID) before the substitution is written.
//
// Enable with `bigfile_trace = 1` in DBHook.ini, or DBH_BIGFILE_TRACE=1.
namespace dbh {

bool BigfileTraceConfigured();

// Install the trace detours at `rt.base + rva`. Returns true when every detour
// installed; a partial install still returns false but keeps what worked.
bool InstallBigfileTrace(const Runtime& rt);

// One summary line at shutdown (no-op when the trace was never enabled).
void LogBigfileTraceSummary();

}  // namespace dbh
