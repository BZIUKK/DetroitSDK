# Changelog - DetroitSDK

Version history, newest first. Current state and open work live in
[`docs/status.md`](docs/status.md).

## Releases

- **0.14.16** \- **DBH namespace trim and typed named-global helpers.** The
  public `DBH` surface is narrowed to a curated safety/lifecycle layer. Broad
  planned facades (`DBH.GameManager`, `DBH.Class(name)`, `DBH.Settings`,
  `DBH.Game.Choices`, `DBH.Game.QTE`, chapter loading) are removed from the
  planned API and docs. Observed-owner diagnostics (`Handle`, `OwnerFor`,
  `OwnerOf`, `GetVariable`, `SetVariable`, `HasVariable`, owner tables) move
  under `DBH.Dev` with top-level compatibility aliases; nav moves to
  `DBH.Dev.Nav` with a `DBH.Nav` alias; experimental freecam moves to
  `DBH.Dev.Camera` and is removed from `DBH.Game.Camera`. New read-only
  accessors `DBH.GetFrame()`, `DBH.IsBooting()` and `DBH.GetCurrentMod()`
  replace mod access to private underscore fields. Named owner-less globals
  get explicit typed getters/setters under `DBH.Game`
  (`GetGlobalInt/Bool/Float/String`, `SetGlobalInt/Bool/Float/String` plus
  value-dispatched `SetGlobal`); the old generic read fallback is gone and
  `DBH.GlobalVariable`/`DBH.SetGlobalVariable` remain aliases. Relationship
  helpers leave core `DBH.Game.Vars` for the optional
  `mods/relations.lua.off` helper. `DBH.Game.Flow`/`OnEvent` are canonical,
  with legacy aliases kept. `DBH.version` now calls the native version binding
  and exposes the version string as documented instead of the function itself.
  Docs, active mods and stale source comments are updated; the Lua syntax check
  now also runs a small `boot.lua` API harness.

- **0.14.15** — **Event/guard audit hardening and unwind metadata for the
  assembly hook thunks.** The three `thunks.S` hooks now carry unwind metadata
  so stack walkers can unwind through them. `ui_subst` uses one shared startup
  wait window instead of restarting the timeout for every later file, and
  validates engine names and replacement ranges before reading, copying or
  formatting them. Guard bodies in the event modules contain only plain data
  reads, with locking and logging kept outside recovery; the event bus guards
  each subscriber, reports a fault to the caller, and skips later subscribers.
  Event bus, UI events, sequence events and UI substitution drain in-flight
  callbacks and reject new ones before plugin shutdown runs. `seq_patch` clamps
  the ring-ahead window to the ring capacity and keeps its registry and
  published table consistent on allocation failure; the remaining detours now
  check for a missing trampoline before forwarding.

- **0.14.14** — **UI file substitution, UI movie events and sequence clip
  events on retail.** The seven anchors these features need were in the demo
  entry only, so `DBH_UI_SUBST`, `DBH_CAP_UI_EVENTS` and
  `DBH_CAP_SEQUENCE_EVENTS` were unavailable on retail. Oriol Gómez Sentís
  located them in the retail executable: the demo's signatures are unique there
  for `ui_file_add`, `engine_alloc`, `ui_handler_call` and `seq_event_feed`;
  `engine_free` differs only in the displacement of its allocator load; and the
  two data anchors are `engine_allocator` and `ui_movie_bridge_vtable`. The
  navmesh route query is still demo-only. See [`docs/hooks.md`](docs/hooks.md)
  S7.3, S7.4 and S7.6.

- **0.14.13** — **UI file substitution: no lost boot movies on a slow start.**
  0.14.12 holds a movie offered between the `ui_subst` detour and plugin
  loading, but the detour itself only went in after the executable had been
  hashed. Hashing reads the whole file; when that took seconds, the engine had
  already loaded its boot movies and no plugin saw them. Bootstrap now
  recognises the build in memory first (`FindTargetVersionByAnchors`: every
  signature of exactly one version entry matches at its RVA) and installs only
  the `ui_subst` detour on that. The SHA-256 stays the version key: every other
  anchor and hook still waits for it, and the early detour is switched off if it
  does not confirm the same entry. Held files are released on every way out of
  bootstrap. The startup hold now defaults to 30 s (`ui_subst_wait_ms`, clamped
  to 1-120 s) so a cold-cache hash cannot outlast it; an early install failure
  is retried by the normal hook pass. `tests/test_version_db.cpp` covers the
  matcher. See [`docs/hooks.md`](docs/hooks.md) S7.3.

- **0.14.12** — **UI file substitution: no lost boot movies.** The engine
  loads some movies once at startup (subtitles, tutorial, gauges, action
  prompts) on its own loader thread while DBHook is still starting. Hooks
  install before plugins load, so a movie offered in that gap passed through
  with no filter registered, and the plugin never saw it for the rest of the
  session; it was a race lost in some launches and won by milliseconds in
  others. The `ui_subst` detour now installs first, and until the host has
  loaded its plugins it holds an offered file (at most
  `kUiSubstStartupWaitMs`, 5 s) before offering it to the filters. The host
  releases it after plugin loading, and on shutdown before the detours are
  removed. The first hold is logged once. `tests/test_ui_subst.cpp` covers
  the gate. See [`docs/hooks.md`](docs/hooks.md) S7.3.

- **0.14.11** — **Sequence clip events (`DBH_CAP_SEQUENCE_EVENTS`, demo).**
  StartMovie and StopMovie report every clip of a cinematic sequence to the
  sequence event feed (`FUN_140715de0` on the demo), the Twitch line formatter
  that runs on every clip start and stop whether Twitch is on or not. A new
  optional detour at its entry offers plugins each start and stop
  (`DBH_Api.sequence_event_subscribe/unsubscribe`, `DBH_SequenceEvent`) with
  the sequence and clip names, read from the clip resource with plain loads.
  It never calls the engine: a resource that is not resident is delivered
  without names. It observes only: the original call always runs unchanged.
  `DBH_CAP_SEQUENCE_EVENTS` reports availability; hook bit 2048; kill switch
  `seq_events=0`. One optional anchor is in the demo entry; retail is not
  located yet. `DBH_PLUGIN_ABI_VERSION` stays `1` (append-only table); SDK
  surface 0.8.0. `tests/test_seq_events.cpp` covers recognition, each link of
  the name chain, truncation and faults. See [`docs/hooks.md`](docs/hooks.md)
  S7.6.

- **0.14.10** — **UI movie events (`DBH_CAP_UI_EVENTS`, demo).** Movies tell
  the engine about user actions with `QDF_SendEvent(name, data)`, but Lua only
  sees those of movies a Lua UI controller owns. Natively owned movies
  (subtitles, action prompts and others) are mapped on the demo: every
  `QD_UI_DATA` movie gets an engine movie bridge whose
  `FunctionHandler::Call` (`FUN_140bc8530`) receives `QDF_SendEventImpl` as
  callback record 0. A new optional detour there offers matching events to
  plugins (`DBH_Api.ui_event_subscribe/unsubscribe` by name prefix,
  `DBH_UiEvent`) and lets them read the event's data members during the
  callback (`ui_event_get_string`, `ui_event_get_number`) through Scaleform's
  own `GetMember`. It observes only: the original call always runs unchanged.
  `DBH_CAP_UI_EVENTS` reports availability; hook bit 1024; kill switch
  `ui_events=0`. Two optional anchors are in the demo entry; retail is not
  located yet. `DBH_PLUGIN_ABI_VERSION` stays `1` (append-only table); SDK
  surface 0.7.0. `tests/test_ui_events.cpp` covers recognition (each rule on
  its own), prefixes, member reads, release and faults. See
  [`docs/hooks.md`](docs/hooks.md) S7.4.

- **0.14.10** — **Navmesh route query (`DBH.Nav`, demo).** A mod can ask for
  the engine's own navmesh route between two points without moving anyone:
  `DBH.Nav.FindPath(sx, sy, sz, ex, ey, ez [, profile])` returns the status,
  length, solve time and up to 128 points. It repeats the engine's synchronous
  query (`FUN_140764530`): read the `AI_CORE_SERVICE` singleton, initialise path
  objects (`FUN_140c03850`), project the start (`FUN_140bfe000`), solve
  (`FUN_140bfa340`, region any, cost profile 0-4, default 2), copy the points,
  release every navmesh observer (`FUN_1401adfe0`). It is an engine call, not
  a detour: Lua thread only, never re-entered, under the foreign-fault guard,
  and latched off for the session after any fault. Kill switch
  `nav_query=0`; five optional anchors are in the demo entry, retail is not
  located yet. `tests/test_nav_query.cpp` covers arguments, points, releases,
  early exits and the fault latch. See [`docs/hooks.md`](docs/hooks.md) S7.5.

- **0.14.9** — **UI file substitution (`DBH_UI_SUBST`, demo).** The runtime
  load path for `UI_MENU_RESOURCE` is mapped: every `MENU_RES` reader hands
  each container file (the Scaleform movie, then inflated images) to
  `FUN_140bbfff0`, which wraps it as a named in-memory file that the UI
  service's own Scaleform `FileOpener` serves to `CreateMovie`. A new optional
  detour there offers each file to plugin filters
  (`DBH_Api.ui_file_filter_add/remove`, `DBH_UiFile`,
  `DBH_UiFileReplacement`). A replacement is copied into the engine allocator
  and the original freed, so ownership is unchanged. Nothing on disk is read or
  written. `DBH_CAP_UI_FILES` reports availability; hook bit 512; kill switch
  `ui_subst=0`. Four optional anchors are in the demo entry; retail has not been
  located yet, so the capability is absent there and `verify_anchors` reports
  them as not located instead of failing. `DBH_PLUGIN_ABI_VERSION` stays `1`
  (append-only table); SDK surface 0.6.0. `tests/test_ui_subst.cpp` covers the
  filter table, ordering, validation, allocation hand-over and a faulting
  filter. See [`docs/hooks.md`](docs/hooks.md) S7.3.

- **0.14.8** — **Lua mod to native plugin messages.** Mods cannot load native
  modules, so a mod that needs native work (speech output, for example) had no
  way to reach a plugin. `DBH.Plugins.Send(channel, text)` publishes the new
  `DBH_EVENT_MOD_MESSAGE` (6) with a `DBH_ModMessage` carrying the sending mod's
  name, a 1..63-byte channel and up to 64 KiB of text (embedded NULs allowed).
  Delivery is synchronous on the game thread under the crash guard, with owned
  NUL-terminated copies; `Send` returns `false` plus a reason when nothing was
  delivered (no subscriber, bad channel, text too long, plugin fault).
  `DBH_PLUGIN_ABI_VERSION` stays `1`; `DBH_EVENT_TYPE_COUNT` becomes 7 and the
  SDK surface version moves to 0.5.0. Validation and delivery live in
  `src/DBHook/src/plugin/mod_message.cpp` so `tests/test_mod_message.cpp` covers them
  without a VM, including bounds, termination and a faulting subscriber.

- **0.14.7** — **native provider slice (ABI schema 1).** `DBH_Api` gains an
  append-only provider surface while `DBH_PLUGIN_ABI_VERSION` stays `1`: a
  provider schema version, capability bits, and functions for Flow, controller
  type, language info, recent audio posts, and asynchronous variable reads.
  `DBHook_GetApi` now returns the same table to in-process consumers; existing
  plugins keep loading and are gated by `struct_size`. Flow and audio are
  structured copies of state the hooks already observe. `iControllerType` is
  cached from `SetVariableInt`/`AddVariableInt` with a global-variable fallback.
  Game.Vars reads are queued and serviced by `DBH._tick` on the game thread
  (`provnext`/`provreply`), so a worker thread never calls `CppCall`. Language
  is polled from the live `QDR.GameManager` getters every 60 frames
  (`provlang`) and validated to `0..25`; the demo confirmed `1` = English and
  `12` = Polish, with GUI and subtitles tied to one text-language setting. The
  old settings-offset probe was removed because its bytes did not validate. The
  sample plugin prints a provider snapshot and exercises the async queue with
  Connor's deviance score; unit tests cover the request queue, result parsing,
  structured Flow copy, and language validation/generation.

- **0.14.6** — **Steam demo build support.** The version database now carries a
  second `TargetVersion` for the Steam demo executable
  (`99383373...7198FCF`), with demo-specific signature tails for the two
  script-event functions and `lua_pushlstring`, and data globals shifted by
  `-0x1000`. `verify_anchors` now hashes the executable and selects the matching
  entry instead of always using the retail one; it reports
  `SIG-MISSING`/`SIG-AMBIGUOUS`/`SIG-MOVED` instead of the misleading
  `SIG-NOT-UNIQUE`, and skips the 83 retail-only recon anchors for non-default
  entries. The plugin API's `target_label` now reports the build actually
  resolved at runtime rather than always the retail label. Tests cover the demo
  lookup by hash. A live smoke test on the Steam demo selected the demo entry,
  resolved all 18 named field anchors, loaded 9 hooks and two Lua mods, reached
  the `MENU DEMO` and `0101 Hostage` scenes, logged 213 distinct `CppCall`
  signatures / 77 named methods, and produced no guard recoveries.

- **0.14.5** — **event and rule-lifecycle hardening.** The event bus now
  publishes immutable subscriber snapshots through `std::shared_ptr` with atomic
  load/store, so a publish no longer takes the registry mutex, copies the
  subscriber table, or retries on concurrent registration; `Event*` is
  documented as callback-lifetime only. The `lua_load` substitution table stores
  replacement bytes in a shared buffer and hands a reference to the detour,
  retries a failed lazy load on the next matching chunk, opens paths as UTF-8,
  and rejects overlong owners; chunk-name decoding is one `size_t`-aware helper
  shared by the trace and substitution probe. `seq_patch` snapshots are now
  reference-counted instead of leaked, `PublishLocked` clamps the rule count,
  handler scratch allocation is non-throwing, and rewrite logging moved outside
  the guarded region. Both rule modules use 128-byte exact-match owner fields
  (`<console>` for console calls) and document per-byte offset verification.
  Tests now cover publish-time subscription, owner limits, and Lua chunk-name
  parsing; `dbh_tests` reports 245 checks.

- **0.14.4** — **runtime lifecycle, core safety, and documentation truth.** This
  release bundles the runtime work that landed after `v0.14.3` with the current
  core and docs pass. The runtime now resolves every `TargetVersion` anchor once
  and logs its provenance from `runtime.cpp` instead of duplicating the table in
  bootstrap. `RequestShutdown` publishes `g_shutdown` before taking the lifecycle
  lock, bootstrap honors its checkpoints including the last one, and a reentrant
  plugin-init shutdown returns to the bootstrap thread while cross-thread callers
  run the idempotent teardown. `ReadLuaStates` returns the newest states first,
  frame/task reads share one scheduler-dword helper, `EventsInit` is explicit, and
  a failed plugin-host init warns and continues without plugins.

  Core safety: owner liveness now requires `MEM_IMAGE` plus executable
  protection, and readable probes reject execute-only pages. The async logger
  enqueues a WARN/ERROR before setting the flush flag, closing the window where
  the writer could flush before the record existed; a failed writer-thread start
  no longer leaves its events open. `game_state` initializes `subscene` to `-1`
  and documents the BigFile scene GUID (`GM strSceneName`) without changing it.
  Service-0 owner bindings are rejected consistently. Hook installation records
  entries before enabling, registers CFG first, disables all hooks during
  shutdown, and rolls back a partially toggled shared bit. Config parsing
  preserves inline `#`, trims an over-cap file at the last newline, and rejects
  trailing junk in integers. The CppCall census allocates its tables lazily,
  return harvesting is Debug-only, and string/GUID helpers validate lengths and
  zero snapshots. Frame-watch records a wedged stop, and DllMain reports a failed
  bootstrap thread.

  Documentation: corrected the CppCall detour description, Debug-only return
  census, `luaLoads` semantics, default game-state logging, guard/plugin scope,
  read-validation wording, event-bus mutex terminology, `DBHook.ini` location,
  `FilterPostComSoundEvent` provenance, and the `music_events.h` line reference.
  Added `tests/test_process_util.cpp`; `dbh_tests` now reports 199 checks.

- **0.14.3** — **plugin fault guard and documentation truth pass.** The crash
  guard now treats registered code ranges as its own: `GuardAddCodeRange` /
  `GuardCoversAddress` (`src/DBHook/src/guard/guard.cpp`) cover loaded plugin
  images, and `plugin_host.cpp` registers each module before `DBH_PluginInit`,
  so a fault in a plugin event/hook callback is recovered instead of escaping as
  a foreign fault. A plugin's own threads and its init/shutdown remain outside a
  guarded frame. `tests/test_guard.cpp` now exercises the real recovery path
  (VEH, unwind and fault counter) as well as range registration, and the opt-in
  `DBHPluginFaultTest.dll` (`-DDBH_BUILD_FAULT_TEST_PLUGIN=ON`) faults inside a
  frame callback for a live proof; it recovered on the Steam build and the game
  continued. Documentation corrections: status release/community/scan
  items, wall-clock loader and real `boot.lua` provenance, the `0xBF` mask claim,
  the freecam API-vs-mod distinction, LICENSE/16-rule/M6 drift, `lua_load`
  detour wording, the trace-default comment, CHANGELOG order, and non-ASCII
  section refs in `version_db.h`.

- **0.14.2** — **hardening pass over the hot paths and the mods folder.** The
  `lua_load` detour no longer interprets the reader's `data` unless a
  substitution rule is active, and that probe now runs under the crash guard (it
  was outside it; `trace_scripts` is also read once instead of per load). The
  plugin host's reject path collects subscriptions under its lock and
  unsubscribes after releasing it, removing a lock-order inversion with
  `ApiUnsubscribe`. `DBH.Game` parses the state snapshot once per frame instead
  of once per accessor, `DBH.Game._drain` returns a shared empty table when
  nothing is queued, and the snapshot/drain pushes no longer copy through a
  `std::string`. `GameStateObserve` checks the scene-variable name's TString
  length before copying, `skip_chapters` contains faults in `node.Run` and
  forwards its return values, and `freecam` caches its key-twin lookups and
  restores the director/dev fields it overwrote. Its `ReadF32s` capture is back
  in a table: the API returns multiple values, so the earlier "no per-frame
  table" edit made the F5 toggle fail with `state unreadable`.
  Development probes moved to `mods/archive/`.

- **0.14.1** — **live scene, `DBH.Game.Flow`, and the checkpoint-restore fix.**
  `DBH.Game.GetSceneName()` now returns the live scene label the storyboard
  publishes (its `SetVariableString`, cached by the CppCall detour) instead of the
  chapter of the last save path, which could lag by a whole chapter;
  `GetChapterId()` prefers that label and falls back to the save path, and
  `GetCheckpoint()` still reports the last save. The flow accessors are grouped
  under `DBH.Game.Flow` (shortcut `DBH.Flow`) with the `DBH.Game.*` names kept as
  aliases, and `OnEvent` gained a `scene` event carrying the label. This also
  fixes the mid-chapter checkpoint restore `ContentRestored` could break: its
  settle window was keyed only on the scene string, so a checkpoint loaded from
  the pause menu (same label) skipped the window and wrote into the variable
  container while the engine was rebuilding it. The mod now re-arms the window on
  every transition event, gates writes on pause/scene state, and retries a write
  at most once per window.

- **0.14.0** — **maintainability: real Lua sources, split translation units, and CI.** The embedded `DBH` namespace and mod sandbox now live in `src/DBHook/lua/boot.lua` and `mod_env.lua` and are embedded at build time by `tools/embed_lua.cmake`, so they can be syntax-checked, highlighted and diffed like any other source. The 52 native bindings are generated from one X-macro list (`src/DBHook/src/lua/lua_api.inc`) and the boot chunk looks them up by name, removing the hand-maintained index mapping. `lua_bridge.cpp` is split into `lua_stack.cpp`, `lua_mem.cpp` and `lua_files.cpp`; `cppcall_diag.cpp` is split into `cppcall_diag.cpp` and `cppcall_owner.cpp`. A new `dbh_tests` target covers config parsing, the event bus, SEQUENCE rules, game-state snapshots and version-DB lookup, and CI builds with UCRT64, runs the tests, `luac -p`, the embedded-chunk/API cross-check and the docs drift check.

- **0.13.2** — **resilience and allocation cleanup.** The Lua bridge now keeps ticking from the CppCall cadence when the frame-dispatcher hook is disabled (or stalls) instead of freezing every mod callback, and checks a shutdown flag so an in-flight detour cannot enter Lua after teardown. Shutdown now removes hooks first and stops event delivery before the plugin host and Lua bridge are torn down. `FramePerf`'s owner/poll timings are atomic, and slow-frame warnings are throttled to one per 5 s so a stutter no longer forces a log flush per frame. The per-frame dispatch loop snapshots subscriber keys into reusable tables instead of allocating a table per entry, `DBH.File.Write` is capped at 16 MB, the mods directory is resolved once, and `DBHook_TargetLabel` reports the version entry actually resolved.

- **0.13.1** — **tick-cache crash fix.** The cached frame-dispatch chunk is now read from the correct Lua stack slot (`top - 16`), so `DBH._tick` no longer receives a stale function pointer and crashes in the engine's closure setup. This release also bundles the 0.13.0 review fixes: the guard compile flags now apply to the real `guard.cpp`, CppCall diagnostics and GameState parsing are corrected, the asm thunks preserve SSE registers, Lua memory writes are page-safe, plugin subscriptions are tracked accurately, and the mod loader validates paths and quarantine state more carefully.

- **0.13.0** — **mod-owned SEQUENCE fixes + folder mods + `DBH.Scripts`.** The
  Police Works THANKS rule is no longer compiled into `DBHook.dll`: the general
  `DBH.Sequence.Subst(from, to)` / `DBH.Sequence.Patch(size, offset, from, to)`
  API registers pattern or size-anchored offset rules, verifies the old bytes
  before writing, and releases them when the owning mod unloads
  (`SequenceReleaseOwner` in `ClearModCallbacks`). `Stats()` exposes
  `{rules, applied}`. The SEQUENCE detours are now installed whenever
  `seq_patch` is not `0`, even with zero rules, so a mod can register rules after
  hooks install; with no rules the read path is a ~6 ns trampoline (one offset
  rule ~16 ns, offline bench). `DBH.Scripts.Replace(match, path)` adds mod-owned
  `lua_load` replacement rules (path relative to `mods\`, lazily loaded, freed on
  unload); `script_subst` still works and the shared table grew to 16 slots. Mods
  may now live in folders: `mods\<Name>\*.lua` is one mod named `Name`, all files
  run in lexical order (up to three levels), hot reload uses the folder aggregate
  mtime+size, and `mods\<Name>.off` disables it. `DBH.File`/`DBH.Config` accept
  nested paths under `mods\`; enumeration is sorted so load order is
  deterministic. Docs: `docs/sequence-patch.md`.
- **0.12.6 (workshop)** - **namespace primitives that mods were writing by
  hand.** `DBH.Perf.GetTimeMs()` (monotonic, frame-rate independent),
  `DBH.LogRate(key, ms, fmt, ...)`, `DBH.Mem.Valid/At/ReadU64At/ReadF32At/
  ScanQword/WriteMat4`, `DBH.File.Exists/Delete`, and
  `DBH.Input.NumLock/Twin/Held`. `ScanQword` is the bounded counterpart to
  `FindVtable` (the caller states the range, capped at 64 MB, holes skipped).
  The boot chunk now pushes 46 closures. `mods/freecam.lua` was rewritten onto
  all of it (no per-frame table allocation, time-based calibration and logging,
  twin handling via `Input.Twin`). Undocumented script features now recorded:
  `DBH.Input.NumLock/Twin/Held`, `DBH.Mem.ScanQword`; `freecam.cfg` stays for
  bind customization.

- **0.12.5** — **`mods/freecam.lua` cleaned up** (default `calibrate = false`, no per-frame table allocation), `DBH.Perf` added `GetFrameTimeMs()/GetFps()`, `mods/ps_buttons.lua` removed its `ps_buttons.cfg` — settings are now hardcoded (target=0 PS4, poll interval 250ms, wall-clock). `DBH.Config` primitives (`Load`/`Save`/`Template`) now available for mods that keep a cfg (`freecam.cfg`); `DBH.OnUnload` dispatches teardown before reload/removal drops the chunk.
- **0.12.4** — **camera readiness is identity-validated.** The 0.12.3 gate
  accepted any non-nil `GetCameraDirector(1)` result. A live probe at a chapter
  load showed the engine returning a non-nil wrapper for the `GM Display`
  viewport (`view name='GM Display', type=4003, id=-5`; director identity
  `nil/nil/nil`), so `IsReady()` returned true and `ViewportGetCamFOV` faulted at
  `exe+0x857de5` (read `0x19c`). `cam_state()` now validates the gameplay pair
  (`view` type 4003 / id -1, `dir` type 4204 / non-empty name) and caches the
  result per frame; `IsReady()` and every viewport method require it. A
  transition line logs the raw identities on change. The three 24.10 dumps
  confirm the separate `ViewportMakeFreeCam` fault at `exe+0x84130d` (read
  `0x1f0`), which is why the viewport methods stay behind the gate.
  A follow-up live experiment supplied `GetCameraBehavior()` as the second
  argument to `ViewportMakeFreeCam` (15 calls): every call was fault-free but
  behavior, FOV and the rendered camera were unchanged. The path is parked as
  photo/debug-context-specific. The read-only camera API and `DBH.Input` remain
  supported.
- **0.12.3** — **camera plumbing + `DBH.Input`.** `DBH.Game.Camera` now resolves
  the 4003 viewport and the 4204 director separately through the shipped
  `opts:GetCameraDirector(1)` call, exposes `IsReady`, `GetViewportInfo`,
  `GetDirectorInfo`, `GetBehavior`, `SwitchNext`, `SwitchPrev`, `GetCamFOV`,
  `GetCameraPosition`, `GetCameraBehavior`, `SetBehavior`, `SetFreeCam` and
  `IsFreeCam`, and gates every viewport call on the null-checked director lookup.
  The undefined `com` helper and the wrong-receiver director calls are gone.
  `DBH.Input` adds `IsKeyDown`, `WasPressed` and `WasReleased` backed by Win32
  `GetAsyncKeyState` (poll-only; no input hook), and `DBH.LogFlush` exposes the
  logger's synchronous drain for crash breadcrumbs. `mods/freecam.lua` now uses
  a C-key edge toggle through the new API. See `docs/dbh-namespace.md` and
  `docs/hooks.md` S8.
- **0.12.0** — **`DBH.Game.Vars`.** GUID-keyed read/write access to
  `GC_VARIABLE_CONTAINER` (float/int/bool/string), plus a built-in registry of
  the eight relationship/deviance entries taken from the shipped scripts:
  `GetRelation`, `SetRelation`, `AddRelation`, `GetRelationInfo`, `GetEntry`,
  `RelationIds`. `SetRelation` also writes the previous-score threshold so the
  game's UI delta stays consistent. Constants are identifiers (GUIDs and holder
  object names), not script source; `docs/history/DetroitSDK-Plan.md` S6 now says so
  explicitly. Writes are verified live (score round-trip `25 → -1 → 25`, threshold
  mirrored). Vars calls are refused during mod load — bootstrap and hot reload
  both run inside a DBHook detour, and a `CppCall` from there wedges the Lua
  thread — so mods must call them from `DBH.OnFrame` / `DBH.Game.OnEvent`.
- **0.11.0** — **`DBH.Game` read-only core.** New `game_state.cpp` turns CppCall
  traffic into lifecycle state: `SceneStart/End`, `SubSceneStart/End`,
  `PauseStart/End`, `MindPalaceStart/End`, `Analyze`, `Reconstruct`. Chapter and
  checkpoint identity come from the engine's own save-path strings
  (`Game/Chapters/...`, `Game/Checkpoints/...`), not from native getters.
  Surface: `GetChapterId`, `GetCheckpoint`, `GetSceneName`, `IsSceneActive`,
  `IsScanMode`, `IsPaused`, `GetState`, `OnEvent`. Live-verified in
  `05C START SHELTER`: `chapter=0501C The Nest`,
  `checkpoint=05C LAST RECONSTRUCT DONE`.
- **0.10.2** — **clean-machine proxy.** `DXGI Helper.dll` (the proxy that replaces the
  game's own helper) previously imported `libwinpthread-1.dll` and shipped without it,
  so on any PC without MSYS2 in PATH the DLL failed to load with error 126 and the
  whole injection chain never started — no `DBHProxy.log`, no `DBHook.log`, no mod.
  `src/DBHProxy/CMakeLists.txt` now links `-static` like `DBHook` itself, so the proxy
  depends only on `KERNEL32.dll` and the Windows UCRT API sets. The PlayStation
  Buttons mod is now packaged as `mods/ps_buttons.lua` inside its archive (DBHook
  scans `<DBHook.dll dir>\mods\*.lua`, never the game root), and `mods/.dbh_state`
  is no longer shipped. Release checklist: extract both archives into the game
  folder with **Replace** on `DXGI Helper.dll`, verify `mods\ps_buttons.lua` exists,
  and confirm `DBHook.log` reports `scanned mods folder: 1 loaded`.
- **0.10.1** — **audio configuration is mod-only and self-cleaning.** Removed the
  `audio_script_filter` startup knob: script-path music filtering is now enabled
  only by a mod (`DBH.Audio.SetScriptFilter` / `SetMusicMuted`). Audio
  configuration is owned by the mod that issued it; unloading or reloading the
  last audio-owning mod resets the filters, policy, mute flag and custom
  blocklist (`AudioReleaseOwner`, called from `ClearModCallbacks`), so deleting a
  mod mid-session cannot leave music muted. `DBH.Audio.GetStats()` reports
  `owner`. `mods/no_music.lua` now ships as `no_music.lua.off` with a warning
  that the mute is not retroactive and that a checkpoint saved while muted can
  load silent (recover via an earlier checkpoint, a chapter restart, or a new
  game).
- **0.10.0** — **owner-less global writes + PlayStation Buttons.**
  `DBH.SetGlobalVariable(name, value)` writes the `GS_GLOBAL_VARIABLES` store
  with `SetVariableInt`/`SetVariableBool`; the service has no float or string
  setter, so those types are rejected instead of silently coerced.
  `mods/ps_buttons.lua` uses it to rewrite `iControllerType` from XBOX (1) to
  PS4 (0). The shipped UI already selects its PlayStation glyph set from that
  one value, so the mod needs no UI hook and no `UI_MENU_RESOURCE` substitution
  (`docs/controller-glyphs.md`). Live-verified on 2026-10-22 with an Xbox pad in
  two runs: the 0.9.1 DLL exercised the raw `CppCall` fallback, and 0.10.0
  logged `PSB: using DBH.SetGlobalVariable (DBH 0.10.0)` followed by
  `XBOX -> PS4` with `readback=PS4`. In the first run the engine periodically
  wrote `XBOX` again and the mod re-applied; the mod now checks every 15 frames.
- **0.9.1** — **lower base-path overhead.** Engine CppCalls bypass the guard
  frame when nothing needs it, the 1-in-8 owner probe starts only after a mod
  requests an owner, and the periodic owner publish no longer runs liveness
  `VirtualQuery` on the game thread. `SetMusicMuted` prefers the native hook
  instead of forcing the per-CppCall script filter, the sample plugin no longer
  subscribes to the 144/frame task stream, and `perf_log=0` plus optional
  `hook_mask` provide opt-in measurements/bisection.
- **0.9.0** — **quiet by default.** `log.cpp` is now an async ring logger
  (`log_level`/`log_flush_ms`, one writer thread, warn/error flush immediately),
  so hooked calls never wait on a `fflush`. The CppCall census, variable-owner
  and return probes are gated behind `log_cppcalls=1`; the frame watcher is
  `frame_watch=0`; the script-load trace is `trace_scripts=0`; script-path music
  filtering is mod-only (off at startup). All keys ship documented in
  `docs/DBHook.ini.example`. Mod reload is wall-clock (`mod_poll_ms=1500`), the
  event bus skips guard/subscriber work when a type has no subscriber, and mods
  with no `OnFrame`/`OnPost` callbacks skip the per-frame Lua tick. `hooks.cpp`
  was split into `cppcall_diag.cpp` and `script_trace.cpp`, the audio filter
  moved into `audio.cpp`, and the ~1 MB of diagnostic tables are only touched
  when `log_cppcalls=1`.
- **0.8.0** — **native audio filter and `DBH.Audio`**. A GNU entry thunk detours
  the engine's shared post wrapper `FUN_1406aeca0` (RVA `0x6AECA0`, engine vtable
  `+0xA8`), reads the ComSoundEvent hash in `EDX`, and returns 0 for a blocked
  post before the original runs. The default custom list is **empty and inert**;
  a mod opts in with `AddBlockedEvent` + `SetNativeFilter(true)`, or uses
  `SetMusicMuted(true)` (the native filter plus the generated `music-play`
  policy, with the script filter as fallback).
  `src/DBHook/src/audio/audio_events.h` is generated from `BigFile` metadata (656
  music-ish events, 66 music-play). The audio-thread path uses only atomics, a
  seqlock blocklist and a 256-slot ring; Lua drains it in `DBH._tick`. Script
  posts remain covered by the existing filter, now independently gated and
  counted. New hook bit `128`, kill switch `audio_hook`/`DBH_AUDIO_HOOK`, four
  `DBHook_Audio*` exports, and a live chapter-1 test that blocked 25 native
  posts. The MSVC path still lacks the GNU-assembler thunks, so native audio is
  unavailable there. See `docs/audio-hooks.md` and `docs/dbh-namespace.md`.
- **0.7.8** — **`DBHook.log` is truncated at startup** (one file per run) instead
  of being appended to forever (`src/DBHook/src/core/log.cpp`, `LogInit`); the
  append-only file made successive sessions pile up in one log.
- **0.7.7** — **`DBHook.ini`**: the startup settings (`trace_scripts`,
  `trace_script_filter`, `script_subst`, `no_mods`) can now come from a config
  file next to the game executable instead of exported `DBH_*` environment
  variables, which still override it per-launch (`src/DBHook/src/core/config.cpp`,
  `ConfigGet`/`ConfigGetBool`). Lets a mod user keep substitution/trace settings
  without a shell wrapper.
- **0.7.6** — **script substitution at the load path** (M5): `DBH_SCRIPT_SUBST`
  replaces a chunk the engine is about to load with a `.luac` built by the
  vendored Lua 5.1.5 compiler (`third_party/lua-5.1.5`,
  `tools/build_luac_float.ps1`), matching the engine's 4-byte `lua_Number` and
  4-byte string lengths. Proven live on `{75dc9c228091bed9}Fake Progress Bar`
  (`docs/qdlua-tool.md` S14).
- **0.7.5** — the `lua_load` **script-load trace is on by default**: every named
  shipped script the engine loads is logged (`scriptload[i] frame=.. bytes=..
  chunk "{tag}Name"`), the primary discovery surface for mod authors
  (`docs/qdlua-tool.md` S11). `DBH_TRACE_SCRIPTS=0` opts out;
  `DBH_TRACE_SCRIPT_FILTER=<substring>` watches one script.
- **0.7.4** — persistent mod quarantine (stamped on name+mtime+size), deferred
  shutdown, and a truthful hook mask.
- **0.7.1-0.7.3** — fixes to the fault-recovery unwind: a mis-placed recovery
  landing pad (re-fault loop), the skipped frames' non-volatile GPRs, and then
  their `xmm6-15`. Details in the journal S26.7-S26.9.
- **0.7.0** — per-mod `setfenv` environments, ~2 s hot reload, and recovery of
  mod-issued `CppCall` faults (a Lua error instead of a crash).
