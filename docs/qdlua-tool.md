# QDLuaTool — script extraction, decompilation, and injection

**Status (2026-10-18): M1 (settings-symbol lookup) done (S10); M2 (script-load
experiment) done — a live run confirms the shipped scripts load fresh through
`lua_load` (S11); M4 (add-a-script) done (S12); M3 (decompiler) done (S13);
M5 (replace-a-chunk) done — the engine runs a chunk built by our compiler
(S14).**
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
- `tools/bigfile/extract_lua.py write` emits ~8.6k `*.luac` files named
  `{tag}Human Name`; each chunk carries its **source name** but not source text,
  and each script appears twice (body + a ~200-byte presence stub; S3).
- `tools/qdlua/lua51_lundump.py` parses a chunk into a prototype tree + constants (S4);
  it is a dumper, **not a decompiler**.

So an outside developer gets bytecode blobs plus a lookup table
(`tools/bigfile/script_api.py index`), not `.lua` files. QDLuaTool closes that gap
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

- The repository is **MIT** (`LICENSE` to be added; see `docs/status.md` open work).
  MinHook is **BSD-2** (`third_party/minhook/LICENSE.txt`) and is compatible.
- **No GPL/copyleft dependency** is introduced by this tool (S3).
- **Game-derived data is never committed.** The game's scripts are Quantic Dream's
  copyrighted content; extracted/decompiled/edited scripts stay under `out/`
  (gitignored), exactly like `game/`.
- Prior art (`Ekey/QD.BIG.Tool`, the `.idx`-rewrite randomizer) is **credited**, and
  the container reader is a clean reimplementation from the format description
  (`docs/bigfile-scripts.md` S1, `docs/DetroitSDK-Plan.md` S6).

## 7. CLI (planned) and GUI (later)

```
qdlua index     --idx game/BigFile_PC.idx            # name -> location
qdlua extract   --name "Amanda Garden Gameplay"      # -> out/scripts/*.lua
qdlua extract   --all                                # whole bundle + manifest.tsv
qdlua build     out/scripts/<name>.lua               # -> chunk (+ round-trip check)
qdlua inject    --name <name> --chunk <file>         # runtime substitution (S5)
```

A GUI, if built, wraps this CLI; the CLI is the contract. Planned entry point:
`tools/qdlua/` (a new package; the existing readers under `tools/bigfile/` and
`tools/qdlua/lua51_lundump.py` are reused, not replaced).

## 8. Milestones

| # | Milestone | Depends on |
|---|---|---|
| M1 | **Locate a settings symbol** in the extracted scripts (e.g. a framerate/settings name) to decide BigFile-script vs engine-side | name index (done) — **result in S10** |
| M2 | **Load-path experiment**: log the resource id for a named script; fresh vs cached | hook framework (done) |
| M3 | **Read path**: extract + decompile + `manifest.tsv` | M1 (informational), decompiler (S3) — **done, result in S13** |
| M4 | **Add-a-script spike**: register a new script; confirm it runs | M2 — **done, result in S12** |
| M5 | **Replace-a-chunk spike**: substitution at the load path | M2, M3 — **done, result in S14** |
| M6 | **First real mod** (the framerate example): behavior via an engine setter `CppCall` where one exists, UI option via add/replace | M4, M5 |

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
under the crash guard, so a fault while reading engine memory is trapped, not
fatal. **The trace is opt-in since 0.9.0** (`trace_scripts=1` in `DBHook.ini`, or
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

- `a, b = f()` on **existing** locals renders as `a = f()`; only
  `local a, b = f()` declarations keep the multiple-result form.
- A table assigned to an existing local and then mutated renders as separate
  statements instead of one constructor.
- Only `or` chains are folded into a single condition; `and` chains spanning
  several tests stay nested `if`s.
- An `if` whose else branch only returns may show a bare `return`.

These are cosmetic or narrow. None of them blocks the replace path, where the
edited script is compiled from source rather than re-derived from bytecode.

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
format, the limits (4 rules, 64 MiB, Lua binary signature required) and the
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
