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
  CHECK(std::strstr(out, "scene=") != nullptr);
  CHECK(std::strstr(out, "scene_active=0") != nullptr);
  CHECK(std::strstr(out, "subscene=-1") != nullptr);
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

  // The storyboard's live scene write is cached and emits one `scene` event per
  // change; any other variable name is ignored.
  const char* kSceneVar = "e0ceec34-3cc2-4ae8-b5b2-bd7477dc9fed";
  CHECK(!GameStateNoteVariableSet("00000000-0000-0000-0000-000000000000",
                                  "0301C Police Works", 40));
  CHECK(GameStateNoteVariableSet(kSceneVar, "0301C Police Works", 41));
  CHECK(!GameStateNoteVariableSet(kSceneVar, "0301C Police Works", 42));
  CHECK(GameStateNoteVariableSet(kSceneVar, "0401C The Interrogation", 43));
  CHECK(GameStateSnapshot(out, sizeof(out)) > 0);
  CHECK(std::strstr(out, "scene=0401C The Interrogation") != nullptr);
  const std::size_t queued = GameStateDrain(out, sizeof(out), 16);
  CHECK(queued > 0);
  CHECK(std::strstr(out, "scene\t41\t0301C Police Works") != nullptr);
  CHECK(std::strstr(out, "scene\t43\t0401C The Interrogation") != nullptr);

  // The structured provider copy is the same state, taken as a value.
  FlowSnapshot flow{};
  CHECK(GameStateCopyFlow(&flow));
  CHECK(std::strcmp(flow.scene, "0401C The Interrogation") == 0);
  CHECK(!flow.scene_active);
  CHECK_EQ(flow.subscene, -1);
  CHECK(!GameStateCopyFlow(nullptr));
}
