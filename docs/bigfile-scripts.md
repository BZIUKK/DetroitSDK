# BigFile script extraction — the shipped Luna scripts

**Status (2026-10-17):** the container is parsed and the **entire Lua script
bundle is extractable** (18,258 chunks / 8,593 scripts); the **name index** is
built and the static **`CppCall` surface is decoded and correlated** against the
live census (S7); and the **override question is answered** — runtime chunk
substitution shipped in M5 (S8). A read-only reader
(`tools/qdlua/bigfile.py`, `tools/qdlua/extract_lua.py`) walks `BigFile_PC.idx`,
pulls the script containers out of the `.dat`/`.dNN` payloads, and every embedded
Lua 5.1 chunk is found, parsed and dumpable with `tools/qdlua/lua51_lundump.py`. The scripts are the **authoritative
statement of the engine's intended API** — method names, arities, owners and
variable names — which is exactly what the live `CppCall` census
(`docs/lua-api-surface.md`) is reconstructing by observation.

Source: the repo's `game/` copy (byte-identical to the Steam install), read-only.
This is a **script-only spike**: no textures/anims/audio are decoded, and no full
asset pipeline is in scope.

## 1. Container format (validated)

`BigFile_PC.idx` is a big-endian table. For the Steam 01.00 build:

| Property | Value |
|---|---|
| magic | `QUANTICDREAMTABINDEX` (20 bytes) |
| version | `18` (Detroit; 13 = Heavy Rain, 17 = Beyond) |
| unknown | `0x00B0385F` |
| sub-magic | `ZEP` × 24 (72 bytes), then 1 skipped byte |
| entries | **373,748** × 28 bytes, ending exactly at EOF |
| payload | ~61.5 GB across `BigFile_PC.dat` + `.d01`–`.d29` |

Each 28-byte entry is `{i32 typeID, i32 flag, i32 fileID, u32 offset, i32 size,
i32 paddedSize, i32 packageID}`; `packageID` 0 selects `.dat`, otherwise
`.d{packageID:02d}`. There are **no filenames** — resources are addressed by
`typeID` + `fileID`. `BigFile_PC.dep` shares the magic but is a separate table
(a dependency/partition list); it is **not needed** to locate or read payloads,
so the reader uses `.idx` alone. The layout is documented by public prior art
(`Ekey/QD.BIG.Tool`, a C# unpacker); the reader here is written from that
description and the on-disk bytes. `tools/qdlua/bigfile.py` re-checks the
header and that the entry table consumes the file exactly, so a wrong assumption
fails loudly rather than mis-reading payloads.

## 2. Where the scripts live

`SCRIPT_COLLECTION` (0x003F) is the primary bundle: 850 of its 855 entries hold
**18,258 parseable Lua chunks** (~8.6 k distinct scripts; S3).

The other two types that carry embedded Lua are now swept **exhaustively** —
every stored byte, streamed straight out of a read-only mmap (`extract_lua.py
sweep`), rather than the earlier ≤ 2 MB sample:

| Resource type | entries | bytes swept | entries w/ Lua | chunks |
|---|---|---|---|---|
| `SEQUENCE` (0x10C0) | 5,479 | 360,678,901 | 531 | **3,964** |
| `DATA_CONTAINER` (0x001D) | 3,265 | 26,284,594,478 | 94 | **94** |

The `SEQUENCE` chunks all share one source name,
`VARIABLE_ASSIGNMENT_ACTION::Compile` — they are the engine's own compiled
variable-assignment helper embedded per sequence, not named Luna scripts. The 94
`DATA_CONTAINER` chunks are `@FXEvent` bodies inside small (≤ 31 KB) containers
that store their sub-resources uncompressed.

**The great majority of `DATA_CONTAINER` bytes are not raw-scannable.** They sit
in containers that compress their payloads, so a raw Lua-signature scan cannot
see through them: the `segs` variant (2,533 entries) is a zlib-deflate segment
stream, and the larger `DC_INFO`/`DC_DATA` object containers store some of their
sub-resources as LZMA blocks. Any Lua inside a compressed block is invisible to
the sweep; reaching it needs the `DC_INFO`/`DC_DATA` framing decoded (a
follow-on, S6). The raw sweep's `DATA_CONTAINER` total is therefore exactly the
94 uncompressed `@FXEvent` chunks above — the zlib/LZMA containers are **out of
reach of a raw scan**.

## 3. Chunk framing

Each script container starts with a small `QZIP`/`SBCHK` resource header; the
first Lua chunk begins at **offset `0x25`**, and subsequent chunks follow after
each preceding chunk (roughly contiguous, with a small gap). Each chunk is a
standard Lua 5.1 chunk:

- signature `1b 4c 75 61 51` (`ESC 'Lua'`, version `0x51`);
- header `format=0 endian=1 int=4 size_t=4 instr=4 number=4 integral=0` — note
  `number=4`, the non-standard 4-byte `lua_Number` the engine ships (the same
  quirk `tools/qdlua/lua51_lundump.py` already handles for the embedded `@luna.lua`);
- source name of the form `{16-hex-tag}Human Name`, e.g.
  `{3363d61a91327a55}Amanda Garden Gameplay`.

Every named script appears **twice**: a full chunk and a tiny (~200-byte,
3-string) stub with the same source name. The stub is the "presence" chunk; the
full chunk is the body. So ~18.3k chunks ≈ ~8.6k distinct scripts (8,593 names).

## 4. What a script contains

`tools/qdlua/extract_lua.py dump --entry <n> --chunk <k>` prints the prototype
tree and constants. Two representative results:

**A template script** (`{3363d61a91327a55}Amanda Garden Gameplay`):

```
proto line 0-0  params=0 vararg=2 ... @{3363d61a91327a55}Amanda Garden Gameplay
  proto line 1-16 ...
    str 'QDR'  'QDScript'  'Luna'  '_create_template'
    str '92896edc-d447-4144-ba08-8c63db5b31d6'   # template uuid
    str '3363d61a91327a55'  'Amanda Garden Gameplay'
    str 'GC_SCRIPT_CONTEXT'  'OnRegistered'  'OnInit'  'OnUnregistered'
    proto ...
      str 'Luna'  '_create_template_instance'  '92896edc-...'
```

This is the canonical shape. Disassembly (`tools/qdlua/lua51_disasm.py`) pins
it down exactly:

```lua
QDR.Luna._create_template(uuid, tag, name,
  { GC_SCRIPT_CONTEXT = {          -- argument 4: the nodes map
      OnRegistered   = function(...) ... end,
      OnInit         = function(...) ... end,
      OnUnregistered = function(...) ... end,
  } },
  {} )                             -- argument 5: the functions map (usually empty)
```

`QDR.Luna` is the real receiver: the `QDScript` constant in the pool is a **dead
global load** (`GETGLOBAL` into a register that is never read), so the earlier
`QDR.QDScript.Luna` reading was wrong — `QDR` has no `QDScript` field at runtime.
The three handlers live in the nodes table, not on the instance: Luna dispatches
`self.nodes[nodeName][handlerName](node, self)`. `_create_template_instance`,
`_get_template_instance` and `_delete_template_instance` are the helpers the
handlers wrap, and a second chunk of the same entry clears `QDR[uuid]` on unload.

**A script that drives the C++ bridge** (`{a9da91ffb022c600}GM_fCheatCodeSound`)
shows real `CppCall` sites and their arguments:

```
proto line 19-23 ...
  str 'CppCall'
  str 'GC_VARIABLE_CONTAINER'
  str ''
  str 'GetVariableString'
  str '48c83545-5289-49b6-97f6-de1aa6cc5715'
  str 'GO_a9da91ffb022c600'
  str '_context'
  str 'SetCheatGroup'      'TEAM SOUND'
  str 'SetMasterAvailability'
```

i.e. the script obtains an object context with
`CppCall(QDScript['GC_VARIABLE_CONTAINER'][''], 'GetVariableString', '<uuid>',
'GO_<tag>', '_context')` and then issues `CppCall(context, 'SetCheatGroup', ...)` /
`CppCall(context, 'SetMasterAvailability', ...)`. The same chunk also uses the
engine controller idioms `_get_or_create_controller_com_instance('CHEAT_CODE_CONTROLLER')`,
`__init_controller_instance__('Start'|'Kill')`, `_raise_user_event('OnCheatCode', …)`
and `nodes['USER_EVENT'|'USER_FUNCTION']`.

These constants line up one-for-one with the method families the live census
already recorded (`GetVariableString`, `SetCheatGroup`, `SetMasterAvailability`,
the `GC_*` service globals), which is the cross-check the plan wanted.

## 5. Tooling

```
# index facts / type histogram
py -3 tools/qdlua/bigfile.py info
py -3 tools/qdlua/bigfile.py types

# list script chunks (optionally only those mentioning a symbol)
py -3 tools/qdlua/extract_lua.py list  --type SCRIPT_COLLECTION --filter CppCall --limit 10

# dump one chunk's prototype tree + constants
py -3 tools/qdlua/extract_lua.py dump  --entry 1308 --chunk 14

# write every chunk out as a standalone .luac (name = "{tag}_Human Name")
py -3 tools/qdlua/extract_lua.py write --type SCRIPT_COLLECTION --out out_luac [--filter S]

# exhaustively stream SEQUENCE + DATA_CONTAINER for embedded Lua (mmap, no RAM load)
py -3 tools/qdlua/extract_lua.py sweep --types SEQUENCE,DATA_CONTAINER --out out/sweep.tsv
```

`lua51_lundump.py` (in `tools/qdlua/`) now exposes a `Lundump`/`Proto` API (`parse()`, `render()`)
that `extract_lua.py` reuses; its CLI still dumps a single chunk.
`script_api.py` builds the **name index** and decodes the static `CppCall`
surface:

```
# name -> (type, entry, chunk, offset) index for every script chunk
py -3 tools/qdlua/script_api.py index --out out/index.tsv

# decode every static CppCall(<svc>, "Method", ...) site from the bytecode
py -3 tools/qdlua/script_api.py cppcalls --out out/calls.tsv --top 30

# decode every call on a CppCall(..., "GetCI") result, with its receiver tag
py -3 tools/qdlua/script_api.py cicalls --out out/ci_calls.tsv --top 30

# join the script surface against the documented (live-census) surface
py -3 tools/qdlua/script_api.py correlate --calls out/calls.tsv \
    --known docs/lua-api-surface.md --section "## 4."

# the same join for the GetCI method census instead of direct CppCall sites
py -3 tools/qdlua/script_api.py correlate --calls out/ci_calls.tsv --ci \
    --known docs/com-instance-surface.md
```

## 6. Findings and next steps

- **The pivot is validated.** The shipped scripts authoritatively enumerate the
  API surface — method names, the `GC_*`/`GO_*` object model, controller wiring
  and `CppCall` argument shapes — so they can be used to *seed and validate* the
  live census instead of only observing it. S7 records the correlation.
- **Template identity is recoverable.** Each script carries both a 16-hex tag and
  a dashed template uuid; the two are the join key between scripts, `GO_*` object
  ids and the runtime `_create_template*` bridge calls. The name index records
  both.
- **Next steps:** (1) name index — **done**, `script_api.py index`; (2) census
  correlation — **done**, `script_api.py cppcalls`/`correlate` (S7); (3) the
  override-feasibility question — **closed**: runtime substitution shipped as
  M5 (`qdlua-tool.md` S14).

## 7. Name index and census correlation (2026-10-17)

`script_api.py` turns the extracted bundle into the two artifacts the plan wanted.

### 7.1 The name index

`index` walks the script containers and records, per chunk:

```
name  tag  uuid  type  entry  fileid  chunk  offset  size
```

Result over `SCRIPT_COLLECTION`: **18,258 chunk rows / 8,593 distinct names**.
Every name appears exactly twice — the full body chunk and the ~200-byte
presence stub — so ~8.6k distinct scripts. `tag` is the 16-hex id from the chunk
source (`{tag}Human Name`) and `uuid` is the dashed template uuid found among the
chunk's string constants; those are the join keys back to `GO_*` object ids and to
the runtime `_create_template*` calls. A script can now be pulled by name instead
of by offset.

### 7.2 The static `CppCall` surface

`cppcalls` decodes each chunk's Lua 5.1 bytecode (a register-tracking linear
pass: `GETGLOBAL R(k), "CppCall"` marks R(k), every later `CALL R(k), B, C` is a
site with `nargs = B - 1`, the method is the string in R(k+2)). Result over
`SCRIPT_COLLECTION`:

| Metric | Value |
|---|---|
| static `CppCall` sites | **344,793** |
| distinct method names | **183** |
| sites with a non-constant method | 0 |

The **hottest method is `GetCI` (60,061 sites)** — the same call S20.1 of
`docs/history/phase3-journal.md` flagged as unexplained (it is the per-object "current
interface" fetch). Next: `ActivateObject` 45,849, `RegisterObject` 27,169,
`InstantiateObjectPack` 27,167, `RegisterScriptEventOverride` 26,872,
`GetVariableComInstance` 26,318.

### 7.3 Correlation against the live census (`docs/lua-api-surface.md` S4)

Joined against the 74 methods the live census recorded on named receivers:

| Bucket | Count | Meaning |
|---|---|---|
| **confirmed** | **54** | in the census *and* named statically by a shipped script |
| **script-only** | **129** | named by scripts, not seen in that census session (census grows; S24) |
| **census-only** | **20** | seen live, never named by a `SCRIPT_COLLECTION` script |

The 54 confirmations also confirm the **arities**, independently of the live
kernel. Examples (from the script bytecode):

```
GetVariableInt              (svc, "GetVariableInt", name, owner)         4 args  x7748
SetVariableInt              (svc, "SetVariableInt", name, value, owner)  5 args  x12927
SetVariableBool             (svc, "SetVariableBool", name, value, owner) 5 args  x20172
RegisterScriptEventOverride (svc, "RegisterScriptEventOverride", ...)    6 args  x26872
GetCI                       (svc, "GetCI")                               2 args  x60061
```

so the census's observed `(str,lud)` / `(str,num,lud)` shapes are exactly what the
shipped code compiles to — the census was reconstructing a surface the scripts
state outright.

The **20 census-only** names are the interesting residue: `HasVariable`,
`HasGlobalVariable`, `GetGlobalVariableInt`, `SetGlobalVariableInt`,
`AddVariableString`, the `*ScriptEventOverride` iterator
(`FirstScriptEventOverride`, `GetCurrentScriptEventOverrideFunction`,
`GetCurrentScriptEventOverrideObjectConte`, `NextScriptEventOverride`),
`GetObjectID`, `GetRootController`, `Bending`/`LogFloat`, and the settings
setters `SetHDR`/`SetVSync`/`SetDisplayMode`/… . These are called from the
engine's **own embedded `@luna.lua`** runtime (in the exe, not in `BigFile`) or
from dynamically-built names, which is why a static scan of the shipped scripts
never names them. That is a clean division: `BigFile` scripts call the *content*
API, the engine Lua calls the *runtime* API.

### 7.4 What the correlation changes

- It **retires** the plan's "extract the scripts to learn the surface" question:
  the scripts are now machine-readable, and the census is confirmed rather than
  merely observed.
- It gives the census a **ground-truth oracle**: any live method not in the 183,
  or any live arity not among the script shapes, is either engine-Lua-driven or a
  census artefact.

### 7.5 The `GetCI` method surface

`GetCI` is not a method with one handler: it returns a COM instance whose class
decides the method table. `cicalls` therefore follows the *result* of
`CppCall(..., "GetCI")` and decodes the calls made on it, in colon form
(`CppCall(o,"GetCI"):M(...)`), through a local (`local ci = ...; ci:M(...)`) and
in dot form (`ci.M(ci, ...)`). Result over `SCRIPT_COLLECTION`:

| Metric | Value |
|---|---|
| static CI method sites | **25,604** |
| distinct CI method names | **150** |
| colon/local sites | 25,604 |
| dot-form sites | 0 |
| sites with a non-constant method | 0 |

Arity is a property of the *name*: all 25,604 sites give every one of the 150
names a single argument count, so `SetActive` takes one argument whichever class
answers. Each row also records the receiver register tag (a named global, a table
expression or a call result) as a script-side hint; the class itself is a runtime
property of the returned object. The per-class native side is in
[`com-instance-surface.md`](com-instance-surface.md).

`correlate --ci --calls out/ci_calls.tsv --known docs/com-instance-surface.md`
joins that census against the documented CI surface.

## 8. Can the scripts be overridden?

Decision (2026-10-17): **runtime substitution at the engine's script-load path
is the viable route; rewriting `BigFile_PC.idx`/`.dat` in place is not.** The
route shipped as M5: see [`qdlua-tool.md`](qdlua-tool.md) S14.

1. **There is no spare room.** Every `SCRIPT_COLLECTION` entry has
   `padded_size == 0` (S1) — the stored `size` is exact and the chunk stream is
   packed. A replacement of a different size needs a container and index rebuild.
2. **The container carries an undecoded check.** Each script container starts
   with a `QZIP`/`SBCHK` header whose field layout is not decoded; writing a
   patched chunk without reproducing that check is a coin-flip.
3. **The index is id-addressed and version-keyed**, so a substituted chunk is
   delivered where the loader reads it — a scoped hook, not an archive edit.

The load path is localised by the `runScript`/`scriptFile`/`scriptName` strings,
the `genericScriptOwner` registry ([`script-model.md`](script-model.md) S1), the
`GenericFunctionToEvaluate` runtime compiler and the `GameManager`
`AddBigFile`/`RemoveBigFile`/`AddContainer`/`RunLuaFile` methods. A
`SCRIPT_COLLECTION` resource is turned into a loaded chunk on that path and our
bytecode is the same Lua 5.1 / 4-byte `lua_Number` ABI, so the VM accepts it
unchanged. The author-side round trip (extract -> decompile -> recompile ->
inject) is in [`qdlua-tool.md`](qdlua-tool.md) M1-M6.

## Caveats

- Read-only; uses the repo's `game/` copy, not the live Steam install.
- The `QZIP`/`SBCHK` container header is treated as opaque framing — the reader
  locates chunks by signature, not by following the header's own index (which is
  not yet decoded).
- `SEQUENCE` and `DATA_CONTAINER` are now swept **exhaustively**: `extract_lua.py
  sweep` streamed all 5,479 + 3,265 entries (360 MB + 26.28 GB) through a cached
  read-only mmap, so no entry was materialised (S2). The 26.6 GB run is I/O-bound
  (tens of seconds warm, minutes cold), not RAM-bound.
- The sweep is a **raw byte scan**, so it only sees Lua stored uncompressed. The
  bulk of `DATA_CONTAINER` is compressed (`segs` = zlib-deflate; the large
  `DC_INFO`/`DC_DATA` containers hold LZMA blocks), so Lua inside those payloads
  is **out of reach** until the container framing is decoded — a follow-on, not
  part of this sweep. The 94 visible chunks are all uncompressed `@FXEvent`
  bodies.
- Resource **type names** come from prior art (`QD.BIG.Tool`); the ids and the
  table layout were re-verified against the on-disk index.
