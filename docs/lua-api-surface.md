# DetroitSDK - Lua API surface (Steam 01.00, ICE 8.0.4.Fix retail)

Generated from a live session (`DBHook.log`): introspection pass 1 (`_G`),
pass 2 (`QDScript`/`QDR`/`QDT`), pass 3 (`QDR.GameManager`), and the class map
joined against the `CppCall` census. Class and method names are stable across
runs; object addresses are not (ASLR) and are deliberately omitted.

Environment: `debug` present; `io`/`os`/`package`/`bit` absent. `print` is a no-op.

> **Census superseded.** For callable methods use the complete static `BigFile`
> census and the generated COM-instance tables:
> [`com-instance-surface.md`](com-instance-surface.md) and
> [`com-instance-methods.md`](com-instance-methods.md) (150 CI method names over
> 25,604 call sites; 129 names / 99.7% of sites resolved to native handlers),
> with the script extraction in [`bigfile-scripts.md`](bigfile-scripts.md). The
> S4 tables below remain as the dated live observation; do not treat their
> 74-method count as current.

> **Status (2026-10-17).** The introspection-derived tables (the `_G` scan, the
> `QDR.GameManager` method list, the `QDScript` class registry) are *complete*
> enumerations read from the live VM. The `CppCall`-derived material (the
> method-by-receiver census in S4) is **not** complete - the census was still
> growing at the end of a full chapter. See `docs/history/phase3-journal.md` S13.6 and S24.

> **Harvest note (2026-10-17, `docs/history/phase3-journal.md` S25).** The 0.6.3 engine-return
> harvest was verified live and settled one route: `GAME_ENGINE_SERVICE.GetGlobalVariableInt`
> returns **no** result (`ret=0`), so the owner-less reader is
> `GS_GLOBAL_VARIABLES.GetVariableInt` (`0x83b95ca0`, the 2-arg `(str)` form), which
> returns real values. The observed-owner read wrapper (formerly `DBH.GetVariable`,
> now `DBH.Dev.GetVariable` with the top-level compatibility alias) agrees with
> the engine's own return values for `TSDone` and `SceneActivated`.

> **Script correlation (2026-10-17, `docs/bigfile-scripts.md` S7).** The shipped
> Luna scripts are now extractable from `BigFile`, so the census below has a
> ground-truth oracle. Decoding every static `CppCall` site in
> `SCRIPT_COLLECTION` (344,793 sites, 183 distinct methods) confirms **54 of the 74
> S4 census methods** *and their arities* outright; 129 methods are script-only
> (the census grows - S24), and the remaining **20 census-only** methods
> (`HasVariable`, `HasGlobalVariable`, the `*GlobalVariable*` pair, the
> `ScriptEventOverride` iterator, the settings setters `SetHDR`/`SetVSync`/…) are
> called by the engine's **embedded `@luna.lua`** runtime, not by a shipped
> `BigFile` script. The S4 tables are therefore confirmed, not just observed.

## 1. Native C functions visible to Lua

40 engine functions (the stock Lua 5.1 library excluded).

* `AddBreakpoint`
* `AddDynAction`
* `AddDynAttribute`
* `AddDynEvent`
* `AddDynEventParam`
* `bitmask`
* `CppCall`
* `CreateController`
* `CreateDynCommunicator`
* `DestroyController`
* `ErrorHandler`
* `ForceBreak`
* `GetBreakpointCount`
* `GetBreakpointInfo`
* `GetDbIdFromTypeAndName`
* `GetDbTypeFromName`
* `GetFunc`
* `GetGameManager`
* `GetLuaMem`
* `GetRegMetatable`
* `GetSimpleTypeBuffer`
* `HasHandle`
* `InvokeFXEvent`
* `IsCompatible`
* `NewOS`
* `NewSimpleType`
* `NewSimpleTypeFromBuffer`
* `QDT_Error`
* `QDT_Warning`
* `ReadBufferFromFile`
* `RegisterDynCommunicator`
* `RemoveBreakpoint`
* `Retrieve`
* `RetrieveByName`
* `SendEvent`
* `SetForceBreakOnAssert`
* `SetUserDataMetatable`
* `TryNewOS`
* `UnRegisterDynCommunicator`
* `WriteBufferToFile`

## 2. Root objects

* `QDScript{CLASS} = { ['"'] = <singleton userdata>, __count__ = <number> }` - 2,872 entries, all singletons.
* `QDR.GameManager` - the live GameManager userdata.
* `QDR.Luna` - template system (`_create_template`, `_get_template_instance`, ...).
* `QDT` - 634 type descriptors; `QDTmp`, `controllerMT`.

## 3. QDR.GameManager methods (168)

* `__eq`
* `__gc`
* `__index`
* `_nType`
* `ActivateInterfaces`
* `AddBigFile`
* `AddContainer`
* `AddContainerDemoPatch`
* `AddLocalVariableBool`
* `AddLocalVariableFloat`
* `AddLocalVariableInt`
* `AddLocalVariableString`
* `AddOnScreenDebugOutput`
* `BeyondLockSettings`
* `BuyContent`
* `CleanInterscene`
* `ClearAlias`
* `ClearPersistentMpars`
* `DialogClearAddress`
* `DialogClearCharacter`
* `DialogClearGlobalOffset`
* `DialogClearLocalOffset`
* `DialogClearObject`
* `DialogClearOffsetBoneName`
* `DialogClearViewportID`
* `DialogSetAddress`
* `DialogSetCharacter`
* `DialogSetDeform`
* `DialogSetGlobalOffset`
* `DialogSetLocalOffset`
* `DialogSetObject`
* `DialogSetOffsetBoneName`
* `DialogSetTextSizeFactor`
* `DialogSetViewportID`
* `DialogsSetDialog1XDiffOffset`
* `DialogsSetDialog1XStaticOffset`
* `DialogsSetDialog1YDiffOffset`
* `DialogsSetDialog1YStaticOffset`
* `DialogsSetDialog1ZDiffOffset`
* `DialogsSetDialog1ZStaticOffset`
* `DisableGameSave`
* `DumpVariables`
* `EnableWorldThread`
* `ExitCurrentAddon`
* `FrameRecorderJSONSnapshot`
* `FrameRecorderSnapshot`
* `FrameRecorderStart`
* `FrameRecorderStop`
* `FullDump`
* `GetAudioLanguage`
* `GetConfusionLevel`
* `GetCurrentStoryBoard`
* `GetDifficultyLevel`
* `GetDisplay`
* `GetForceCamIcoEnabled`
* `GetGameManagerById`
* `GetHideMparsInIconicMode`
* `GetIconicSelectionScoreCamBased`
* `GetID`
* `GetIhmLanguage`
* `GetKernelVersionString`
* `GetMainPad`
* `GetName`
* `GetNbrActiveMpars`
* `GetNbrWaitingTrophies`
* `GetProductionStoryboard`
* `GetSubtitleLanguage`
* `GetSystemLanguage`
* `GetType`
* `GetUserActionDisabled`
* `GetUserMasterVolume`
* `GetUserMusicVolume`
* `GetUserSoundVolume`
* `GetUserVoiceVolume`
* `GetVariableBool`
* `GetVariableCRC32`
* `GetVariableFloat`
* `GetVariableInt`
* `GetVariableString`
* `GetWorld`
* `GetWorldRunningContainersCount`
* `HasVariable`
* `InstallTheme`
* `IsAudioLanguageAvailable`
* `IsGameInstalled`
* `IsGuiLanguageAvailable`
* `IsLanguageAvailable`
* `IsLoaded`
* `IsSubtitleLanguageAvailable`
* `Kill`
* `KillChildByContext`
* `KillChildren`
* `Load`
* `LoadAddon`
* `LockFrameRate`
* `OnBoot`
* `OnInit`
* `OnKill`
* `OnNextScene`
* `OnNextSceneLoaded`
* `OnNextSceneRequested`
* `OnSceneInit`
* `OnSceneScriptRun`
* `OnStoryboardSceneRun`
* `OpenStore`
* `PauseAllSequence`
* `PauseGame`
* `PreloadData`
* `ReadScriptVariables`
* `RegisterCustomFootEventNames`
* `RegisterFootEventIgnoreTag`
* `RemoveAlias`
* `RemoveBigFile`
* `RemoveContainer`
* `RemoveLocalVariable`
* `RemoveLocalVariables`
* `ResumeAllSequence`
* `ResumeGame`
* `ResynchContent`
* `RunLuaFile`
* `SeekAddon`
* `SetActive`
* `SetAddressAlias`
* `SetAlias`
* `SetAllCharactersLodDistanceFactor`
* `SetAudioLanguage`
* `SetConfusionLevel`
* `SetDifficultyLevel`
* `SetFilterMessage`
* `SetForceCamIcoEnabled`
* `SetFullBodyAliases`
* `SetHideMparsInIconicMode`
* `SetIconicSelectionScoreCamBased`
* `SetIhmLanguage`
* `SetInstanceContext`
* `SetIntersceneVideo`
* `SetMainPad`
* `SetMegaVideoMode`
* `SetPauseMode`
* `SetProductionStoryboard`
* `SetRenderAllZones`
* `SetRootController`
* `SetSubtitleLanguage`
* `SetTimescaleActionDifficultyFactor`
* `SetTimescaleActionDifficultyMinLength`
* `SetUserActionDisabled`
* `SetUserMasterVolume`
* `SetUserMusicVolume`
* `SetUserSoundVolume`
* `SetUserVoiceVolume`
* `SetVariableBool`
* `SetVariableCRC32`
* `SetVariableFloat`
* `SetVariableInt`
* `SetVariableString`
* `SetWorldRunningContainersCount`
* `StopAllSequence`
* `StopAllSounds`
* `SwitchPauseGame`
* `TestExport`
* `TrophyFlush`
* `TrophyResetProtection`
* `TrophyUnlock`
* `UnactivateInterfaces`
* `UnloadCurrentAddon`
* `UnlockAllTrophies`
* `UnlockFrameRate`
* `WorldSetEntitiesCapsuleUpdateEnabled`

## 4. Methods observed on named receivers (census x class map)

### GAME_ENGINE_SERVICE (10)

* `ActivateObject`
* `DeactivateObject`
* `DestroyObject`
* `GetGlobalVariableInt`
* `HasGlobalVariable`
* `RegisterObject`
* `RegisterScriptEventOverride`
* `SetGlobalVariableInt`
* `UnregisterObject`
* `UnregisterScriptEventOverride`

### GC_FIND_LAST_MODIFIED_SAVE_CONTROLLER (1)

* `SetDirectory`

### GC_GUI_2D (2)

* `CallFunction`
* `CallFunctionWithVariables`

### GC_GUI_3D (1)

* `CallFunctionAdvanced`

### GC_LIGHT_BAR_CONTROLLER (1)

* `Stop`

### GC_ROOT_CONTROLLER (1)

* `GetRootController`

### GC_SCRIPT_CONTEXT (5)

* `FirstScriptEventOverride`
* `GetCurrentScriptEventOverrideFunction`
* `GetCurrentScriptEventOverrideObjectConte`
* `InstantiateObjectPack`
* `NextScriptEventOverride`

### GC_SCRIPT_EXPRESSIONS (1)

* `Evaluate`

### GC_STORE_TO_SAVE_CONTROLLER (1)

* `SetDebugName`

### GC_VARIABLE_CONTAINER (15)

* `AddVariableBool`
* `AddVariableString`
* `GetVariableBool`
* `GetVariableComInstance`
* `GetVariableFloat`
* `GetVariableGameObject`
* `GetVariableInt`
* `GetVariableString`
* `HasVariable`
* `SetVariableBool`
* `SetVariableComInstance`
* `SetVariableFloat`
* `SetVariableGameObject`
* `SetVariableInt`
* `SetVariableString`

### GCTRL_INPUT (1)

* `Start`

### GO_13fae23a56277b7e (1)

* `GetLabel`

### GO_43b016967f223e11 (1)

* `GetLabel`

### GO_4749ec15090353db (1)

* `GetCI`

### GO_5832932a5273cdd4 (1)

* `Activate`

### GO_b31ecf7d661f93b0 (1)

* `GetCI`

### GO_b82a91da76f2a792 (1)

* `GetCI`

### GO_e12ade4a54496728 (1)

* `GetLabel`

### GS_3D_ENGINE (16)

* `GetAllDisplayResolutionsString`
* `GetAmbientOcclusion`
* `GetDepthOfField`
* `GetDisplayQuality`
* `GetFrameRateLimit`
* `GetScreenSpaceReflection`
* `GetSubSurfaceScattering`
* `GetTextureFiltering`
* `GetTextureQuality`
* `SetDisplayMode`
* `SetDisplayResolution`
* `SetHDR`
* `SetMotionBlurQuality`
* `SetParticleQuality`
* `SetShadowQuality`
* `SetVSync`

### GS_ACHIEVEMENT (1)

* `Flush`

### GS_GAME_CONFIG (2)

* `SetCameraRemoveRollIco`
* `SetDifficultyParTimerFactor_1`

### GS_GLOBAL_VARIABLES (4)

* `AddVariableInt`
* `GetVariableInt`
* `SetVariableBool`
* `SetVariableInt`

### GS_GUI (1)

* `OverrideSubtitleOffsetMode`

### GS_INPUT (4)

* `ActivateObjectMappings`
* `ClearObjectMapping`
* `GetObjectID`
* `RegisterObjectMapping`

### GS_SAVE_SERVICE (1)

* `EnableCutsceneCheck`

### GS_TELEMETRY (3)

* `Bending`
* `LogFloat`
* `SceneStart`

### GS_TITLE_CERTIFICATE (1)

* `Initialize`

### GS_USER_ACTION_CONFIG (1)

* `GetMparCount`

### MESSAGE_SERVICE (1)

* `DispatchMessage`

## 5. Live engine behaviour (runtime mod findings)

These come from live mod probes (`mods/archive/probe_options*.lua`,
`mods/archive/unlock_fps.lua`), not the static census.

### 5.1 The frame-rate cap is a five-value enum; the PC menu exposes two
`GS_3D_ENGINE:GetFrameRateLimit` / `SetFrameRateLimit(<int>)` read/write the cap.
Measured live with VSync off (150-frame windows, FPS from `DBHook.log` stamps - see 5.5):

| setting | observed fps |
|---|---|
| 0 | 29.8 |
| 1 | 59.2 |
| 2 | 85.3 |
| 3 | 134.0 |
| 4 | 496.7 |

`SetFrameRateLimit` accepts `0-4`; any other value (5, 6, 16, 64, 144, ...) clamps
to `0`. The PC options menu offers only `0/1` (30/60). `GameManager:UnlockFrameRate()`
also uncaps (487 fps) and `LockFrameRate(<int>)` takes a number; **neither changes
the `GetFrameRateLimit` read-back** - they drive a separate runtime lock.

### 5.2 The pause menu drives that same lock - do not poll `UnlockFrameRate`
`GameManager` exposes both `LockFrameRate`/`UnlockFrameRate` and
`PauseGame`/`ResumeGame`/`SetPauseMode`/`SwitchPauseGame`, and the pause menu uses
the frame-rate lock. A mod calling `UnlockFrameRate()` every 600 frames **un-paused
the game by itself** while sitting in the menu (and left the pause music duck
stuck). There is no pause getter (`IsPaused`/`GetPauseMode` do not exist). A working
FPS-uncap mod therefore writes the cap *setting* once and never touches the runtime
lock (`mods/archive/unlock_fps.lua`).

### 5.3 `GameManager` volume API is inert in this build
`SetUserMasterVolume`, `SetUserMusicVolume`, `SetUserSoundVolume`,
`SetUserVoiceVolume` accept a value (tested `0`, `0.5`, `1` and `-80`..`100`) but
the matching `GetUser*Volume` getters read back `0` every time.

### 5.4 `QDT.COM_SOUND_MANAGER` is set-only
39 functions, all `[function]`, **no getters** (`CustomizeBusMixing`,
`GetNumChannels`, `LoadBank`, `PauseAll*`, `PostEvent*`, `PostTrigger*`,
`Register*RTPC`, `ResumeAllEvents`, `SetMasteringConfiguration`,
`SetPadSpeakerVolume`, `SetRTPC_*`, `SetState`, `SetSwitch_*`, `StopAllEvents`,
`StopEvent`, `Unregister*`). The only working volume path observed is
`SetRTPC_Global(<rtpc 228>, <float>)`, which is what the shipped audio-options
handler uses.

### 5.5 Measurement technique
The mod sandbox has **no clock** (`os.clock` is nil). Since 0.12.6,
`DBH.Perf.GetTimeMs()` provides a monotonic millisecond clock; older mods derive
FPS from `DBHook.log`, which stamps every line to 1 ms, so a mod that logs a
line every N frames yields `fps = N / (t2 - t1)`. Validated against the
`hello.lua` heartbeat (300 frames -> ~59.5 fps). `DBHook.log` is **truncated at
startup** (one file per run), so a fresh session starts from an empty file.

