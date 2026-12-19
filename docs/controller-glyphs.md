# Controller glyphs: the `iControllerType` switch

**Status: implemented as `mods/ps_buttons.lua` and live-verified on 2026-10-22
with both the 0.9.x `CppCall` fallback and DBHook 0.10.0
(`DBH.SetGlobalVariable`).**
This note records why the PlayStation Buttons mod needs no UI hook and no asset
substitution. All binary claims are against the target SHA-256 in
`docs/status.md` (`ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`).

---

## 1. The game already ships both glyph sets

The PC build's `UI_MENU_RESOURCE` resources contain both PlayStation and Xbox
art. There is no platform-specific asset to install: the UI chooses a glyph by
asking the engine for one integer.

`ControlsTypes` in `UI_MENU_RESOURCE` fileID 50 (`comData.global_tutorial_01`)
defines:

| Name | Value |
|---|---:|
| `PS4` | 0 |
| `XBOX` | 1 |
| `KEYBOARD` | 2 |
| `MOUSE` | 3 |
| `UNKNOWN` | 255 |

The same class also defines the device/platform enums (`DT_*`, `DP_*`), but the
glyph code uses only the four values above.

## 2. The authoritative read

`QD_UI_DATA.getController` (fileID 50, body 1075 / method 1079) is:

```
GetLocal0
FindPropStrict/GetLex VARTYPE_INT
PushString 'iControllerType'
CallProperty QDF_GetVariable argc=2
Coerce Object
SetLocal1
GetLocal1
PushNull
IfNe +7
  GetLex ControlsTypes; GetProperty PS4; ReturnValue   // missing -> PS4
FindPropStrict int
GetLocal1
CallProperty int argc=1
ReturnValue
```

So the source is the owner-less global `iControllerType`, read as an int. If the
variable is missing, the UI defaults to PS4 (0).

`GLOBAL_TUTORIAL_01` (fileID 50) builds:

```text
controllersInstances = [ PS4Pad, XBOXPad, KeyboardDisplay, MouseDisplay ]
```

and `QDF_setText` (method 1153, body 1149) refreshes it:

```text
QDGV.controllerType = getController()
controllersInstances[QDGV.controllerType] -> _currentControlContainer
```

The container is selected again every time prompt text is set. A glyph already
on screen can keep its old container until its next `QDF_setText`; the next
prompt uses the new value. No restart and no UI reload is required.

## 3. Interaction prompts use the same value

`GLOBAL_ACTION_01` (fileID 50, body 185 / method 189 and body 188 / method 192)
computes `isXbox = (QDGV.controllerType == ControlsTypes.XBOX)` and then picks:

| Xbox asset | PlayStation asset |
|---|---|
| `GLOBAL_ACTION_button_XBOX_A` | `GLOBAL_ACTION_button_Cross_2000` |
| `XBOX_B` | `Circle` |
| `XBOX_Y` | `Triangle` |
| `XBOX_X` | `Square` |
| `XBOX_LB` | `L1` |
| `XBOX_LT` | `L2` |
| `XBOX_RB` | `R1` |
| `XBOX_RT` | `R2` |
| `XBOX_LBRB` | `L1R1` |
| `XBOX_LTRT` | `L2R2` |

Only the exact value `1` takes the Xbox branch. PS4 (0), KEYBOARD (2), MOUSE (3)
and UNKNOWN (255) all take the PlayStation branch.

## 4. The options-menu controller selector is not this switch

FileID 217 (`MENU_OPTIONS_PC.gfx`) has a `CONTROLLER` choice list with `PS4` (0),
`XBOX` (1) and `KEYBOARD & MOUSE` (2), plus `CUSTOMIZE CONTROLLER` pages. That
selector chooses which control layout page to customize. It does not change the
glyph set:

- `MenuOptionsMainControls.onControllerChange` updates a label only.
- `MenuMainOptionsPC._onControlsValidate` maps the current `QDGV.controllerType`
  to `OPTIONS_PS4CONTROLS` / `OPTIONS_XBOXCONTROLS` / `OPTIONS_MOUSESETTINGS` and
  changes page.
- `QD_UI_DATA_MENU.changeController(value)` sets the UI-local
  `QDGV.controllerType`, not `iControllerType`.
- The only `PushString 'iControllerType'` in file 217 is inside
  `QD_UI_DATA.getController`; the menu never writes the global.

This is why simply changing the visible "controller" option would not switch the
glyphs.

## 5. The mod path

The write is one call on the global store:

```lua
local svc = QDScript.GS_GLOBAL_VARIABLES[""]
CppCall(svc, "SetVariableInt", "iControllerType", 0)
```

The canonical wrapper is `DBH.Game.GetGlobalInt` / `DBH.Game.SetGlobal`
(`DBH.SetGlobalVariable` is a deprecated compatibility alias):

```lua
DBH.Game.GetGlobalInt("iControllerType") -- calls GetVariableInt
DBH.Game.SetGlobal("iControllerType", 0) --> true, "SetVariableInt"
```

`DBH.Game.GetGlobalInt/Bool/Float/String` and `SetGlobalInt/Bool/Float/String`
target `GS_GLOBAL_VARIABLES`; each read calls the matching typed method directly
instead of guessing from a fallback chain. `DBH.Game.SetGlobal` dispatches on
the Lua value type. Bool/int behavior matches the older wrappers; float/string
methods are present in the mapped method table (`docs/com-instance-methods.md`)
and wrapped with `pcall`, but are not live-verified on the target build. The
legacy owner-bound `DBH.SetVariable` (now `DBH.Dev.SetVariable`) cannot be used
here because this global has no per-object owner.

### Policy in `mods/ps_buttons.lua`

- Default (`OVERRIDE_KEYBOARD = false`): rewrite only `XBOX` (1) to `PS4` (0).
  Keyboard and mouse prompts keep their key prompts.
- `OVERRIDE_KEYBOARD = true`: keep forcing `PS4` for every non-nil value.
- The mod re-applies on a later `XBOX` value. This is required: the engine
  rewrites `iControllerType` back to `XBOX` while a pad is active.

The documented PC value is `2` (KEYBOARD), not `1` (`docs/lua-api-surface.md`,
journal S25). The live runs below show that using an Xbox pad makes it `1`, and
that the engine can write `1` again even after the mod forces `0`.

### Live result (2026-10-22)

The first run used the installed DBHook 0.9.1, so the mod took the raw `CppCall`
fallback. `DBHook.log` showed:

```text
12:16:25.600 [lua] PSB: iControllerType KEYBOARD -> XBOX
12:16:25.600 [lua] PSB: XBOX -> PS4 (SetVariableInt), readback=PS4
12:16:28.652 [lua] PSB: iControllerType PS4 -> XBOX
12:16:28.652 [lua] PSB: XBOX -> PS4 (SetVariableInt), readback=PS4
```

The engine rewrote `PS4 -> XBOX` again at 12:18:16 and 12:18:26, and the mod
re-applied each time. No faults appeared, and the reported behavior was correct
PlayStation glyphs on an Xbox pad. This confirms both the global write and the
need for re-assertion.

The second run used DBHook 0.10.0 and exercised the new API:

```text
12:33:09.850 [lua] PSB: using DBH.SetGlobalVariable (DBH 0.10.0)
12:33:25.638 [lua] PSB: iControllerType KEYBOARD -> XBOX
12:33:25.638 [lua] PSB: XBOX -> PS4 (SetVariableInt), readback=PS4
```

No engine rewrite occurred during that short session, but the re-assert remains
in place for active pad use. The shipped mod checks every 15 frames (~0.25 s at
60 fps) to shorten the window in which a fresh prompt could read the engine's
`XBOX` value.

The one-shot `mods/archive/ps_buttons_probe.lua` remains useful for a clean
measurement of `GameManager:GetMainPad()` and `bIsCircleAndCrossInverted` if the
engine's rewrite behavior changes.

## 6. Verification recipe

1. Build/install DBHook 0.10.0 and copy `mods/ps_buttons.lua` next to the DLL in
   `mods\`.
2. Launch, use an Xbox pad, and follow `DBHook.log` for `PSB:` lines.
3. Expected on current builds: `PSB: using DBH.Game.SetGlobal (DBH ...)`, then
   `XBOX -> PS4` with `readback=PS4`; interaction prompts show
   Cross/Circle/Square/Triangle and L1/L2/R1/R2. Older DLLs log the legacy
   `DBH.SetGlobalVariable` line.
4. If no `XBOX` line appears, run `mods/archive/ps_buttons_probe.lua` instead.
   It reports whether the write applies and whether the engine overwrites it.
5. Existing on-screen prompts may keep old glyphs until their text changes; test
   a fresh prompt.

The engine does rewrite `iControllerType` while a pad is active, but the mod's
15-frame re-assert handled it without faults. If a visible one-frame flicker is
ever reported, the next step is a targeted write hook, not a UI replacement. The
UI substitution tooling in `tools/comui` remains for actual menu/layout mods.

## 7. Provenance

- `UI_MENU_RESOURCE` fileID 50, BigFile entry 41965, pkg 3, 255,175 bytes
  (`comData.global_tutorial_01`; `QD_UI_DATA`, `ControlsTypes`,
  `GLOBAL_TUTORIAL_01`, `GLOBAL_ACTION_01`, `PS4Pad`, `XBOXPad`).
- `UI_MENU_RESOURCE` fileID 217, BigFile entry 373743, 1,233,464 bytes
  (`MENU_OPTIONS_PC.gfx`; options menu and `QD_UI_DATA_MENU`).
- Tools: `tools/comui/as3abc.py`, `tools/comui/avm2dis.py`,
  `tools/comui/comcont.py`.
- Global store: `QDScript.GS_GLOBAL_VARIABLES` (`0x83B95CA0` in the target
  image), owner-less `GetVariableInt` / `SetVariableInt` path documented in
  `docs/lua-api-surface.md` and journal S25.
- Implementation: `src/DBHook/lua/boot.lua` (`DBH.Game.GetGlobal*`/
  `SetGlobal*`; legacy aliases `DBH.GlobalVariable`/`DBH.SetGlobalVariable`),
  `mods/ps_buttons.lua`, `mods/archive/ps_buttons_probe.lua`.
