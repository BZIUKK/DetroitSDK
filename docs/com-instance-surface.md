# COM instance surface

Reference for the object-side API that `CppCall(..., "GetCI")` returns. This is
the companion to [`lua-api-surface.md`](lua-api-surface.md) S4 and
[`script-model.md`](script-model.md) S3.3.

## Status

Observed on the retail build `1222140`, SHA-256
`ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`, with DBHook
`0.14.12`. The class list is the union of live probe runs V2-V5 and static
registry extraction. The CI method call census is static from the shipped
BigFile scripts.

The names and class IDs are stable. The per-run type numbers are probe-local and
are kept only to show how the list was assembled.

The exhaustive name-to-handler map is no longer hand-built: it is generated from
a Ghidra database by `tools/ghidra/ExportMethodTables.java` and
`tools/ghidra/merge_registrars.py`, and ships as
[`com-instance-methods.md`](com-instance-methods.md). That export covers 3,078
method rows over 315 classes and resolves 129 of the 150 CI method names the
scripts call, which is 99.7% of all CI call sites. This document keeps the
narrative, the mechanism and the curated tables; the reference file holds the
full list.

## What `GetCI` returns

`GetCI` is registered on `GAME_ENGINE_SERVICE`. Its registration docstring is:

> Get corresponding COM_INSTANCE (target object must contain a GC_COM_INSTANCE
> compatible component)

It is a generic component accessor, not a monomorphic method. The returned
object is a Lua full userdata whose class determines the method table:

| Offset | Meaning |
|---:|---|
| `+0x00` | Lua GC next pointer |
| `+0x08` | Lua type tag / marked |
| `+0x10` | metatable |
| `+0x18` | environment |
| `+0x20` | payload length, normally `8` |
| `+0x28` | class-specific handle |

The payload at `+0x28` is **not** a universal `COM_INSTANCE*`. Some classes store
a native C++ object pointer there and read a vtable from it; many store a
string, a Lua table, or another class-specific handle. Do not treat `+0x28` as
a generic native pointer.

Method dispatch is:

```text
ci:Method(...)
  -> userdata metatable.__index
  -> shared Lua function get_event(table, key)
  -> rawget(metatable, key)
  -> else native GetFunc(table, key)
  -> C method
```

`get_event` is a shared Lua function with no upvalues. `GetFunc` is native. The
per-class metatable is a Lua table of C functions, which is why metatable
patching works.

## Class registry

`FUN_140588fb0` is the class/base-object initializer. It is called from 486
factory sites. Each call supplies a class name and a 16-bit class ID:

```text
FUN_140588fb0(obj, "NAME", class_id, ?, object_size, factory, ?, base, flags)
```

It installs the object vtable, allocates the method array at `obj[0x40]`, and
stores the base class at `obj[5]`. Of the 486 xrefs, **476** name the class
inline and **5** pass the name through a `DAT_` pointer, so **481** resolve to a
`name -> class_id` pair. The other five xrefs are not class definitions:

| Xref site | Kind |
|---|---|
| `FUN_1405634A0` (`0x140563675`, `0x140563730`, `0x1405637B0`) | generic instance creator: looks a class up by name, creates it with `FUN_140562D30` if absent |
| `0x141FE3460`, `0x142B81E68` | data references, not procedures |

The five indirect names are `NODE` (`0x07D2`, `DAT_141DB1238`), `MESH`
(`0x07D9`, `DAT_141DA8D0C`), `MENU` (`0x10B0`, `DAT_141E47108`), `ANIM`
(`0x0FA2`, `DAT_141E5DDD8`) and `AREA` (`0x0FA0`, `DAT_141E5EC64`). The
registry spans IDs `0x0003` (`CATALOG`) through `0x4E23` (`COM_VIDEO_CATALOG`).

`_com_type` in `_create_controller_tables` is the same class ID. The embedded
scripts prove this, e.g. `GM_fMindPalace.lua` uses `4268` (`0x10AC`,
`SCRIPT_DELAY`), `4301` (`0x10CD`, `MESSAGE_CONTROLLER`) and `4673`
(`0x1241`, `PLAYER_INPUT_CONTROLLER`).

`GetType()` and `_nType` agree on every observed class. `GetID()` is `-1` for
controllers and negative for the direct interfaces, so it is not a class ID.

## Method registration and handler RVAs

The `obj[0x40]` array is allocated by `FUN_140588fb0`, but it is filled by
per-class registration functions. The `GAME_MANAGER` registrar is
`FUN_1407BD790` (`0x1407BD790-0x1407C1268`, 15,065 bytes). It creates 130
method/property descriptors; 76 are methods with a handler:

```text
LEA RCX, [name]        ; method name
CALL 0x140565F50       ; create descriptor
LEA R9,  [handler]     ; native handler
...
CALL 0x140558350       ; register method
```

The remaining descriptors are variables/properties registered through
`FUN_1405665B0` plus a getter (`FUN_140566090`) or setter (`FUN_140565FE0`),
so they have no per-method handler. A name registered repeatedly with different
type IDs is a typed overload set: the shared accessor dispatches on the argument
type instead of a per-method function pointer.

That is the *first* of three registration paths; see
[Registration APIs](#registration-apis) below.

Representative `GAME_MANAGER` handlers:

| Method | Handler RVA |
|---|---:|
| `PauseGame` | `0x1407C1CB0` |
| `ResumeGame` | `0x1407C2040` |
| `Pause_Internal` | `0x1407C1EA0` |
| `Resume_Internal` | `0x1407C2230` |
| `SwitchPauseGame` | `0x1407C23D0` |
| `SetActive` | `0x1407C2A90` |
| `LockFrameRate` | `0x1407C3370` |
| `UnlockFrameRate` | `0x1407C3490` |
| `RunLuaFile` | `0x1407C3E50` |
| `FrameRecorderStart` | `0x1407BD2A0` |
| `FrameRecorderSnapshot` | `0x1407BD3D0` |
| `FrameRecorderJSONSnapshot` | `0x1407BD500` |
| `FrameRecorderStop` | `0x1407BD630` |
| `AddBigFile` | `0x1407C9500` |
| `RemoveBigFile` | `0x1407C9670` |

`PauseGame`'s handler calls `FUN_1405665B0(0x1078)` (the `GAME_MANAGER` class
ID) and checks the class object's vtable at `+0x50`, confirming the method
belongs to `GAME_MANAGER`. It takes only the receiver context in the pseudocode;
the Lua-visible arity is `0`, from the static call census below.

The registrar is not unique: `FUN_140558350` has 2,593 registration xrefs.
A sequential sweep resolved 2,592 of them to **315 distinct registrar
functions**; one xref remains unresolved. The sample is consistent with one
registrar per class, and `FUN_1407BD790` is one of the 315. The grouping stage
is complete; the remaining work is mechanical:

1. Parse each registrar for the `LEA RCX,[name]` -> `CALL 0x140565F50` ->
   `LEA R9,[handler]` -> `CALL 0x140558350` triples.
2. Read the name strings and join the handlers to the runtime metatable names.
3. Associate each registrar with its class ID/name.

### Registration APIs

Three different calls register Lua-visible members. A name is a method only if
one of the first two forms binds a handler to it; the third form declares a
variable.

**A. Class registrar** — the form used by `FUN_140558350`:

```text
LEA RCX, [name]        ; name in RCX
CALL 0x140565F50       ; create descriptor
LEA R9,  [handler]     ; native handler
CALL 0x140558350       ; register method
```

Form A has two variants, read from the demo build with
`tools/scan_method_tables.py`:

- A near-twin of the register function serves 39 further sites, among them
  KERNEL, MATH and LOCALIZATION_CONTAINER. It is at `0x140558390` in the demo,
  next to the main one at `0x140558450`. Retail has the same pair at
  `0x140558290` and `0x140558350`; the near-twin has been confirmed against the
  retail executable.
- The compiler inlined the register call at some 300 sites. There is then no
  `LEA R9` for the method: the handler is stored at `+0x10` of a record on the
  stack whose `+0x00` is the descriptor. The next `LEA R9` belongs to an
  unrelated callback, so the first `LEA R9` after the descriptor is not a safe
  rule.

Most inlined registrations point at `0x140131250` (`XOR EAX,EAX` / `RET`), a
stub shared by 582 demo registrations: base-class `On...` callbacks and methods
that do nothing in that build.

**B. Framework registrar** — `FUN_14059E0D0`, used by the game-control
classes:

```text
LEA RDX, [name]        ; name in RDX, not RCX
LEA R8,  [paramdesc]   ; parameter/type descriptor, e.g. 0x141DE5960
LEA R9,  [handler]     ; native handler
MOV RCX, RDI           ; class/container
CALL 0x14059E0D0       ; register method
```

**C. Variable declaration** — `FUN_1405CA7B0`, a variable slot, not a method:

```text
MOV R8D, typeid        ; value type
LEA RDX, [name]
LEA RCX, [container]
CALL 0x1405CA7B0       ; declare variable
```

Handlers found only through form B: `SetVariableFloat` in `FUN_1404EA7D0`
(`0x1404DA7D0`), `FUN_14050E8E0` (`0x1404F66C0`), `FUN_1407D0200`
(`0x14078D820`) and `FUN_1407D2500` (`0x14078F290`); `SaveAttachments` and
`LoadAttachments` in `FUN_14043E440` (`0x140434660` for `SaveAttachments`).

Form B and C registrars are not class factories. Their callers are
game-control metadata setup functions, each carrying one class string, so
attribution goes `xrefs(registrar)` -> `resolve_containing_procedure` ->
`batch_decompile` the caller and read that string:

| Registrar | Setup function | Class string |
|---|---|---|
| `FUN_14043E440` | `FUN_140434450` | `GC_ANIMATION_SYSTEM` |
| `FUN_1407D0200` | `FUN_14078D5C0` | `GC_GUI_2D` |
| `FUN_1407D2500` | `FUN_14078EFD0` | `GC_GUI_3D` |
| `FUN_1404D24A0` | `FUN_14047E4B0` | `GCP_VARIABLE_ABC` / `GCP_VARIABLE_FLOAT` |
| `FUN_1404EA7D0` | `FUN_140476020` | `GC_VARIABLE_CONTAINER` |
| `FUN_14050E8E0` | `FUN_140486ED0` | `GS_GLOBAL_VARIABLES` |
| `FUN_1404D1810` | `FUN_14047E4B0` family | `GCP_VARIABLE_ABC` / `BOOL` |

These setup functions contain only `FUN_14059E0D0` and `FUN_1405CA7B0` calls —
no `FUN_140588FB0`, `FUN_140557E60` or `FUN_140588E20` — which is why the
`GC_*`/`GS_*`/`GCP_*` framework classes cannot be attributed through the class
registry.

### Scoped top CI-method handlers

The first scoped pass maps the highest-volume static CI methods. `Sites` is the
number of static `CppCall(...,"GetCI"):Method(...)` call sites in
`out/ci_calls.tsv`; `Registrar` is the containing class registration function.

A method name is **not** one handler. Each class registers its own handler for a
shared name, so a name resolves to one handler per class that declares it. This
is the concrete explanation for why `GetCI` looks monomorphic from the script
side but is not from the native side: the same Lua name dispatches to a
different native function per returned class.

`SetActive` (5,862 sites) declares handlers in twelve classes:

| Registrar | Class | Class ID | Handler |
|---|---|---:|---:|
| `FUN_14029C070` | `PARTICLE_COLLIDER` | `0x088E` | `0x14029D6D0` |
| `FUN_14029F360` | `PARTICLE_EMITTER` | `0x07E3` | `0x1402AA380` |
| `FUN_14070D170` | `SCRIPT_WIND` | `0x11BC` | `0x14070EC10` |
| `FUN_14075FB10` | `PREDICT_MOTION_TARGET_CONTAINER` | `0x101B` | `0x140760400` |
| `FUN_1407BD790` | `GAME_MANAGER` | `0x1078` | `0x1407C2A90` |
| `FUN_140878D00` | `ACTION3D_CONTEXT` | `0x1228` | `0x140879580` |
| `FUN_1408C8010` | `SCRIPT_ZONE` | `0x0FC5` | `0x1408C93B0` |
| `FUN_1409499F0` | `PLAYER_DEVICE_ABC` | `0x123F` | `0x140949BA0` |
| `FUN_1409EB550` | `CAMERA_POI_CONTAINER` | `0x0FCD` | `0x1409EBEC0` |
| `FUN_140AA14F0` | `OBSTACLE_CORRECTION` | `0x11D9` | `0x140AA2160` |
| `FUN_140B3DD80` | `RETICLE` | `0x0FFE` | `0x140B3E5E0` |
| `FUN_140CBFA30` | `TRAFFIC_MANAGER` | `0x109F` | `0x140CC12F0` |

The other high-volume names resolve the same way:

| Method | Sites | Registrar | Class | Handler |
|---|---:|---|---|---:|
| `InvokeFXEventNow` | 1,666 | `FUN_1401EBC60` | `ENTITY_ABC` (`0x07D6`) | `0x1401F11C0` |
| `InvokeFXEventNow` | 1,666 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` (`0x0FDA`) | `0x1408B1A20` |
| `InvokeFXEventNow` | 1,666 | `FUN_140A640F0` | *unattributed* | `0x140A681B0` |
| `SetMotionGraphFloatParameter` | 1,320 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` | `0x1408B6410` |
| `LockMotionGraphFloatParameter` | 1,062 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` | `0x1408B6640` |
| `ApplyShaderController` | 1,016 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` | `0x1408AFA50` |
| `Attach` | 827 | `FUN_140B1A690` | `CAMERA_SYSTEM_BANK` (`0x109E`) | `0x140B1DE50` |
| `FadeInMotionGraph` | 478 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` | `0x1408B78A0` |
| `GetName` | 356 | `FUN_14057E1E0` | `COMMUNICATOR` (`0x0001`) | `0x140583050` |
| `EnableTemporalMovieAnalysis` | 224 | `FUN_140749A00` | `CHARACTER` (`0x0FA6`) | `0x140758F30` |
| `SetTextureStreamingBias` | 222 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` | `0x1408B9AC0` |
| `SetVariableBool` | 204 | `FUN_14057E1E0` | `COMMUNICATOR` | `0x1405841A0` |
| `SetShaderControllerValue` | 198 | `FUN_140749A00` | `CHARACTER` | `0x140751860` |
| `ForceHighDef` | 178 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` | `0x1408B97F0` |
| `SetMotionGraphStateFromTags` | 133 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` | `0x1408B6E40` |
| `InvokeFxEvent` | 131 | `FUN_1408A0ED0` | `SCRIPT_ENTITY_ABC` | `0x1408B1CB0` |
| `ActivateFootLock` | 118 | `FUN_140749A00` | `CHARACTER` | `0x14074EA60` |

`Pause` (233 sites) and `Resume` (242 sites) each declare eleven and ten
handlers respectively, spread across the controller and movie registrars, and
are tabulated in `out/ci_top_handlers.tsv` rather than inlined here.

The three other high-volume short names resolve too, but they need byte search
rather than string search: `search_strings` returns nothing for names shorter
than five characters, so `Show`, `Hide` and `Stop` have to be found with a
NUL-terminated byte pattern. Each has exactly one real string start:

| Method | Sites | Registrars | Methods | Handler example |
|---|---:|---:|---:|---|
| `Show` | 3,556 | 8 | 5 | `SCRIPT_ENTITY_ABC` -> `0x1408A4DB0` |
| `Hide` | 3,220 | 7 | 4 | `SCRIPT_ENTITY_ABC` -> `0x1408A4C10` |
| `Stop` | 242 | 49 | 41 | `FUN_14025B2E0` -> `0x14025C360` |
| `Start` | 200 | 111 | 104 | `FUN_14044A8D0` -> `0x14044AC30` |

`Show`/`Hide` are the entity visibility pair and are registered side by side on
`SCRIPT_ENTITY_ABC` (`0x1408A4DB0` / `0x1408A4C10`) and on
`CAMERA_SYSTEM_BANK` (`0x140B1D540` / `0x140B1D6E0`). `Stop` is a controller
primitive with 41 per-class handlers spread across the controller registrars.
The `Stop` name string has 51 xrefs but only 49 registrars; the extras are
non-registrar tables (see below).
`Start` is the widest single name: almost every controller registers it, which
is why its 200 script sites fan out over 111 registrars.

Two high-volume names, `WatchEntityWithParams` (1,020) and `SetLocalOffset`
(296), register no single handler at all. Their registrar creates one descriptor
and then registers the same name repeatedly as typed overloads through the
shared setter `FUN_140565FE0`, with type IDs such as `0xFDA`, `0x0B` and `0x0D`:

```text
LEA RCX, [name] -> CALL 0x140565F50
  -> MOV ECX, type -> CALL 0x1405665B0 -> CALL 0x140565FE0   (repeated)
```

The native side dispatches these by argument type, so their "handler" is an
overload set rather than one RVA.

`SCRIPT_ENTITY_ABC` (`FUN_1408A0ED0`) dominates the entity-facing surface: it
owns most of the motion-graph, shader-controller and FX methods that scripts call
on a character.

### Second-tier CI methods

The next eighteen names (rank 26-43) were resolved the same way. Together with
the table above they cover roughly **93%** of all CI call sites.

The tail is a long one: **75** of the 150 names cover **99%** of the 25,604
static sites, and the remaining 107 names account for 991 sites (3.9%), about
nine sites each. Those are single-scene helpers — traffic, parking and zone
setters — so the mapped set above is the practical surface rather than a sample
of it.

| Method | Sites | Arity | Class / registrar | Handler |
|---|---:|---:|---|---:|
| `ActivateWatchWithParams` | 114 | 5 | `CHARACTER` | overload set |
| `HasTag` | 112 | 2 | `PEDESTRIAN_MANAGER` (`0x121E`) | overload set |
| `AddLocalVariableBool` | 103 | 2 | `COMMUNICATOR` (`0x0001`) | `0x140584D20` |
| `SetWatchTargetWait` | 102 | 2 | `CHARACTER` | `0x1407562C0` |
| `StopScript` | 102 | 0 | `SCRIPT_FUNCTION` (`0x113A`), `SCRIPT_TIMER` (`0x0FED`), `SCRIPT_ZONE` (`0x0FC5`) | `0x140700440`, `0x140706C50`, `0x1408CDBA0` |
| `SetWatchSourceWait` | 100 | 3 | `CHARACTER` | `0x140755BE0` |
| `AddRoadEx` | 91 | 6 | `TRAFFIC_MANAGER` (`0x109F`) | overload set |
| `SetVariableFloat` | 90 | 2 | `COMMUNICATOR` | `0x140584640` |
| `SetWatchTargetRaycast` | 83 | 1 | `CHARACTER` | `0x140756960` |
| `GetVariableBool` | 81 | 1 | `COMMUNICATOR` | `0x140583870` |
| `SaveAttachments` | 73 | 3 | `SCRIPT_ENTITY_ABC` (`0x0FDA`) | `0x1408B2F70` |
| `EnableMotionKit` | 69 | 1 | `SCRIPT_ENTITY_ABC` | `0x1408AA430` |
| `LoadAttachments` | 67 | 3 | `SCRIPT_ENTITY_ABC` | `0x1408B3200` |
| `ActivateWatch` | 61 | 1 | `CHARACTER` | `0x14074F800` |
| `DetachAll` | 58 | 0 | `SCRIPT_ENTITY_ABC` | `0x1408B2B30` |
| `UnsetCatalog` | 47 | 0 | `CHARACTER` | `0x140753110` |
| `SetRoadVehicleTypeBan` | 47 | 2 | `TRAFFIC_MANAGER` | `0x140CC6070` |
| `AddLocalVariableFloat` | 47 | 2 | `COMMUNICATOR` | `0x1405851C0` |

`SetVariableFloat`, `GetVariableBool` and `SaveAttachments` also appear in the
game-control framework registrars described under
[Registration APIs](#registration-apis), on their form-B handlers — the same Lua
name is reachable through more than one class family.

### Full maps for the two entity classes

Because those two registrars carry most of the entity surface, both were parsed
end to end instead of just for the top names:

| Class | Class ID | Registrar | Descriptors | Methods | Overload sets |
|---|---:|---|---:|---:|---:|
| `CHARACTER` | `0x0FA6` | `FUN_140749A00` | 107 | **74** | 15 |
| `SCRIPT_ENTITY_ABC` | `0x0FDA` | `FUN_1408A0ED0` | 139 | **115** | 18 |

Representative `CHARACTER` handlers: `Init` `0x140750030`, `SetCatalog`
`0x140752B20`, `SetNullCatalog` `0x140752F30`, `GetCatalog` `0x1407532F0`,
`AttachObjectToBodyNode` `0x1407503F0`, `DetachObjectFromBodyNode`
`0x1407515F0`.

Representative `SCRIPT_ENTITY_ABC` handlers: `GetNode` `0x1408A5FB0`,
`SetEntity` `0x1408A6150`, `SetPosition` `0x1408A6330` (three overloads),
`SetOrientation` `0x1408A6530`, `SetCurrentFrame` `0x1408A6800`, `IsPlaying`
`0x1408A73C0`, `PauseAnim` `0x1408A7860`, `ResumeAnim` `0x1408A7A10`,
`TeleportToAddress` `0x1408A7BC0`.

The property `type` column is a value type, not a size. It reuses the same class
IDs as the registry for object references and a small primitive range for the
scalars, e.g. `GetCatalog` -> `0x0003` (`CATALOG`), `SetEntity` -> `0x07D6`
(`ENTITY_ABC`), `DetachObjectFromBodyNode` -> `0x0FA5` (`SCRIPT_OBJECT`),
`TeleportToAddress` -> `0x0FE8` (`ADDRESS`), `0x000B` = bool, `0x000D` =
vector, `0x000E` = float, `0x0010` = string. This is independent confirmation
that `0x0FE8` is a real class ID, not a probe artefact.

Registrar-to-class attribution is now mechanical and complete for the sweep: take
the registrar's xrefs, resolve each to its containing procedure (the factory),
and read the `FUN_140588FB0` / `FUN_140557E60` / `FUN_140588E20` call inside it,
which carries the class name and 16-bit ID. There are three class initializers,
not one — `FUN_140588FB0` (486 xrefs), `FUN_140557E60` (59) and `FUN_140588E20`
(539) — so the 476-entry `FUN_140588FB0` table alone does not name every class.
This resolved all twelve `SetActive` registrars and all 47 registrars reached by
`Pause`, `Resume` and `Stop`.

Nine further functions initially looked like unnamed registrars because they
reference the name strings: `FUN_1404B8C80`, `FUN_1405D5DF0`, `FUN_1405DBD70`,
`FUN_140AA3B50`, `FUN_140F95C00`, `FUN_14048ACA0`, `FUN_1404EA140`,
`FUN_140725210`, `FUN_14094FF40`. They are not registrars: none contains a single
`CALL 0x140565F50` (descriptor creation) or `CALL 0x140558350` (registration),
and none has a `0x140558350` call site inside its body. They reference the names
in other tables — a per-index string switch (`LEA RAX,[name]` / `RET` runs, e.g.
`FUN_1405DBD70`) and the class-metadata table (`"GameControl"`, `"Base class for
controller components."`, `"Comment"`, `"Category"` in `FUN_14048ACA0`). Naming a
string is therefore not evidence of registering it; the `FUN_140565F50` /
`FUN_140558350` pair is the test.

The `Pause`/`Resume`/`Stop` group is the controller lifecycle trio, and the same
name resolves to a different handler in each controller class, e.g.
`SCRIPT_DELAY` `FUN_140704300` -> `0x1407048A0` (`Pause`), `SCRIPT_TIMER`
`FUN_140704C40` -> `0x140705DA0`, `SEQUENCE_CONTROLLER_PLAY` `FUN_140710C10` ->
`0x140712770`, `VIDEO_CONTROLLER` `FUN_14095BDD0` -> `0x14095B410`,
`WALLCLIMB_GOTO_CONTROLLER` `FUN_1409269E0` -> `0x140927150`, `STORYBOARD`
`FUN_140A0B080` -> `0x140A0C5A0`, `ENGINE_TEXTURE_VIDEO` `FUN_14025B2E0` ->
`0x14025C1A0`, `COM_VIDEO_INSTANCE` `FUN_140BDA930` -> `0x140BDACA0`,
`VARIABLE_CONNECTOR_CONTROLLER` `FUN_1404D9400` -> `0x1404DA0F0`.

The `GAME_MANAGER` map above is the proof of the pattern, not the full
1,416-method map.

## Direct `GetCI` interfaces

These are the five interfaces reached by `CppCall(<GO_*>, "GetCI")` in the
probes. Their class IDs come from the live metatable and the static registry.

| Probe type | Class ID | Class | Runtime methods | Own methods | Instance name |
|---:|---:|---|---:|---:|---|
| 14 | `0x1078` | `GAME_MANAGER` | 168 | 76 | `GameManager` |
| 15 | `0x0FE8` | `ADDRESS` | 60 | 22 | `AdMagazineHide` |
| 16 | `0x0FA6` | `CHARACTER` | 290 | 74 | `FakeCharacter` |
| 17 | `0x0FA5` | `SCRIPT_OBJECT` | 193 | 13 | `GM RelativeHandle` |
| 18 | `0x11DA` | `SCRIPT_LOCATOR` | 178 | 0 | `slGlobalWatchTarget` |

`GAME_MANAGER` is confirmed by the embedded script at `0x141DA51E0`, which does
`QDT.GAME_MANAGER.New("GameManager", 0)` and then assigns
`QDR.GameManager = QDR.GameManager.GetGameManagerById(0)`. Strings:
`GAME_MANAGER` `0x141E19518`, `GC_GAME_MANAGER` `0x141E198C8`,
`GAME_MANAGER_CFG` `0x141E23080`.

`AdMagazineHide`, `FakeCharacter`, `GM RelativeHandle` and
`slGlobalWatchTarget` are instance names, not class names. The class for
`0x0FE8` is `ADDRESS`, which resolves the last open ID from the probe:

- The factory `FUN_140A277C0` was found by byte-searching for the class ID
  immediate (`41 B8 E8 0F 00 00`, `MOV R8D, 0x0FE8`).
- It calls the **alternate** initializer,
  `FUN_140588E20(obj, "ADDRESS", 0x0FE8, ..., 0x150, FUN_140A26720)`, so the
  class never appears in the 486-xref `FUN_140588FB0` table.

That is the general explanation for attribution gaps: there are three class
initializers (`FUN_140588FB0` 486 xrefs, `FUN_140557E60` 59, `FUN_140588E20`
539), and only the first was tabulated.

### Own methods of the direct interfaces

Method counts in this table are runtime totals; the per-class registrar only adds
that class's own methods, and the rest arrive through the base chain passed as
the `base_class_id` argument of the initializer.

| Class | Factory | Registrar | Descriptors | Own methods |
|---|---|---|---:|---:|
| `GAME_MANAGER` (`0x1078`) | `FUN_1407BD670` | `FUN_1407BD790` | 130 | 76 |
| `ADDRESS` (`0x0FE8`) | `FUN_140A277C0` | `FUN_140A26720` | 30 | 22 |
| `CHARACTER` (`0x0FA6`) | `FUN_14074D350` | `FUN_140749A00` | 107 | 74 |
| `SCRIPT_OBJECT` (`0x0FA5`) | `FUN_1408994A0` | `FUN_140898DA0` | 14 | 13 |
| `SCRIPT_LOCATOR` (`0x11DA`) | `FUN_1408BD880` | `FUN_1408BD750` | 1 | 0 |

`ADDRESS` (`FUN_140A26720`, 972 instructions) registers 22 methods: `SetPosition`
`0x140A27FE0`, `GetPosition` `0x140A281E0`, `SetPositionX` `0x140A28400`,
`GetPositionX` `0x140A285F0`, `SetPositionY` `0x140A287C0`, `SetPositionZ`
`0x140A28B80`, `SetOrientation` `0x140A28F40`, `SetRoll` `0x140A29300`,
`SetHead` `0x140A296C0` and the matching getters.

`SCRIPT_OBJECT` (`FUN_140898DA0`, 410 instructions) declares its base as
`0x0FDA` (`SCRIPT_ENTITY_ABC`), size `0x918`, and registers 13 methods:
`SetCatalog` `0x140899980`, `GetCatalog` `0x140899BC0`,
`SetCurrentQdTransform` `0x140899EB0`, `GetCurrentQdTransform` `0x14089A460`,
`SetCloned` `0x14089A600`, `GetCloned` `0x14089A790`, `AttachCharacter`
`0x14089AE70`, `AttachObject` `0x14089B0B0`, `DetachCharacter` `0x14089B2F0`,
`DetachObject` `0x14089B560`, `SetBlockSilhouette` `0x14089B7E0`,
`GetBlockSilhouette` `0x14089B970`, `SetCurrentEntityCatalog` `0x140899730`.

`SCRIPT_LOCATOR` (`FUN_1408BD750`, 65 instructions) declares the same base
`0x0FDA`, size `0x898`, and registers **one descriptor, a property**. All 178
methods visible on `slGlobalWatchTarget` are inherited from
`SCRIPT_OBJECT`/`SCRIPT_ENTITY_ABC`. This is the cleanest statement of the rule:
a class's registrar adds only deltas, and the metatable count is the whole base
chain.

## Observed controller classes

These are the controller classes observed across probe runs V2-V5. The class
column is the `_prototypeName`/`_com_type` join, not the arbitrary Lua
controller key.

| Probe type | Class ID | Class | Methods |
|---:|---:|---|---:|
| 1 | `0x10CD` | `MESSAGE_CONTROLLER` | 49 |
| 2 | `0x10AC` | `SCRIPT_DELAY` | 57 |
| 3 | `0x1000` | `CHEAT_CODE_CONTROLLER` | 45 |
| 4 | `0x122E` | `SCRIPT_SOUND_CONTROLLER_POST_EVENT` | 61 |
| 5 | `0x1230` | `UI_EVENT_CONTROLLER` | 39 |
| 6 | `0x1212` | `INPUT_CLIENT_LOG_CONTROLLER` | 50 |
| 7 | `0x1180` | `INPUT_DEVICE_CONNECTION_CONTROLLER` | 54 |
| 8 | `0x1226` | `NETWORK_USER_CONNECTION_CONTROLLER` | 52 |
| 9 | `0x1227` | `NETWORK_CONTROLLER` | 49 |
| 10 | `0x1188` | `WARMING_CONTROLLER` | 48 |
| 11 | `0x10A2` | `VIDEO_CONTROLLER` | 54 |
| 12 | `0x4A3B` | `GAME_OBJECT_REGISTER_CONTROLLER` | 42 |
| 13 | `0x1241` | `PLAYER_INPUT_CONTROLLER` | 63 |
| 19 | `0x4A3E` | `GAME_OBJECT_ACTIVATE_CONTROLLER` | 42 |
| 20 | `0x1189` | `CONTROLLER_SYNC` | 57 |
| 21 | `0x127E` | `WAIT_STREAMING_CONTROLLER` | 39 |
| 22 | `0x115B` | `FADE_CONTROLLER` | 73 |
| 23 | `0x1219` | `TUS_LOAD_VUSER_DATA_FROM_SERVER_CONTROLLER` | 59 |
| 24 | `0x002B` | `VARIABLE_CONTROLLER` | 48 |
| 25 | `0x1247` | `UI_CONTROLLER` | 53 |
| 26 | `0x10C2` | `SEQUENCE_CONTROLLER_PLAY` | 85 |
| 27 | `0x1186` | `GRAPHIC_OPTIONS_CONTROLLER` | 39 |
| 28 | `0x4A3C` | `GAME_OBJECT_UNREGISTER_CONTROLLER` | 42 |
| 29 | `0x11A2` | `FOOTSTEP_SURFACE_CONTROLLER` | 61 |
| 30 | `0x1039` | `TUS_FRIEND_STATISTICS_CONTROLLER` | 58 |
| 31 | `0x123D` | `THOUGHT_LIST_CONTROLLER` | 53 |
| 32 | `0x1229` | `ACTION3D_CONTROLLER` | 51 |
| 33 | `0x0030` | `VARIABLE_CONNECTOR_CONTROLLER` | 47 |
| 34 | `0x1119` | `ANIM_SOUND_CONTROLLER` | 53 |
| 35 | `0x11F3` | `WATCH_ENTITY_CONTROLLER` | 96 |
| 36 | `0x003A` | `COM_INSTANCE_LIST_ITERATOR` | 42 |
| 37 | `0x1038` | `SEQUENCE_CONTROLLER_INSTANTIATE` | 51 |
| 38 | `0x10F5` | `UA_EVENT_CONTROLLER_MPAR` | 54 |
| 39 | `0x1147` | `SCRIPT_ENTITY_CONTROLLER_DISTANCE` | 75 |
| 40 | `0x1014` | `SCRIPT_ENTITY_ONSCREEN_CONTROLLER` | 64 |
| 41 | `0x0FE4` | `SCREEN_SELECTION_CONTROLLER` | 92 |
| 42 | `0x11E2` | `VIBRATE_CONTROLLER` | 68 |
| 43 | `0x0FAE` | `BLEND_CONTROLLER` | 48 |
| 44 | `0x10E3` | `SCRIPT_ENTITY_CONTROLLER_PLAY_CATT` | 198 |
| 45 | `0x0FB7` | `DISTANCE_TRACKER_CONTROLLER` | 54 |
| 46 | `0x1258` | `ROOT_AIM_CONTROLLER` | 58 |
| 47 | `0x1094` | `TRAFFIC_VEHICLE_EVENT_CONTROLLER` | 49 |
| 48 | `0x1235` | `TRAFFIC_SIGNALS_CONTROLLER` | 51 |
| 49 | `0x0FC0` | `DYNAMIC_POSITION_CONTROLLER` | 48 |
| 50 | `0x0FD9` | `DRONE_GOTO_PATH_CONTROLLER` | 51 |
| 51 | `0x1238` | `TIMED_ENTITY_VALUE_CONTROLLER` | 68 |
| 52 | `0x0FD4` | `CONTROLLER_ENTITY_GOTO_ADDRESS` | 83 |
| 53 | `0x0FDB` | `CAMERA_CHARACTER_COLLIDER_CONTROLLER` | 48 |
| 54 | `0x36B1` | `WAIT_IN_LINE_CONTROLLER` | 76 |
| 55 | `0x36B5` | `GATHERING_CONTROLLER` | 64 |
| 56 | `0x0FC6` | `SCRIPT_ENTITY_CONTROLLER_PLAY_ANIM` | 114 |
| 57 | `0x1239` | `TRAFFIC_PARKING_CONTROLLER` | 66 |
| 58 | `0x4A3F` | `GAME_OBJECT_DEACTIVATE_CONTROLLER` | 42 |
| 59 | `0x11EA` | `STAIRS_ZONE_CONTROLLER` | 68 |
| 60 | `0x1254` | `LOADING_CONTROLLER_CATALOG` | 51 |
| 61 | `0x0FEE` | `ROOMBA_CONTROLLER` | 71 |
| 62 | `0x1095` | `WHEELCHAIR_CONTROLLER` | 56 |
| 63 | `0x1206` | `IK_CONSTRAINT_CONTROLLER` | 78 |
| 64 | `0x122C` | `SCRIPT_SOUND_CONTROLLER_SOUND_BANK` | 39 |
| 65 | `0x0FE7` | `CONTROLLER_FOLLOW_HAND_IN_HAND_PLAYER` | 85 |
| 66 | `0x10CE` | `HAND_IN_HAND_CONTROLLER` | 108 |

All types share a base surface of roughly 40 methods: `AddLocalVariable*`,
`DumpVariables`, `FullDump`, `GetID`, `GetName`, `GetType`, `GetVariable*`,
`HasVariable`, `IsLoaded`, `Kill*`, `Load`, `SetInstanceContext`,
`SetRootController`, `Start`, `Stop`, `TestExport`, `__eq`, `__gc`,
`__index`, and `_nType`. The type-specific methods are the interesting part.

## Static CI method call census

`tools/qdlua/script_api.py` decodes calls on the result of
`CppCall(..., "GetCI")` in all three shapes the bytecode can produce:

```text
CppCall(obj, "GetCI"):Method(...)      -- colon form, receiver is implicit self
local ci = CppCall(obj, "GetCI")
ci:Method(...)                         -- colon form through a local
ci.Method(ci, ...)                     -- dot form, receiver is argument 1
```

Full scan of the shipped scripts:

- **25,604** static CI method sites.
- **150** distinct CI method names.
- **0** dynamic method names.

The dot form contributes **no sites**: the scripts always use the colon form
(receiver excluded from `Arity`), so the three shapes agree on the same census.
A CI row now also carries the `receiver` register tag of the expression passed to
`CppCall`, which separates a table expression (`tbl`), a call result
(`callresult`) and a named global (`g:Name`) — it is a script-side hint, not a
class, because the returned class is only known at run time.

Top CI methods by static site count (`Arity` is the Lua-visible argument count
excluding the receiver):

| Method | Sites | Arity |
|---|---:|---:|
| `SetActive` | 5,862 | 1 |
| `Show` | 3,556 | 0 |
| `Hide` | 3,220 | 0 |
| `InvokeFXEventNow` | 1,666 | 1 |
| `SetMotionGraphFloatParameter` | 1,320 | 2 |
| `LockMotionGraphFloatParameter` | 1,062 | 2 |
| `WatchEntityWithParams` | 1,020 | 8 |
| `ApplyShaderController` | 1,016 | 2 |
| `Attach` | 827 | 3 |
| `FadeInMotionGraph` | 478 | 1 |
| `GetName` | 356 | 0 |
| `SetLocalOffset` | 296 | 6 |
| `Stop` | 242 | 0 |
| `Resume` | 242 | 0 |
| `Pause` | 233 | 0 |

Arity is a property of the **name**, not of the class: all 25,604 sites across
all 150 method names use a single argument count per name (zero names have mixed
arity). The same `SetActive` is `1` argument whether it resolves to a
`GAME_MANAGER`, `RETICLE` or `TRAFFIC_MANAGER` handler. Native handler
signatures cannot supply this — handlers receive a dispatch context — so the
static call census is the arity source of record. Remaining arities for the
documented methods: `EnableTemporalMovieAnalysis` 1, `SetTextureStreamingBias`
1, `SetVariableBool` 2, `Start` 0, `SetShaderControllerValue` 2, `ForceHighDef`
1, `InvokeFxEvent` 3, `SetMotionGraphStateFromTags` 1, `ActivateFootLock` 1,
`AddIntersection` 3.

### Complete CI method list

All **150** names the shipped scripts call on a `GetCI` result, with static
site count and Lua arity (arguments excluding the receiver).

| Method | Sites | Arity |
|---|---:|---:|
| `SetActive` | 5,862 | 1 |
| `Show` | 3,556 | 0 |
| `Hide` | 3,220 | 0 |
| `InvokeFXEventNow` | 1,666 | 1 |
| `SetMotionGraphFloatParameter` | 1,320 | 2 |
| `LockMotionGraphFloatParameter` | 1,062 | 2 |
| `WatchEntityWithParams` | 1,020 | 8 |
| `ApplyShaderController` | 1,016 | 2 |
| `Attach` | 827 | 3 |
| `FadeInMotionGraph` | 478 | 1 |
| `GetName` | 356 | 0 |
| `SetLocalOffset` | 296 | 6 |
| `Resume` | 242 | 0 |
| `Stop` | 242 | 0 |
| `Pause` | 233 | 0 |
| `EnableTemporalMovieAnalysis` | 224 | 1 |
| `SetTextureStreamingBias` | 222 | 1 |
| `SetVariableBool` | 204 | 2 |
| `Start` | 200 | 0 |
| `SetShaderControllerValue` | 198 | 2 |
| `ForceHighDef` | 178 | 1 |
| `AddIntersection` | 162 | 3 |
| `SetMotionGraphStateFromTags` | 133 | 1 |
| `InvokeFxEvent` | 131 | 3 |
| `ActivateFootLock` | 118 | 1 |
| `ActivateWatchWithParams` | 114 | 5 |
| `HasTag` | 112 | 2 |
| `AddLocalVariableBool` | 103 | 2 |
| `SetWatchTargetWait` | 102 | 2 |
| `StopScript` | 102 | 0 |
| `SetWatchSourceWait` | 100 | 3 |
| `AddRoadEx` | 91 | 6 |
| `SetVariableFloat` | 90 | 2 |
| `SetWatchTargetRaycast` | 83 | 1 |
| `GetVariableBool` | 81 | 1 |
| `SaveAttachments` | 73 | 3 |
| `EnableMotionKit` | 69 | 1 |
| `LoadAttachments` | 67 | 3 |
| `ActivateWatch` | 61 | 1 |
| `DetachAll` | 58 | 0 |
| `AddLocalVariableFloat` | 47 | 2 |
| `SetRoadVehicleTypeBan` | 47 | 2 |
| `UnsetCatalog` | 47 | 0 |
| `SetIntersectionProbability` | 46 | 3 |
| `UnsetGenericMotionKit` | 45 | 0 |
| `SetWatchChestInfluence` | 44 | 2 |
| `RetriggerZones` | 40 | 0 |
| `StopWatchAllTargets` | 37 | 0 |
| `TeleportToAddressWithAnimPose` | 37 | 6 |
| `SetFromAddressWithOffset` | 36 | 7 |
| `EnableMeshStreaming` | 33 | 1 |
| `GetAddress` | 31 | 0 |
| `ForceFinish` | 26 | 0 |
| `GetEntity` | 26 | 0 |
| `GetCatalog` | 24 | 0 |
| `RemoveLocalVariable` | 24 | 1 |
| `SetNextSmartObjectFilter` | 23 | 2 |
| `BindSignalsPedestrianToTraffic` | 21 | 2 |
| `BindSignalsTraffic` | 21 | 2 |
| `GetVariableInt` | 21 | 1 |
| `AddOnScreenDebugOutput` | 20 | 1 |
| `AddTags` | 20 | 2 |
| `SetVariableInt` | 19 | 2 |
| `SetGMKSpeed` | 18 | 1 |
| `UnsyncMotionKit` | 17 | 0 |
| `AddLocalVariableInt` | 16 | 2 |
| `GetVariableFloat` | 15 | 1 |
| `Clear` | 11 | 0 |
| `UnmapHierarchy` | 11 | 0 |
| `BindSignalsPedestrian` | 10 | 2 |
| `Init` | 10 | 0 |
| `SetDiversityR` | 10 | 1 |
| `SetIntersectionCurveOffset` | 10 | 5 |
| `SetMaxSpawnPerLane` | 10 | 1 |
| `SetMaxVehicleCount` | 10 | 1 |
| `SetMinimalAnimation` | 10 | 1 |
| `SetVehicleSpawnTimer` | 10 | 1 |
| `Set` | 9 | 7 |
| `SetTrafficSignalType` | 9 | 2 |
| `TeleportToAddressWithAnimOffset` | 9 | 4 |
| `GetSystemLanguage` | 8 | 0 |
| `LoadDynamicChain` | 8 | 1 |
| `SetPdtCrossAllowedDuration` | 8 | 1 |
| `SetPdtCrossClearDuration` | 8 | 1 |
| `SetRoadSpawnPriority` | 8 | 2 |
| `SetSubtitleLanguage` | 8 | 1 |
| `AddLane` | 7 | 4 |
| `SetRandSpawnOnInit` | 7 | 1 |
| `AddLocalVariableString` | 6 | 2 |
| `GetWorld` | 6 | 0 |
| `SetVehicleFullspeedMax` | 6 | 1 |
| `SetVehicleFullspeedMin` | 6 | 1 |
| `SyncMotionKit` | 6 | 2 |
| `EnableDynamicChain` | 4 | 2 |
| `LockFrameRate` | 4 | 1 |
| `SetAlias` | 4 | 3 |
| `SetIhmLanguage` | 4 | 1 |
| `UnlockFrameRate` | 4 | 0 |
| `WatchAddressWithParams` | 4 | 8 |
| `GetDisplay` | 3 | 0 |
| `Move` | 3 | 4 |
| `SetAudioLanguage` | 3 | 1 |
| `SetParkingLaneAutoFillUp` | 3 | 3 |
| `SetParkingLaneParkStyle` | 3 | 3 |
| `SetParkingSpaceSize` | 3 | 3 |
| `SetPlayableCharacterNavigationOnRoads` | 3 | 1 |
| `SetPosition` | 3 | 3 |
| `SetVehicleCountAroundPlayerAngle` | 3 | 1 |
| `SetVehicleCountAroundPlayerDistance` | 3 | 1 |
| `SetVehicleInterruptionDistanceThreshold` | 3 | 1 |
| `SetVehicleInterruptionSpeedThreshold` | 3 | 1 |
| `ActivateWatchEx` | 2 | 2 |
| `AddParkingLane` | 2 | 5 |
| `GetGlobalPosition` | 2 | 0 |
| `HidePedestrians` | 2 | 0 |
| `ResumeGame` | 2 | 0 |
| `SetFromOffsetFromAddress` | 2 | 7 |
| `SetHead` | 2 | 1 |
| `SetOrientation` | 2 | 3 |
| `SetParkingSpaceSideBlocked` | 2 | 4 |
| `SetParkingSpaceTypeRestriction` | 2 | 3 |
| `SetVehicleDefaultWarningCooldown` | 2 | 1 |
| `AddBusParkingLane` | 1 | 5 |
| `CleanInterscene` | 1 | 0 |
| `DeleteDynamicChain` | 1 | 1 |
| `GetHead` | 1 | 0 |
| `GetPositionX` | 1 | 0 |
| `GetPositionY` | 1 | 0 |
| `GetPositionZ` | 1 | 0 |
| `GetShapeDirection` | 1 | 2 |
| `GetVariableString` | 1 | 1 |
| `HasVariable` | 1 | 1 |
| `Kill` | 1 | 0 |
| `MoveY` | 1 | 2 |
| `MoveZ` | 1 | 2 |
| `PauseGame` | 1 | 0 |
| `SetGMKContext` | 1 | 1 |
| `SetHierarchyLodDistanceFactor` | 1 | 1 |
| `SetLodBias` | 1 | 1 |
| `SetLodDistanceFactor` | 1 | 1 |
| `SetParkingLaneBlendToCenter` | 1 | 3 |
| `SetPlayableCharacterClearPathOnCrosswalks` | 1 | 1 |
| `SetSpeedVariableInertia` | 1 | 1 |
| `SetTriggerLoadigns` | 1 | 1 |
| `SetVehicleInterruptionEventGlobalCooldown` | 1 | 1 |
| `SetVehicleStuckDistanceThreshold` | 1 | 1 |
| `SetVehicleStuckEventGlobalCooldown` | 1 | 1 |
| `SetVehicleStuckSpeedThreshold` | 1 | 1 |
| `SetVehicleStuckWarningDelay` | 1 | 1 |
| `SetZoneType` | 1 | 1 |

The direct `CppCall` census is unchanged by this extension: **344,793** sites,
**183** distinct methods, **0** dynamic. The top entries remain `GetCI`
(60,061), `ActivateObject` (45,849), `RegisterObject` (27,169),
`InstantiateObjectPack` (27,167) and `RegisterScriptEventOverride` (26,872).

Run the CI census with:

```text
py -3 tools/qdlua/script_api.py cicalls --out out/ci_calls.tsv --top 30
```

## Clarification: `GenericGetCI`

`GenericGetCI` is an engine-internal generic variable accessor, not a
script-facing `CppCall` method and not a universal substitute for `GetCI`.

- String `GenericGetCI` at `0x141DF0BA8`; code reference `0x14055B072`.
- Paired with `GenericSetCI` at `0x141DF0BB8`; code reference `0x14055AFE0`.
- Registered by `FUN_14055AB30`, the generic variable-accessor initializer, with
  the rest of the `GenericGet*`/`GenericSet*` family.
- It reads a CI-typed value from a variable container; it does not resolve an
  object component.

The object-component accessor remains `GetCI`.

## Limitations and next work

- `0x0FE8` is `ADDRESS`, registered through the alternate initializer
  `FUN_140588E20` by factory `FUN_140A277C0`, so it is absent from the
  481-entry `FUN_140588FB0` table. `AdMagazineHide` is an instance name.
- The `FUN_140588FB0` registry is fully resolved: 481 named classes plus three
  generic instance-creation calls in `FUN_1405634A0` and two data xrefs.
- The 2,593 `FUN_140558350` registration xrefs are grouped into 315 registrar
  functions (2,592 covered), and every one of them is now parsed: the Ghidra
  export reads 3,078 method rows with 3,077 native handlers over 315 classes,
  resolving 129 of the 150 CI method names — 99.7% of CI call sites. Arity is
  settled for every name by the static call census. The twenty-one names that do
  not resolve are traffic-manager setters whose strings are absent from the
  executable, so they are not native method names at all. The full map is
  [`com-instance-methods.md`](com-instance-methods.md).
- Three registration APIs exist, not one: `FUN_140558350` (class registrars),
  `FUN_14059E0D0` (game-control framework registrars, name in `RDX` plus a
  parameter descriptor) and `FUN_1405CA7B0` (variable declaration, not a method).
  The `GC_*`/`GS_*`/`GCP_*` classes are only reachable through the second and
  third, which is why they do not appear in the 481-entry class registry.
- The map does not follow inlined registrations, nor all of those made through
  the near-twin register function (form A above). Read from the demo, 73
  class/name pairs are missing from classes it lists, 144 are listed as
  properties although a handler is registered, and 19 classes with methods have
  no method table. Five methods carry the address of the callback that follows
  them instead of their own handler: `CheckIfValidAndDumpReport`,
  `SetEnableCollision`, `NextExplicitByID`, `ImportGraphFromXml` (all the
  return-zero stub in the demo) and `AddEffector`. Regenerating it needs the
  exporter to read the inlined form; until then use
  `tools/scan_method_tables.py` on the executable.
- Seven classes it gives without a class ID have one in the demo:
  `VECTOR` `0x19`, `SCRIPT_EVENT_CONTROLLER` `0x1E`, `VARIABLE_CONTROLLER`
  `0x2B`, `VARIABLE_HARDCODED_CONNECTOR` `0x2C`, `VARIABLE_CONNECTOR_CONTROLLER`
  `0x30`, `VARIABLE_CONNECTOR_BANK_INSTANCE` `0x33` and
  `COM_INSTANCE_LIST_ITERATOR` `0x3A`. Every other shared class has the same ID
  in both builds.
- `search_strings` returns no hits for names shorter than five characters; use
  a NUL-terminated `search_bytes` pattern for names such as `Show`/`Hide`/`Stop`.
- The `Stop` name string `0x141DB1A80` has 51 xrefs but only 49 registrars. The
  extra two are non-registrar tables: per-index `LEA RAX,[name]` / `RET` string
  switches (e.g. `FUN_1405DBD70`) and class metadata (`FUN_14048ACA0` carries
  `"GameControl"`, `"Comment"`, `"Category"`). None of the nine functions
  previously listed as "unnamed" contain `CALL 0x140565F50` or
  `CALL 0x140558350`. Naming a string is not evidence of registering it.
- Registrar-to-class attribution uses the registrar's xrefs -> containing
  factory -> `FUN_140588FB0`/`FUN_140557E60`/`FUN_140588E20` name+ID call. All
  twelve `SetActive` registrars and all 47 `Pause`/`Resume`/`Stop` registrars
  are named.
- `WatchEntityWithParams` (1,020 sites) and `SetLocalOffset` (296 sites) register
  one descriptor per accepted argument type, so their native side is a typed
  overload set dispatched by the shared accessor rather than one handler RVA.
- Arity is taken from the static call census (`nargs` in `out/ci_calls.tsv`), not
  from the native handler signatures. Handlers receive a dispatch context, so
  their C prototype does not state the Lua argument count.
- The live probe covers 66 of 486 registered classes. The remaining classes are
  scene-specific; the static registry is the path to naming them.
- `FUN_140588fb0` names and IDs are not yet committed as a table file; they can
  be regenerated from the binary.

## Sources

- Live probe: `mods/archive/probe_ci.lua` (V5, archived).
- Static call decoder: `tools/qdlua/script_api.py`.
- Class registry: `FUN_140588fb0`, 486 xrefs, retail executable; alternate
  initializers `FUN_140557e60` (59 xrefs) and `FUN_140588e20` (539 xrefs).
- Registrar grouping: 2,593 xrefs to `FUN_140558350` -> 315 registrars.
- Full method-table export: `tools/ghidra/ExportMethodTables.java` (headless
  Ghidra) and `tools/ghidra/merge_registrars.py`.
- Method tables read from the executable, demo or retail:
  `tools/scan_method_tables.py`.
- Scoped handler rows: `out/ci_top_handlers.tsv` (regenerable artifact).
- `GetCI` registration: `FUN_140470540`, docstring at the `GetCI` string
  `0x141DD8884`.
- CppCall hook and owner handling:
  `src/DBHook/src/core/hooks.cpp`,
  `src/DBHook/src/core/cppcall_owner.cpp`.
- Script-side controller model: [`script-model.md`](script-model.md) S3.3.
- Live API inventory: [`lua-api-surface.md`](lua-api-surface.md) S4.
