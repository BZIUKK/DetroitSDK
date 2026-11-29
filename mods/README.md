# mods/

Lua mods authored against the engine's own Lua API and the `DBH` helper namespace
exposed by `DBHook.dll`. They are loaded from loose `<game>\mods\*.lua` files and
from multi-file mod folders (`<game>\mods\<Name>\`, every `.lua` inside run in
lexical order, up to three levels deep) at bootstrap and hot-reloaded while the
game runs (polled every `mod_poll_ms`, 1500 ms of wall-clock time; a changed file
is reloaded in place, an added one loaded, a deleted one unloaded). The interval
does not depend on frame rate, so uncapping the FPS does not make the scan more
frequent. See [`docs/modding.md`](../docs/modding.md) for the author guide and
[`docs/hooks.md`](../docs/hooks.md) for the loader internals.

Each mod runs in its **own environment** (`setfenv`, reads falling through to the
real globals), so a mod's globals cannot clobber another mod's or the engine's.
Inside that environment `CppCall` is wrapped: if a mod-issued engine call faults
inside the engine, the crash guard recovers it and the wrapper raises a real Lua
error (catchable with `pcall`) instead of taking the process down.

Active mods:

- `ContentRestored/` — restores the cut THANKS/DEVIANT content by writing the
  cross-scene GM flags the shipped scripts expect (`bHankHelpedInterrogation` in
  Police Works, `0501CRuppertIDFound` in The Nest) through `DBH.Game.Vars`.
  Writes are gated on the live scene, the pause state and a settle window that is
  re-armed by scene/checkpoint/pause events, so they never land while the engine
  is rebuilding the variable container. This is the reference for a stateful mod:
  folder layout, `state.cfg`, event handling and throttled reads.
- `freecam.lua` — a free camera with position/orientation controls, freeze and a
  debug dev-flag write. The reference for `DBH.Input`, `DBH.Mem` and the
  `DBH.Game.Camera` helpers; it caches its key bindings and restores every
  engine field it touched on unload.
- `skip_chapters.lua` — redirects selected storyboard nodes so a chapter can be
  skipped (for example Hostage to Partners, From The Dead to Police Works) and
  seeds the Kara flags. The reference for wrapping storyboard template nodes and
  writing engine variables with a read-back check.
- `ps_buttons.lua` — shows PlayStation button glyphs on a PC gamepad. The UI
  already ships both sets and selects one from the owner-less global
  `iControllerType` (`PS4=0`, `XBOX=1`, `KEYBOARD=2`, `MOUSE=3`); the mod
  rewrites only `XBOX` to `PS4` by default, so keyboard/mouse prompts keep their
  key hints. Set `OVERRIDE_KEYBOARD = true` to force PS4 glyphs for every device.
  The engine can rewrite the value back to `XBOX` while a pad is active, so the
  mod re-checks every 15 frames and re-applies. See
  [`docs/controller-glyphs.md`](../docs/controller-glyphs.md).
- `no_music.lua.off` — **not loaded.** Mutes game music with
  `DBH.Audio.SetMusicMuted(true)` (native filter + the generated `music-play`
  policy). Shipped disabled; rename to `no_music.lua` to enable. The mute is not
  retroactive, and a checkpoint written while it is active can load silent later,
  so test on a throwaway save. Removing or renaming the file while the game runs
  releases its audio configuration automatically (0.10.1+).

`archive/` holds retired mods and one-shot probes kept for reference; nothing in
it is loaded:

- `unlock_fps.lua` — the first real mod: raises the frame-rate cap setting to
  Unlimited without calling `UnlockFrameRate()`. Verified live; the PC menu only
  exposes 30/60. Needs VSync off and a high-refresh panel to matter.
- `music_filter.lua` — the `COM_SOUND_MANAGER` script-post filter experiment.
- `music_volume.lua` — sound-event volume experiment.
- `audio_example.lua.off` — native-filter example: blocks only the chapter-1
  score start `Music_Play_Hostage` via `DBH.Audio.AddBlockedEvent` +
  `SetNativeFilter(true)`; see [`docs/audio-hooks.md`](../docs/audio-hooks.md).
- API probes: `hello.lua`, `gamestate.lua`, `vars.lua`, `deepapi.lua`,
  `luna_probe2.lua`, `faulttest.lua`, `test_timescale.lua`, `ThanksProbe/`.
- Earlier RE probes: `introspect.lua`, `introspect2.lua`, `classmap.lua`,
  `deepapi-owner-matrix.lua`, `probe_options*.lua`.
- `ps_buttons_probe.lua` — the one-shot diagnostic for the controller-glyph
  switch: writes `iControllerType` once, then logs every later change plus
  `GameManager:GetMainPad()` and `bIsCircleAndCrossInverted`. Copy it into
  `mods/` and disable `ps_buttons.lua` for a clean run.

Note: `DBHook.log` is **truncated at startup** — one file per run — so it only
ever holds the current session's lines.

Performance note: the hot-reload poll enumerates `mods\*.lua` and executes
changed files synchronously on the game thread. That scan is directory I/O and
can hitch with many mods or antivirus interference, but its frequency is
wall-clock (`mod_poll_ms`, 1500 ms), not frame-rate dependent. Keep `OnFrame`
callbacks short and never issue engine `CppCall`s every frame; see
[`docs/modding.md`](../docs/modding.md) for the cost model.

Kill switches:

- `mods\disabled` (file) or `DBH_NO_MODS` (env var) — disable every mod.
- `mods\<name>.lua.off` — disable a single loose mod (the loader globs `*.lua`).
- `mods\<Folder>.off` — disable a single folder mod.
- `mods\.dbh_state` — the boot-crash quarantine stamp; a non-`ok` value means the
  named mod killed the previous session and it is skipped. Delete the file to
  clear.
