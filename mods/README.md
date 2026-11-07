# mods/

Lua mods authored against the engine's own Lua API and the `DBH` helper namespace
exposed by `DBHook.dll`. They are loaded from loose `<game>\mods\*.lua` files and
from multi-file mod folders (`<game>\mods\<Name>\`, every `.lua` inside run in
lexical order, up to three levels deep) at bootstrap and hot-reloaded while the
game runs (polled every `mod_poll_ms`, 1500 ms of wall-clock time; a changed file
is reloaded in place, an added one loaded, a deleted one unloaded). The interval
no longer depends on frame rate, so uncapping the FPS does not make the scan more
frequent. See `docs/hooks.md` for the loader and the `DBH` surface; the 0.7.0
loader design (per-mod `setfenv`, hot reload) is in
`docs/archive/phase3-journal.md` S26. Folder mods run each file as an independent
entry point with its own Lua environment; files share the folder identity, not
globals.

Each mod runs in its **own environment** (`setfenv`, reads falling through to the
real globals), so a mod's globals cannot clobber another mod's or the engine's.
Inside that environment `CppCall` is wrapped: if a mod-issued engine call faults
inside the engine, the crash guard recovers it and the wrapper raises a real Lua
error (catchable with `pcall`) instead of taking the process down.

Active mods:

- `unlock_fps.lua` — **the first real mod.** Lifts the PC frame-rate cap by
  writing the cap *setting* (`SetFrameRateLimit(4)` = Unlimited) once, re-applying
  only if it reverts. The engine's cap enum was measured live as
  `{0=30, 1=60, 2=90, 3=144, 4=Unlimited}`; the PC menu only exposes `0/1`.
  It deliberately never calls `UnlockFrameRate()`: the pause menu drives the same
  frame-rate lock (`GameManager` also has `PauseGame`/`ResumeGame`/`SetPauseMode`),
  so a periodic `UnlockFrameRate()` un-pauses the game by itself. Verified live:
  the game boots at setting `0`, the mod raises it to `4` for the whole session
  (133-1286 fps measured, VSync off), and `GraphicOptions.JSON` stays the game's
  own file (it kept `0`), so the mod re-applies each launch. Needs VSync off / a
  >60 Hz panel for the increase to be visible.
- `ps_buttons.lua` — shows PlayStation button glyphs on a PC gamepad. The UI
  already ships both sets and selects one from the owner-less global
  `iControllerType` (`PS4=0`, `XBOX=1`, `KEYBOARD=2`, `MOUSE=3`); the mod
  rewrites only `XBOX` to `PS4` by default, so keyboard/mouse prompts keep their
  key hints. Set `OVERRIDE_KEYBOARD = true` to force PS4 glyphs for every device.
  No UI asset patch or hook is involved. The engine can rewrite the value back
  to `XBOX` while a pad is active, so the mod re-checks every 15 frames and
  re-applies. Live-verified on 2026-10-22 with an Xbox pad on both the 0.9.x
  `CppCall` fallback and DBHook 0.10.0 (`DBH.SetGlobalVariable`). See
  `docs/controller-glyphs.md`.
- `ContentRestored/` — **folder-mod example.** `init.lua` registers the
  mod-owned SEQUENCE fix for the chapter's `THANKS` condition (sequence 10168,
  offset `0x54C5`, dead alias `9b02d3a93db84d84` → `a5b49b6ccb325e4a`) through
  `DBH.Sequence.Patch` and, when present, replaces script `fConclusion1` via
  `DBH.Scripts.Replace`. See `docs/sequence-patch.md`.
- `hello.lua` — bridge smoke test (`DBH.Log` + a `DBH.OnFrame` heartbeat).
- `gamestate.lua` — reads live game state through the engine's own
  `QDR.GameManager` / `QDScript` API; this is the read path that currently works.
- `vars.lua` — sweeps a fixed name list through `DBH.GetVariable` and logs
  changes; exercises the (still partial) DBH-owned read path.
- `deepapi.lua` — read-only probe of owner-less `CppCall` methods.
- `music_filter.lua` — mutes script-posted music while leaving stop/transition
  events and non-music audio intact. It is the Lua-path companion to the native
  score work in `docs/audio-hooks.md`; 0.8.0 also has an opt-in native filter
  through `DBH.Audio`.
- `audio_example.lua.off` — **not loaded**. A native-filter example that blocks
  only the chapter-1 score start (`Music_Play_Hostage`, `0x7F759221`) via
  `DBH.Audio.AddBlockedEvent` + `SetNativeFilter(true)`, with optional `OnPost`
  and stats logging. Rename to `.lua` to enable; reload the checkpoint so the
  score start is seen. See `docs/audio-hooks.md`.
- `no_music.lua.off` — **not loaded.** Mutes game music with
  `DBH.Audio.SetMusicMuted(true)` (native filter + the generated `music-play`
  policy). Shipped disabled; rename to `no_music.lua` to enable. The mute is not
  retroactive, and a checkpoint written while it is active can load silent later,
  so test on a throwaway save (recover via an earlier checkpoint, a chapter
  restart, or a new game). Removing or renaming the file while the game runs
  releases its audio configuration automatically in DBH 0.10.1.

`archive/` holds superseded one-shot probes kept for reference
(`introspect.lua`, `introspect2.lua`, `classmap.lua`, `deepapi-owner-matrix.lua`,
`probe_options*.lua`). `archive/ps_buttons_probe.lua` is the one-shot diagnostic
for the controller-glyph switch: it writes `iControllerType` once, then logs
every later change plus `GameManager:GetMainPad()` and
`bIsCircleAndCrossInverted`. It is not loaded from `archive/`; copy it into
`mods/` and disable `ps_buttons.lua` for a clean run.

Note: `DBHook.log` is **truncated at startup** — one file per run — so it only
ever holds the current session's lines.

Performance note: the hot-reload poll enumerates `mods\*.lua` and executes
changed files synchronously on the game thread. That scan is still directory I/O
and can hitch with many mods or antivirus interference, but its frequency is now
wall-clock (`mod_poll_ms`, 1500 ms), not frame-rate dependent. This is separate
from the game's in-game scan-mode hitch. See `docs/audio-hooks.md` S10.

Kill switches:

- `mods\disabled` (file) or `DBH_NO_MODS` (env var) — disable every mod.
- `mods\<name>.lua.off` — disable a single loose mod (the loader globs `*.lua`).
- `mods\<Folder>.off` — disable a single folder mod.
- `mods\.dbh_state` — the boot-crash quarantine stamp; a non-`ok` value means the
  named mod killed the previous session and it is skipped. Delete the file to
  clear.
