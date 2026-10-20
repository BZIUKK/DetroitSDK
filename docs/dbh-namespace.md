# DBH namespace plan: Audio, Perf, Game

**Status: design note, not implemented.** The verified native audio proof is in
`docs/audio-hooks.md`. This note records the API shape and implementation order
agreed for a later session. Nothing here changes the shipped DBH 0.7.8 surface.

---

## 1. Why this shape

The audio work found a real engine path that the current Lua filter cannot see:
the native chapter score reaches the engine's PostEvent wrapper without a Lua
`CppCall`. Exposing that capability needs native code in `DBHook.dll`, but the
Lua side should not become a thin wrapper around raw engine pointers.

The same namespace will eventually need game-state and game-manipulation APIs.
Those are much larger and riskier than audio, so the namespace is split by
capability instead of becoming one `DBH.Game` object.

Target SHA-256 for all native claims:
`ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`.
Address convention: image base `0x140000000`; runtime address is
`module_base + RVA`.

---

## 2. `DBH.Audio`

### 2.1 Native hook

- Detour `FUN_1406aeca0` at its entry (`RVA 0x6AECA0`) with MinHook and the
  version DB. This is the engine's PostEvent wrapper (engine vtable `+0xA8`),
  not the inner vtable patch used by the Frida proof.
- The event hash arrives in `param_2`.
- For a blocked event, return `0` without calling the trampoline. Otherwise call
  the trampoline with all six arguments unchanged.
- This catches native score posts and script posts that reach the engine.
- If the anchor does not resolve on an unknown build, do not install the hook;
  `DBH.Audio.IsAvailable()` returns false.

The block set is native. Lua supplies names or hashes; DBHook computes the
FNV-1 lowercase hash and updates an immutable snapshot. The audio thread
binary-searches the snapshot. No Lua calls, allocations, or locks on the audio
thread.

### 2.2 Planned Lua surface

```lua
DBH.Audio.IsAvailable()

-- existing script-path filter (595 COM IDs)
DBH.Audio.SetScriptFilter(true)

-- native engine-path filter
DBH.Audio.SetNativeFilter(true)
DBH.Audio.SetNativePolicy("music-play") -- "music-play" | "custom" | "all-music"

-- convenience: both filters on, generated music-play policy
DBH.Audio.SetMusicMuted(true)
DBH.Audio.IsMusicMuted()

-- custom per-chapter / per-event control
DBH.Audio.AddBlockedEvent("Music_Play_Hostage")
DBH.Audio.RemoveBlockedEvent("Music_Play_Hostage")
DBH.Audio.ClearBlockedEvents()

-- discovery
DBH.Audio.HashName("Music_Play_Hostage") --> 0x7F759221
DBH.Audio.GetStats() --> { posts, native_drops, script_drops, last_hash, last_name }
DBH.Audio.GetRecentPosts(32)
DBH.Audio.OnPost(function(post) ... end)
```

`SetMusicMuted(true)` enables both filters and the generated `music-play`
policy. `SetNativePolicy("custom")` uses only `AddBlockedEvent` entries;
`"all-music"` is the broad policy and should be opt-in because it can interfere
with state and mix transitions.

The generated `music-play` policy drops names containing music/song/soundtrack
and play/start/trigger, excluding `stop`, `mute`, `silence`, `none`, `fadeout`,
`fade_out`, and `pause`. It must not blindly drop `Music_Set_State_*`, volume, or
mix-bus events.

### 2.3 Event delivery

The native PostEvent detour must not call Lua. It records posts into a fixed-size
lock-free ring buffer: hash, frame, blocked flag. `LuaBridgeOnFrame` drains the
buffer on the Lua thread and dispatches `OnPost` callbacks there, capped per
frame (for example 32 records). `GetRecentPosts(n)` is the pull-based alternative
for discovery.

### 2.4 Chapter scope

The verified event is chapter 1 only: `Music_Play_Hostage` (`12165`,
`0x7F759221`). The event table has only two `Music_Play_*` names:

- `Music_Play_Hostage` (`12165`, `0x7F759221`)
- `A02_Music_Play_Trigger_Kara_Outro_Stress` (`21144`, `0xD34FAE77`)

Other chapters may use different names, state-driven music, or mix-bus events.
The default is the generated policy, not a hardcoded chapter-1 hash. Use
`GetRecentPosts` plus `HashName` to discover per-chapter exceptions, then add
them with `AddBlockedEvent`.

### 2.5 Threading and diagnostics

- Copy-on-write blocklist snapshot with an atomic pointer swap.
- Fixed-size lock-free ring buffer; overflow increments a dropped-record counter
  instead of blocking.
- Add a hook-mask bit for the audio hook.
- Add a diagnostic export for native drop counts.
- If the native hook is unavailable, the existing `FilterPostComSoundEvent`
  script filter continues to work independently.

---

## 3. `DBH.Perf`

Small read-only helpers, useful for the scan-mode investigation and for mod
authors who need timing without touching engine internals:

```lua
DBH.Perf.GetFrameTimeMs()
DBH.Perf.GetFps()
DBH.Perf.GetCppCallCount()
DBH.Perf.GetModPollTimeMs()
```

Keep this namespace read-only. Do not add frame-control or timing mutations
here.

---

## 4. `DBH.Game` (later)

`DBH.Game` should be a thin, typed facade over `DBHSDK`, not a second engine API
and not one god object. It should expose capability modules, each with a narrow
surface:

```lua
DBH.Game                  -- read-only state and shared queries
DBH.Game.GetChapterId()
DBH.Game.GetSceneName()
DBH.Game.IsScanMode()
DBH.Game.IsPaused()

DBH.Game.Vars             -- named game/script variables
DBH.Game.Vars.Get("SoftwareInstability")
DBH.Game.Vars.Set("HankRelationship", 50)

DBH.Game.Choices          -- active choices and timers
DBH.Game.Choices.GetActive()
DBH.Game.Choices.SetTimer(seconds)

DBH.Game.QTE              -- QTE state and timing
DBH.Game.QTE.GetActive()
DBH.Game.QTE.SetWindow(seconds)

DBH.Game.Camera           -- camera mode/control
DBH.Game.Camera.GetMode()
DBH.Game.Camera.SetMode(...)

DBH.Game.Actors           -- local player/NPCs, noclip, teleport
DBH.Game.Actors.GetLocal()
DBH.Game.Actors.SetNoclip(true)

DBH.Game.Flow             -- chapters, scenes, checkpoints
DBH.Game.Flow.GetChapters()
DBH.Game.Flow.LoadChapter(id)
```

Layering:

1. **Read-only first.** Wrap the stable `QDR` / `QDScript` / `GameManager`
   reads that `mods/gamestate.lua` already proves. No raw pointers and no
   stringly-typed `CppCall` in the public API.
2. **Typed actions.** One documented function per operation, with validation
   and a clear failure return.
3. **Experimental native layer.** Keep risky or unrecovered operations behind
   `DBH.Dev` or plugin-only APIs, not in the public `DBH.Game` surface.

`SetSoftwareInstability` and `SetHankRelationship` belong under
`DBH.Game.Vars` or a future relationship module, not at the top level. Camera,
noclip, and teleport belong under `Camera` / `Actors`. Choice timers and QTEs
belong under `Choices` / `QTE`. Chapters and checkpoints belong under `Flow`.

Do not add a generic `DBH.Native` or arbitrary native-call escape hatch yet.

---

## 5. Scan mode is separate from mod-loader timing

Two different problems were found:

- **Mod-loader timing:** `kModPollIntervalFrames = 120`
  (`src/DBHook/src/lua_bridge.cpp:754`) is frame-based. At high FPS the loader
  scans `mods\*.lua` and runs changed mods synchronously many times per second.
  This is a real mod-loader hitch, documented in `docs/audio-hooks.md` S10.
- **In-game scan mode:** entering the game's scan/investigation mode can be
  delayed and choppy. It has not been isolated. It is not explained by the
  native audio proof, which is not integrated into `DBHook.dll` yet.

Isolation order:

1. `DBH_NO_MODS=1`, FPS capped at 60; enter scan mode.
2. DBHook active, no mods, FPS capped; compare.
3. Enable mods one at a time: `unlock_fps`, `gamestate`, `vars`, `deepapi`,
   `music_filter`.
4. Test uncapped vs 60/144 fps.
5. If the hitch persists with no mods and capped FPS, test with the `CppCall`
   hook disabled through the hook mask.

The mod-loader wall-clock fix is still worth doing, but it should not be
assumed to fix scan mode.

---

## 6. Implementation order

1. FNV-1 hash utility, generated native music-play hash table, unit vectors.
2. Native `FUN_1406aeca0` detour, version anchor, blocklist snapshot, ring
   buffer, diagnostics.
3. `DBH.Audio` Lua bindings and stats.
4. Test chapter 1 with the script filter on and off; check SFX, dialogue, UI,
   pause menu, and scan mode.
5. Test chapters 2+ and add per-chapter hashes only where needed.
6. Scan-mode isolation and the wall-clock mod-poll fix.
7. Update `docs/audio-hooks.md` and `docs/hooks.md` after integration.

---

## 7. Decisions still open

- **Default policy:** generated `music-play` set with custom overrides
  (recommended) or custom-only requiring per-chapter configuration.
- **API scope:** `DBH.Audio` + `DBH.Perf` first, with `DBH.Game` later
  (recommended), or start `DBH.Game` read-only in the same pass.
- **Write gating:** whether mutating `DBH.Game` calls need an explicit opt-in
  flag, or whether clear submodule names and documentation are enough.

---

## 8. Provenance

- Native path and verified block: `docs/audio-hooks.md`.
- Script filter: `src/DBHook/src/hooks.cpp:1329`, `src/DBHook/src/music_events.h:12`.
- Mod loader timing: `src/DBHook/src/lua_bridge.cpp:754`,
  `src/DBHook/src/lua_bridge.cpp:1081`.
- Working read path for future `DBH.Game`: `mods/gamestate.lua`.
