# SEQUENCE load-path patching

DBHook can rewrite bytes of a `SEQUENCE` resource (type id `0x10C0`) **while the
engine loads it**, without touching the archive on disk. This is the stream-level
analogue of script substitution (`docs/qdlua-tool.md` S14): the same resource is
fixed on every load, and `BigFile` stays byte-identical.

The original use case is the Police Works "Waiting For Hank" choice record
(fileID 10168). Each choice record carries three condition slots - **Visible**,
**Default**, **Locked**, in that order - and the shipped THANKS record already
expresses the intended gate: slot A empty (always visible), slot C
`(bHankHelpedInterrogation) == (false)` (greyed out until the flag is true).
The choice is permanently locked in normal play because nothing ever sets that
flag; the missing write, not a broken condition, is the cut content. An earlier
version of this document read slot A as "availability" and recommended forcing
A and C to `== (true)`; that hides the option whenever the flag is false and
inverts the lock when it is true. Section 3 has the corrected map.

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
is one atomic snapshot load plus the trampoline call.

## 2. Rule kinds

A rule is one of:

- **Pattern** — `from` bytes anywhere in any stream. This is the historical
  `seq_subst` form. The bytes are matched contiguously in one read; a parser
  that splits a record across reads will not see the pattern.
- **Offset** — `from` bytes at a fixed logical `offset` inside a stream whose
  total size equals `stream_size`. This is the form that works for the choice
  record, because the parser reads the ids 4 bytes at a time. The stream size
  identifies the resource; the offset pins the field.

Every rewritten byte is checked against the corresponding `from` byte first.
Offset rules are anchored by the stream's total size, so a different resource
(including the expression bank, which has a different size) is not considered
at all. Because the parser may read an 8-byte field in two 4-byte pieces, this
verification is per byte rather than one atomic whole-run check: a same-size
stream whose leading bytes match but whose remaining bytes do not can be
partially rewritten. Pattern rules avoid that caveat because they require the
whole run in one read. This is why an 8-byte dead-id rule is safe here even
though the same id also occurs in an expression-definition bank
(`BigFile_PC.dat` 0x23a603b).

Limits: 512 rules per session (shared by all mods and the ini), 256 bytes per `from`/`to` pattern. Rules are
immutable snapshots read lock-free by the loader threads; changing the set
builds a new snapshot and publishes it with one release store. The previous
snapshot is freed once the last in-flight reader releases it.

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

Rules are owned by the current mod tracked by the loader (`DBH.GetCurrentMod()`
exposes the same name read-only; the loader sets it before running a mod's chunk
and while its callbacks run). Unloading or
reloading that mod releases its rules via `SequenceReleaseOwner`, called from
`ClearModCallbacks`. A mod can also call `Clear()` itself. Owner names are
limited to 127 bytes; calls made outside a mod use the reserved `<console>`
owner, and a longer name is rejected so every stored rule can always be released
by exact match.

The THANKS example that motivated this API needs no rule at all: its shipped
record already means "visible, locked until `bHankHelpedInterrogation` is true".
Restoring the choice means writing that flag from a mod at run time, where its
Police Works holder exists - see `mods/ContentRestored/init.lua` - not rewriting
the sequence. The snippet below documents the offset form only; **do not copy
it**, because the C swap is precisely the inversion bug described above.

```lua
DBH.Sequence.Patch(
  177086, 0x54C5,               -- offset of the 8-byte condition id in slot C
  "9b02d3a93db84d84",           -- shipped node: bHankHelpedInterrogation == false
  "5cd47534348169c0")           -- sibling node:  bHankHelpedInterrogation == true
```

The THANKS record starts at `0x5491` **and is 64 bytes**, laid out as
`u64 index` (`+0`), then three `u8 flag + 16-byte payload` slots at `+8`, `+25`
and `+43`, then trailing padding. The slots are, in file order, **Visible**
(`FUN_140b82290`), **Default** (`FUN_140b820f0`) and **Locked**
(`FUN_140b821c0`). The one-byte flag is the **fallback value** used only when
the slot has no expression; it is not an "in use" marker. Shipped contents:

| slot | flag | payload | meaning |
|---|---|---|---|
| A `+8` | 1 | all zeros | Visible = true |
| B `+25` | 1 | all zeros | Default = true |
| C `+43` | 1 | `f65f9b15b5a649a9` + `9b02d3a93db84d84` | Locked = `(flag) == (false)` |

DESK carries `f65f9b15b5a649a9` + `27b36cc0028cbc85`
(`(iTalkPartnerDesk) >= (1)`) in **slot A**, which is why it disappears until
the player has talked to Hank once. Visible=false removes a choice from the
list entirely; Locked=true only greys it out. When slot C is empty the getter
returns false and ignores its flag byte, so an empty C can never lock a choice.

The offset form is required because the parser reads the ids in 4-byte pieces.

The id must be a **node** from the bank's expression graph, not a bare
expression. `f65f9b15b5a649a9` is the `Expressions - Alias` namespace; both
shipped ids resolve inside it to `89 73 41 fd 08` node records whose trailing
reference is the child expression. Pointing the slot straight at an expression
id (`a5b49b6ccb325e4a`) does not resolve as a node and the condition is skipped,
so the slot falls back to its own default (for Locked, that means unlocked,
regardless of the flag byte).

## 4. Ini compatibility

`seq_subst` in `DBHook.ini` still accepts semicolon-separated `from=to` hex byte
pairs and registers pattern rules at startup (owner `"ini"`):

```ini
seq_subst=9b02d3a93db84d84=5cd47534348169c0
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

Matching never takes a lock, allocates, or calls `VirtualQuery`. The
destination buffer was filled by the engine's own copy and is committed by
definition. A rewrite is counted and logged after `GuardRun` returns (and the
log is rate-limited), so logging cannot hold a lock inside the recovery region.
The rare handler-entry path validates the ring window against committed memory
before scanning, the same clamp that prevents the 2026-11-04 crash.

## 6. Implementation map

- Rules, snapshots, detours: `src/DBHook/src/event/seq_patch.{h,cpp}`
  (`SequenceAddPattern`, `SequenceAddOffset`, `SequenceReleaseOwner`,
  `SeqReadDetourBody`, `SeqPatchDetourBody`).
- Install gate: `src/DBHook/src/core/hooks.cpp` (`InstallHooks`); the
  `SeqPatchEnabled` predicate is in `src/DBHook/src/event/seq_patch.cpp`.
- Lua surface: `src/DBHook/src/lua/lua_bridge.cpp` (`LuaSequenceSubst`,
  `LuaSequencePatch`, `LuaSequenceClear`, `kBootSrc`).
- Release on unload: `ClearModCallbacks`.
- Offline evidence: `out/police/test_seq_patch.cpp`,
  `out/police/bench_seq_patch.cpp`.
