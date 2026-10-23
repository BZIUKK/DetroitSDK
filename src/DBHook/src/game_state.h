#pragma once

#include <cstddef>
#include <cstdint>

// Read-only game state derived from the engine's own CppCall traffic.
//
// CppCall exposes no getters for chapter/scene/choice/QTE state, but it does
// publish the lifecycle methods (SceneStart/End, SubSceneStart/End,
// PauseStart/End, MindPalaceStart/End, Analyze, Reconstruct) and the save-path
// strings the engine writes through SetVariableString:
//
//   Game/Chapters/<chapter>
//   Game/Checkpoints/<chapter>/<checkpoint>
//
// Those strings are the same values the save system puts in
// `fInternalSave`, so caching them gives DBH.Game chapter/checkpoint identity
// without shipping any game-derived GUID constants.
namespace dbh {

// Observe one CppCall at entry, before the engine executes it. `nargs` is the
// Lua argument count from CppCallArgCount(); `frame` is HookCurrentFrame().
// Cheap enough for the hot path: the method string is read, and only the ten
// lifecycle names plus SetVariableString/AddVariableString do any more work.
void GameStateObserve(void* L, int nargs, std::uint64_t frame);

// Newline-separated key=value snapshot for the Lua bridge:
//   chapter, checkpoint, scene_active, scan, paused, subscene, frame,
//   generation, last_event
// Returns bytes written (excluding NUL), or 0 when `cap` is too small.
std::size_t GameStateSnapshot(char* out, std::size_t cap);

// Drain up to `max_events` queued events as tab-separated lines:
//   type \t frame \t arg \t arg2 \n
// Returns bytes written (excluding NUL); 0 when the queue is empty.
std::size_t GameStateDrain(char* out, std::size_t cap, std::size_t max_events);

// Clear cached chapter/checkpoint and pending events. Used by tests; the game
// itself never needs it (the next save-path write replaces the value).
void GameStateReset();

}  // namespace dbh
