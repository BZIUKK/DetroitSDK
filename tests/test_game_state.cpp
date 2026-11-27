#include <cstddef>
#include <cstring>

#include "check.h"
#include "game_state.h"
#include "tests.h"

void RunGameStateTests() {
  using namespace dbh;
  char out[1024];

  GameStateReset();
  const std::size_t n = GameStateSnapshot(out, sizeof(out));
  CHECK(n > 0);
  CHECK(std::strstr(out, "chapter=") != nullptr);
  CHECK(std::strstr(out, "checkpoint=") != nullptr);
  CHECK(std::strstr(out, "scene_active=0") != nullptr);
  CHECK(std::strstr(out, "frame=0") != nullptr);
  CHECK_EQ(out[n], '\0');

  // A buffer that cannot hold the snapshot is reported, not truncated.
  CHECK_EQ(GameStateSnapshot(out, 4), std::size_t{0});
  CHECK_EQ(out[0], '\0');
  CHECK_EQ(GameStateSnapshot(nullptr, sizeof(out)), std::size_t{0});
  CHECK_EQ(GameStateSnapshot(out, 0), std::size_t{0});

  // Nothing has been queued since the reset.
  CHECK_EQ(GameStateDrain(out, sizeof(out), 16), std::size_t{0});
  CHECK_EQ(GameStateDrain(out, sizeof(out), 0), std::size_t{0});
  CHECK_EQ(GameStateDrain(out, 0, 16), std::size_t{0});
}
