# Status — DetroitSDK

Single source of truth for **what is built right now** and **what is open**.
Everything here is derived from the code; if this file disagrees with the code,
the code wins — and `tools/check_docs.py` will flag it.

- **Current build: DBH `0.14.2`** (`src/DBHook/src/core/dbh_version.h`, macro
  `DBHOOK_VERSION_STRING`).
- **Target:** `game/DetroitBecomeHuman.exe`, Steam app 1222140, ICE `8.0.4.Fix`
  retail, x64, offline single-player.
- **Version key (SHA-256):**
  `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`.
- **Source structure:** DBHook `src/` reorganized into domain subfolders (`core/`, `guard/`, `audio/`, `lua/`, `event/`, `plugin/`, `runtime/`, `asm/`) — flat layout eliminated.
- **Toolchain:** MinGW-w64 UCRT (gcc/g++ 16.1.0) verified; the MSVC path is
  retained but unverified.
- **License:** MIT (the target for the public release; the root `LICENSE` file is
  not yet added — see open work).

---

## Phase status

| Phase | State | Where |
|---|---|---|
| 0 — Tooling & baseline | **Done** | `docs/phase0-baseline.md` |
| 1 — Script-model fingerprint | **Done** | `docs/script-model.md` |
| 2 — Injection & bootstrap | **Done** | `docs/phase2-injection.md` |
| 3 — Core hook framework | **Done** | `docs/hooks.md` |
| 4 — Lua bridge | **Infra done; goal in progress** | `docs/hooks.md`, journal S13-S25 |
| 5 — Hardening & distribution | **In progress** | journal S26 |

- **Phase 3** is complete and verified live: version-keyed detours on the frame
  loop and the script-event primitive, a typed event bus, a crash guard, and a
  native plugin ABI. `verify_anchors` resolves 99/99 anchors, 95/95
  signature-bearing anchors `sig-unique`, 0 failures.
- **Phase 4**'s *infrastructure* runs in the shipped build (the `DBH` namespace,
  the per-frame callback, the `mods/*.lua` loader, boot-crash quarantine). Its
  *goal* — a mapped, validated call/API surface — is **not complete**: the
  `CppCall` census is not saturated and DBH's own read layer is thin.
- **Phase 5** hardening landed across 0.7.0-0.7.4 (below).

## What shipped recently

- **0.7.0** — per-mod `setfenv` environments, ~2 s hot reload, and recovery of
  mod-issued `CppCall` faults (a Lua error instead of a crash).
- **0.7.1-0.7.3** — fixes to the fault-recovery unwind: a mis-placed recovery
  landing pad (re-fault loop), the skipped frames' non-volatile GPRs, and then
  their `xmm6-15`. Details in the journal S26.7-S26.9.
- **0.7.4** — persistent mod quarantine (stamped on name+mtime+size), deferred
  shutdown, and a truthful hook mask.
- **0.7.5** — the `lua_load` **script-load trace is on by default**: every named
  shipped script the engine loads is logged (`scriptload[i] frame=.. bytes=..
  chunk "{tag}Name"`), the primary discovery surface for mod authors
  (`docs/qdlua-tool.md` S11). `DBH_TRACE_SCRIPTS=0` opts out;
  `DBH_TRACE_SCRIPT_FILTER=<substring>` watches one script.
- **0.7.6** — **script substitution at the load path** (M5): `DBH_SCRIPT_SUBST`
  replaces a chunk the engine is about to load with a `.luac` built by the
  vendored Lua 5.1.5 compiler (`third_party/lua-5.1.5`,
  `tools/build_luac_float.ps1`), matching the engine's 4-byte `lua_Number` and
  4-byte string lengths. Proven live on `{75dc9c228091bed9}Fake Progress Bar`
  (`docs/qdlua-tool.md` S14).
- **0.7.7** — **`DBHook.ini`**: the startup settings (`trace_scripts`,
  `trace_script_filter`, `script_subst`, `no_mods`) can now come from a config
  file next to the game executable instead of exported `DBH_*` environment
  variables, which still override it per-launch (`src/DBHook/src/core/config.cpp`,
  `ConfigGet`/`ConfigGetBool`). Lets a mod user keep substitution/trace settings
  without a shell wrapper.
- **0.7.8** — **`DBHook.log` is truncated at startup** (one file per run) instead
  of being appended to forever (`src/DBHook/src/core/log.cpp`, `LogInit`); the
  append-only file made successive sessions pile up in one log.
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
- **0.9.1** — **lower base-path overhead.** Engine CppCalls bypass the guard
  frame when nothing needs it, the 1-in-8 owner probe starts only after a mod
  requests an owner, and the periodic owner publish no longer runs liveness
  `VirtualQuery` on the game thread. `SetMusicMuted` prefers the native hook
  instead of forcing the per-CppCall script filter, the sample plugin no longer
  subscribes to the 144/frame task stream, and `perf_log=0` plus optional
  `hook_mask` provide opt-in measurements/bisection.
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
- **0.11.0** — **`DBH.Game` read-only core.** New `game_state.cpp` turns CppCall
  traffic into lifecycle state: `SceneStart/End`, `SubSceneStart/End`,
  `PauseStart/End`, `MindPalaceStart/End`, `Analyze`, `Reconstruct`. Chapter and
  checkpoint identity come from the engine's own save-path strings
  (`Game/Chapters/...`, `Game/Checkpoints/...`), not from native getters.
  Surface: `GetChapterId`, `GetCheckpoint`, `GetSceneName`, `IsSceneActive`,
  `IsScanMode`, `IsPaused`, `GetState`, `OnEvent`. Live-verified in
  `05C START SHELTER`: `chapter=0501C The Nest`,
  `checkpoint=05C LAST RECONSTRUCT DONE`.
- **0.12.0** — **`DBH.Game.Vars`.** GUID-keyed read/write access to
  `GC_VARIABLE_CONTAINER` (float/int/bool/string), plus a built-in registry of
  the eight relationship/deviance entries taken from the shipped scripts:
  `GetRelation`, `SetRelation`, `AddRelation`, `GetRelationInfo`, `GetEntry`,
  `RelationIds`. `SetRelation` also writes the previous-score threshold so the
  game's UI delta stays consistent. Constants are identifiers (GUIDs and holder
  object names), not script source; `docs/DetroitSDK-Plan.md` S6 now says so
  explicitly. Writes are verified live (score round-trip `25 → -1 → 25`, threshold
  mirrored). Vars calls are refused during mod load — bootstrap and hot reload
  both run inside a DBHook detour, and a `CppCall` from there wedges the Lua
  thread — so mods must call them from `DBH.OnFrame` / `DBH.Game.OnEvent`.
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
- **0.12.5** — **`mods/freecam.lua` cleaned up** (default `calibrate = false`, no per-frame table allocation), `DBH.Perf` added `GetFrameTimeMs()/GetFps()`, `mods/ps_buttons.lua` removed its `ps_buttons.cfg` — settings are now hardcoded (target=0 PS4, poll interval 250ms, wall-clock). `DBH.Config` primitives (`Load`/`Save`/`Template`) now available for mods that keep a cfg (`freecam.cfg`); `DBH.OnUnload` dispatches teardown before reload/removal drops the chunk.
- **0.12.6 (workshop)** - **namespace primitives that mods were writing by
  hand.** `DBH.Perf.GetTimeMs()` (monotonic, frame-rate independent),
  `DBH.LogRate(key, ms, fmt, ...)`, `DBH.Mem.Valid/At/ReadU64At/ReadF32At/
  ScanQword/WriteMat4`, `DBH.File.Exists/Delete`, `DBH.Input.NumLock/Twin/Held`,
  `DBH.Config.Load/Save/Template`, and `DBH.OnUnload(fn)`. `ScanQword` is the
  bounded counterpart to `FindVtable` (the caller states the range, capped at
  64 MB, holes skipped); `Config.Load` coerces values to the default's type and
  writes a commented template on first run; `OnUnload` is dispatch-owned
  teardown, run by `ClearModCallbacks` before a reload or removal drops the
  mod's chunk, with CppCall fault recovery and per-mod attribution. The boot
  chunk now pushes 46 closures. `mods/freecam.lua` was rewritten onto all of
  it (no per-frame table allocation, time-based calibration and logging, twin
  handling via `Input.Twin`). `mods/ps_buttons.lua` dropped its `ps_buttons.cfg`:
  settings are hardcoded (target=PS4, poll=250ms, wall-clock); it relies on
  `DBH.SetGlobalVariable` with no external file. Undocumented script features
  now recorded: `DBH.Config.Template`, `DBH.Input.NumLock/Twin/Held`,
  `DBH.Mem.ScanQword`; `freecam.cfg` stays for bind customization.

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
  forwards its return values, and `freecam` caches its key-twin lookups, stops
  allocating per frame, and restores the director/dev fields it overwrote.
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

## Open work

1. **Map the `CppCall` surface** and validate DBH's read path against the engine
   (Phase 4 goal). `GetCI` (the hottest call, 60,061 static sites) remains
   unresolved — no single statically-readable handler.
2. **Mod-facing API** — `DBH.GameManager`, `DBH.Class(name)` and `DBH.Settings`
   remain **planned**. The live-state helper is shipped as `DBH.Game` (0.11.0)
   with `DBH.Game.Vars` (0.12.0).
3. **Plugin-module fault guard** — extend `InSelf` to registered plugin image
   ranges so a plugin that faults in its own code is recovered (audit D4).
4. **Script override question** — **answered and done** (M2 + M5): shipped
   `BigFile` scripts load **fresh through `lua_load`** at load time (a boot burst;
   `docs/qdlua-tool.md` S11), and that detour now substitutes a chunk with one
   built by our compiler. A live run replaced
   `{75dc9c228091bed9}Fake Progress Bar` (1,384 -> 1,273 bytes) and the engine
   registered the edited template (`docs/qdlua-tool.md` S14). The archive is
   never modified.
5. **Phase 5 remainder** — a mod manager, a release pipeline, and a live smoke
   test of the 0.7.4 quarantine / deferred shutdown.
6. **Script-level modding (`docs/qdlua-tool.md`)** — **QDLuaTool**, the author-side
   toolchain: extract -> decompile -> named `.lua` -> recompile -> inject, sequenced
   **add-first** (add a new script before replacing a shipped one). **M1 done**
   (`docs/qdlua-tool.md` S10): the PC video-options UI is the BigFile script
   `{996ef6cbd0b1d38d}GM fGestionOptions`, which drives engine getters/setters via
   `CppCall` (`SetFrameRateLimit`, `SetVSync`, `SetHDR`, ...); the values persist in
   `game/GraphicOptions.JSON`. **M2 done** — a live run confirmed the shipped
   scripts load fresh through `lua_load` (`docs/qdlua-tool.md` S11.1). **M4 done**
   (`docs/qdlua-tool.md` S12) — a DBHook-added script template registers through
   `QDR.Luna._create_template`, instantiates on a live game object, and its
   `OnRegistered`/`OnInit`/`OnUnregistered` handlers execute through Luna's own
   dispatch, with clean teardown. **M3 done** (`docs/qdlua-tool.md` S13):
   `tools/qdlua/lua51_decomp.py` turns a shipped chunk back into readable Lua, using
   the chunk's debug info for real local names and line annotations, validated
   against the exe's `@luna.lua`. **M5 done** (`docs/qdlua-tool.md` S14):
   `DBH_SCRIPT_SUBST` substitutes a chunk at the load path, proven live with a
   chunk built by the vendored Lua 5.1.5 compiler. **M6 (first real mod) - done and
   verified live**: `mods/unlock_fps.lua` is a *plain* mod (no substitution) that
   raises the runtime frame-rate cap. A live session logged the game's own setting
   as `0` (30 fps) before the mod ran and `4` for the rest of the run (86 samples,
   **133-1286 fps** with VSync off), with the pause menu intact - it never calls
   `UnlockFrameRate()`, which shares machinery with the pause state
   (`docs/lua-api-surface.md` S5.2). The *scripted* menu version, and the next mod
   ("New Options": an FPS "OFF" row, more volume sliders, and menu theming if the
   colours turn out to be data rather than textures), is **blocked on new tooling**
   (item 7).
7. **UI-resource tooling (`UI_MENU_RESOURCE`)** — the options screen's control
   definitions (choice lists, widget keys) are **not** in Lua: they live in the
   binary BigFile resource `#373743` (fileID 217), format `COM_CONT` v6 with
   1-byte length-prefixed strings. The FPS control is the static binding
   `$GUI_MENU_OPTIONS_VIDEO_FPSLIMIT` + `30` + `60` + key `iFPS` (an int index);
   the script can only read/write existing keys, and the sole script-settable
   choice list anywhere is `strAllResolutions`. Adding an FPS choice or a new
   volume row therefore needs a `UI_MENU_RESOURCE` substitution hook (the
   analogue of `DBH_SCRIPT_SUBST`; no BigFile writer exists). The offline side is
   partly built: `tools/comui` has a read-only `COM_CONT` parser, a full ABC
   reader/writer, and `modui.py`, which patches fileID 217's
   `MENU_OPTIONS_PC.gfx`. `modui.py` expects a future `DBH_UI_SUBST` hook; that
   hook does not exist in `src/` yet.
   Target mod: **"New Options"** - separate from Unlock Frame Rate - showing an FPS
   "OFF"/Unlimited row, additional volume sliders, and (open question) menu
   theming / dark mode **if the menu colours are data values rather than textures**;
   that must be settled once the `COM_CONT` parser exposes the style data.
   Controller **glyphs** are a separate, simpler path and do **not** need this
   tooling: the UI already ships and selects the PS4 set from the
   `iControllerType` global (`docs/controller-glyphs.md`).
8. **MIT release tasks** — add the root `LICENSE`, keep third-party notices
   (MinHook is BSD-2), and confirm no game-derived data is tracked. The **first
   public artifact** is the standalone Unlock Frame Rate mod (DBHook bundled),
   distributed outside the repo; the repo/SDK itself is not public yet.
9. **Native audio score filter** — **integrated in 0.8.0** as a version-keyed
   hook plus a separate native-hash list (`src/DBHook/src/audio/audio.cpp`,
   `audio_events.h`). The custom list is empty by default, so no chapter-1 hash
   ships as a global mute. A live chapter-1 run blocked 25 native posts end to
   end. Remaining: per-chapter discovery and testing (chapters 2+), and a full
   regression pass for SFX/dialogue/UI/pause/scan mode with a list enabled.
   `docs/audio-hooks.md` records the original Frida proof and the discovery
   recipe.
10. **Mod hot-reload timing** — **done in 0.9.0**: the fixed 120-frame poll is
    now the wall-clock `mod_poll_ms` (default 1500 ms, `0` disables) checked with
    `GetTickCount64` in `LuaBridgeOnFrame`. Directory enumeration still runs on
    the game thread; moving it to a worker remains open.
11. **In-game scan-mode hitch** — unisolated and separate from the mod-loader
    timing issue. Test with `DBH_NO_MODS=1` and a 60 fps cap, then compare
    DBHook with no mods, enable mods one at a time, test uncapped vs capped FPS,
    and test with the `CppCall` hook disabled. The planned read-only `DBH.Perf`
    helpers are described in `docs/dbh-namespace.md`.
See `docs/DetroitSDK-Plan.md` for decisions, the target fingerprint, risks, and
the legal/ethical scope; `docs/archive/phase3-journal.md` for the full history.

---

## Known limitations

The authoritative list is `docs/hooks.md` section 10. In brief: `SendEvent` never
fires in normal play; the guard does not catch faults inside plugin modules or
native userdata method calls (only `CppCall` traffic is covered); the per-thread
read cache assumes long-lived regions; `thunks.S` is GNU-as only (the MSVC build
skips the task, registrar and audio thunk hooks); the native audio filter is
inert until a mod enables it.

---

## Documentation map

| Read this | For |
|---|---|
| `docs/status.md` (this file) | current build, phase state, open work |
| `docs/hooks.md` | the hook framework: hook set, detours, guard, plugin ABI, mod loader, `DBH` surface |
| `docs/audio-hooks.md` | audio paths: script filter, native post hook, event hashing, chapter-1 proof, mod-loader timing |
| `docs/dbh-namespace.md` | `DBH.Audio` (implemented in 0.8.0); planned `DBH.Perf` / `DBH.Game` surfaces |
| `docs/controller-glyphs.md` | `iControllerType` glyph switch; the PlayStation Buttons mod path |
| `docs/DetroitSDK-Plan.md` | decisions, target fingerprint, architecture, risks, legal scope |
| `docs/script-model.md` | recovered scripting/frame model + name->RVA signature tables |
| `docs/lua-api-surface.md` | observed Lua-visible `CppCall`/engine API surface |
| `docs/bigfile-scripts.md` | `BigFile` format + shipped-script extraction |
| `docs/qdlua-tool.md` | QDLuaTool plan: extract / decompile / recompile / inject |
| `docs/phase0-baseline.md` | toolchain + version key baseline |
| `docs/phase2-injection.md` | injection paths + bootstrap |
| `docs/code-audit.md` | the repository audit; corrections applied (rows 4/5 re-marked kept) |
| `docs/archive/phase3-journal.md` | chronological engineering journal (provenance only) |

## Doc conventions

- **Cite the code.** Any factual claim about behaviour must name a symbol or
  `path:line` that exists under `src/`. Claims about the binary must carry the
  exe SHA-256 above.
- **Section refs are ASCII.** Use `S25`/`S3.4`, never the section-sign glyph
  (U+00A7) — it mangles in Windows tooling and breaks copy/paste.
- **State vs history.** Put current state in `docs/status.md`; put dated
  sessions and superseded findings in the archive.
- **Run the drift check:** `python tools/check_docs.py` flags docs that mention a
  version, `docs/` path, or `src/` path the tree no longer has.
