#pragma once

#include <cstddef>
#include <cstdint>

// Version database: maps the target executable's SHA-256 to a set of named
// anchor points. This is the "signatures keyed on exe hash" contract (plan
// Phase 3): nothing in DBHook may hardcode a static VA as an absolute address.
//
// Each anchor carries both an RVA (exact, recovered from the offline REA/Ghidra
// analysis in docs/script-model.md) and an AOB signature. Resolution prefers
// the RVA and *verifies* it against the signature; when the RVA does not
// validate (or is absent) the scanner searches the module image by signature,
// so entries tolerate minor rebuilds. Data globals (which have no meaningful
// code signature) carry a null AOB and are resolved by RVA only.

namespace dbhsdk {

struct Anchor {
  // RVA relative to the module base (0 = unknown).
  std::uint32_t rva;
  // IDA-style AOB signature ("48 8B ?? ...") or nullptr.
  const char* aob;
  // Bytes from the start of the signature match to the anchor address.
  std::uint32_t aob_offset;

  bool has_rva() const { return rva != 0; }
};

// One named RVA in the target build (Phase 4 recon; docs/script-model.md S3.5).
// These entries cross-reference the *live* Lua surface - the engine C functions
// registered into Lua `_G` (docs/lua-api-surface.md S1) and the
// `GAME_ENGINE_SERVICE` methods reached through Luna's `CppCall` (S4) - back to
// the binary. They drive no hooks and carry no runtime behaviour of their own;
// they exist so the Lua names observed at runtime and the RVAs recovered from
// the shipped exe can be verified against one another.
struct NamedAnchor {
  const char* name;  // Lua-visible name, e.g. "SendEvent" or "GES.RegisterObject"
  Anchor anchor;     // RVA plus an image-unique signature (aob_offset is 0)
};

struct TargetVersion {
  const char* sha256_hex;  // hex SHA-256 of the executable; primary key (case-insensitive)
  const char* label;       // human-readable build label for logs

  // --- Frame loop --------------------------------------------------------
  // Per-frame task dispatcher (FUN_1405c40a0): iterates 144 task slots.
  Anchor frame_dispatcher;
  // The instruction that advances the current-task index (inside the
  // dispatcher); the hook site for per-task events.
  Anchor frame_task_advance;
  // Global object holding the runtime-processing scheduler at +field
  // (DAT_142a171e8): `scheduler = *(*((base+rva) + field))`.
  Anchor runtime_context;
  std::uint32_t runtime_scheduler_field_offset;
  // Current-task index is the scheduler dword at this index; the frame counter
  // is the dword at the second index.
  std::uint32_t scheduler_current_task_index;
  std::uint32_t scheduler_frame_counter;

  // --- Scripting runtime (Luna / Lua 5.1) --------------------------------
  // Luna VM manager (DAT_142a14978). This global holds a *pointer* to the
  // manager object: `mgr = *(base+rva)`. Live state count is a dword at
  // +count_offset, the `lua_State*` array at +array_offset (8 bytes/entry).
  Anchor luna_vm_manager;
  std::uint32_t luna_vm_state_count_offset;
  std::uint32_t luna_vm_state_array_offset;
  // GS_VM_SERVICE object (DAT_142a14110).
  Anchor gs_vm_service;
  // GCP_SCRIPT_EVENT carrier (DAT_142a14358) and its registrar/accessor.
  Anchor gcp_script_event;
  Anchor gcp_script_event_registrar;
  Anchor gcp_script_event_accessor;
  // Luna `CppCall` handler (a branch target reached via lua_pushcfunction).
  Anchor cpp_call_handler;
  // Luna `SendEvent` handler: the native script-event send primitive.
  Anchor send_event;

  // --- Lua 5.1 C API (the game's embedded VM) ----------------------------
  // Used by the DBH bridge to bootstrap a Lua namespace and load mods. The Lua
  // C functions share near-identical prologues, so their signatures extend well
  // past the frame setup to stay unique.
  Anchor lua_tolstring;     // const char* lua_tolstring(L, idx, size_t* len)
  Anchor lua_pushcclosure;  // void lua_pushcclosure(L, fn, n)
  Anchor lua_load;          // int lua_load(L, reader, data, chunkname)
  Anchor lua_pcall;         // int lua_pcall(L, nargs, nresults, errfunc)
  // void lua_pushlstring(L, const char* s, size_t len). Used by DBH.Audio to
  // return hashes/names/stats without a createtable/setfield surface.
  Anchor lua_pushlstring;

  // --- Native audio -------------------------------------------------------
  // FUN_1406aeca0, the engine object's post wrapper (engine vtable +0xA8). Its
  // second argument (EDX) is the 32-bit ComSoundEvent FNV-1 hash; returning 0
  // before the original runs is the verified drop path. Resolved optionally:
  // when absent, DBH.Audio.IsAvailable() is false and the script filter still
  // works. See docs/audio-hooks.md and docs/dbh-namespace.md.
  Anchor audio_post;

  // --- SEQUENCE chunk stream (seq_patch) ----------------------------------
  // FUN_14071ba10, a SEQ_CHK chunk dispatcher handler (type 0x10C0 registry,
  // chunk idx 0xd). Signature: stream object (RCX) with u32 total size@+0x00,
  // ring base@+0x18, ring capacity@+0x24, read cursor@+0x28, producer
  // peer@+0x30 (fill level at peer+0x28). At handler entry DBHook patches the
  // rule bytes in the ring window already ahead of the cursor. Optional
  // anchor: when absent the seq_patch detour just doesn't install; see
  // docs/sequence-patch.md.
  Anchor seq_chunk_handler;

  // --- Ring-stream read primitive (seq_patch read path) -------------------
  // FUN_1405A8040(stream, dst, n): the generic consumer of the SEQUENCE
  // (and every other ring-buffered) stream. stream: u32 size@+0x00, ring base
  // ptr@+0x18, ring capacity@+0x24, cursor@+0x28, producer peer@+0x30 (whose
  // +0x28 is the fill level). DBHook patches the just-copied dst buffer after
  // the original read, so every read granularity sees the fix; see
  // docs/sequence-patch.md.
  Anchor stream_read;

  // --- UI_MENU_RESOURCE file substitution (ui_subst) ----------------------
  // The MENU_RES readers (one per version, registered with the type-18002
  // resource) hand every file of the container - the Scaleform movie first,
  // then its compressed images inflated - to ui_file_add(resource, name,
  // size, data). It wraps the buffer in a named in-memory file that the UI
  // service's own Scaleform FileOpener serves when CreateMovie asks for that
  // name, and takes ownership: the file object frees `data` through
  // engine_free. A replacement buffer therefore has to come from
  // engine_alloc(*engine_allocator, size, nullptr), the call the readers use.
  // All four are optional; ui_subst installs only when all resolve. Located on
  // both builds. See docs/hooks.md S7.3.
  Anchor ui_file_add;       // void ui_file_add(resource, const String* name, u32 size, u8* data)
  Anchor engine_alloc;      // void* engine_alloc(allocator, u32 size, const void* tag)
  Anchor engine_free;       // void engine_free(void* p) on the same allocator
  Anchor engine_allocator;  // data global holding the allocator object

  // --- UI movie events (ui_events) ------------------------------------------
  // Every QD_UI_DATA movie calls ExternalInterface "QDF_RegisterForScript" on
  // construction, and the engine answers by building one movie bridge per
  // movie, whatever later owns it (a Lua UI controller or a native service).
  // The bridge is a Scaleform FunctionHandler: it stores numbered callback
  // records and sets QDF_SendEventImpl (record 0), QDF_PlayImpl (1), ... as
  // AS3 Function members of the movie, so `QDF_SendEvent(name, data)` lands
  // in the bridge's FunctionHandler::Call(const Params&) with the record as
  // pUserData. ui_handler_call is that Call, shared with a second bridge
  // class whose own records start at 0 with QDF_PlayImpl;
  // ui_movie_bridge_vtable tells the two apart. Both are
  // optional; ui_events installs only when both resolve. Located on both
  // builds. See docs/hooks.md S7.4.
  Anchor ui_handler_call;         // void Call(FunctionHandler* self, const Params* params)
  Anchor ui_movie_bridge_vtable;  // data: the movie bridge's vtable (Call at +8)

  // --- Navmesh route query (nav_query) --------------------------------------
  // The engine's own path query, run on a mod's request: project the start
  // onto the navmesh, solve a path between two points into a path object, copy
  // the points out, release the navmesh registrations. Nothing is kept between
  // calls. All five are optional; DBH.Nav.FindPath is available only when every
  // one resolves. Demo-only for now. See docs/hooks.md S7.5.
  Anchor nav_ai_core_service;  // data: cached AI_CORE_SERVICE singleton pointer
  Anchor nav_project;          // bool project(void* instances, const vec4* pos, void* result, int)
  Anchor nav_path_init;        // void* init(void* path_part)  (path + 0x850)
  Anchor nav_path_solve;       // uint32_t* solve(void* ctx, uint32_t* status, void* path, int profile, int region)
  Anchor nav_observer_release; // void release(void* observer)

  // --- Sequence clip events (seq_events) ------------------------------------
  // StartMovie and StopMovie report every clip of a cinematic sequence to one
  // function, the sequence event feed (feed, &movie->clip_handle, event name),
  // which formats it for the Twitch integration and returns at once while that
  // is off. Optional; located on both builds. See docs/hooks.md S7.6.
  Anchor seq_event_feed;  // void feed(void* twitch, uint32_t** handle, const char* event)

  // --- Phase 4 recon: named anchors for the live Lua surface --------------
  // The 83 named anchors (40 engine Lua C functions + 43
  // GAME_ENGINE_SERVICE CppCall targets) are *not* fields of this struct:
  // nothing in DBHook reads them, so they are compiled into tools/verify_anchors
  // alone (tools/recon_named_anchors.cpp) rather than shipping their ~10 KB of
  // signature rodata inside DBHook.dll. Reach them through ReconNamedAnchors().
};

// The Phase-4 recon named-anchor table. Defined in tools/recon_named_anchors.cpp,
// which is linked only into verify_anchors; DBHook never references it.
const NamedAnchor* ReconNamedAnchors(std::size_t& count);

// Returns the entry whose sha256_hex matches (case-insensitive), or nullptr.
const TargetVersion* FindTargetVersion(const char* sha256_hex);

// Returns the entry the mapped image at `module_base` matches: the only one
// whose every signature-bearing anchor validates at its RVA. nullptr when none
// or several do. Touches a few pages instead of hashing the file, so it can run
// before FindTargetVersion; the SHA-256 remains the version key.
const TargetVersion* FindTargetVersionByAnchors(std::uintptr_t module_base,
                                                std::size_t module_size);

// Convenience: the entry for dbhsdk::kTargetExeSha256.
const TargetVersion* KnownTargetVersion();

// Resolve `a` to a runtime address.
//   1. if a.rva != 0: candidate = module_base + a.rva; when a.aob is set the
//      signature must match at candidate - aob_offset for the RVA to be used;
//   2. otherwise (or on verify failure), scan the module image for a.aob and
//      return the sole match + aob_offset; if the signature is not unique the
//      result is ambiguous and 0 is returned (hooking the wrong site is worse
//      than not hooking at all).
// Returns 0 when nothing resolves. `used_signature` (optional) is set to true
// when the returned address came from a signature scan rather than the RVA.
std::uintptr_t ResolveAnchor(std::uintptr_t module_base, std::size_t module_size,
                             const Anchor& a, bool* used_signature = nullptr);

}  // namespace dbhsdk
