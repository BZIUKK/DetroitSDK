# tools/ghidra/

Offline extraction of the COM-instance method tables from a Ghidra database.

The Lua-side surface is already decoded statically; this directory covers the
**native** side: which class registers which method name, and what handler RVA
that name maps to. Doing that by hand means inspecting ~315 registration
functions with ~3,000 descriptors. A Ghidra post-script does it in one pass and
writes tables that `tools/ghidra/merge_registrars.py` joins into documentation.

## Prerequisites

- Ghidra 11.x or newer. The export is a **Java** script, so it needs no Jython
  and no pip packages; Ghidra compiles it on demand. (Ghidra 12 dropped Jython,
  which is why this is not a `.py` script.)
- The retail executable, analysed once:
  `C:\Program Files (x86)\Steam\steamapps\common\Detroit Become Human\DetroitBecomeHuman.exe`
- Addresses in the tables are Ghidra image-base addresses and match the RVAs in
  `docs/com-instance-surface.md`, because the retail PE loads at `0x140000000`.

## First pass: import and analyse

`analyzeHeadless.bat` forwards its arguments through `%*`, which drops the quotes
of any argument that contains a space. Importing the game from its Steam path
therefore fails with `\Steam\steamapps\common\Detroit was unexpected at this
time`. Reach the executable through a junction, and put the whole call in a
`.cmd` file so the quoting itself is under control:

```cmd
mklink /J C:\dbh_exe "C:\Program Files (x86)\Steam\steamapps\common\Detroit Become Human"
```

```cmd
@echo off
"C:\ghidra_12.1.4_PUBLIC\support\analyzeHeadless.bat" ^
    "C:\Users\Komfig\ghidra_proj" DBH ^
    -import "C:\dbh_exe\DetroitBecomeHuman.exe" ^
    -scriptPath "C:\Users\Komfig\Documents\Programming\c++\DetroitSDK\tools\ghidra" ^
    -postScript ExportMethodTables.java "C:\Users\Komfig\Documents\Programming\c++\DetroitSDK\out" ^
    -analysisTimeoutPerFile 5400
```

Run it with `cmd /c <that file>`. The project directory must already exist;
`analyzeHeadless` creates the project itself but not its parent.

Analysis is the slow part (tens of minutes on a large executable). Do **not**
pass `-deleteProject`: the second and later runs reuse the database.

## Later passes: script only

```cmd
@echo off
"C:\ghidra_12.1.4_PUBLIC\support\analyzeHeadless.bat" ^
    "C:\Users\Komfig\ghidra_proj" DBH ^
    -process DetroitBecomeHuman.exe -noanalysis ^
    -scriptPath "C:\Users\Komfig\Documents\Programming\c++\DetroitSDK\tools\ghidra" ^
    -postScript ExportMethodTables.java "C:\Users\Komfig\Documents\Programming\c++\DetroitSDK\out"
```

That run takes seconds, so iterating on the parser is cheap.

## Outputs

| File | Contents |
|---|---|
| `ghidra_entries.tsv` | one row per registered name: `function api name kind handler types aux call_addr` |
| `ghidra_functions.tsv` | one row per registration function: descriptor/method/property counts |
| `ghidra_callers.tsv` | registration function -> referencing functions (the factory join) |
| `ghidra_classes.tsv` | factory -> class name, 16-bit class id and the exact `registrar` argument |

`api` is the registration path:

- `A` - class registrar, `FUN_140565F50` descriptor + `FUN_140558350` registration.
- `B` - game-control framework registrar, `FUN_14059E0D0`.
- `C` - variable declaration, `FUN_1405CA7B0` (a slot, not a method).

`kind` is `method` when the registration window found a `LEA R9,[handler]` or
reached the `FUN_140558350` registration call without one (the handler then sits
outside the window), `property` when the window ended at the descriptor call
with value types but no handler, `variable` for path `C`, and `descriptor` when
neither was resolved. Nothing is inferred beyond that: an unresolved row stays
visible instead of being dropped.

The `registrar` column of `ghidra_classes.tsv` is the strongest link between a
class and its methods: the class initializer takes the registrar as its sixth
argument, so a factory contains `LEA reg,[registrar]` followed by
`MOV [RSP+n],reg` before the call. That argument is validated against the
registry-function set before it is written, which is why 311 classes carry it.

## Merge into the documentation shape

```powershell
py -3 tools/ghidra/merge_registrars.py --ci out/ci_calls.tsv
py -3 tools/ghidra/merge_registrars.py --ci out/ci_calls.tsv `
    --doc docs/com-instance-methods.md
```

The first command writes `out/registrar_methods.tsv` (`class_id class_name
registrar name kind handler types sites arity`) and prints coverage: how many
registration functions got a class, how many names resolved, and the classes
with the most own methods. The second additionally writes the reference table
that ships in the repository. The merger lives here rather than in `qdlua/`
because it reads no Lua: the only qdlua artifact it uses is the census TSV that
supplies site counts and arity.

Rows with the same class and name are merged, and their value types are
collected, so a name registered once per accepted argument type shows up as one
row with a type list instead of several rows with the same handler. That is the
typed overload set described in `docs/com-instance-surface.md`. When the same
name has both a handler and a property registration, the row keeps the handler
and the type list, because the getter/setter pair shares the name.

Method arity is **not** taken from the native handler: handlers receive a
dispatch context, not the Lua arguments. Arity comes from the static call census
(`out/ci_calls.tsv`) joined by method name.

## Sanity checks

The hand-verified registrars are good regression targets. These are the counts
the retail build produces:

| Class | Registrar | Descriptors | Methods | Properties |
|---|---|---:|---:|---:|
| `GAME_MANAGER` `0x1078` | `0x1407BD790` | 129 | 95 | 17 |
| `CHARACTER` `0x0FA6` | `0x140749A00` | 107 | 77 | 27 |
| `SCRIPT_ENTITY_ABC` `0x0FDA` | `0x1408A0ED0` | 139 | 131 | 8 |
| `SCRIPT_LOCATOR` `0x11DA` | `0x1408BD750` | 1 | 1 | 0 |
| `ADDRESS` `0x0FE8` | `0x140A26720` | 30 | 26 | 2 |
| `SCRIPT_OBJECT` `0x0FA5` | `0x140898DA0` | 14 | 14 | 0 |

The method column counts every descriptor that carries a handler, so it is
larger than the "own methods" figure in `docs/com-instance-surface.md`, which
excludes repeated registrations of the same name. If `ghidra_functions.tsv`
shows very different counts for those six, the descriptor window in the script
needs widening before the rest is trusted.

## Measured result on the retail build

| Metric | Value |
|---|---|
| registration functions scanned | 2,268 |
| names registered | 6,720 |
| method rows | 3,078 (3,077 with a handler) |
| distinct handler addresses | 2,736 |
| classes with own methods | 315 |
| CI method names called by shipped scripts | 150, of which **129** resolve |
| CI call sites resolved | **25,515 of 25,604 (99.7%)** |

The twenty-one unresolvable names are traffic-manager setters
(`SetVehicleSpawnTimer`, `SetMaxVehicleCount`, `SetVehicleFullspeedMax`, ...).
Their strings do not exist in the executable at all - a memory scan for
`SetVehicleSpawnTimer` finds nothing while the same scan finds `SetActive` - so
they are not native method names. Either the shipped scripts call them on a
Lua-side wrapper or those call sites never succeed at run time. This is a
property of the game data, not a gap in the export.

## Known limits

- Registration functions reached only indirectly can miss the factory join; they
  are reported with an empty class instead of a guess. 61 of the 2,268 functions
  (433 method rows, mostly game-control framework registrars reached from setup
  functions rather than class factories) still have no class.
- A registrar referenced by more than one factory is attributed to the lowest
  factory address; shared registrars should be checked by hand if the class looks
  wrong.
- Path `B` exports the address of its parameter descriptor but does not decode
  it, so parameter types for framework methods are not in the export.
- Path `C` records a variable slot; it must not be read as a method.
- A function that merely mentions a name string is not a registrar, and the
  script never emits rows for one: a row requires an actual descriptor or
  registration call.
