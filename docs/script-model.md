# Script model — Detroit: Become Human (ICE engine)

Status: **Phase 1 complete** — string/bytecode model + Ghidra function model
recorded (S3.4); the frame dispatcher and Lua host are named and located. A
short Frida session confirmed the frame dispatcher dynamically.
Date: 2026-10-15
Target SHA-256: `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`

This document records the Phase 1 "script-model fingerprint": how scripting,
events and the frame loop work in the shipped ICE engine, and — the key open
question — **whether gameplay logic runs in Lua or in data-driven
storyboard/sequence controllers.** Findings are labelled with how they were
observed (string scan vs. Ghidra function analysis).

Address convention: image base `0x140000000`. For `.rdata`
(raw `0x18b4000` → VA `0x18b5000`), `VA = 0x140000000 + file_offset + 0x1000`.

---

## 0. Method

Static (REA Ghidra, `ephemeral-source-immutable`; Windows P0 rejects annotation):

1. `search_strings` for anchors → `xrefs` / `find_xrefs_to_name` to the code.
2. `analyze_function` + `procedure_pseudo_code` on anchor functions.
3. Independent cross-check: `tools/pe_report.py` and raw byte/string scans of
   the exe (no Ghidra), to pre-locate anchors and inventories.

Dynamic (REA Frida), used once to confirm the frame dispatcher: attach to the
live Steam build, read the runtime module base (the build is **relocated** —
ASLR — so all addresses are `module_base + RVA`), then a write-watch on the
scheduler's current-task dword trapped the dispatcher instruction
(`0x1405c41af` inside `FUN_1405c40a0`).

Note: Windows-Ghidra P0 cannot persist annotations. Names/notes here are
re-derived by signature at runtime (Phase 3 version DB), never trusted from the
database.

---

## 1. String anchors — all confirmed present (byte-scan evidence)

| Anchor | File offset | VA | Notes |
|---|---|---|---|
| `Lua 5.1` | `0x1e02a80` | `0x141E03A80` | Lua version banner |
| `lua_debug> ` | `0x1e02fc8` | `0x141E03FC8` | Engine Lua REPL prompt |
| `LUA_dummynode` | `0x1decb50` | `0x141DEDB50` | Lua 5.1 internal symbol-ish string |
| `@luna.lua` | `0x1d971a0` | `0x141D981A0` | chunk name for engine bootstrap script |
| `Immediate.lua` | `0x1da3b50` | `0x141DA4B50` | engine Lua support library |
| `runScript` | `0x1b69320` | `0x141B6A320` | script entry surface |
| `scriptFile` | `0x1b69d50` | `0x141B6AD50` | script load |
| `scriptName` | `0x1b6a0c8` | `0x141B6B0C8` | script id |
| `QDScript` | `0x1d97418` | `0x141D98418` | script object/type (5+ occurrences) |
| `GenericScriptOwner` | `0x1daf548` | `0x141DB0548` | script owner/registry |
| `GCP_SCRIPT_EVENT` | `0x1dcf9a8` | `0x141DD09A8` | central script event type |
| `FP_LUA_LISTENER` | `0x1da2bf5` | `0x141DA3BF5` | frame stage |
| `FP_LUALOG` | `0x1da2fee` | `0x141DA3FEE` | frame stage |
| `FP_GAMEMANAGER` | `0x1da2c3f` | `0x141DA3C3F` | frame stage |
| `FP_EVENTMANAGER` | `0x1da2be3` | `0x141DA3BE3` | frame stage |
| `COM_INSTANCE` | `0x1dbd1cc` | `0x141DBE1CC` | reflection model |
| `COM_SERVICE` | `0x1deca20` | `0x141DEDA20` | reflection model |
| `DXGI_Helper` | `0x1da3840` | `0x141DA4840` | dynamic-load DLL name (Phase 2) |

Not present as strings (expected): `lua_pcall`, `luaL_newstate`, `package.loaded`
— the Lua C API is statically linked and its symbols are stripped.

### Embedded Lua fragments (string evidence)

- `"LUA ERROR caught: " .. result) end end return result end` — an embedded Lua
  wrapper with `pcall`-style error handling.
- `function GenericFunctionToEvaluate() return (` — the engine **generates Lua
  source at runtime** to evaluate an expression, then calls it.
- `GenericFunctionToEvaluate`, `RunLuaFile`, `GetLuaMem` — binding/allocator
  names.
- Error strings: `Lua Compilation Error : `, `Lua compilation error!`,
  `Lua function expected`, `Lua memory allocation error!`.
- `Evaluate*` family (`EvaluateFloat`, `EvaluateInt`, `EvaluateBool`,
  `EvaluateString`, `EvaluateVector2/4`, `EvaluateQuaternion`, `EvaluateColor*`,
  `EvaluateAngle3D`, `EvaluateGameObject`, `EvaluateComInstance`) plus
  `hkbEvaluateExpressionModifier`, `hkbEvaluateHandleModifier` — a typed
  expression evaluator shared with Havok Behavior (`hkb*`).

---

## 2. Hypotheses

- **H1 — Lua host exists and is reachable.** ✅ **Confirmed (strings + Ghidra)**:
  Lua 5.1 banner, `luaopen_base`, the state allocator (`FUN_1406c0b00`), the
  `@luna.lua` bootstrap chunk, and the **Luna VM service** (`DAT_142a14978`) that
  owns the live `lua_State*` array (`+0x58`). The host is `FUN_140545380`
  (`VM::CreateState`), first called from the VM constructor `FUN_140542610`
  (see S3.4).
- **H2 — Gameplay is data-driven, Lua as glue.** 🟡 **Refined**: gameplay scripts
  *are* Lua (Luna templates/instances/controllers), but they are driven by the
  C++ frame pipeline (`FP_SCRIPTCONTROLLERS_*`, `FP_UPDATEVARIABLES_*`,
  `FP_EVENTMANAGER`) and backed by `COM_*` instances. Best hook points are the
  pipeline + event layers, with Luna as the script-facing surface.
- **H3 — `GCP_SCRIPT_EVENT` / script-event overrides are central.** ✅
  `_raise_user_event` + `ScriptEventOverride*` are confirmed in Luna; the native
  carrier is `DAT_142a14358` with registrar `FUN_14045e8a0` and accessor
  `FUN_1404341b0` (S3.4).
- **H4 — `GS_VM_SERVICE` wraps the scripting VM.** ✅ `GS_VM_SERVICE` is a
  concrete engine service object (`DAT_142a14110`, ctor `FUN_140486b00`,
  accessor `FUN_140486cc0`) sitting alongside the separate Luna VM service
  (`DAT_142a14978`). They are **two objects**: the `GS_*` service (engine
  lifecycle/restore) and the Luna VM (the Lua state owner).
- **H5 — One frame dispatcher iterates the `FP_*` table.** ✅ **Confirmed**:
  `FUN_1405c40a0(scheduler)` loops 144 task slots and runs each slot's callback
  list, where `scheduler = *(*(base+0x2A171E8)+8)`. Driven once per pump
  iteration by `FUN_1401352b0`. Verified dynamically (Frida write-watch). The
  `FP_*` names are the display table for the same 144 slots.

---

## 3. Findings

### 3.1 Frame pipeline — 145 stages observed (string evidence)

The names are stored as one delimited blob in `.rdata`. Full ordered list is in
Appendix A. Modding-relevant stages:

- **Time/dispatch:** `FP_TIME`, `FP_PRESENT`, `FP_COUNT` (sentinel).
- **Script layer:** `FP_SCRIPTZONES_SYNCHRO`, `FP_SCRIPTZONEMANAGER_UPDATE`,
  `FP_SCRIPTZONES_JOB`, `FP_SCRIPTENTITIES`/`FP_SCRIPTENTITYBEHAVIORS`,
  `FP_SCRIPTCONTROLLERS_JOB`, `FP_SCRIPTCONTROLLERS_SYNCHRO`,
  `FP_UPDATEVARIABLES_JOB`, `FP_UPDATEVARIABLES_SYNCHRO`,
  `FP_SCRIPTDISPLAY`, `FP_POSTSCRIPTDISPLAY`, `FP_POSTSCRIPT`, `FP_SCRIPTTEXT`.
- **Flow/narrative:** `FP_SEQUENCE`, `FP_STORYBOARD`, `FP_GAMEPLAY`,
  `FP_LUA_LISTENER`, `FP_LUALOG`.
- **Events:** `FP_PREEVENTMANAGER`, `FP_EVENTMANAGER`, `FP_POSTEVENTMANAGER`.
- **Input/UI:** `FP_PRE_INPUT`, `FP_INPUT`, `FP_PLAYERDEVICE`, `FP_GUI`,
  `FP_UI_BEGIN_FRAME`/`FP_UI_END_FRAME`, `FP_USERACTION_ICONICLOOP`,
  `FP_USERACTIONDISPLAY`.
- **World:** `FP_WORLD`, `FP_GAMEMANAGER`, `FP_GAMEOBJECTFACTORY`,
  `FP_LOADING_MANAGER`, `FP_LOADINGSTACK`, `FP_STREAMING_MANAGER_UPDATE`.

### 3.2 Service / system inventory (string evidence)

`GS_*` (engine services/global systems) — full list in Appendix B. Highlights:
`GS_GLOBAL_VARIABLES`, `GS_SAVE_SERVICE` (+ `SetScriptVersion()` failure
string), `GS_SEQUENCE`, `GS_VM_SERVICE`, `GS_SCRIPT*`, `GS_DIALOG_CONFIG`,
`GS_USER_ACTION_CONFIG`, `GS_ASSERT`-style services, `GS_INPUT`, `GS_GUI`.

`COM_*` (reflection / component model) — Appendix C. Highlights: attribute
containers (`COM_ATTRIBUTE_CONTAINER_ABC/VECTOR/DLIST`), `COM_INSTANCE*`,
`COM_RESOURCE`, `COM_SERVICE`, and typed catalogs (`COM_SOUND_*`,
`COM_VIDEO_*`, `COM_UI_MENU_RESOURCE`).

### 3.3 Embedded scripting runtime — **"Luna"** (`@luna.lua`)

A complete Lua 5.1 chunk is embedded in `.rdata`:

- File offset `0x1d97190`, VA `0x141D98190`, 13,528 bytes, source name
  `@luna.lua`.
- Header: `version=0x51 format=0 endian=little int=4 size_t=4 instr=4
  number=4 integral=0` → **`lua_Number` is a 4-byte float**, not a double.
  (Relevant if we compile our own Lua for the Phase 4 bridge — the ABI must
  match.)

Full prototype dump saved at `analysis/luna_lundump.txt`. The chunk defines the
global **`Luna`** runtime — the engine's Lua script layer. Recovered API:

**Templates (script classes)**
`Luna._create_template`, `_get_template`, `_delete_template`,
`_create_template_instance`, `_get_template_instance`,
`_delete_template_instance`; metatables `__template_metatable__`,
`__template_prototype__`, `__template_instance_protype__`; keys `_template_uuid`,
`_prototypeName`, `_runtime_id`, `_name`.

**Instances (live script objects)**
`_create_instance`, `_get_instance`, `_delete_instance`, `_set_behavior`;
`__key_instance_nodes__`, `_user_functions`, `__key_old_style_user_functions__`.

**Controllers (COM-backed)**
`_create_controller_table`, `_create_controller_tables`,
`_get_or_create_controller_com_instance`, `_destroy_controller_com_instance`;
`_context`, `_ciName`, `_com_type`; CppCall `GAME_ENGINE_SERVICE` →
`CreateController`, `SetInstanceContext`, `SetRootController`,
`DestroyController`, `GetRootController`; `GC_ROOT_CONTROLLER`,
`RootController`, `_get_next_available_context`.

**Function dispatch**
`QDR`, `QDScript`, `_call_internal_function`, `_call_user_function`;
error `" function not found on template instance "`, `__index`.

**Script events / overrides**
`_raise_user_event`, `_register_event_override`, `_unregister_event_overrides`;
CppCall `FirstScriptEventOverride`, `GetCurrentScriptEventOverrideFunction`,
`GetCurrentScriptEventOverrideObjectContext`, `NextScriptEventOverride`,
`UnregisterScriptEventOverrides`; `GC_SCRIPT_CONTEXT`.

**Variables** — CppCall `GAME_ENGINE_SERVICE`:
`HasVariable`, `HasGlobalVariable`, `AddGlobalVariableInt`,
`SetGlobalVariableInt`, `GetGlobalVariableInt`, `AddVariableString`,
`GetVariableString`; `GC_VARIABLE_CONTAINER`.

**Object lifecycle:** `DeactivateObject`, `UnregisterObject`, `DestroyObject`.
**Logging:** `print`/`tostring`/`table.concat`; prefix `ERROR > Luna.`.

Only **one** embedded chunk exists; `Immediate.lua` is referenced by name but
not embedded (it is loaded from the game's script database, i.e. the BigFile
container). No other `.lua` payloads are present in the exe.

**Why this matters:** gameplay scripts are Lua "templates" instantiated per
game object/context, and controllers are backed by `COM_*` instances via the
`CppCall`→`GAME_ENGINE_SERVICE` bridge. This is exactly the surface the Phase 4
`DBH` bridge should attach to (`_call_user_function`, `_raise_user_event`, and
the `GAME_ENGINE_SERVICE` CppCall dispatcher).

### 3.4 Function-level findings (Ghidra, session snapshot `DBH_ECF52321`)

All findings below are from the live Ghidra 12.1.4 analysis (93,979 procedures,
40,166 strings). Addresses are VAs (image base `0x140000000`). Names like
`FUN_*`/`DAT_*` are Ghidra placeholders; the identities in brackets are analyst
inferences from the code/strings and are re-derived at runtime by signature
(Phase 3 version DB), never trusted from the database.

**Lua 5.1 core — statically linked, stripped (`0x1406b0000–0x1406d0000`).**
Identified by walking `luaopen_base`:

| Ghidra | Inferred identity | Evidence |
|---|---|---|
| `FUN_1406ba730` | `luaopen_base` | pushes `"Lua 5.1"` + registers `_VERSION`, `assert`, `ipairs`, `pairs`, `newproxy` |
| `FUN_1406b3440` | `lua_pushlstring` | `(L, str, len)` then `lua_setfield(L, LUA_GLOBALSINDEX, ...)` |
| `FUN_1406b3fe0` | `lua_setfield` | `(L, index=-10002=LUA_GLOBALSINDEX, "name")` |
| `FUN_1406b3690` | `lua_pushcclosure`/`pushcfunction` | `(L, fnptr, 0)` |
| `FUN_1406b57a0` | `luaL_register` | `(L, "coroutine", &funcs)` |
| `FUN_1406b4750` | `luaL_loadbuffer` | `(L, &chunk, &{src,len})` then pcall |
| `FUN_1406b4640` | `lua_pcall` | `(L, 0, -1, 0)` after loadbuffer |
| `FUN_1406b2960` | `lua_settop` | `(L, ~(n))` |
| `FUN_1406b2cd0` | `lua_pushvalue` | `(L, LUA_GLOBALSINDEX)` |
| `FUN_1406c0b00` | **state allocator** (`lua_newstate`-shaped) | mallocs `0x268` via `FUN_1406b7540` (the allocator), fills the state struct, returns the pointer |
| `FUN_1406c01a0` | **Lua REPL** | prints `lua_debug> `, `loadbuffer`+`pcall`; **no callers** (debug entry, likely dead) |

`FUN_1406ba730` is called only from `0x140544860` (S below); `FUN_1406c01a0`
(the REPL) has **zero** callers — so the game does not use the interactive
shell, it is a leftover debug path.

**Luna VM service — the scripting VM.**
`FUN_140542610` is the VM-service constructor. It registers the debug names
`"LUA_dummynode"` and `"VM_SERVICE"` in the engine's global name table
(`DAT_142a14c80` count, `DAT_142a14d08` entries, `0x88` stride), allocates a
`0x708`-byte object through `FUN_140542270`, stores it in the **global
`DAT_142a14978`**, then calls `FUN_140545380` twice (two VM states/threads).

The VM manager object layout (observed):

| Offset | Meaning |
|---|---|
| `+0x54` | live state count (capped at `0x31` = 49) |
| `+0x58` | array of `lua_State*` (indexed by state slot) |
| `+0x1e8` | parallel array of per-state records |
| `+0x6c8` | cleared during construction |

- `FUN_140545380` = **VM::CreateState** — calls `FUN_1406c0b00` (new state),
  then `FUN_140544860` to register libraries, and appends the state to
  `DAT_142a14978+0x58`.
- `FUN_140544860` = **VM::RegisterLibraries(state)** — opens the standard
  libraries (`luaopen_base`, coroutine/table/string/math/random/debug; renames
  `gmatch`→`gfind`) and then registers the **full Luna C API** into that state
  and runs embedded Lua bootstrap (`print = function (txt) end`,
  `ShowTable = ...`, `TableSize = ...`, `function try(what) ...`).

Registered Luna C functions (name → handler), in order:
`getgccount`, `bitmask`, `assert`, `QDT_Error`, `QDT_Warning`,
`collectgarbage`, `GetLuaMem`, `NewOS`, `CreateController`,
`DestroyController`, `TryNewOS`, `HasHandle`, `Retrieve`, `RetrieveByName`,
`GetDbTypeFromName`, `GetDbIdFromTypeAndName`, `IsCompatible`, `NewSimpleType`,
`GetRegMetatable`, `WriteBufferToFile`, `ReadBufferFromFile`,
`SetUserDataMetatable`, `NewSimpleTypeFromBuffer`, `GetSimpleTypeBuffer`,
`GetFunc`, `CreateDynCommunicator`, `AddDynAttribute`, `AddDynAction`,
`AddDynEvent`, `AddDynEventParam`, `RegisterDynCommunicator`,
`UnRegisterDynCommunicator`, `SendEvent`, `ForceBreak`, `SetForceBreakOnAssert`,
`AddBreakpoint`, `GetBreakpointCount`, `RemoveBreakpoint`, `GetBreakpointInfo`,
**`CppCall`**, `ErrorHandler`.

- The **`CppCall` handler is `0x140549e90`** (a branch target reached via
  `lua_pushcfunction`; Ghidra has not split it into its own function). This is
  the native entry point for Luna's `CppCall("<SERVICE>", "<Method>", ...)`
  bridge — i.e. the Lua→C++ service dispatcher.
- `FUN_1406b2810` is a per-state setup helper called with the `lua_State*`
  (identity not yet pinned; not `luaopen_base`).

**`GS_VM_SERVICE` — engine-side VM service wrapper.**
- `FUN_140486b00` = constructor: allocates a `0x168`-byte object, sets vtable
  `PTR_FUN_141ddb3f0` (sit `0x14049d000…`), name `"GS_VM_SERVICE"`, stores it in
  global **`DAT_142a14110`**.
- `FUN_140486cc0` = name-keyed accessor (hashes `"GS_VM_SERVICE"`, walks the
  service hash table, returns `DAT_142a14110`) — i.e. `GS_VM_SERVICE::Get()`.
- Vtable entries observed: `0x14049d000`, `0x14049d0f0`, `0x14049d0c0`,
  `0x14049cf60`, `0x14049cfd0`, `0x14049d4b0`, `0x140469b10`, `0x14049d3e0`,
  `0x14013bc40`, `0x1404694e0`, `0x14049d5a0`, `0x1401311a0`, `0x140139ff0`,
  `0x14049d220`, `0x14049d1b0`, `0x140131250`, `0x1401876e0`, `0x14049d230`,
  `0x14049dda0`, `0x14045b480`, `0x14045e640`, `0x14049de60`, `0x14049e0e0`.

**Script events (`GCP_SCRIPT_EVENT`).**
- String `0x141dd09a8`; the class/type object lives at global **`DAT_142a14358`**.
- `FUN_1404341b0` = name-keyed **accessor** for `"GCP_SCRIPT_EVENT"`.
- `FUN_14045e8a0` = **registrar/constructor**: allocates `0x140` bytes, sets
  vtable `FUN_14045e850`, then writes `+0x27 = 0x78` (event payload/field size).
- Override methods exist both as engine strings
  (`0x141dd99d8…`: `RegisterScriptEventOverride`,
  `UnregisterScriptEventOverride(s)`, `FirstScriptEventOverride`,
  `GetCurrentScriptEventOverrideFunction/ObjectContext`,
  `NextScriptEventOverride`) and as Luna chunk strings (`0x141d9982d…`) — the
  Lua side calls the native side through `CppCall`.

**`GAME_ENGINE_SERVICE` — the `CppCall` target.**
- `FUN_140490a10` registers the `"Game engine main service"` / `"Game engine"`
  method table: `ActivateObject`, `DeactivateObject` (args typed via
  `FUN_14059e0d0`/`FUN_1402e0d40`), and the variable + script-event-override
  APIs. This is the native counterpart of Luna's
  `CppCall("GAME_ENGINE_SERVICE", …)` bridge.

**Frame dispatcher — CONFIRMED (`FUN_1405c40a0`).**
- Runtime-processing **scheduler object**: `scheduler = *(*(base+0x2A171E8)+8)`.
- `FUN_1405c40a0(scheduler)` iterates **144 task slots**
  (`while (i < 0x90)`), each `0x26` dwords. It writes the **current task index**
  to `scheduler[0]` (this is exactly the `dword` the WndProc overlay reads),
  keeps a **frame counter** at `scheduler[0x1564]`, and for each populated slot
  walks the registered callback list (`head = *(scheduler + idx*0x26 + 4)`),
  invoking every entry's virtual **`Run` at `vtable+8`** (plus per-slot helpers
  `FUN_1405c33d0`/`FUN_1405c3830`).
- The 144 slots map 1:1 to the 145 `FP_*` names (the last, `FP_COUNT`, is a
  sentinel) — so **the `FP_*` order is the per-frame task order**.
- **Sole caller:** `FUN_1401352b0` — the engine **main pump**
  (`CWinApp::Run`-style, reached via vtable; 0 direct callers) ⇒ one dispatcher
  pass per pump iteration.
- **Confirmed dynamically** (REA Frida, attached to the live game): a
  write-watch on `[[base+0x2A171E8]+8]` (scheduler object `0x80021c80`, thread
  `19008`) trapped instruction `0x1405c41af` inside `FUN_1405c40a0`.
- The `FP_*` **name list** (`FUN_1401310c0` → `DAT_142b45a00`, split from the
  `.rdata` blob at `0x141da3340`) is only a display table: the WndProc overlay
  (`FUN_140131410`, format `"Runtime processing (%.2fsec) - CurTask:%s -
  Loading stack:%d - %s"` at `0x141da4450`) indexes it by `scheduler[0]`
  via `FUN_1405a7ca0`. Profiler/timing counters live behind `[0x142a17650]`.
- Separately, `FUN_1401352b0` also submits the `"Immediate.lua"` job through
  `FUN_14055fca0`; the filename is a data reference only (not the Lua loader).

`DAT_142a14c70` is the engine allocator context used pervasively
(`FUN_1405a4520`/`FUN_1405a45c0`); `DAT_142b43ee0` holds the engine service
hash-table base (`+0x16588`/`+0x16590` bucket array for scripts, `+0x165b0`/
`+0x165b8` for the VM service).

### 3.5 Lua-surface cross-reference (Phase 4 recon, plan S7.7)

_Recovered clean-room from the shipped exe - no live game, no hooks, no
behaviour change. The authoritative name lists are the introspection tables in
`docs/lua-api-surface.md` S1 and S4; this section ties each name to an RVA in
the binary and to an image-unique signature, so the Lua surface observed at
runtime and the disassembly can be checked against one another._

**Where the names come from.** `FUN_140544860` (`VM::RegisterLibraries`, S3.4)
registers 41 C functions into Lua `_G` with
`lua_pushcclosure(L, handler, 0)` (`FUN_1406b3690`) followed by
`lua_setfield(L, LUA_GLOBALSINDEX /* 0xffffd8ee */, "name")`
(`FUN_1406b3fe0`). Three of those - `assert`, `collectgarbage`, `getgccount` -
are stock/runtime helpers and are excluded from S1, leaving 38 engine
functions. The two remaining S1 names, `GetGameManager` and `InvokeFXEvent`,
are registered separately by `FUN_140702d50`. The 43 `GAME_ENGINE_SERVICE`
methods are published by `FUN_140490a10` as
`FUN_14059e0d0(param_1, "Name", "desc", &handler)`.

**Signature policy.** Every recon anchor stores its RVA plus the *shortest
exact byte prefix at that RVA that occurs exactly once in the image* (mapped
`LOAD_LIBRARY_AS_IMAGE_RESOURCE`-style; uniqueness proven offline by
`tools/verify_anchors.cpp`, 16-69 bytes). The RVA is authoritative for this build
(SHA-256 key); the signature is the cross-build fallback and the self-check.
No non-unique signature was accepted, and no absolute VA is hardcoded: the
table stores `module_base + RVA`.

**Verification.** `tools/verify_anchors` resolves every named field anchor and
every table row through the real DBHSDK path (`ModuleImageSize` +
`ParseBytePattern` + `VerifyAnchor`/`ScanModule`), then re-locates each
signature with its RVA forced to 0. Result: **101/101 anchors resolve (83 recon +
18 hook anchors), all 97 signature-bearing anchors are image-unique, failures
0.** The two 0.8.0 additions are `lua_pushlstring` (`0x6B3440`) and the native
audio wrapper `FUN_1406aeca0` (`0x6AECA0`, `audio_post`).

**Three hook-driving signatures hardened** (plan S7.7). The `GCP_SCRIPT_EVENT`
registrar (`FUN_14045e8a0`) and accessor (`FUN_1404341b0`) and `SendEvent`
(`FUN_140549c30`) shared a *wildcarded* large-frame prologue with 263 / 295 / 9
other sites. Those wildcards are now replaced by the exact image-unique tail
(34 / 28 / 40 bytes); the associated hook behaviour is unchanged, only the
verify/fallback signature differs. The other 8 non-data fields were already
unique and are left byte-for-byte as they were.

**Confidence.** All 83 rows are RVA decompiler-confirmed *and*
signature-unique. Two RVA collisions are genuine registrations that reuse one
handler under several names: `QDT_Error`/`QDT_Warning` share the stock
`assert` handler `FUN_140547280`, and
`ForceBreak`/`SetForceBreakOnAssert`/`ErrorHandler` share the retail `return 0`
stub `FUN_140131250`.

**Out of scope / still unresolved.** `QDScript` class-method mapping (S2,
2,872 singletons) and the hot `GetCI` call (`docs/history/phase3-journal.md` S20) are
**not** part of this slice. `GetCI` is observed only on per-object `GO_*`
receivers (S4) with no single statically-readable handler, so it is left
explicitly unresolved rather than guessed.

#### 3.5.1 The 40 S1 engine C functions (name -> RVA -> signature length)

| Lua name | RVA | sig (B) | registered by |
|---|---|---:|---|
| `AddBreakpoint` | `0x5490D0` | 27 | `FUN_140544860` |
| `AddDynAction` | `0x549610` | 69 | `FUN_140544860` |
| `AddDynAttribute` | `0x548D10` | 41 | `FUN_140544860` |
| `AddDynEvent` | `0x549750` | 69 | `FUN_140544860` |
| `AddDynEventParam` | `0x549890` | 19 | `FUN_140544860` |
| `bitmask` | `0x547170` | 30 | `FUN_140544860` |
| `CppCall` | `0x549E90` | 16 | `FUN_140544860` |
| `CreateController` | `0x5460C0` | 16 | `FUN_140544860` |
| `CreateDynCommunicator` | `0x548BD0` | 32 | `FUN_140544860` |
| `DestroyController` | `0x546440` | 16 | `FUN_140544860` |
| `ErrorHandler` | `0x131250` | 18 | `FUN_140544860` |
| `ForceBreak` | `0x131250` | 18 | `FUN_140544860` |
| `GetBreakpointCount` | `0x549240` | 61 | `FUN_140544860` |
| `GetBreakpointInfo` | `0x549410` | 16 | `FUN_140544860` |
| `GetDbIdFromTypeAndName` | `0x5456B0` | 26 | `FUN_140544860` |
| `GetDbTypeFromName` | `0x545570` | 36 | `FUN_140544860` |
| `GetFunc` | `0x5458B0` | 23 | `FUN_140544860` |
| `GetGameManager` | `0x7C74E0` | 38 | `FUN_140702d50` |
| `GetLuaMem` | `0x547010` | 63 | `FUN_140544860` |
| `GetRegMetatable` | `0x548440` | 36 | `FUN_140544860` |
| `GetSimpleTypeBuffer` | `0x548590` | 31 | `FUN_140544860` |
| `HasHandle` | `0x546C80` | 23 | `FUN_140544860` |
| `InvokeFXEvent` | `0x217D30` | 32 | `FUN_140702d50` |
| `IsCompatible` | `0x545DF0` | 16 | `FUN_140544860` |
| `NewOS` | `0x545E60` | 43 | `FUN_140544860` |
| `NewSimpleType` | `0x547850` | 16 | `FUN_140544860` |
| `NewSimpleTypeFromBuffer` | `0x5486B0` | 16 | `FUN_140544860` |
| `QDT_Error` | `0x547280` | 25 | `FUN_140544860` |
| `QDT_Warning` | `0x547280` | 25 | `FUN_140544860` |
| `ReadBufferFromFile` | `0x547FF0` | 30 | `FUN_140544860` |
| `RegisterDynCommunicator` | `0x549A60` | 25 | `FUN_140544860` |
| `RemoveBreakpoint` | `0x549300` | 63 | `FUN_140544860` |
| `Retrieve` | `0x546880` | 16 | `FUN_140544860` |
| `RetrieveByName` | `0x546A10` | 38 | `FUN_140544860` |
| `SendEvent` | `0x549C30` | 40 | `FUN_140544860` |
| `SetForceBreakOnAssert` | `0x131250` | 18 | `FUN_140544860` |
| `SetUserDataMetatable` | `0x548570` | 16 | `FUN_140544860` |
| `TryNewOS` | `0x546600` | 33 | `FUN_140544860` |
| `UnRegisterDynCommunicator` | `0x549B50` | 61 | `FUN_140544860` |
| `WriteBufferToFile` | `0x547D90` | 22 | `FUN_140544860` |

#### 3.5.2 The 43 `GAME_ENGINE_SERVICE` methods (name -> RVA -> signature length)

| Method | RVA | sig (B) | registered by |
|---|---|---:|---|
| `ActivateObject` | `0x45D5E0` | 16 | `FUN_140490a10` |
| `DeactivateObject` | `0x45D5F0` | 16 | `FUN_140490a10` |
| `IsObjectActivated` | `0x45D600` | 16 | `FUN_140490a10` |
| `CreateObjectInstance` | `0x45D610` | 16 | `FUN_140490a10` |
| `CreateObjectInstanceEx` | `0x45D620` | 16 | `FUN_140490a10` |
| `DestroyObject` | `0x45D630` | 16 | `FUN_140490a10` |
| `DestroyAllObjects` | `0x45D640` | 16 | `FUN_140490a10` |
| `RegisterObject` | `0x45D660` | 16 | `FUN_140490a10` |
| `UnregisterObject` | `0x45D670` | 16 | `FUN_140490a10` |
| `IsObjectRegistered` | `0x45D680` | 16 | `FUN_140490a10` |
| `SetObjectMapping` | `0x45D690` | 16 | `FUN_140490a10` |
| `ClearObjectMapping` | `0x45D6A0` | 16 | `FUN_140490a10` |
| `ClearObjectMappings` | `0x45D6B0` | 16 | `FUN_140490a10` |
| `GetObjectFromComInstance` | `0x45D6D0` | 16 | `FUN_140490a10` |
| `TestObject` | `0x45D6E0` | 16 | `FUN_140490a10` |
| `GetObjectToTest` | `0x45D6F0` | 16 | `FUN_140490a10` |
| `RegisterScriptEventOverride` | `0x45D750` | 16 | `FUN_140490a10` |
| `UnregisterScriptEventOverride` | `0x45D760` | 16 | `FUN_140490a10` |
| `UnregisterScriptEventOverrides` | `0x45D770` | 16 | `FUN_140490a10` |
| `AddGlobalVariableBool` | `0x45D780` | 19 | `FUN_140490a10` |
| `AddGlobalVariableInt` | `0x45D7F0` | 19 | `FUN_140490a10` |
| `AddGlobalVariableFloat` | `0x45D860` | 16 | `FUN_140490a10` |
| `AddGlobalVariableString` | `0x45D8E0` | 16 | `FUN_140490a10` |
| `AddGlobalVariableComInstance` | `0x45D8F0` | 16 | `FUN_140490a10` |
| `AddGlobalVariableGameObject` | `0x45D900` | 16 | `FUN_140490a10` |
| `AddGlobalVariableVector4` | `0x45D910` | 16 | `FUN_140490a10` |
| `RemoveGlobalVariable` | `0x45D980` | 16 | `FUN_140490a10` |
| `HasGlobalVariable` | `0x45D9D0` | 16 | `FUN_140490a10` |
| `GetGlobalVariableBool` | `0x45DA10` | 23 | `FUN_140490a10` |
| `GetGlobalVariableInt` | `0x45DA70` | 24 | `FUN_140490a10` |
| `GetGlobalVariableFloat` | `0x45DAE0` | 23 | `FUN_140490a10` |
| `GetGlobalVariableString` | `0x45DB40` | 16 | `FUN_140490a10` |
| `GetGlobalVariableComInstance` | `0x45DB50` | 16 | `FUN_140490a10` |
| `GetGlobalVariableGameObject` | `0x45DB60` | 16 | `FUN_140490a10` |
| `GetGlobalVariableVector4` | `0x45DB70` | 23 | `FUN_140490a10` |
| `SetGlobalVariableBool` | `0x45DBE0` | 19 | `FUN_140490a10` |
| `SetGlobalVariableInt` | `0x45DC30` | 19 | `FUN_140490a10` |
| `SetGlobalVariableFloat` | `0x45DC80` | 19 | `FUN_140490a10` |
| `SetGlobalVariableString` | `0x45DCD0` | 20 | `FUN_140490a10` |
| `SetGlobalVariableComInstance` | `0x45DD20` | 16 | `FUN_140490a10` |
| `SetGlobalVariableGameObject` | `0x45DD30` | 16 | `FUN_140490a10` |
| `SetGlobalVariableVector4` | `0x45DD40` | 19 | `FUN_140490a10` |
| `GetGameDeltaTime` | `0x45DD90` | 16 | `FUN_140490a10` |

`sig (B)` is the length of the exact-prefix signature; the literal bytes live in
`kNamedAnchors[]` in `tools/recon_named_anchors.cpp` (tool-only, so the table is
not linked into `DBHook.dll`). The 43 methods are the
*complete* published table, a superset of the 10-method live census in
`docs/lua-api-surface.md` S4.

---

## 4. Hook-point shortlist (drives Phase 3/4)

_String-level, now upgraded with function evidence (S3.4)._

| # | Hook point | Address / global | Why |
|---|---|---|---|
| 0 | **Frame dispatcher** | `FUN_1405c40a0`, `scheduler = *(*(base+0x2A171E8)+8)` | one pass/frame over 144 tasks; per-task `Run` at `vtable+8`; ideal frame-tick + task-tap |
| 1 | `VM::CreateState` | `FUN_140545380` | captures every new `lua_State*` at creation |
| 1b | Luna VM manager `+0x58` | `[DAT_142a14978+0x58]` | live `lua_State*` array — read at any time (Phase 4) |
| 2 | `VM::RegisterLibraries` | `FUN_140544860` | run `DBH` registration right after the game's libs |
| 3 | `CppCall` handler | `0x140549e90` | the Lua→C++ service bridge (observe/redirect) |
| 4 | `GAME_ENGINE_SERVICE` registrar | `FUN_140490a10` | enumerate the CppCall-exposed methods |
| 5 | `GS_VM_SERVICE` ctor / accessor | `FUN_140486b00` / `FUN_140486cc0` | engine VM service object `DAT_142a14110` |
| 6 | `GCP_SCRIPT_EVENT` registrar / accessor | `FUN_14045e8a0` / `FUN_1404341b0` | script events (`DAT_142a14358`) |
| 7 | FP task-name list | `FUN_1401310c0` / `DAT_142b45a00` | display table for the 144 slots |
| 8 | Main pump | `FUN_1401352b0` | calls the dispatcher; app Run-level hook |
| 9 | Input | `FP_INPUT` / `FP_PLAYERDEVICE` tasks | input events (dispatch via #0) |

Chosen primary targets: **#0** for the per-frame tick, **#1/#1b** to obtain the
live `lua_State*`, then **#3** (`CppCall`) as the compromise point for a `DBH`
namespace without editing the game's own registrations.

---

## Appendix A — `FP_*` pipeline (145, observed order)

```
FP_LOAD_PLUGINS, FP_SERVICE_MANAGER, FP_AUTOREPLAY, FP_FX_CLOCK_MANAGER,
FP_WAIT_FOR_RENDER_QUEUE_FILL_CLOTH_BUFFER_SYNC_POINT, FP_CLOTH_FETCH,
FP_ANIMATION_SYNCHRO, FP_PHYSICS_MANAGER_START_CLOTH, FP_POSTANIMATION,
FP_PEDESTRIAN_UPDATE, FP_SCRIPTZONES_SYNCHRO, FP_UIMENUENTITYSYNC,
FP_UIMENUENTITYANIMATIONS, FP_PHYSICS_MANAGER_PRE_PHYSICS,
FP_PHYSICS_MANAGER_START_PHYSICS, FP_PRE_DISPLAY, FP_WAIT_RQ_IF_DISPLAY_CHANGE,
FP_UPDATE_CAM_VR, FP_TEST_VISIBILITY, FP_WAIT_FOR_RENDER_QUEUE,
FP_WAIT_FOR_SCALEFORM, FP_WAIT_FOR_GPU, FP_TIME, FP_START_BENCHMARK,
FP_MEASURE_BENCHMARK, FP_MEASURE_AUTODTECT_BENCHMARK,
FP_UPDATE_AMBIENCE_CONTROL_SHADERS, FP_UPDATE_SHADERS_CONTROLLER,
FP_COMPILE_SHADERS, FP_TAKESCREENSHOTS, FP_DEBUGHUD, FP_CHECK_DISPLAY_CHANGE,
FP_PHYSICS_MANAGER_SYNC_CLOTH, FP_UI_UPDATE, FP_ACTION3D_DEBUG_DISPLAY,
FP_UI_DISPLAY_QUAD, FP_STREAMING_MANAGER_UPDATE, FP_VIDEO_UPDATE, FP_DISPLAY,
FP_GLOBAL_ILLUMINATION_BAKE, FP_UI_BEGIN_FRAME, FP_VIDEO_DISPLAY_FULLSCREEN,
FP_UI_DISPLAY_FULLSCREEN, FP_VIDEO_DISPLAY_FULLSCREEN_FOREGROUND,
FP_UI_DISPLAY_FULLSCREEN_FOREGROUND, FP_PICKING, FP_UI_END_FRAME,
FP_DISPLAY_SCREEN_ZOOM, FP_DISPLAY_DEBUG_HUD, FP_UPDATE_DEBUG_HUD,
FP_PREPARE_DISPLAY_PAUSE, FP_SAVE_RENDERPASS, FP_POST_DISPLAY,
FP_PHYSICS_MANAGER_SYNC_PHYSICS, FP_PHYSICS_MANAGER_POST_SYNC_PHYSICS,
FP_PHYSICS_MANAGER_UPDATE_DEBUG, FP_PHYSICS_MANAGER_UPDATE_TIME,
FP_DYNAMICPOSITIONCONTROLLER, FP_PRE_INPUT, FP_NETWORK, FP_INPUT,
FP_LOADINGSTACK, FP_TRIGGER_FILTERS_UPDATE, FP_TRIGGER_DEFERRED_EVENTS,
FP_SCRIPTZONEMANAGER_UPDATE, FP_ZONE_SHAPE_APERTURE_UPDATE,
FP_WORLD_THREAD_WAIT, FP_OCCLUSIONGPQUERY, FP_ACTION3D_BEHAVIOR, FP_ACTION3D,
FP_MOVIE_JOB, FP_SOUNDMANAGER, FP_COLLISIONSOUNDMANAGER, FP_GUI,
FP_SCRIPTSOUNDMANAGER_OLD, FP_SCRIPTSOUNDMANAGER, FP_SCRIPTSOUNDMGR,
FP_SCRIPTSOUNDACOUSTICSMGR, FP_SCRIPTENTITYBEHAVIORS, FP_SCRIPTWIND,
FP_LOADING_MANAGER, FP_MOVIE_SYNCHRO, FP_SEQUENCE, FP_SCRIPTCONTROLLERS_JOB,
FP_UPDATEVARIABLES_JOB, FP_STORYBOARD, FP_GAMEPLAY, FP_SCRIPTTEXT,
FP_UPDATEVARIABLES_SYNCHRO, FP_PLAYERDEVICE, FP_PREEVENTMANAGER,
FP_ICONICMPARMANAGER, FP_SCRIPTCONTROLLERS_SYNCHRO, FP_EVENTMANAGER,
FP_LUA_LISTENER, FP_POSTEVENTMANAGER, FP_GAMEOBJECTFACTORY, FP_WORLD,
FP_GAMEMANAGER, FP_POSTSCRIPT, FP_VARIABLECONNECTOR_DEFAULT,
FP_WIND_MANAGER_START, FP_WIND_MANAGER_SYNC, FP_SOUND_RENDER,
FP_MOUSEMANIPULATORS, FP_PREDICT_MOTION, FP_POST_VARIABLECONNECTORS,
FP_PRE_VARIABLECONNECTOR_INTERNAL, FP_VARIABLECONNECTOR_INTERNAL_JOB,
FP_AI_CORE, FP_AI_SPATIALHASH, FP_AI_CORE_SYNCHRO, FP_AI_NAVLOCATION,
FP_AI_LOCOMOTION, FP_AI_FINALIZATION, FP_SOUNDCOMPONENT, FP_PREANIMATION,
FP_VARIABLECONNECTOR_INTERNAL_SYNCHRO, FP_UPDATE_AMBIENCE_CONTROL,
FP_ANIMATION_JOB, FP_MOTION_KIT, FP_PHYSICS_MANAGER_FIRST, FP_AI_TIME,
FP_SCRIPTZONES_JOB, FP_HIERARCHY_MAPPING,
FP_AFTER_PHYSIC_AND_BEFORE_EXPRESSION, FP_MOKIT_SYNC_POST_PHYSIC,
FP_CHARACTEREYEMANAGER, FP_BEFORE_SCRIPTDISPLAY, FP_DIALOGDISPLAY,
FP_WORLD_DEBUG_LOG, FP_SCRIPTDISPLAY, FP_POSTSCRIPTDISPLAY,
FP_USERACTION_ICONICLOOP, FP_USERACTIONDISPLAY, FP_DEBUG_2D, FP_IAMAPP,
FP_IAMLITE, FP_IAMBATCHER, FP_WORLD_THREAD_START, FP_LUALOG, FP_PRESENT,
FP_PROFILER, FP_TELEMETRY, FP_COUNT
```

## Appendix B — `GS_*` services (observed)

```
GS_3D_ENGINE, GS_ACHIEVEMENT, GS_ACTION_3D, GS_CAMERA_OCCLUSION_SERVICE,
GS_DIALOG_CONFIG, GS_DISPLAY, GS_FINALIZE_MANAGER, GS_GAMEPLAY_GRID,
GS_GAME_CONFIG, GS_GLOBAL_VARIABLES, GS_GUI, GS_INPUT, GS_MEMORY,
GS_MIND_PALACE_SERVICE, GS_OCCLUSION_QUERY, GS_PHYSICS_WORLD,
GS_PIGEON_SERVICE, GS_PLAY_GO_MANAGER, GS_REPLAY, GS_SAVE_SERVICE,
GS_SEQUENCE, GS_SOUND_SERVICE, GS_TELEMETRY, GS_THOUGHT_SERVICE,
GS_TITLE_CERTIFICATE, GS_TITLE_USER_STORAGE, GS_TRIGGER_SERVICE,
GS_USER_ACTION_CONFIG, GS_VM_SERVICE, GS_WIND_MANAGER
```

## Appendix C — `COM_*` reflection model (observed, 45)

```
COM_ATTRIBUTE_CONTAINER_ABC, COM_ATTRIBUTE_DLIST, COM_ATTRIBUTE_VECTOR,
COM_ATTRIB_ACTION, COM_ATT_DATA, COM_ATT_DATA_TYPE, COM_ATT_DYNAMIC,
COM_ATT_EXIST, COM_ATT_NAME, COM_ATT_TYPE, COM_CONT, COM_DATE_TIME,
COM_DESTROYER, COM_ID, COM_ID/id, COM_ID/type, COM_INSTANCE,
COM_INSTANCE_LIST, COM_INSTANCE_LIST_ITERATOR, COM_NBR_ATTRIBS, COM_NO_TABLE,
COM_RES, COM_RESOURCE, COM_SERVICE, COM_SOUND_*, COM_UI_MENU_RESOURCE,
COM_VERSION, COM_VIDEO_CATALOG, COM_VIDEO_INSTANCE, COM_VIDEO_RESOURCE
```
