#pragma once

#include <windows.h>

// DBHook bootstrap: identifies the host build, resolves the version-DB entry
// and (on a known target) installs the hooks, Lua bridge, plugin host and the
// 1 Hz frame watch. Runs on its own thread, never under the loader lock.

namespace dbh {

void Bootstrap(HMODULE self);

// Signals all worker threads to stop and closes the log. Idempotent.
void RequestShutdown();

// Label of the version-DB entry resolved for this session, or "" when the host
// build is unknown. Set once by Bootstrap; safe to read from any thread.
const char* ResolvedTargetLabel();

}  // namespace dbh
