# BigFile script extraction — the shipped Luna scripts

**Status (2026-10-17):** the container is parsed and the **entire Lua script
bundle is extractable**. A read-only reader (`tools/bigfile/`) walks
`BigFile_PC.idx`, pulls the script containers out of the `.dat`/`.dNN` payloads,
and every embedded Lua 5.1 chunk is found, parsed and dumpable with
`tools/lua51_lundump.py`. The scripts are the **authoritative statement of the
engine's intended API** — method names, arities, owners and variable names — which
is exactly what the live `CppCall` census (`docs/lua-api-surface.md`) is
reconstructing by observation.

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
description and the on-disk bytes. `tools/bigfile/bigfile.py` re-checks the
header and that the entry table consumes the file exactly, so a wrong assumption
fails loudly rather than mis-reading payloads.

## 2. Where the scripts live

Scanning every entry ≤ 2 MB for the Lua 5.1 signature:

| Resource type | entries with Lua |
|---|---|
| `SCRIPT_COLLECTION` (0x003F) | 850 of 855 |
| `SEQUENCE` (0x10C0) | 512 |
| `DATA_CONTAINER` (0x001D) | 94 |

`SCRIPT_COLLECTION` is the primary bundle: those entries hold **18,258 parseable
Lua chunks**. (`DATA_CONTAINER` also holds many multi-GB entries that were not
exhaustively scanned; the same tool can be pointed at it with `--type`.)

## 3. Chunk framing

Each script container starts with a small `QZIP`/`SBCHK` resource header; the
first Lua chunk begins at **offset `0x25`**, and subsequent chunks follow after
each preceding chunk (roughly contiguous, with a small gap). Each chunk is a
standard Lua 5.1 chunk:

- signature `1b 4c 75 61 51` (`ESC 'Lua'`, version `0x51`);
- header `format=0 endian=1 int=4 size_t=4 instr=4 number=4 integral=0` — note
  `number=4`, the non-standard 4-byte `lua_Number` the engine ships (the same
  quirk `tools/lua51_lundump.py` already handles for the embedded `@luna.lua`);
- source name of the form `{16-hex-tag}Human Name`, e.g.
  `{3363d61a91327a55}Amanda Garden Gameplay`.

Every named script appears **twice**: a full chunk and a tiny (~200-byte,
3-string) stub with the same source name. The stub is the "presence" chunk; the
full chunk is the body. So ~18.3k chunks ≈ ~9.1k distinct scripts.

## 4. What a script contains

`tools/bigfile/extract_lua.py dump --entry <n> --chunk <k>` prints the prototype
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

This is the canonical shape: each script registers a **template**
(`QDR.QDScript.Luna._create_template(<uuid>, <tag>, <name>, ...)`) and exposes
`OnRegistered`/`OnInit`/`OnUnregistered`, with `Luna._create_template_instance` /
`_get_template_instance` / `_delete_template_instance` helpers, and a
`GC_SCRIPT_CONTEXT` controller.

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
py -3 tools/bigfile/bigfile.py info
py -3 tools/bigfile/bigfile.py types

# list script chunks (optionally only those mentioning a symbol)
py -3 tools/bigfile/extract_lua.py list  --type SCRIPT_COLLECTION --filter CppCall --limit 10

# dump one chunk's prototype tree + constants
py -3 tools/bigfile/extract_lua.py dump  --entry 1308 --chunk 14

# write every chunk out as a standalone .luac (name = "{tag}_Human Name")
py -3 tools/bigfile/extract_lua.py write --type SCRIPT_COLLECTION --out out_luac [--filter S]
```

`lua51_lundump.py` now exposes a `Lundump`/`Proto` API (`parse()`, `render()`)
that `extract_lua.py` reuses; its CLI still dumps a single chunk.
See `tools/bigfile/README.md`.

## 6. Findings and next steps

- **The pivot is validated.** The shipped scripts authoritatively enumerate the
  API surface — method names, the `GC_*`/`GO_*` object model, controller wiring
  and `CppCall` argument shapes — so they can be used to *seed and validate* the
  live census instead of only observing it.
- **Template identity is recoverable.** Each script carries both a 16-hex tag and
  a dashed template uuid; the two are the join key between scripts, `GO_*` object
  ids and the runtime `_create_template*` bridge calls.
- **Natural next steps** (these turn the spike into the extraction product the
  plan described):
  1. build a **name → (type, entry, chunk, offset)** index so any script can be
     pulled by name rather than offset;
  2. **correlate** census signatures/methods against script `CppCall` sites to
     confirm arities and owners, filling the `docs/lua-api-surface.md` tables;
  3. decide whether scripts are **overridable** (does the engine read them fresh
     from `BigFile`, or from a cache/registry the bridge could substitute) — this
     determines whether mods can patch behaviour rather than just observe it.

## Caveats

- Read-only; uses the repo's `game/` copy, not the live Steam install.
- The `QZIP`/`SBCHK` container header is treated as opaque framing — the reader
  locates chunks by signature, not by following the header's own index (which is
  not yet decoded).
- `DATA_CONTAINER` was only scanned for entries ≤ 2 MB; large containers may hold
  further scripts.
- Resource **type names** come from prior art (`QD.BIG.Tool`); the ids and the
  table layout were re-verified against the on-disk index.
