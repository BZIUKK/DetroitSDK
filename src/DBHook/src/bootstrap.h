#pragma once

#include <windows.h>

// DBHook bootstrap: identifies the host build, resolves the version-DB entry
// and (on a known target) installs the hooks, Lua bridge, plugin host and the
// 1 Hz frame watch. Runs on its own thread, never under the loader lock.

namespace dbh {

void Bootstrap(HMODULE self);

// Signals all worker threads to stop and closes the log. Idempotent.
void RequestShutdown();

}  // namespace dbh
