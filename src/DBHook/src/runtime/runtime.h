#pragma once

#include <cstddef>
#include <cstdint>

#include "dbhsdk/version_db.h"

// The resolved, version-keyed view of the target process: module base plus the
// runtime address of every engine anchor DBHook cares about. Anchors are
// resolved once during bootstrap (RVA verified against an AOB signature, with
// a signature scan fallback) and then shared read-only with the hook layer.

namespace dbh {

struct Runtime {
  std::uintptr_t base = 0;
  std::size_t image_size = 0;
  // Borrowed pointer to the static version-DB entry. The DB stores entries in
  // static storage, so it outlives every Runtime; callers must not pass a
  // temporary or a short-lived local TargetVersion.
  const dbhsdk::TargetVersion* tv = nullptr;

  std::uintptr_t frame_dispatcher = 0;
  std::uintptr_t frame_task_advance = 0;
  std::uintptr_t runtime_context = 0;
  std::uintptr_t luna_vm_manager = 0;
  // Resolved and reported for diagnostics; the hook layer does not read these
  // three directly (the accessor is ambiguous in the version DB, the other two
  // are data globals the current feature set does not need).
  std::uintptr_t gs_vm_service = 0;
  std::uintptr_t gcp_script_event = 0;
  std::uintptr_t gcp_script_event_accessor = 0;
  std::uintptr_t gcp_script_event_registrar = 0;
  std::uintptr_t cpp_call_handler = 0;
  std::uintptr_t send_event = 0;

  // SEQUENCE chunk handler entry (a SEQ_CHK registry handler). At entry the
  // seq_patch detour patches rule bytes in the ring window ahead of the parser
  // cursor (see event/seq_patch.h). Optional: hook skipped when 0.
  std::uintptr_t seq_chunk_handler = 0;
  // The generic ring-stream read primitive FUN_1405A8040(stream, dst, n): the
  // seq_patch detour patches the just-copied dst buffer after the original
  // read, so the parser sees the fix at any read granularity (the
  // deterministic path; see event/seq_patch.h). Optional: hook skipped when 0.
  std::uintptr_t stream_read = 0;

  // Lua 5.1 C API (embedded VM), used by the DBH bridge.
  std::uintptr_t lua_tolstring = 0;
  std::uintptr_t lua_pushcclosure = 0;
  std::uintptr_t lua_load = 0;
  std::uintptr_t lua_pcall = 0;
  // String-returning APIs (DBH.Audio hashes/names/stats) and the native audio
  // post wrapper. Audio is optional: when the anchor is unresolved the hook is
  // skipped and IsAvailable() is false.
  std::uintptr_t lua_pushlstring = 0;
  std::uintptr_t audio_post = 0;

  // UI_MENU_RESOURCE file substitution (event/ui_subst.h). Optional: the
  // ui_subst detour installs only when all four resolve.
  std::uintptr_t ui_file_add = 0;
  std::uintptr_t engine_alloc = 0;
  std::uintptr_t engine_free = 0;
  std::uintptr_t engine_allocator = 0;  // address of the global, not its value

  // UI movie events (event/ui_events.h). Optional: the ui_events detour
  // installs only when both resolve.
  std::uintptr_t ui_handler_call = 0;
  std::uintptr_t ui_movie_bridge_vtable = 0;  // address of the vtable

  // Navmesh route query (lua/lua_nav.cpp). Optional: DBH.Dev.Nav.FindPath is
  // available only when all five resolve.
  std::uintptr_t nav_ai_core_service = 0;  // address of the global, not its value
  std::uintptr_t nav_project = 0;
  std::uintptr_t nav_path_init = 0;
  std::uintptr_t nav_path_solve = 0;
  std::uintptr_t nav_observer_release = 0;

  // Sequence clip events (event/seq_events.h). Optional.
  std::uintptr_t seq_event_feed = 0;
};

// Resolve every anchor for `tv` at `base`. Returns true when the two anchors
// required for the hook framework (frame dispatcher and SendEvent) resolved.
// `hooked_ui_file_add` is that anchor when its detour is already in: the jump
// over its first bytes means the signature no longer matches there.
bool ResolveRuntime(std::uintptr_t base, const dbhsdk::TargetVersion& tv, Runtime& rt,
                    std::uintptr_t hooked_ui_file_add = 0);

// Only the four UI-substitution anchors, without logging: what Bootstrap needs
// to install that detour before the executable is hashed.
void ResolveUiSubstAnchors(std::uintptr_t base, const dbhsdk::TargetVersion& tv, Runtime& rt);

// `runtime_context` is the address of a global that holds a pointer; the
// scheduler is the pointer at `*runtime_context + runtime_scheduler_field_offset`.
// Returns 0 until the scheduler exists.
std::uintptr_t ResolveScheduler(const Runtime& rt);

// Read the live Luna VM `lua_State*` array (manager = *(luna_vm_manager); count
// at manager+count_offset; pointers at manager+array_offset). Fills up to `max`
// non-null states into `out`, newest (highest index) first, and returns how many
// were written. Returns 0 when the VM is not created yet — safe to poll from a
// worker thread (read-only).
std::size_t ReadLuaStates(const Runtime& rt, std::uintptr_t* out, std::size_t max);

// Set once during bootstrap before any detour or worker thread can run; the
// resolved view is read-only afterwards. Do not call SetRuntime concurrently
// with GetRuntime.
const Runtime& GetRuntime();
void SetRuntime(const Runtime& rt);

// Read the frame counter / current task straight from a live scheduler pointer.
std::uint32_t ReadFrameCounter(const Runtime& rt, std::uintptr_t scheduler);
std::uint32_t ReadCurrentTask(const Runtime& rt, std::uintptr_t scheduler);

}  // namespace dbh
