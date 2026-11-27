#include <cstdint>

#include "hooks.h"

// The tests compile the real CppCall diagnostic translation units (they provide
// ReadStringValue, which game_state.cpp calls) but never install hooks. These
// two accessors only feed diagnostics and owner-TTL bookkeeping, so a fixed
// zero frame is enough for every path the tests exercise.
namespace dbh {

std::uint32_t HookCurrentFrame() { return 0; }

std::uint64_t HookFrameCount() { return 0; }

}  // namespace dbh
