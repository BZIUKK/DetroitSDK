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

bool SafeReadU32(std::uintptr_t addr, std::uint32_t& out);
bool SafeReadPtr(std::uintptr_t addr, std::uintptr_t& out);

// One-shot diagnostic: average wall time of a raw VirtualQuery in this process.
// Used to confirm whether memory validation is unusually expensive (address
// space lock contention) rather than merely frequent.
double MeasureReadCostUs(int iterations);

}  // namespace dbh
