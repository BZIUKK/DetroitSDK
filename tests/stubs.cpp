#include <cstddef>
#include <cstdint>
#include <cstring>

#include "audio.h"
#include "hooks.h"
#include "lua_bridge.h"
#include "runtime.h"

// The tests compile the real CppCall diagnostic translation units (they provide
// ReadStringValue, which game_state.cpp calls) but never install hooks. These
// accessors only feed diagnostics, the provider host surface and owner-TTL
// bookkeeping, so fixed inert values are enough for every path the tests
// exercise.
namespace dbh {

std::uint32_t HookCurrentFrame() { return 0; }

std::uint64_t HookFrameCount() { return 0; }

const Runtime& GetRuntime() {
  static const Runtime rt{};
  return rt;
}

bool AudioAvailable() { return false; }

std::size_t AudioRecentPosts(AudioPostView*, std::size_t) { return 0; }

bool LuaBridgeReady() { return false; }

}  // namespace dbh
