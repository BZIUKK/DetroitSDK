# tools/bigfile/ — BigFile script extraction

Read-only readers for the game's `BigFile_PC` container, scoped to **extracting
the shipped Luna scripts** (compiled Lua 5.1). No asset pipeline: only script
payloads are read, and only by index.

| File | Role |
|---|---|
| `bigfile.py` | `QUANTICDREAMTABINDEX` index reader: `info`, `types`, `list`, `extract`, `scan`. |
| `extract_lua.py` | Walks script containers, finds every embedded Lua 5.1 chunk, parses and dumps/writes it (uses `../qdlua/lua51_lundump.py`). |
| `script_api.py` | Name index + static `CppCall` surface: `index`, `cppcalls`, `correlate`. Decodes the chunk bytecode to recover each `CppCall(<svc>, "Method", ...)` site's method and arity. |

Both default to `game/BigFile_PC.idx` (the repo's byte-identical copy); pass
`--idx` to target another install.

## Format (validated)

`BigFile_PC.idx` is a big-endian table. Header: 20-byte magic
`QUANTICDREAMTABINDEX`, `i32 version` (18 for Detroit), `i32 unknown`
(`0x00B0385F`), 72-byte sub-magic (`ZEP`×24), one skipped byte, `i32 totalFiles`.
Then `totalFiles` fixed **28-byte** entries:

| field | type | meaning |
|---|---|---|
| `typeID` | i32 | resource type (see `bigfile.py` `TYPE_NAMES`) |
| `flag` | i32 | 1 (constant here) |
| `fileID` | i32 | id-addressed resource id (no filename) |
| `offset` | u32 | byte offset in the archive |
| `size` | i32 | stored size |
| `paddedSize` | i32 | padded size (0 when unpadded) |
| `packageID` | i32 | 0 → `BigFile_PC.dat`, else `BigFile_PC.d{NN}` |

For the Steam 01.00 build: **373,748 entries** ending exactly at EOF, spanning
~61.5 GB across `.dat`/`.d01`–`.d29`. `BigFile_PC.dep` shares the magic but is a
separate dependency table and is not needed to read payloads, so only `.idx` is
parsed. The layout is documented by public prior art
(`Ekey/QD.BIG.Tool`); this reader is written from that description and the
on-disk bytes. The `TYPE_NAMES` map is the subset this title actually uses and is
credited there.

## Usage

```
py -3 tools/bigfile/bigfile.py info
py -3 tools/bigfile/bigfile.py types
py -3 tools/bigfile/bigfile.py list  SCRIPT_COLLECTION --limit 20
py -3 tools/bigfile/bigfile.py extract SCRIPT_COLLECTION 196 out.bin
py -3 tools/bigfile/bigfile.py scan --max-size 2000000

py -3 tools/bigfile/extract_lua.py list  --type SCRIPT_COLLECTION --filter CppCall --limit 10
py -3 tools/bigfile/extract_lua.py dump  --entry 1308 --chunk 14
py -3 tools/bigfile/extract_lua.py write --type SCRIPT_COLLECTION --out out_luac [--filter S]
py -3 tools/bigfile/extract_lua.py sweep --types SEQUENCE,DATA_CONTAINER --out out/sweep.tsv

py -3 tools/bigfile/script_api.py index     --out out/index.tsv
py -3 tools/bigfile/script_api.py cppcalls  --out out/calls.tsv --top 30
py -3 tools/bigfile/script_api.py correlate --calls out/calls.tsv \
    --known docs/lua-api-surface.md --section "## 4."
```

`index` records `name/tag/uuid/type/entry/fileid/chunk/offset/size` per chunk;
`cppcalls` decodes each chunk's bytecode and emits one row per
`CppCall(<svc>, "Method", ...)` site (`script/tag/entry/chunk/method/nargs/argsig`);
`correlate` joins the script method set against a markdown inventory or a plain
word list and prints confirmed / script-only / known-only.

Then read an extracted chunk with the standalone dumper:

```
py -3 tools/qdlua/lua51_lundump.py out.bin 0x25
```

See `docs/bigfile-scripts.md` for what the scripts contain.
