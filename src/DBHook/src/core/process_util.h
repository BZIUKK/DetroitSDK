#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

// Small, defensive process-memory helpers. DBHook reads game state from a
// worker thread, so every read is validated first (no SEH needed under MinGW).

namespace dbh {

// Base address of the host executable (the game) in this process.
std::uintptr_t MainModuleBase();

// Full path of the host executable.
std::wstring MainModulePath();

// True if [addr, addr+len) is committed, readable and not guarded.
bool IsReadable(const void* addr, std::size_t len);

// Uncached "mapped, committed and readable right now". Unlike IsReadable this
// deliberately ignores the positive region cache: an owner object can be freed
// and its block reused by other data, so a cached 'readable' can outlive what it
// was taken for. Used by the S21 owner-liveness probe.
bool FreshReadable(std::uintptr_t addr, std::size_t len);

// Mirrors the two steps the engine performs on an object argument: read the
// pointer at `owner + 8`, then the code pointer at `+8` of that. The final target
// must be module (MEM_IMAGE) memory with execute permission, which is the one
// thing the engine's `call *0x8(%rax)` cannot survive without. A freed or
// recycled block fails; a live-but-unusual owner is also rejected, because
// rejecting a live owner only costs a read while accepting a freed one costs the
// session (docs/history/phase3-journal.md S21).
bool OwnerLooksLiveRaw(std::uintptr_t owner);

bool SafeReadU32(std::uintptr_t addr, std::uint32_t& out);
bool SafeReadPtr(std::uintptr_t addr, std::uintptr_t& out);
// Copy a NUL-terminated string after validating every page it spans. Succeeds
// only if a terminating NUL is found within max_len characters; on failure out
// is cleared and false is returned.
bool SafeReadCString(std::uintptr_t addr, std::string* out, std::size_t max_len);

// One-shot diagnostic: average wall time of a raw VirtualQuery in this process.
// Used to confirm whether memory validation is unusually expensive (address
// space lock contention) rather than merely frequent.
double MeasureReadCostUs(int iterations);

}  // namespace dbh
