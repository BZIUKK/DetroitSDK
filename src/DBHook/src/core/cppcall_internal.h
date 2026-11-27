#pragma once

#include <cstdint>
#include <mutex>

// Internal surface shared by the CppCall diagnostic translation units. The
// signature census (cppcall_diag.cpp) and the variable-owner table
// (cppcall_owner.cpp) record from the same sampled call, so they share one
// mutex and the census probe calls straight into the owner recorder.

namespace dbh {

// Guards the signature/name tables and the variable-owner table. Held only for
// the table edits themselves; the liveness probes run outside it because a
// single VirtualQuery can take hundreds of microseconds.
std::mutex& CppSigMutex();

// Record (service, variable) -> owner from a sampled engine call. The caller
// must hold CppSigMutex().
void RecordVarOwner(std::uintptr_t service, const char* name, std::uintptr_t owner,
                    const char* method);

// Structural liveness probe for a recorded owner (fresh-readable + object
// shape). Runs inside the guard: the object can be torn down mid-read.
bool OwnerLooksLive(std::uintptr_t owner);

}  // namespace dbh
