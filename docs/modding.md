# Writing mods

This is the author guide. It assumes DBHook is installed and the game launches
with it; see the [README](../README.md) for injection and build steps.

There is no separate example folder. The shipped mods in [`mods/`](../mods/) are
the examples, and the retired ones in [`mods/archive/`](../mods/archive/) cover
the experimental APIs. Every section below names the mod that demonstrates it.

## 1. Install and layout

A mod is either one `.lua` file or a folder:

- loose: `<game>\mods\MyMod.lua`
- folder: `<game>\mods\MyMod\` with an `init.lua` (and any other `.lua` files)

Folder mods run every `.lua` inside in lexical order, up to three levels deep,
each as its own entry point. Files in a folder share the folder identity but not
globals: every mod runs in its own environment with reads falling through to the
real globals.

Disable one mod without deleting it by renaming a loose file to `MyMod.lua.off`
or a folder to `MyMod.off`. `mods\disabled` or `DBH_NO_MODS=1` disables all of
them. Nothing under `mods\archive\` is loaded.

The loader scans at bootstrap and then polls every `mod_poll_ms` (default
1500 ms). A changed file is reloaded in place, an added one loaded, a deleted one
unloaded. Reloading re-runs the top-level chunk, so clear your globals in
`DBH.OnUnload` and rebuild them at the top of the file.

## 2. Lifecycle

A mod's top-level chunk runs once at load. That is the place to read config,
subscribe, and create state. It is **not** the place to call the engine: while
mods are loading, `DBH.IsBooting()` is true (loader state) and
`DBH.Game.Vars`, named globals and `DBH.Game.Camera` refuse calls, because an
engine `CppCall` from a top-level chunk can wedge the Lua thread. Use
`DBH.GetFrame()` / `DBH.GetCurrentMod()` for read-only lifecycle context instead
of underscore fields.

Callback sources:

- `DBH.OnFrame(fn)` — once per engine frame, before the engine's own tasks.
  Keep it short; everything here delays the frame. `mods/freecam.lua` shows the
  input-driven pattern.
- `DBH.OnUnload(fn)` — on hot reload, deletion, or shutdown. Restore what you
  changed. `mods/freecam.lua` restores every engine field it wrote here.
- `DBH.Game.OnEvent(fn)` — storyboard/save lifecycle events. Events are drained
  before `OnFrame` in the same tick, so a handler that re-arms a timer is visible
  to that frame's callback.
- `DBH.Audio.OnPost(fn)` — native audio posts seen by the hook (details below).

`DBH.Game.OnEvent` receives a table with `type`, `frame`, `arg` and `arg2`. Kinds:

| Kind | Meaning |
|---|---|
| `scene` | the live scene label changed; `arg` is the new label |
| `scene_start`, `scene_end` | the engine reported a scene boundary |
| `subscene_start`, `subscene_end` | sub-scene boundary; `arg` is the index |
| `chapter` | the save path reported a chapter; `arg` is the path |
| `checkpoint` | the save path reported a checkpoint; `arg` is the path |
| `pause_start`, `pause_end` | the game paused or resumed |
| `scan_start`, `scan_end` | Mind Palace / scan mode |

`DBH.Audio.OnPost(fn)` delivers native audio posts seen by the hook. Each post
has `hash` (hex string), `id`, `frame`, `blocked` and an optional `name`.
`mods/archive/music_filter.lua` and `mods/archive/music_volume.lua` show the
audio APIs.

## 3. API map

| Category | What it is for | Look at |
|---|---|---|
| `DBH.Game.Flow` | read-only live scene, chapter, checkpoint, active state; `DBH.Game.IsPaused`/`IsScanMode` remain on `DBH.Game`. | `mods/ContentRestored/init.lua` |
| `DBH.Game.OnEvent` | lifecycle event subscription; `Flow.OnEvent` is a deprecated alias | `mods/ContentRestored/init.lua` |
| `DBH.Game.Vars` | generic typed access to engine variable containers by GUID and holder object; optional relationship helper in `mods/relations.lua.off` | `mods/ContentRestored/init.lua`, `mods/skip_chapters.lua` |
| `DBH.Game.GetGlobalInt/Bool/Float/String`, `SetGlobal*` | named owner-less globals, typed getters/setters with safe failures | `mods/ps_buttons.lua` |
| `DBH.Game.Camera` | validated read-only camera queries (behavior, position, FOV) | [`dbh-namespace.md`](dbh-namespace.md) S12.3 |
| `DBH.Dev` | diagnostics/experimental/legacy helpers: observed-owner probes, `Nav` (demo), freecam commands | [`dbh-namespace.md`](dbh-namespace.md) S2.3, S11, S12.3 |
| `DBH.Input` | key/pad queries (`IsKeyDown`, `WasPressed`, `WasReleased`, `Held`, `Twin`) | `mods/freecam.lua` |
| `DBH.Audio` | script and native music filters, post ring, mute | `mods/archive/music_filter.lua`, `mods/archive/audio_example.lua.off` |
| `DBH.Plugins` | one-way string messages to native plugins | [`hooks.md`](hooks.md) S7.2 |
| `DBH.Mem` | raw read/write helpers (`ReadU8/32/64`, `ReadF32s`, `WriteF32s`, `Add`, `Valid`, `ScanQword`, ...) | `mods/freecam.lua` |
| `DBH.File` | file I/O sandboxed to `mods\` | `mods/ContentRestored/init.lua` (`state.cfg`) |
| `DBH.Config` | small key/value config on top of `DBH.File` | `mods/ContentRestored/init.lua` |
| `DBH.Scripts` | replace a shipped Luna chunk from a file | [`qdlua-tool.md`](qdlua-tool.md) |
| `DBH.Sequence` | mod-owned SEQUENCE patches | [`sequence-patch.md`](sequence-patch.md) |
| `DBH.Perf` | frame time, FPS and a monotonic millisecond clock | [`dbh-namespace.md`](dbh-namespace.md) |
| `DBH.Log`, `DBH.LogRate` | log to `DBHook.log`, with rate limiting | every shipped mod |

Older names remain as compatibility aliases: `DBH.GlobalVariable` maps to the
int-only `DBH.Game.GetGlobalInt` and `DBH.SetGlobalVariable` maps to
`DBH.Game.SetGlobal` (value-dispatched setter); `DBH.Handle`, `DBH.OwnerFor`,
`DBH.OwnerOf`, `DBH.GetVariable`, `DBH.SetVariable` and `DBH.HasVariable` map
to the legacy diagnostics under `DBH.Dev`. New code should use
`DBH.Game.Vars` for GUID-keyed containers and the explicit
`DBH.Game.GetGlobalInt/Bool/Float/String` getters (or `SetGlobal`/typed
setters) for named globals. `DBH.Flow`, legacy `DBH.Game.Get*` getters and
`DBH.Nav` are deprecated aliases too. The full reference, including
removed/deferred scope, is [`dbh-namespace.md`](dbh-namespace.md).

## 4. Pitfalls

**Engine calls are expensive.** A `CppCall` from a mod crosses the Lua bridge and
the detour. One per frame is measurable; a handful per frame is a frame-rate
problem. Read at 4 Hz or on an event, and cache the result. `ContentRestored`
polls the scene every 15 frames and uses `DBH.Game.Flow` (cached, no engine call)
for everything else.

**Writes can be silently dropped during transitions.** The engine rebuilds
variable containers while a scene or checkpoint loads. A write that lands in that
window is lost, and re-writing every frame is what broke checkpoint restores
before 0.14.1. Arm a settle window from `scene_start`, `scene_end`,
`subscene_*`, `pause_*`, `chapter` and `checkpoint`, then write once, re-read,
and retry at most once per window. `ContentRestored` is the reference.

**Do not call the engine at top level.** See section 2. If you need a value at
load time, read it on the first frame instead.

**Keep `OnFrame` short.** It runs inside the frame dispatcher, before the engine
updates. Allocate nothing per frame if you can; reuse scratch tables.
`mods/freecam.lua` shows the cached-key pattern.

**`DBH.File` cannot escape `mods\`.** Paths are relative to the mods folder,
reject `..`, absolute paths, drive letters, reserved device names and control
characters. Subdirectories must already exist.

**State files are global, not per-save.** `ContentRestored`'s `state.cfg` records
what the mod did across every playthrough. If your mod must track a save, key it
on something the save carries and validate the value you read before trusting it.

**Mods are hot-reloaded.** A reload re-runs the chunk. Clear timers, subscriptions
and engine writes in `DBH.OnUnload`, and make the top-level code idempotent.

## 5. Debugging

`DBHook.ini` (next to the game executable; start from
[`DBHook.ini.example`](DBHook.ini.example)) controls the host:

| Key | Use |
|---|---|
| `log_level` | `info`, `warn`, `error` |
| `log_cppcalls` | census of engine calls and their signatures |
| `trace_scripts` / `trace_script_filter` | log every shipped chunk the engine loads (optionally filtered) |
| `crash_diag` | arm the crash breadcrumb for faults outside DBHook |
| `perf_log` | frame-time breakdown |
| `no_mods` / `mods\disabled` | disable every mod |
| `mod_poll_ms` | hot-reload interval; `0` disables the poll |
| `hook_mask` | enable an exact subset of hooks (for bisecting) |
| `script_subst`, `seq_patch`, `seq_subst` | script/sequence substitution switches |
| `audio_hook` | native audio post hook |

`DBHook.log` is truncated at startup, so it only contains the current run. A mod
that crashes the game during load is quarantined in `mods\.dbh_state` and skipped
until the file changes; delete `.dbh_state` to clear it. `DBH.LogRate(key, ms,
...)` keeps a noisy callback to one line per interval.

## 6. Reading the shipped mods

| Mod | Read it for |
|---|---|
| [`mods/ContentRestored/init.lua`](../mods/ContentRestored/init.lua) | folder mod, config file, event-driven settle window, throttled reads, gated writes |
| [`mods/freecam.lua`](../mods/freecam.lua) | input handling, cached bindings, raw memory writes, restoring engine state on unload |
| [`mods/skip_chapters.lua`](../mods/skip_chapters.lua) | wrapping storyboard template nodes, variable writes with read-back |
| [`mods/ps_buttons.lua`](../mods/ps_buttons.lua) | a small, low-rate polling mod |
| [`mods/archive/unlock_fps.lua`](../mods/archive/unlock_fps.lua) | the smallest real mod (one engine call, re-applied when it reverts) |
| [`mods/archive/gamestate.lua`](../mods/archive/gamestate.lua) | dumping the live game state |
| [`mods/archive/vars.lua`](../mods/archive/vars.lua) | probing the variable containers |
| [`mods/archive/faulttest.lua`](../mods/archive/faulttest.lua) | how a recovered engine fault surfaces as a Lua error |
