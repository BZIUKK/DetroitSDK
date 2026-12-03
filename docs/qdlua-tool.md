# QDLuaTool — script extraction, decompilation, and injection

**Status (2026-12-01): M1 (settings-symbol lookup) done (S10); M2 (script-load
experiment) done — a live run confirms the shipped scripts load fresh through
`lua_load` (S11); M4 (add-a-script) done (S12); M3 (decompiler) done (S13);
M5 (replace-a-chunk) done — the engine runs a chunk built by our compiler
(S14); M6 (first real mod) done — `mods/archive/unlock_fps.lua` raised the
runtime frame-rate cap in a live run (see `docs/status.md`).**
This file is the author-side
toolchain plan. Current build state lives in `docs/status.md`, the hook framework
in `docs/hooks.md`, and the container/extraction findings in
`docs/bigfile-scripts.md`.

QDLuaTool is the **author-facing** tool for the game's shipped Luna scripts. It
turns the `BigFile` script bundle into **named, readable Lua source**, and turns
edited source back into a **loadable chunk** the engine accepts. It is *not* the
runtime mod loader — that is DBHook's LuaHost (`mods/*.lua`; see `docs/hooks.md`
S8) — and it does not hook the game itself.

## 1. Why it exists

Today the extraction path stops at **compiled chunks**:

- `BigFile_PC.idx` is id-addressed; there are **no filenames** (`docs/bigfile-scripts.md` S1).
- `tools/qdlua/extract_lua.py write` emits ~8.6k `*.luac` files named
  `{tag}Human Name`; each chunk carries its **source name** but not source text,
  and each script appears twice (body + a ~200-byte presence stub; S3).
- `tools/qdlua/lua51_lundump.py` parses a chunk into a prototype tree + constants (S4);
  it is a dumper, **not a decompiler**.

So an outside developer gets bytecode blobs plus a lookup table
(`tools/qdlua/script_api.py index`), not `.lua` files. QDLuaTool closes that gap
and provides the round trip.

## 2. Read path

```
BigFile_PC.idx
  -> name index        (script_api.py index: name/tag/uuid/type/entry/chunk/offset/size)
  -> chunk extract     (extract_lua.py: body chunk, stub skipped)
  -> decompile         (ours; S3 below)
  -> out/scripts/{tag}_<Human Name>.lua  +  out/scripts/manifest.tsv
```

The output is **name-addressed**: a developer picks a script by its recovered name
and gets a `.lua` file, not an offset. `out/` is already gitignored (`.gitignore`),
so extracted and decompiled content never enters the repository (S6).

## 3. The decompiler is ours (MIT-clean)

The engine ships a **non-standard 4-byte `lua_Number`** (standard Lua 5.1 uses an
8-byte double; `docs/bigfile-scripts.md` S3). `tools/qdlua/lua51_lundump.py` already
parses Lua 5.1 *with* that quirk and exposes a `Lundump`/`Proto` API.

**Decision: write our own Lua 5.1 bytecode -> source emitter on top of that
parser.** Rationale:

- **License.** The project is **MIT**. `luadec`-class decompilers are
  **GPL/copyleft** and cannot be bundled in an MIT repository; `unluac` is MIT but
  is Java and would still need work for the 4-byte-number ABI. Our own emitter has
  no third-party license at all and is correct by construction for the engine's
  number format.
- **ABI.** We control the 4-byte-number handling end to end (read *and* write), so
  a decompiled chunk and a recompiled chunk agree.

This is a bounded piece of work (standard `luadec`-style control-flow
reconstruction: `OP_*` dispatch, register/value tracking, upvalue and constant
emission) built on a parser we already own.

**The compiler side is not ours.** Lua 5.1 itself is **MIT**, so the write path
(S4) uses genuine Lua 5.1 (`luac`) built with `LUA_NUMBER=float` for compiling,
rather than reimplementing an emitter. Only the decompiler has no MIT option and
is written here. So the round trip is: *our* emitter (decompile) + *real Lua 5.1*
(compile).

## 4. Write path

```
edited out/scripts/<name>.lua
  -> compile to a Lua 5.1 chunk with 4-byte lua_Number
  -> round-trip check (decompile the result, diff against the source)
  -> hand the bytecode to the injector (S5)
```

The engine's Lua VM accepts our chunks unchanged because they are the same Lua 5.1
/ 4-byte-number ABI (`docs/bigfile-scripts.md` S8). The compiler is **genuine Lua
5.1** (`luac`) built with `LUA_NUMBER=float` (S3), so it is MIT-clean like the
rest of the tree. A round-trip self-check keeps a silent compiler mismatch from
producing a chunk the VM rejects at load time.

## 5. Injection: add first, replace later

Overriding a shipped script is a **runtime substitution at the engine's script-load
path**, not an archive rewrite — decided in `docs/bigfile-scripts.md` S8 (no spare
room: `padded_size == 0`; the `QZIP`/`SBCHK` header carries a check whose layout is
not decoded; the index is id-addressed and version-keyed).

Sequence the work **add-first**:

1. **Add a new script** — register one via the engine's own idiom
   (`QDR.Luna._create_template(uuid, tag, name, nodes, functions)` with
   `nodes = { GC_SCRIPT_CONTEXT = { OnRegistered=..., OnInit=..., OnUnregistered=... } }`,
   the shape every shipped script uses; `docs/bigfile-scripts.md` S4, proven in
   S12). This proves the script registry is reachable and that our chunks load at
   all, with a low blast radius.
2. **Replace a chunk** — substitute bytecode at the load path. This depends on the
   load-path experiment below (fresh-from-`BigFile` vs cached).

### The experiment that closes substitution

Hook the script-load path, log the resource id for one named script, and confirm
whether it is read **fresh** from `BigFile` (not from a cache/registry the bridge
cannot reach). Fresh -> substitution is a scoped hook. Cached -> the cache becomes
the substitution point. Either way it is a code hook, not an archive rewrite.

The load path is already localised: `runScript`/`scriptFile`/`scriptName`, the
`genericScriptOwner` registry (`docs/script-model.md` S1), the
`GenericFunctionToEvaluate` runtime compiler, and the `GameManager` methods
`AddBigFile`/`RemoveBigFile`/`AddContainer`/`RunLuaFile`.

## 6. Licensing and data handling (MIT)

- The repository is **MIT** (`LICENSE`; see `docs/status.md`).
  MinHook is **BSD-2** (`third_party/minhook/LICENSE.txt`) and is compatible.
- **No GPL/copyleft dependency** is introduced by this tool (S3).
- **Game-derived data is never committed.** The game's scripts are Quantic Dream's
  copyrighted content; extracted/decompiled/edited scripts stay under `out/`
  (gitignored), exactly like `game/`.
- Prior art (`Ekey/QD.BIG.Tool`, the `.idx`-rewrite randomizer) is **credited**, and
  the container reader is a clean reimplementation from the format description
  (`docs/bigfile-scripts.md` S1, `docs/history/DetroitSDK-Plan.md` S6).

## 7. CLI (planned) and GUI (later)

```
qdlua index     --idx game/BigFile_PC.idx            # name -> location
qdlua extract   --name "Amanda Garden Gameplay"      # -> out/scripts/*.lua
qdlua extract   --all                                # whole bundle + manifest.tsv
qdlua build     out/scripts/<name>.lua               # -> chunk (+ round-trip check)
qdlua inject    --name <name> --chunk <file>         # runtime substitution (S5)
```

A GUI, if built, wraps this CLI; the CLI is the contract. The entry point is
`tools/qdlua/`: `bigfile.py` and `extract_lua.py` read the container,
`lua51_lundump.py` parses chunks, and the rest of the package decompiles,
recompiles and verifies.

## 8. Milestones

| # | Milestone | Depends on |
|---|---|---|
| M1 | **Locate a settings symbol** in the extracted scripts (e.g. a framerate/settings name) to decide BigFile-script vs engine-side | name index (done) — **result in S10** |
| M2 | **Load-path experiment**: log the resource id for a named script; fresh vs cached | hook framework (done) |
| M3 | **Read path**: extract + decompile + `manifest.tsv` | M1 (informational), decompiler (S3) — **done, result in S13** |
| M4 | **Add-a-script spike**: register a new script; confirm it runs | M2 — **done, result in S12** |
| M5 | **Replace-a-chunk spike**: substitution at the load path | M2, M3 — **done, result in S14** |
| M6 | **First real mod** (the framerate example): behavior via an engine setter `CppCall` where one exists, UI option via add/replace | M4, M5 — **done, result in `docs/status.md`** |

M1 is deliberately first and cheap: a single name lookup decides which route the
first real mod takes.

**Suggested order: M1 -> M2 -> M4 -> M3 (thin) -> M5 -> M6.** M4 (add) is **not**
blocked by the decompiler: a brand-new script is authored and compiled, never
decompiled, so the add-first spike runs before the read path. Only M5 (replace a
shipped chunk) needs M3, and M3 can start thin (one script -> readable source)
rather than covering the whole bundle up front.

## 9. Open questions

- **Two script domains.** BigFile content scripts (overridable via the load hook)
  vs the engine's own `@luna.lua` runtime (compiled into the exe; the "census-only"
  setters `SetVSync`/`SetDisplayMode`/`SetHDR` that no shipped script names;
  `docs/bigfile-scripts.md` S7.3). A mod whose target is engine-side is **not**
  reachable by BigFile override and needs a different route.
- **Input.** A keybind route needs the input hook, which is only a Phase-1
  shortlist item (`docs/script-model.md` S4 #9) — uncharted; do not depend on it.
- **Decompiler completeness.** Lua 5.1 is the target; verify the emitter against
  the shipped bundle (decompile -> recompile -> byte-compare where possible).

## 10. M1 findings — the settings UI is a BigFile script (2026-10-18)

Looked up the framerate/settings symbols in the extracted `SCRIPT_COLLECTION`
(`extract_lua.py list --filter ...`; ~7 s per pass).

- The PC video-options UI is a shipped script:
  **`{996ef6cbd0b1d38d}GM fGestionOptions`** (entry 373171, fileID 971, chunk 0,
  offset `0x25`, 344,500 bytes, 4,834 string constants). It registers a
  `GRAPHIC_OPTIONS_CONTROLLER` (`InitializeOptions` / `ShowOptions` /
  `KillOptions` / `BackOptions`).
- Every video option is driven through `CppCall(GC_VARIABLE_CONTAINER, ...)`
  engine getters/setters: `GetFrameRateLimit`/`SetFrameRateLimit`,
  `GetVSync`/`SetVSync`, `GetHDR`/`SetHDR`, `GetDisplayMode`/`SetDisplayMode`,
  `GetResolutionScaling`/`SetResolutionScaling`, `GetBrightness`/`SetBrightness`,
  `GetCASSharpen`/`SetCASSharpen` and the quality getters/setters. Its UI string
  keys include `UI_MENU_OPTIONS_PC_FPSLIMIT_CHANGE`,
  `UI_MENU_OPTIONS_PC_VSYNC_CHANGE` and `UI_MENU_OPTIONS_PC_VIDEO_APPLY`.
- `SetFrameRateLimit` is also referenced by `MENU`, `MENU DEMO` and `FirstBoot`
  (the settings entry points).
- The framerate cap is the engine key **`FRAME_RATE_LIMIT`** in
  `game/GraphicOptions.JSON` (`GRAPHIC_OPTIONS.VIDEO_OPTIONS`). **No script names
  `FRAME_RATE_LIMIT`** (0 hits), so the JSON key is engine-internal — scripts
  drive the value only through the setters above. The engine owns and persists
  that JSON (it carries live `GPU_INFO`).

**Route decision (answers the S1 question):** the settings **UI is
BigFile-scripted**, so the add/override route applies to the menu; the option
**values are engine-side** (engine setters reached by `CppCall`). A "frame
unlock" mod therefore does **not** need a new setting — the FPS-limit option
already exists (`UI_MENU_OPTIONS_PC_FPSLIMIT_CHANGE`, `SetFrameRateLimit`) — so
the mod either calls `SetFrameRateLimit` or overrides `GM fGestionOptions`.
Inventing a genuinely **new** engine option would need engine-side support and is
out of reach of a BigFile-only mod.

**Target for M2:** `GM fGestionOptions` is the natural first named script to log
at the load path — self-contained and with an observable effect.

## 11. M2 — the script-load experiment (done: scripts load fresh)

M2 asks whether a shipped BigFile script is read **fresh** at load time (so a
substitution is a scoped hook) or handed to the VM from a cache/registry.

**Method.** DBHook detours the engine's `lua_load` (`0x6B4750`, a version-DB
anchor; see `docs/hooks.md` S3) and logs each load with its frame and, for a
binary chunk, the source name embedded in the chunk header (`{tag}Human Name`). A
BigFile script is loaded the `luaL_loadbuffer` way (`reader = getS`, `data =
LoadS{const char* s; size_t size}`), so the trace reads the loader's `data`
argument directly; the detour is a **function-entry** hook and runs the trace
under the crash guard, so a fault whose `RIP` is inside DBHook while reading
engine memory is trapped, not fatal (a fault that lands inside the CRT is
outside the guard's image range and still terminates the process). **The trace is opt-in since 0.9.0** (`trace_scripts=1` in `DBHook.ini`, or
`DBH_TRACE_SCRIPTS=1`): it detours a very hot loader and is not needed to play.
When enabled it is part of the hook mask (bit 64)
(`src/DBHook/src/event/script_trace.cpp`, `TraceScriptsEnabled`).

**Read it.** Enable the trace, launch the game and read `DBHook.log` (it lives in
the game directory):

```
type "C:\Program Files (x86)\Steam\steamapps\common\Detroit Become Human\DBHook.log"
```

Enable it with `set DBH_TRACE_SCRIPTS=1` (or `trace_scripts=1` in `DBHook.ini`),
or with `--hookmask` including bit 64.

By default only **named** chunks are logged — the engine's own per-boot
`SCRIPT_EXPRESSION_0x...` text loads (dynamic expressions, not `BigFile` content)
are skipped — and the per-load lines are capped at 8192. Set
`DBH_TRACE_SCRIPT_FILTER=<substring>` (case-insensitive) to log only names
containing it, uncapped — the way to watch one script directly, e.g.
`set DBH_TRACE_SCRIPT_FILTER=GestionOptions`. The whole-run load count is the
`luaLoads=` value on the shutdown line (`HookLuaLoadCount`) when the game exits
cleanly.

**Interpretation.**

- Target appears in a `scriptload` line around bootstrap -> it is read through the
  loader -> substitution is a scoped hook (**M5 viable**).
- Target never appears while other scripts do -> it came from a cache/registry the
  loader is not consulted for -> the cache is the substitution point.
- **No** `scriptload` lines at all -> the loader is not the path the engine uses
  for BigFile scripts; the probe needs a different anchor.

### 11.1 Result — a live run (2026-10-18)

With `DBH_TRACE_SCRIPTS=1` in the shipped build, DBHook logged a boot burst of
`scriptload` lines handing **named shipped scripts to the VM through `lua_load`**,
as binary chunks, all inside a ~75 ms window **before the first engine tick**
(every line `frame=0`). 160 of the first 512 logged loads were named scripts
(`GM_GameManagerOnInit`, `GM_GameManagerOnSceneLaunch`, `LoadingController`,
`GM_GCV_*`, `GM_fNav*`, `SOUND_*`, `Magazines`, ...).

So the engine reads the shipped scripts **fresh through the loader at load time**
— there is a reachable load-path substitution point and **M5 is viable**. The
run also showed two things the trace now handles:

- ~350 of the 512 loads were `SCRIPT_EXPRESSION_0x...` **text** loads — the
  engine's own dynamically-built expressions, not `BigFile` content. They are now
  skipped by default.
- The per-load cap (then 512) was reached before the M2 target appeared; a second
  run with the refined defaults captured it directly by name:
  `scriptload[734] frame=0 bytes=344500 chunk "{996ef6cbd0b1d38d}GM fGestionOptions"`
  — the byte size matches the extracted chunk (entry 373171, 344,500 bytes), so
  the loader receives the raw shipped chunk. The `luaLoads=` total was absent
  because the game was closed without a clean shutdown line.

## 12. M4 - the add-a-script spike (done: added handlers execute)

M4 asks whether a mod can add a script that the engine's Luna runtime accepts and
runs. It can. Three live stages, each a `mods/*.lua` spike in the shipped build:

1. **Reach the registry** (`mods/m4probe.lua`): `QDR.Luna` exposes
   `_create_template`, `_get_template`, `_delete_template`,
   `_create_template_instance`, `_get_template_instance`,
   `_delete_template_instance` as live Lua functions.
2. **Register + instantiate** (`mods/m4add.lua`): a 5-argument
   `_create_template(uuid, runtime_id, name, nodes, functions)` returns a template
   carrying our identity (`_uuid`, `_runtime_id`, `_name`), and
   `_create_template_instance(uuid, tag, <game object>)` returns a live instance
   on `QDR.GameManager`. Teardown leaves no residue.
3. **Run the handlers** (`mods/m4add.lua`, final form): with the shipped nodes
   shape, `OnRegistered`, `OnInit` and `OnUnregistered` all execute through Luna's
   own dispatch, and `_call_user_function` works once the instance carries a
   `_user_functions = { <handler> = <node> }` map.

### 12.1 How the runtime actually works

The engine's embedded `@luna.lua` (exe offset `0x1d97190`) was **disassembled**
with the new `tools/qdlua/lua51_disasm.py`; the handlers are not instance methods:

```lua
-- registration: both tables are stored raw
t._uuid, t._runtime_id, t._name = uuid, runtime_id, name
t.nodes = nodes          -- argument 4: node name -> handler map
t.functions = functions  -- argument 5: user-function map (usually empty)
t.instances = {}
QDR[uuid] = t

-- dispatch
Luna._call_internal_function(self, node_name, func_name)
  -> self.nodes[node_name][func_name](node, self)

Luna._call_user_function(self, func_name)
  -> self._user_functions[func_name] -> _call_internal_function(node_name, func_name)
```

`inst.__index` only delegates `nodes` / `functions` / `instances` to the template,
so `inst.OnInit` is **never** a field — reading it always returned nil, which is
what stalled the first two attempts. The correct shape is the shipped one:

```
nodes     = { GC_SCRIPT_CONTEXT = { OnRegistered=..., OnInit=..., OnUnregistered=... } }
functions = {}
```

`_set_behavior(self, behavior)` is template-side (`self.nodes = behavior`); it is
not reachable on an instance.

### 12.2 What this proves, and what it does not

Proven: a DBHook mod can register a brand-new template at runtime, instantiate it
on a real game object, and have its handler code execute through the engine's
dispatch path, with clean teardown. That closes M4 and is the mechanism the
add-first route (S5) needs.

Not yet proven: the **engine** calling those handlers on its own schedule (the
spike invokes the dispatcher directly, because a mod-registered template has no
shipped context driving it). That belongs to M5/M6, where a real script either
replaces a shipped chunk in a context the engine already advances, or is
registered under a context the engine polls. The `tag` is the instance key
(`template.instances[tag]`), so driving it is a matter of matching a real context
name once M5 puts us on the load path.

## 13. M3 - the decompiler (done: shipped chunks back to readable Lua)

`tools/qdlua/lua51_decomp.py` is the second half of the read path (S2): a clean-room
Lua 5.1 bytecode-to-source emitter written on top of the parser from S4. It adds
no third-party code, so the MIT constraint of S3 holds.

### 13.1 What it recovers

- statements and expressions: locals, assignments, arithmetic, concatenation,
  comparisons, `and`/`or` values, and unary `not`/`-`/`#`
- calls, including `obj:method(...)` and nested `CppCall(...)` argument lists
- table constructors, including named fields (`{ GC_SCRIPT_CONTEXT = ... }`)
- closures with their parameter names
- control flow: `if`/`elseif`/`else`, `while`, `repeat ... until`, numeric and
  generic `for`, and `break`

### 13.2 Debug info is reused

The shipped chunks still carry Lua debug info: every proto in
`GM fGestionOptions` has a line table and 336 of 337 have local names. The
parser now keeps both (`Proto.lines`, `Proto.locvars`), so the emitter prints
real identifiers and can annotate statements with `-- L<line>` (`--lines`).

That is why handler parameters come out as `Id, ThisObject, Context` instead of
`a1, a2, a3` - the names are recovered from the chunk, not guessed. It also
confirms the argument order noted in S12.

### 13.3 Validation

- Decompiling the engine's own `@luna.lua` reproduces the `__index` from S12.1
  exactly, including the duplicated `key == __key_instance_nodes__` test - an
  independent check of comparison polarity and chain folding.
- `GM fGestionOptions` (entry 373171, 344,500 bytes, 337 protos) decompiles to
  874 KB of Lua with no unhandled opcodes and no temporary placeholders.
- The M1 settings path is readable again:

```lua
CppCall(QDScript.GS_3D_ENGINE[""], "SetFrameRateLimit",
        CppCall(QDScript.GC_VARIABLE_CONTAINER[""], "GetVariableInt",
               "9cb15ea6-2945-4eb7-9ce2-6a5ade0f278c",
               QDScript.GO_5eedd0b7efaaa5c4[""]))
```

### 13.4 Known limitations

- `a, b = f()` on **existing** locals still renders as `a = f()` (the extra
  results are dropped); `local a, b = f()` declarations are folded correctly
  since 2026-11-09 (13.11).
- A local whose debug scope is empty - a function assigned at the very end of a
  chunk and never used after - is dropped from the output. The definition is
  dead code; no behaviour is lost.
- A table assigned to an existing local and then mutated renders as separate
  statements instead of one constructor.
- Only `or` chains are folded into a single condition; `and` chains spanning
  several tests stay nested `if`s.
- An `if` whose else branch only returns may show a bare `return`.

These are cosmetic or narrow. The replace path still needs care: a chunk
rebuilt from decompiled source is not automatically instruction-equivalent
(see 13.6 and 13.7), so a replacement must be validated against the original
before it ships - `qdlua.py verify` (13.9) does that comparison.

Round-tripping also exposes two *equivalent* renderings that a text diff still
shows: comparison operand order (`x > 0` vs `0 < x`) and empty-`if` layout
(`if X then` / `else` / `end` vs `if X then end`). Both compile to the same
behaviour; treat a round-trip diff as "inspect", not necessarily "broken".

### 13.6 Short-circuit initializers (`local x = a or b`) - fixed 2026-11-08

The emitter used to drop the assignment and print the *condition* instead:

```lua
-- bytecode shape:  local x = t[k] or t.Default
-- old output:      if _switch_table_[_switch_expression_] or _switch_case_ then
--                    _switch_case_(instance)          -- _switch_case_ is never assigned
```

This is the idiom the QD compiler emits for its `switch` construct, so the
lost initializer made every extracted switch read as a call to an undefined
global. Two defects fed it:

1. `cond_branch` (TEST/TESTSET) preferred the local's name as soon as its
   scope started at the test instruction. But that register still holds the
   *initializer value* at that pc; the name is not assigned yet. It now uses
   `test_operand()`, which returns the tracked register value for a local that
   starts exactly at `pc`.
2. `emit_if` merged the short-circuit pairs into the `if` condition and
   consumed the merge pc, where `declare` would have emitted `local x = ...`.
   It now detects that the tested register becomes a local at the merge pc,
   rebuilds the value from the pair operands (`or` when the first test jumps on
   true, `and` when it jumps on false), and emits
   `local name = <value>` before `if name then`.

TESTSET was also misclassified: `run()` treated it as a value instruction only
when `sbx == 0`, but sBx is meaningless for TEST/TESTSET and is never zero, so
`emit_if` hijacked it and `step()`'s pending-merge branch was dead. TESTSET now
always goes through `step()`, which produces `local x = a or b` /
`local x = a and b` again.

Validation (2026-11-08): `local x = a or b`, `local x = a and b`, `local x = a`,
`if a or b`, and the four-way switch all round-trip correctly. All 18 extracted
scripts that contained the broken switch idiom (44 sites, including
`ZInterrogationDoor`, `ZInterrogationChair`, `ZChoice`, `Storyboard map`,
`GM fGestionOptions`) now decompile to valid Lua with the case local declared
and zero occurrences of the old pattern.

### 13.7 Table constructors and duplicated calls - fixed 2026-11-09

Two more defects surfaced when a whole shipped script (`ZInterrogationDoor`)
was recompiled and its instruction stream diffed against the original. Both
were silent at the source level: the output looked plausible and compiled.

1. **SETLIST off-by-one.** `values(a, b, pc)` walks `b - 1` registers, which is
   right for `CALL`/`RETURN` (B counts the function plus arguments) but wrong
   for `SETLIST`, whose B *is* the element count. The last array element was
   always dropped: `{ "a", "b", "c" }` became `{ "a", "b" }`, and the game's
   `table.concat({ uuid, uuid })` sites became `table.concat({})`. `SETLIST`
   now asks for `b + 1` values (`b == 0` still takes the count from the next
   word).
2. **`consumed()` only looked one instruction ahead.** When a call result was
   used after some intervening `LOADK`s (the common
   `f(..., g(...))` argument shape), the call was emitted both as a statement
   *and* inline, so the callee ran twice. This duplicated
   `CppCall(..., "GetCI")` at 4 sites, `CppCall(..., "GetVariableInt", ...)` at
   6 sites, and - the dangerous one - `NewOS("", 4288, 6367/6370)`. `consumed()`
   is now a forward liveness scan: it walks until the register is read
   (consumed), overwritten, or the block ends, using a new `writes_reg()`
   helper. `reads_reg(TESTSET)` was also corrected to read B only.

Validation (2026-11-09): the recompiled `ZInterrogationDoor` was compared
instruction-by-instruction with the shipped chunk. Both have 138 prototypes
after the chunk wrapper and the injected helper; only 7 differ, all explained:
4 are the intended flag injection (body, `IF.Test`, the `topJauge_Hanksave`
case body, plus one upvalue-binding instruction in the switch table), 2 are
unused-result calls compiled as 0 rather than 1 result (C=1 vs C=2, with no
read of that register afterwards), and 1 is a constant-table reorder (same
values, shifted indices). Decompiling the recompiled chunk reproduces the
original source exactly except for the 3 injection hunks. The 18-script
corpus still decompiles to valid Lua.


### 13.8 Symbols: GUIDs and ids become names (2026-11-09)

The engine never stores `bHankHelpedInterrogation` next to
`5585cafa-d839-433c-b476-decbae0b0b6f` in a script; the script only has the
GUID. The display names live in the **GAME_OBJECT_GROUP** bank entries
(`type_id 0x4A38`), as text records:

```
<8-byte record id> 83 b5 83 5c 00 <u32 length> <UTF-8 text>
```

The record id printed as hex **in file order** (no byte reversal) is the id the
scripts and sequence conditions use. A UUID record is paired with the nearest
preceding identifier record (512-byte window), which is how
`5585cafa-...` -> `bHankHelpedInterrogation` and
`0f624035-...` -> `bConclusion1` are recovered. The bank stores both the
symbol id (`eb37453faa8dd51d`) and the GUID for the same variable, plus the
expression records (`a5b49b6ccb325e4a` = `(bHankHelpedInterrogation) == (true)`).

```
py -3 tools/qdlua/qdlua.py symbols build            # scan every 0x4A38 entry
py -3 tools/qdlua/qdlua.py symbols lookup bHankHelpedInterrogation
py -3 tools/qdlua/qdlua.py symbols lookup 5585cafa-d839-433c-b476-decbae0b0b6f
py -3 tools/qdlua/qdlua.py symbols lookup a5b49b6ccb325e4a
py -3 tools/qdlua/qdlua.py symbols stats
```

`build` writes `out/symbols/symbols.json` (gitignored, ~5 MB, built in about a
second). Current totals: 1,156 entries scanned, 146,852 text records, 46,039
ids, 28,284 GUIDs, 33,635 names. 1,179 names are ambiguous because the same id
is reused per scene (`!Unspawn01`); the first definition wins and the count is
reported. Records whose text starts with `QDR[` are compiler bookkeeping (about
45k of them) and are skipped. Scoped engine keys such as
`internalScriptVariable/<template-uuid>/OnEvent/sName` are reduced to their
leaf name.

The decompiler consumes the same table: every double-quoted literal containing a
GUID or 16 hex digits gets a `--[[name]]` comment appended, which is valid Lua
anywhere and cannot change behaviour. `decompile` builds the cache on first use
and degrades gracefully (`symbols: unavailable (...)`), and `--no-symbols`
turns the annotations off. Example from the shipped interrogation script:

```lua
CppCall(QDScript.GC_VARIABLE_CONTAINER[""], "GetVariableBool",
        "0f624035-37aa-4a2d-bf1c-5f922d82caa4", --[[bConclusion1]]
        QDScript.GO_b7ae6ac98f1eac10[""])
```

Not every id resolves. Some choice-condition entries are registry keys with no
text record of their own - the THANKS dead id `9b02d3a93db84d84`, the DESK id
`27b36cc0028cbc85` and the shared alias `f65f9b15b5a649a9` are examples. A raw
scan finds them only as references, never as definitions; `lookup` reports
`not found` and the decompiler leaves the literal bare.

### 13.9 `verify`: is the rebuilt chunk the same program? (2026-11-09)

Text diffs cannot answer that (13.4). `verify` compares the two chunks as
bytecode, prototype by prototype:

```
py -3 tools/qdlua/qdlua.py verify <original.luac> <rebuilt.luac> [--strict]
                            [--max N] [--no-diff] [--json PATH]
```

- Both chunks are loaded with `lua51_lundump`. A shipped chunk starts with a
  `CLOSURE 0 0 / CALL / RETURN` wrapper; that wrapper is stripped so it does not
  look like an extra prototype, since `luac` emits the main function directly.
- Prototypes are paired by `(numparams, is_vararg, nups, code_length)` with
  `difflib.SequenceMatcher`. Equal blocks keep their order; a replaced block is
  paired positionally; leftovers are reported as `only in original` /
  `only in rebuilt`.
- Each pair reports `numparams`, `is_vararg`, `nups`, `maxstack`, instruction
  count, constants (added/removed, or "same values, different order"), local
  names and upvalues. With the default diff it prints a unified listing of the
  disassembly, so a real code change is readable.

Exit code: 0 by default (the report *is* the output), 1 with `--strict` when
anything differs or cannot be paired, and 1 when prototypes remain unpaired on
both sides (the trees do not correspond). `--json` writes the same data for
scripting.

```text
original : orig_door.luac  (138 prototypes)
rebuilt  : ZInterrogationDoor.luac  (139 prototypes)
paired   : 138  (131 by code, 7 by shape)
changed  : 7
only in rebuilt : root.0
```

`roundtrip <chunk.luac>` is the stability test: decompile -> compile with
`build/luac-float/luac.exe` -> decompile again, and diff the two sources. It
prints the work directory and exits 1 on any text difference. For
`ZInterrogationDoor` it reports `round trip clean`; other scripts may show the
two equivalent rendering classes from 13.4. `verify` is authoritative for
"did I change the program", `roundtrip` for "is the source stable".

### 13.10 SEQUENCE parsing: choices and conditions (2026-11-09)

Choices do not live in Lua at all - they are records in a SEQUENCE
(`type_id 0x10C0`) container. `qdlua.py sequence` reads them, resolving ids
through the symbol table:

```
py -3 tools/qdlua/qdlua.py sequence info    <source>
py -3 tools/qdlua/qdlua.py sequence choices <source> [--name SUBSTR] [--json]
py -3 tools/qdlua/qdlua.py sequence strings <source> [--min N]
py -3 tools/qdlua/qdlua.py sequence find    <source> <16hex>
py -3 tools/qdlua/qdlua.py sequence hex     <source> <offset> <length>
```

`<source>` is a raw `.bin` (for example `out/police/seq_10168.bin`) or a
numeric BigFile fileID, which is looked up as SEQUENCE.

- `info` prints the `COM_CONT` magic, the five header words and the offsets of
  the embedded containers/records (`LOADCONT`, `SCRIPT  `, `SEQ_CHK_`,
  `SCPTCOND`, `MOV_MISC`, `MOVIEABC`, `MOV_ELEM`).
- `choices` finds choice tables by scanning **every 2 bytes** for a plausible
  `u32 count` followed by `count` x `(u32 name length, printable name,
  64-byte record with u64 index == i)`. The 2-byte stride is required: in
  `seq_10168` the count sits at `0x538e`, which is not 4-aligned. Tables nested
  inside an accepted table are skipped.
- A 64-byte record is `+0 u64 index`; then three slots of `u8 flag + 16-byte
  payload` at `+8`, `+25`, `+43`. Each payload holds two 8-byte ids in file
  byte order. The last 4 bytes of the record are padding. A non-zero flag means
  the slot is in use.
- `find` searches both orientations (file order and reversed) and prints the
  offsets, which is how patch targets are confirmed; `hex` dumps raw bytes.

```text
@0x538e count=4 [X0302C_HANK_PARTNER_PC_CHOICE02] records 0x5392..0x553d
  0 TEAMMATES @0x53bf
  1 DESK     @0x5427  A f65f9b15b5a649a9 27b36cc0028cbc85
  2 THANKS   @0x5491  C f65f9b15b5a649a9 9b02d3a93db84d84
  3 POSITIVE @0x54fd
```

The THANKS condition id is the second half of slot C (`0x54c5`), which is
exactly the offset `docs/sequence-patch.md` rewrites. `find` confirms it, and
`choices --json` gives the same data to a script. Symbols make the difference
visible: `a5b49b6ccb325e4a` resolves to
`(bHankHelpedInterrogation) == (true)`, while the dead id does not resolve at
all - the reason the shipped condition never completes.

### 13.11 Chunk-wrapper detection and multi-result declarations (2026-11-09)

Two more defects, both found by the new self-test:

1. **The chunk wrapper was matched too loosely.** Shipped chunks begin with
   `CLOSURE 0 0; CALL 0 1 1; RETURN` and the decompiler unwraps them. The test
   was "starts with CLOSURE and has at most four instructions", which also
   matches a genuine main chunk such as
   `local function f(a) if a then end end` (`CLOSURE 0 0; RETURN`). That chunk
   was decompiled as the *closure body* instead of the chunk. The wrapper test
   now also requires the following `CALL` with `A == 0`. The same fix is in
   `verify.py`, which strips the wrapper before comparing trees.
2. **`local a, b = f()` dropped `b`.** The call stores a `Multi` in `R[a]` and
   nothing in `R[b]`, so `declare` emitted `local a, b` and then `a = f()` -
   `b` always nil. It now detects a `Multi` initializer whose following locals
   have no value and emits a single `local a, b = f()`, letting Lua assign the
   extra results. Assignments to *existing* locals are still lossy (13.4).

Validation: `local function f(a) if a then end end` now decompiles to the
function (was empty), and `local a, b = f()` keeps both names. The shipped
`ZInterrogationDoor` source is byte-identical to the previous decompile apart
from the injection hunks.

### 13.12 Self-test (2026-11-09)

```
py -3 tools/qdlua/qdlua.py selftest [--verbose]
```

Runs the regression suite for the stack, with no fixed paths besides the
repository:

1. Eight decompiler fixtures (switch initializer, `local x = a or b`,
   `local x = a and b`, empty `if`, empty `if` inside a function, table
   constructors, inline nested calls, multiple results). Each fixture is
   compiled with `build/luac-float/luac.exe`, decompiled, checked for the
   construct the emitter used to lose, and the recovered source must pass
   `luac -p`.
2. An annotation fixture: a GUID-bearing `CppCall` must gain the
   `--[[bHankHelpedInterrogation]]` comment, must not leak a Python `None`, and
   the annotated source must still compile (13.13 explains why this check
   caught a real bug).
3. Three symbol lookups: the `bHankHelpedInterrogation` GUID and id, the
   `bConclusion1` GUID, and the THANKS expression id.
4. The `seq_10168` choice table must be found at `0x538e` with four records,
   `THANKS` in slot 2, and the condition id at `0x54c5` - the exact offset
   the SEQUENCE patch rewrites.

Exit code 0 when every check passes (currently `OK - 16 checks, 0 failure(s)`),
1 otherwise. The suite is the quickest way to confirm a decompiler change did
not regress a shipped-chunk workflow; run it before rebuilding a replacement
chunk.

### 13.13 Return epilogues and empty else branches (2026-11-10)

The annotation self-test compiles the decompiled output, and that caught a
construct the text-only checks missed: `return` was emitted twice.

```lua
return CppCall(...)        -- from TAILCALL
return CppCall, ...        -- from the RETURN that follows TAILCALL
```

`return f(x)` compiles to `TAILCALL` plus a `RETURN`, and every function ends
with `RETURN 0 1`. Both trailing returns are unreachable, but Lua 5.1 requires
`return` to be the last statement of its block, so the source was a syntax
error (`luac -p`: `'end' expected ... near 'return'`). `run()` now drops a
`RETURN` that directly follows `TAILCALL` or another `RETURN`; the existing
TAILCALL handler already prints the return.

One cosmetic asymmetry also remained in `roundtrip`: a guard whose branches
were both empty rendered as three lines in the first pass and one line in the
second (`if cond then` / `else` / `end` vs `if cond then end`). `emit_if` now
collapses that layout to the one-line form, so the sole remaining round-trip
noise is comparison operand order (`x > 0` vs `0 < x`), which is equivalent
Lua.

Validation: `selftest` 16/16; the 18-script corpus still decompiles to valid
Lua (all `broken=0`); the 24-chunk round-trip sample is unchanged in pass/fail
counts while one script's diff shrank from 13 to 8 lines; and the shipped
`ZInterrogationDoor` source still differs from a fresh decompile only by the
three injection hunks.

### 13.5 Using it

```
py -3 tools/qdlua/lua51_decomp.py <chunk.luac> --lines
py -3 tools/qdlua/lua51_decomp.py --scan <binary> <file_offset_hex>
```

Add `--offset 0x...` when the chunk does not start at the beginning of the file.
`--lines` is what a mod author wants: it makes the recovered source line up with
the original `-- L<line>` numbers, so a decompiled script can be compared with
the engine's own error messages.

## 14. M5 - the replace-a-chunk spike (done: a shipped chunk runs our build)

M5 asked whether bytecode can be substituted **at the engine's script-load path**.
It can, and the live run proves the engine executes the replacement.

### 14.1 Method

1. Pick a target from the **boot burst**, not from the bundle by name alone. The
   `scriptload` trace (S11) lists the chunks the engine actually hands to
   `lua_load` during startup; `{75dc9c228091bed9}Fake Progress Bar` (1,384 bytes)
   is one of the smallest and does exactly one thing: register a template.
2. Decompile it with `tools/qdlua/lua51_decomp.py` (S13) and change **only** the
   template's display-name string, so the replacement cannot change behaviour:
   `"Fake Progress Bar"` -> `"Fake Progress Bar [DBH M5]"`.
3. Compile it with the vendored float-ABI compiler (S14.2).
4. Point DBHook at it with
   `DBH_SCRIPT_SUBST=75dc9c228091bed9=<path to the new chunk>` (S14.3).
5. Read the template back from the live registry with a mod script
   (`QDR["5cd62361-800a-4a17-bc63-26c91f175fe3"]._name`).

### 14.2 The compiler

The write path uses genuine Lua 5.1.5 (MIT) vendored under
`third_party/lua-5.1.5/` and built by `tools/build_luac_float.ps1` into
`build/luac-float/`. The build patches a *copy* of the sources so the serialized
ABI matches the engine exactly:

- `lua_Number` is `float`, with `%f`/`%.9g` scan and format strings
- string lengths are written as 4-byte values (the engine's `sizeof(size_t)` is 4)

The result carries the header the engine itself emits:
`version=0x51 format=0 endian=1 int=4 size_t=4 instr=4 number=4 integral=0`.
Building before those patches produced `size_t=8`, which the engine's undump would
reject - checking the header is what makes the ABI verifiable rather than assumed.

### 14.3 The substitution hook

`lua_load` is already detoured for the script-load trace (S11). The same detour
now also rewrites the loader's `(buffer, size)` pair when the chunk's embedded
source name matches a configured rule; `docs/hooks.md` documents the environment
format, the limits (16 rules, 64 MiB, Lua binary signature required) and the
`subst:` log lines. Substitution works with the trace switched off.

### 14.4 Result (live)

```
subst: loaded "...fakepb_m5.luac" (1273 bytes) for pattern "75dc9c228091bed9".
subst: "{75dc9c228091bed9}Fake Progress Bar" bytes=1384 -> 1273 (...)
M5: template name = Fake Progress Bar [DBH M5] uuid=5cd62361-800a-4a17-bc63-26c91f175fe3 runtime=75dc9c228091bed9
M5: ** SUBSTITUTION CONFIRMED **
```

The engine loaded a chunk produced by our compiler in place of the shipped
1,384-byte one, and the live Luna registry then held the edited template name.
The archive on disk was not touched.

### 14.5 What this does and does not cover

- A substitution fires whenever the engine calls `lua_load` for a matching chunk,
  so any shipped script is reachable **when it loads**.
- Scripts that only load in a later scene do not appear in a menu-only session and
  so never match. The first attempt targeted
  `{3363d61a91327a55}Amanda Garden Gameplay`, a scene script, and produced no
  `subst:` line at all; that is a targeting mistake, not a hook limitation. Choose
  the target from the observed `scriptload` list.
- Only the loader path is covered. Engine-side behaviour reachable solely through
  `@luna.lua` (S9) remains out of scope.
