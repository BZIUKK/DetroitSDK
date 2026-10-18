# mods/

Lua mods authored against the engine's own Lua API and the `DBH` helper namespace
exposed by `DBHook.dll`. They are loaded from `<game>\mods\*.lua` at bootstrap and
hot-reloaded while the game runs (polled every ~2 s; a changed file is reloaded in
place, an added one loaded, a deleted one unloaded). See `docs/hooks.md` for the
loader and the `DBH` surface; the 0.7.0 loader design (per-mod `setfenv`, hot
reload) is in `docs/archive/phase3-journal.md` S26.

Each mod runs in its **own environment** (`setfenv`, reads falling through to the
real globals), so a mod's globals cannot clobber another mod's or the engine's.
Inside that environment `CppCall` is wrapped: if a mod-issued engine call faults
inside the engine, the crash guard recovers it and the wrapper raises a real Lua
error (catchable with `pcall`) instead of taking the process down.

Active mods:

- `hello.lua` — bridge smoke test (`DBH.Log` + a `DBH.OnFrame` heartbeat).
- `gamestate.lua` — reads live game state through the engine's own
  `QDR.GameManager` / `QDScript` API; this is the read path that currently works.
- `vars.lua` — sweeps a fixed name list through `DBH.GetVariable` and logs
  changes; exercises the (still partial) DBH-owned read path.
- `deepapi.lua` — read-only probe of owner-less `CppCall` methods.

`archive/` holds superseded one-shot probes kept for reference
(`introspect.lua`, `introspect2.lua`, `classmap.lua`, `deepapi-owner-matrix.lua`).

Kill switches:

- `mods\disabled` (file) or `DBH_NO_MODS` (env var) — disable every mod.
- `mods\<name>.lua.off` — disable a single mod (the loader globs `*.lua`).
- `mods\.dbh_state` — the boot-crash quarantine stamp; a non-`ok` value means the
  named mod killed the previous session and it is skipped. Delete the file to
  clear.
