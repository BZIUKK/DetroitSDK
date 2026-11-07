# SEQUENCE load-path patching

DBHook can rewrite bytes of a `SEQUENCE` resource (type id `0x10C0`) **while the
engine loads it**, without touching the archive on disk. This is the stream-level
analogue of script substitution (`docs/qdlua-tool.md` S14): the same resource is
fixed on every load, and `BigFile` stays byte-identical.

The original use case is the Police Works "Waiting For Hank" choice record
(fileID 10168): the shipped THANKS condition points at a dead condition id, so
the choice cannot complete. Replacing that id with the bank's own
`(bHankHelpedInterrogation) == (true)` expression unlocks it. The fix is
**mod-owned** since 0.13.0: there is no compiled-in SEQUENCE rule.

## 1. How the stream is observed

A SEQUENCE loads through a ring-buffered producer/consumer pair. The consumer
object (decompiled layout) has:

| offset | field |
|---|---|
| `+0x18` | ring base pointer |
| `+0x24` | ring capacity (u32) |
| `+0x28` | read cursor (u32) |
| `+0x30` | producer peer pointer (fill level at peer `+0x28`) |
| `+0x00` | total entry size (u32) |

The engine reads entry bytes through the generic primitive `FUN_1405A8040`.
DBHook detours it and patches the destination buffer **after** the original
copy, so the parser never observes the old bytes regardless of read granularity
(1-byte, 4-byte or whole-record reads). A second detour at the `SEQ_CHK`
handler entry (`FUN_14071BA10`) patches the bytes already available in the ring
ahead window as a belt-and-braces path.

Both detours are plain function-entry detours and are MSVC-safe. They are
installed whenever the anchors resolve and `seq_patch` is not `0` — even with
zero rules — because mods load **after** hooks. With no rules the hot read path
is one atomic pointer load plus the trampoline call.

## 2. Rule kinds

A rule is one of:

- **Pattern** — `from` bytes anywhere in any stream. This is the historical
  `seq_subst` form. The bytes are matched contiguously in one read; a parser
  that splits a record across reads will not see the pattern.
- **Offset** — `from` bytes at a fixed logical `offset` inside a stream whose
  total size equals `stream_size`. This is the form that works for the choice
  record, because the parser reads the ids 4 bytes at a time. The stream size
  identifies the resource; the offset pins the field.

Both verify `from` before writing `to`. A stream that merely happens to share
the size is left untouched, and a pattern that does not match is not rewritten.
This is why an 8-byte dead-id rule is safe here even though the same id also
occurs in an expression-definition bank (`BigFile_PC.dat` 0x23a603b).

Limits: 16 rules per session, 256 bytes per `from`/`to` pattern. Rules are
immutable snapshots read lock-free by the loader threads; changing the set
builds a new snapshot and publishes it with one release store.

## 3. Lua API

```lua
DBH.Sequence.Subst(fromHex, toHex)                 -- pattern rule
DBH.Sequence.Patch(size, offset, fromHex, toHex)   -- offset rule
DBH.Sequence.Clear()                               -- drop the calling mod's rules
DBH.Sequence.Stats()                               -- { rules = n, applied = n }
```

Hex strings accept spaces/tabs (`"9b 02 d3 a9..."`). `size` and `offset` accept
decimal or `0x` hex; plain Lua numbers are 4-byte floats, so pass a string for
values above 2^24 if exactness matters (177086 is exact).

Rules are owned by the mod named in `DBH._loading` (the loader sets it before
running a mod's chunk, and it is also set while its callbacks run). Unloading or
reloading that mod releases its rules via `SequenceReleaseOwner`, called from
`ClearModCallbacks`. A mod can also call `Clear()` itself.

```lua
-- ContentRestored/init.lua
DBH.Sequence.Patch(
  177086, 0x54C5,
  "9b02d3a93db84d84",           -- dead condition id
  "a5b49b6ccb325e4a")           -- (bHankHelpedInterrogation) == (true)
```

The offset (`0x54C5`) is the 8-byte condition id in the THANKS choice record of
entry 10168; the 17-byte slot at `0x54BC` is `01` + alias `f65f9b15b5a649a9` +
the id. The offset form is required because the parser reads the ids in 4-byte
pieces.

## 4. Ini compatibility

`seq_subst` in `DBHook.ini` still accepts semicolon-separated `from=to` hex byte
pairs and registers pattern rules at startup (owner `"ini"`):

```ini
seq_subst=9b02d3a93db84d84=a5b49b6ccb325e4a
```

The old `seq_patch=0` meaning "remove the builtin rule" is gone: there is no
builtin rule. `seq_patch=0` / `DBH_SEQ_PATCH=0` now removes **both detours**,
exactly like a kill switch. Leave it at `1` while authoring.

## 5. Performance and safety

Measured offline (`out/police/bench_seq_patch.cpp`, 300k calls, single thread):

| state | detour overhead |
|---|---|
| one offset rule | ~16 ns/call |
| no rules | ~6 ns/call |

The hot path never takes a lock, allocates, or calls `VirtualQuery`. The
destination buffer was filled by the engine's own copy and is committed by
definition. The rare handler-entry path validates the ring window against
committed memory before scanning, the same clamp that prevents the 2026-11-04
crash.

## 6. Implementation map

- Rules, snapshots, detours: `src/DBHook/src/event/seq_patch.{h,cpp}`
  (`SequenceAddPattern`, `SequenceAddOffset`, `SequenceReleaseOwner`,
  `SeqReadDetourBody`, `SeqPatchDetourBody`).
- Install gate: `src/DBHook/src/core/hooks.cpp` (`SeqPatchEnabled`,
  `InstallHooks`).
- Lua surface: `src/DBHook/src/lua/lua_bridge.cpp` (`LuaSequenceSubst`,
  `LuaSequencePatch`, `LuaSequenceClear`, `kBootSrc`).
- Release on unload: `ClearModCallbacks`.
- Offline evidence: `out/police/test_seq_patch.cpp`,
  `out/police/bench_seq_patch.cpp`.
