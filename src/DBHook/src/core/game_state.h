#pragma once

#include <cstddef>
#include <cstdint>

// Read-only game state derived from the engine's own CppCall traffic.
//
// CppCall exposes no getters for chapter/scene/choice/QTE state, but it does
// publish the lifecycle methods (SceneStart/End, SubSceneStart/End,
// PauseStart/End, MindPalaceStart/End, Analyze, Reconstruct) and the strings the
// engine writes through SetVariableString:
//
//   Game/Chapters/<chapter>
//   Game/Checkpoints/<chapter>/<checkpoint>   (save path, lags by a chapter)
//   <scene-label guid> -> "<chapter label>"   (storyboard, live)
//
// The save path is the same value the save system puts in `fInternalSave`. The
// scene label is the one the storyboard publishes for the scene it launches, so
// it names what is running right now instead of what was last saved.
namespace dbh {

// Observe one CppCall at entry, before the engine executes it. `nargs` is the
// Lua argument count from CppCallArgCount(); `frame` is HookCurrentFrame().
// Cheap enough for the hot path: the method string is read, and only the ten
// lifecycle names plus SetVariableString/AddVariableString do any more work.
void GameStateObserve(void* L, int nargs, std::uint64_t frame);

// Newline-separated key=value snapshot for the Lua bridge:
//   chapter, checkpoint, scene, scene_active, scan, paused, subscene, frame,
//   generation, last_event
// `scene` is the live scene label the storyboard last published (e.g.
// "0301C Police Works"); `chapter` is the last save-path chapter and can lag by
// a whole chapter. Returns bytes written (excluding NUL), or 0 when `cap` is
// too small.
std::size_t GameStateSnapshot(char* out, std::size_t cap);

// Record a SetVariableString/AddVariableString the engine issued through
// CppCall. Returns true when `name` is the storyboard's scene-label variable and
// the value changed. The detour calls this through GameStateObserve; it is
// public so the unit tests can drive the same path without a Lua VM.
bool GameStateNoteVariableSet(const char* name, const char* value,
                              std::uint64_t frame);

// Drain up to `max_events` queued events as tab-separated lines:
//   type \t frame \t arg \t arg2 \n
// Returns bytes written (excluding NUL); 0 when the queue is empty.
std::size_t GameStateDrain(char* out, std::size_t cap, std::size_t max_events);

// Clear cached chapter/checkpoint and pending events. Used by tests; the game
// itself never needs it (the next save-path write replaces the value).
void GameStateReset();

}  // namespace dbh
