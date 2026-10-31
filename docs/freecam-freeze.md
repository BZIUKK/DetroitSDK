# freecam freeze mechanism — discovered 2026-10-29

Freeze toggle (`F4`) freezes the game time while allowing the free camera to fly (fixed `dt = 1/60`).

## How freeze works (engine side)

Extracted and decompiled the shipped pause-menu script from `BigFile_PC.idx` (`GM fGestionPause`, GUID `{705f2a1c151721d7}`) using `qdlua.py` / `lua51_decomp.py`:

- `CppCall(QDScript.GO_b31ecf7d661f93b0[""], "GetCI"):PauseGame()` freezes (line 936 of `.lua` source).
- `CppCall(QDScript.GO_b31ecf7d661f93b0[""], "GetCI"):ResumeGame()` unfreezes (line 947).
- `QDT.MOTEUR_3D:TogglePauseRender(true/false)` mirrors freeze/unfreeze (lines 937/948).
- `CppCall(QDScript.GS_TELEMETRY[""], "PauseStart")` / `PauseEnd` (lines 938/964).

Also observed in the same script (`L473`):

- `controller_com_instance:SetExcludeTimeScale(true)`
- `controller_com_instance:SetUseSystemTime(true)`

These confirm the engine excludes the time scale during freeze and uses system time.

No `GetTimeScale` exists in the binary; freeze is driven through the `GetCI` object obtained from `GO_b31ecf7d661f93b0`.

## Implementation in `mods/freecam.lua`

- `cfg.freeze = 'F4'` (default, configurable via `freecam.cfg`).
- `DBH.OnFrame` handles the toggle; when frozen it calls the exact engine method chain above.
- `frame_dt()` returns `1/60` while frozen so camera movement stays smooth independently of game time.
