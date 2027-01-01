# DBH namespace: Lua API reference

`DBH` is the mod-facing Lua API added by `DBHook.dll` on top of the game's own
Lua globals (`CppCall`, `QDScript`, ...). The authoritative implementation is
[`src/DBHook/lua/boot.lua`](../src/DBHook/lua/boot.lua) (embedded at build time
by `tools/embed_lua.cmake` as `kBootSrc`) with the native bindings in
[`src/DBHook/src/lua/lua_api.inc`](../src/DBHook/src/lua/lua_api.inc). See
[`status.md`](status.md) for build state, [`modding.md`](modding.md) for the
author guide, and [`hooks.md`](hooks.md) S8 for the loader and environment.

Implemented: top-level core helpers (`Log`, `LogFlush`, `LogRate`, `OnFrame`,
`OnUnload`, `GetFrame`, `IsBooting`, `GetCurrentMod`), `DBH.Audio`, `DBH.Perf`,
`DBH.Input`, `DBH.Mem`, `DBH.File`, `DBH.Config`, `DBH.Sequence`, `DBH.Scripts`,
`DBH.Plugins`, `DBH.Game` (`Flow`, `Vars`, named globals, `Camera`), and
`DBH.Dev` (diagnostics/experimental/legacy owner helpers, `Nav`, freecam).
S13 records removed/deferred scope; there is no promise of the old broad
facades.

---

## 1. Conventions

- Addresses use image base `0x140000000`; a runtime address is
  `module_base + RVA`. Native claims are version-keyed; see
  [`status.md`](status.md).
- The game's Lua is 5.1 with a 4-byte `lua_Number` float: integers are exact
  only up to 2^24. Pointers are lightuserdata, never numbers, and exact values
  above 2^24 (addresses as arguments, byte offsets) are passed as hex strings.
- Each mod runs in its own environment (`setfenv`, reads falling through to the
  game's globals). There is no `io`, `os`, `require` or `package`; file access
  goes through `DBH.File`. `CppCall` is wrapped: a fault inside the engine is
  recovered by the crash guard and raised as a Lua error instead of killing the
  game.
- **Do not call the engine from a mod's top-level chunk.** Mod loading runs
  inside a DBHook detour, and issuing a `CppCall` there wedges the Lua thread.
  Use `DBH.OnFrame` or an event callback. `DBH.Game.Vars`,
  `DBH.Game.GetGlobal*`/`SetGlobal*` and `DBH.Game.Camera` also refuse calls
  during mod load.
- Calls that can fail return success plus a value, or `false`/`nil` plus a
  reason string.
- Loader/bridge state is read through accessors (`DBH.GetFrame()`,
  `DBH.IsBooting()`, `DBH.GetCurrentMod()`); underscore fields remain
  loader-internal.
- `DBH.version` is the DBHook build version string, read from the same
  `DBHOOK_VERSION_STRING` macro as the `DBHook.log` startup banner.

---

## 2. Top-level functions

### 2.1 Logging

```lua
DBH.Log(...)                 -- append to DBHook.log
DBH.LogFlush()               -- drain the async logger synchronously
DBH.LogRate(key, ms, fmt, ...) -- log at most once per ms (returns true if logged)
```

`DBH.Log` converts each argument with `tostring`, joins them with spaces and
writes one line prefixed `[lua]`; it does not accept format strings. Each value
is truncated to 320 characters. `DBH.LogRate` is the throttled form: `key`
separates call sites, `fmt` is passed to `string.format` only when extra
arguments are given, and the return value is `false` when the interval has not
elapsed. The clock is `DBH.Perf.GetTimeMs`.

`DBH.LogFlush()` is worth calling before a native operation that can hard-fault,
so the log breadcrumb is on disk if the game dies.

### 2.2 Frame and unload callbacks

```lua
DBH.OnFrame(fn)              -- per engine frame, before the engine's own tasks
DBH.OnUnload(fn)             -- on reload, removal, disable or shutdown
```

`DBH.OnFrame(fn)` returns the callback index in the current mod's list, or
`nil` if `fn` is not a function. Callbacks are grouped by the mod being loaded.
Keep them short: they run inside the frame dispatcher, and everything there
delays the frame. `DBH.Audio` post callbacks and `DBH.Game` events are drained
before `OnFrame` in the same tick.

`DBH.OnUnload(fn)` registers teardown for the current mod. It runs when the mod
is reloaded, edited, renamed to `*.lua.off`, deleted, disabled, or the host
shuts down. This is the only safe place to undo a patch: a reload drops the mod
chunk and every function it defined, so top-level undo code would never run.
Callbacks run in the mod environment with the usual `CppCall` fault recovery
while the mod name is still current (so audio ownership and diagnostics are
attributed correctly). A failing callback is logged as
`DBH.OnUnload[<mod>] callback <n> error: ...` and does not stop the others.

Read-only state accessors for mods that need lifecycle context without touching
loader internals:

```lua
DBH.GetFrame()               -- current engine frame number, or nil before first tick
DBH.IsBooting()              -- true while mods are loading / engine calls must wait
DBH.GetCurrentMod()          -- mod name currently loading/running, or nil
```

### 2.3 Legacy owner helpers and named globals

Observed-owner helpers are **legacy/diagnostic** and live under `DBH.Dev`; the
old top-level names remain as functional compatibility aliases:

```lua
-- DBH.Dev (preferred diagnostic location)
DBH.Dev.Handle(hex)                  -- service address (hex string) -> handle
DBH.Dev.OwnerFor(svcHex, name)       -- owner handle the game itself used
DBH.Dev.OwnerOf(name)                -- svcHex, owner, method, hits (or nil)
DBH.Dev.GetVariable(name)            -- value, svcHex, methodUsed (or nil, reason)
DBH.Dev.HasVariable(name)            -- boolean
DBH.Dev.SetVariable(name, value)     -- true, methodUsed (or false, reason)
DBH.Dev.GetOwners()                  -- copied owner snapshot; starts observation
DBH.Dev.GetOwnersVersion()           -- published snapshot version number

-- Deprecated compatibility aliases (same behavior)
DBH.Handle, DBH.OwnerFor, DBH.OwnerOf, DBH.GetVariable, DBH.HasVariable,
DBH.SetVariable
```

The engine records which object owns a variable when the game itself reads or
writes it. The owner table is republished from C++ periodically, so a name
resolves only while the engine is still using that owner; a scene change frees
old objects, and passing a freed owner to the engine faults it. `OwnerOf` and
`GetOwners` start owner tracking on demand. `GetVariable` tries the observed
getter first and then `GetVariableInt`, `GetVariableBool`, `GetVariableFloat`,
`GetVariableString`. `SetVariable` chooses the setter from the Lua value type.
This heuristics layer is best-effort and should not be the default for new mods.

Named owner-less globals (canonical under `DBH.Game`):

```lua
DBH.Game.GetGlobalInt(name)          -- calls GetVariableInt
DBH.Game.GetGlobalBool(name)         -- calls GetVariableBool
DBH.Game.GetGlobalFloat(name)        -- calls GetVariableFloat
DBH.Game.GetGlobalString(name)       -- calls GetVariableString
DBH.Game.SetGlobalInt(name, value)   -- true, "SetVariableInt" (or false, reason)
DBH.Game.SetGlobalBool(name, value)
DBH.Game.SetGlobalFloat(name, value)
DBH.Game.SetGlobalString(name, value)
DBH.Game.SetGlobal(name, value)      -- dispatches on the Lua value type
-- Deprecated aliases: DBH.GlobalVariable(name) = GetGlobalInt(name),
-- DBH.SetGlobalVariable(name, value) = SetGlobal(name, value)
```

Reads are explicit because the store has a separate native getter for each
value type; trying them in order can misread a non-int global (for example an
int getter returning `0` for a bool slot). The typed getters call the matching
mapped `GS_GLOBAL_VARIABLES` method directly (`docs/com-instance-methods.md`)
with no guessing fallback. The typed setters validate their Lua value type (Int
requires a finite integral number, Float a finite number, Bool a boolean,
String a string), call the matching `SetVariable*` method behind `pcall`, and return
`true, method` or `false, reason`. `DBH.Game.SetGlobal` keeps the older
value-dispatched setter shape; `DBH.GlobalVariable` is the int-only historical
reader, while `DBH.SetGlobalVariable` is the historical setter alias. They
refuse calls during mod load and each surface logs one warning per session.
Int/bool behavior matches the older global wrappers; float and string support is
mapped but not live-verified on the target build. New code should prefer these
named globals or `DBH.Game.Vars` (S12.2) over the observed-owner heuristics.

---

## 3. `DBH.Audio`

Core operations are the filter/mute switch, post subscription and ownership
cleanup. Tuning/policy/discovery knobs (`SetNativePolicy`, custom event lists,
`HashName`, `GetRecentPosts`, `GetStats`) are **advanced/experimental** and
documented here for diagnostics rather than expanded into new public wrappers.

### 3.1 Native hook and filters

A version-keyed detour on the engine's `PostEvent` wrapper (`audio_post`, RVA
`0x6AECA0`) blocks posts by native event hash. Lua supplies names or hashes and
DBHook publishes a lock-free sorted list (max 1024 entries, seqlock with a
Lua-side authoritative vector; readers fail open) that the audio thread
binary-searches. If the anchor does not resolve, the detour is not installed,
`IsAvailable()` returns false and only the Lua script-path filter (489
`COM_SOUND_EVENT` IDs) works.

Hook bit `128` (`kHookAudio`) installs the detour by default when the anchor
resolves and `audio_hook` / `DBH_AUDIO_HOOK` is not disabled; the hook stays
inert until the native filter is enabled. Hashing, the Frida proof and the
wrapper internals are in [`audio-hooks.md`](audio-hooks.md).

### 3.2 Lua surface

```lua
DBH.Audio.IsAvailable()

-- existing script-path filter
DBH.Audio.SetScriptFilter(true)

-- native engine-path filter
DBH.Audio.SetNativeFilter(true)
DBH.Audio.SetNativePolicy("music-play") -- "music-play" | "custom" | "all-music"

-- convenience: native filter (script fallback) + generated music-play policy
DBH.Audio.SetMusicMuted(true)
DBH.Audio.IsMusicMuted()

-- custom event list (used by the default "custom" policy)
DBH.Audio.AddBlockedEvent("Music_Play_Hostage")
DBH.Audio.RemoveBlockedEvent("Music_Play_Hostage")
DBH.Audio.ClearBlockedEvents()

-- discovery
DBH.Audio.HashName("Music_Play_Hostage") --> "0x7F759221"
DBH.Audio.GetStats() --> {
  -- numeric: available, enabled, native_filter, script_filter, muted,
  --   custom_count, posts, native_drops, script_drops, lookup_misses,
  --   drain_lost
  -- strings: policy, owner, last_hash, last_name
}
DBH.Audio.GetRecentPosts(32)
  -- { { hash = "0x...", id = n, frame = n, blocked = bool, name = string|nil }, ... }
DBH.Audio.OnPost(function(post) ... end)
```

`GetRecentPosts(n)` defaults to 16. `OnPost` returns the subscriber index (or
`nil` if the argument is not a function) and is grouped per mod. The setters
return `true` or `false, reason`; `AddBlockedEvent` returns the resolved
`hash`/`name` string or `nil, reason`. `HashName` returns a hex string because
the engine's `lua_Number` is a 4-byte float.

The **default policy is `"custom"` with an empty list**: installing the hook is
inert until a mod adds an event and calls `SetNativeFilter(true)`. No chapter-1
hash ships as a global mute. `SetMusicMuted(true)` is the broad opt-in: it
enables the native filter and the generated `music-play` policy, falling back to
the script filter only when the native hook is unavailable. That policy
includes the menu loop, the credits song and diegetic cues, is not
chapter-scoped and cannot stop an already-playing instance. `"all-music"` is
broader still; keep it opt-in.

Audio configuration is owned by the mod that made the call. When the last
audio-owning mod unloads or reloads, DBHook resets the filters, policy and mute
flag and clears the custom list, so a deleted mod cannot leave the session
muted. The mute is not retroactive.

### 3.3 Event delivery, diagnostics and scope

The detour never calls Lua. It records posts into a fixed-size lock-free ring
(256 slots); the Lua tick drains up to 32 and dispatches `OnPost` before
`OnFrame`, only when a subscriber exists. Records lost to ring overwrite are
reported as `drain_lost`.

Exports: `DBHook_AudioAvailable`, `DBHook_AudioPostCount`,
`DBHook_AudioNativeDropCount`, `DBHook_AudioScriptDropCount`. The script filter
works independently and counts drops separately.

The verified event is chapter 1 only: `Music_Play_Hostage` (`12165`,
`0x7F759221`). Other chapters may use different names, state-driven music or
mix-bus events; use `GetRecentPosts` plus `HashName` to discover them. The
discovery recipe and the live proof are in [`audio-hooks.md`](audio-hooks.md)
S6-S7.

---

## 4. `DBH.Perf`

Read-only timing helpers for mod pacing and diagnostics:

```lua
DBH.Perf.GetFrameTimeMs()   -- last frame length, from QPC
DBH.Perf.GetFps()           -- 1000 / GetFrameTimeMs()
DBH.Perf.GetTimeMs()        -- monotonic ms since bridge init
```

`GetFrameTimeMs()` is measured at the top of the frame tick, before mods run,
so a mod that scales movement by it is frame-rate independent. It is clamped
to `[1, 250]` ms so a loading hitch or debugger break cannot teleport the
camera. `GetTimeMs()` is the clock for anything expressed in seconds rather
than frames (poll intervals, timed sequences, throttled logging); it is
monotonic and independent of the frame rate. Because `lua_Number` is a 4-byte
float, past roughly 4.6 hours of uptime it advances in 2 ms steps: fine for
pacing, not for measurement.

Keep this namespace read-only. Do not add frame-control or timing mutations
here.

---

## 5. `DBH.Input`

Poll-only keyboard/mouse state. It does not hook or consume the engine's input;
the native half calls Win32 `GetAsyncKeyState` on the Lua thread.

```lua
DBH.Input.IsKeyDown("C")       -- held
DBH.Input.WasPressed("C")      -- edge, sampled once per frame
DBH.Input.WasReleased("C")
DBH.Input.Held("NUMPAD8")      -- held, also accepts the NumLock/Shift twin
DBH.Input.Twin("NUMPAD8")      -- "UP" (and NUMPAD2/4/6, 9/3, 7/1, both ways)
DBH.Input.NumLock()            -- true when the NumLock toggle is on
```

Names are case-insensitive: single letters/digits, `F1`-`F12`, `NUMPAD0`-
`NUMPAD9`, arrows, `SPACE`, `ENTER`/`RETURN`, `ESC`/`ESCAPE`, `TAB`, `SHIFT`,
`CTRL`/`CONTROL`, `ALT`, `MOUSE1`-`MOUSE5`, and the other common keys in the
boot map; a numeric virtual-key code is accepted directly, and an unknown name
returns false. Edge state is sampled once per frame (`_keydown`), so several
mods can observe the same key without consuming each other's press. Sample from
`DBH.OnFrame` (or an event callback), not from a mod's top-level chunk.

Windows quirk: **with NumLock ON**, holding Shift makes the pad report as
`UP`/`DOWN`/`LEFT`/`RIGHT` (and `HOME`/`END`/`PAGEUP`/`PAGEDOWN`) instead of
`NUMPAD8`/`2`/`4`/`6` (and `7`/`1`/`9`/`3`), so polling `NUMPAD8` returns
false. `Twin(name)` names the other half and `Held(name)` accepts either;
`NumLock()` reads the low bit of `GetAsyncKeyState(VK_NUMLOCK)`. A mod that
binds both halves to different actions keeps its own guard (see
`mods/freecam.lua`).

---

## 6. `DBH.Mem`

Read/write primitives for mods that follow engine pointers. Addresses are
lightuserdata; offsets and floats are numbers.

```lua
DBH.Mem.Base()                 -- module base
DBH.Mem.At(rva)                -- Base() + rva
DBH.Mem.Ptr(userdata)          -- wrapper/userdata address
DBH.Mem.Add(ptr, off)          -- ptr + off (negative allowed)
DBH.Mem.Diff(a, b)             -- a - b (small values only)
DBH.Mem.InModule(ptr)          -- inside the exe image
DBH.Mem.Valid(ptr[, len])      -- committed, readable range
DBH.Mem.ReadU8/U32/U64/F32(ptr)
DBH.Mem.ReadU64At(ptr, off)    -- read with an offset, one call per field
DBH.Mem.ReadF32At(ptr, off)
DBH.Mem.ReadF32s(ptr, n)       -- up to 16 floats, multiple returns
DBH.Mem.ScanQword(start, len, value[, step])
DBH.Mem.FindVtable(addr, max[, hint, radius])
DBH.Mem.WriteU8/U32/F32(ptr, v)
DBH.Mem.WriteF32s(ptr, v1..v16)
DBH.Mem.WriteMat4(ptr, t)      -- t[1..16] in one write
```

- `Valid` is a `VirtualQuery` walk over the range: committed, not
  `PAGE_NOACCESS`, not `PAGE_GUARD`. Discovery code should use it instead of
  inferring liveness from a read that happened to fail, and re-check cached
  pointers with it after a scene change.
- `ScanQword` searches a **caller-bounded** range (capped at 64 MB, unmapped
  holes skipped) and returns the first address holding `value`. This is the
  bounded counterpart to `FindVtable`, which walks the whole private heap.
- Every read re-checks the range, and every write re-checks it and restores the
  original page protection, so a stale pointer fails instead of faulting.
- `WriteMat4` exists for the per-frame case: with a persistent 16-float table it
  writes a matrix with no allocation and no `unpack` in the hot path. It returns
  false if `t` is not a table.
- Numbers are 4-byte floats, so they are exact only up to 2^24 and, above that,
  only at the step the exponent allows (2 at 16-24 MB, 4 at 32-64 MB). Every RVA
  used in this repository is a multiple of 4, which is why `At(rva)` is safe;
  for arbitrary addresses use `Base()` plus `Add` with a lightuserdata operand.

---

## 7. `DBH.File` and `DBH.Config`

Mods have no `io`, so file access is native and limited to paths inside
`<game>\mods`. A path may contain subdirectories (`MyMod/settings.cfg`) so a
folder mod can keep data next to its chunk; every component is validated (drive
letters, absolute paths, `.`/`..` and Windows reserved characters are rejected)
and reads are capped at 64 KB. Subdirectories must already exist.

```lua
DBH.File.Read(name)            -- string|nil
DBH.File.Write(name, text)     -- true|false
DBH.File.Exists(name)
DBH.File.Delete(name)
```

`DBH.Config` is a small `key = value` layer on top of `DBH.File`:

```lua
local cfg, existed, used, seen = DBH.Config.Load('thing.cfg', DEFAULTS, HEADER)
DBH.Config.Save('thing.cfg', cfg, HEADER)
DBH.Config.Template(t)         -- sorted "key = value" text
```

`Load` starts from the defaults, parses `key = value` lines (comments and blanks
ignored), coerces each value to the **type of the default**, and drops unknown
keys, so a typo cannot silently change behaviour:

- number: `tonumber(v)`, default kept when unparseable;
- boolean: `yes`/`true`/`1`/`on` are true, anything else false;
- string: trimmed, default kept when empty.

A missing file is written as `HEADER .. Template(defaults)`, which makes a
mod's config self-documenting and player-editable on first run; `Load` then
returns the defaults with `existed=false, used=0, seen=0`. Otherwise it returns
`existed=true` and the number of applied keys (`used`) and keys found (`seen`).
Key lookup is lowercased, so `DEFAULTS` keys should be lowercase.

---

## 8. `DBH.Sequence`

Mod-owned SEQUENCE load-path rules (type `0x10C0`). The fix runs in memory while
the engine streams the entry; the archive is never modified. See
[`sequence-patch.md`](sequence-patch.md) for the ring-buffer model and the
10168 offset facts.

```lua
DBH.Sequence.Subst(fromHex, toHex)                 -- pattern rule, any stream
DBH.Sequence.Patch(size, offset, fromHex, toHex)   -- offset rule, size-identified stream
DBH.Sequence.Clear()                               -- drop this mod's rules
DBH.Sequence.Stats()                               -- { rules = n, applied = n }
```

- `Subst` mirrors `seq_subst`: the byte run must arrive contiguously in one
  read. `Patch` works for any read granularity because it is anchored to a
  logical offset inside a stream whose total size equals `size`.
- Both verify the `from` bytes before writing, so a size collision cannot
  corrupt another resource.
- Limits: 512 rules per session, 256 bytes per pattern. Numbers are Lua 4-byte
  floats; pass a string (`"0x54C5"`) for exact values above 2^24.
- Rules are registered under the calling mod and released on unload/reload;
  `Clear()` releases the calling mod's rules immediately.

The THANKS choice needs no SEQUENCE rule: restore it by writing
`bHankHelpedInterrogation` at run time from Police Works (`mods/ContentRestored`).
The record layout, slot order and the earlier slot mistakes are documented in
[`sequence-patch.md`](sequence-patch.md).

`seq_patch=0` / `DBH_SEQ_PATCH=0` removes both SEQUENCE detours (kill switch);
there is no compiled-in rule since 0.13.0.

---

## 9. `DBH.Scripts`

Mod-owned chunk replacement, the runtime counterpart of `script_subst`:

```lua
DBH.Scripts.Replace(match, path)   -- path relative to <game>\mods
```

`match` is a case-insensitive substring of the chunk's embedded source name
(`{tag}Human Name`); `path` points at a Lua binary chunk built by
`tools/build_luac_float.ps1` (for example `"SomeMod/some_script.luac"`). The
path is UTF-8. The file is loaded lazily on the first matching `lua_load`,
exactly like an ini rule; a failed load (missing file, bad header) is retried on
the next match, so writing the file while the game is running works. Rules are
owned by the calling mod and freed on unload/reload; owner names longer than
127 bytes are rejected so release can always match exactly.

**Caution:** replacing a shipped script works only if the replacement chunk is
behaviourally equivalent to the original. A chunk rebuilt from
`tools/qdlua/lua51_decomp.py` output is not guaranteed equivalent - the
decompiler is lossy by construction, and a difference can silently break the
script rather than fail loudly. Validate the rebuilt chunk against the shipped
one with `py -3 tools/qdlua/qdlua.py verify <shipped.luac> <rebuilt.luac>`;
it reports every prototype whose code, constants, locals or upvalues differ
(see [`qdlua-tool.md`](qdlua-tool.md) S13.6-S13.9). Prefer observing engine
state from `DBH.OnFrame` / `DBH.Game.Vars` when the goal is to react to an
existing event rather than to change script logic.

The ini form (`script_subst=match=path`) still works; ini and mod rules share
one table of 16 slots, matched in registration order.

---

## 10. `DBH.Plugins`

A one-way channel from Lua mods to native plugins:

```lua
local ok, why = DBH.Plugins.Send(channel, text)
```

Mods cannot load native modules (there is no `require`/`package.loadlib`, and a
module bundling its own Lua would not match the game's float-`lua_Number` VM),
so work that needs native code - speech output, IPC, file formats - lives in a
plugin, and the mod hands it strings. `channel` is a free-form name of 1..63
bytes without NUL, so several plugins can share the event; `text` is up to
64 KiB of bytes, passed through unchanged (UTF-8 by convention, embedded NULs
allowed). The plugin receives `DBH_EVENT_MOD_MESSAGE` with a `DBH_ModMessage`
that also names the sending mod (loader-owned current mod; `DBH.GetCurrentMod()`,
`""` outside a mod).

Delivery is synchronous on the calling (game) thread. `Send` returns `true` once
at least one plugin received it, otherwise `false` plus a reason: no plugin
subscribed, an invalid channel, text over 64 KiB, or a plugin faulted while
handling it (the guard abandons that delivery). Plugins should copy the strings
and return; see [`hooks.md`](hooks.md) S7.2.

---

## 11. `DBH.Dev.Nav` (demo/diagnostic only)

`DBH.Dev.Nav` is demo/diagnostic surface with unresolved retail anchors. The old
`DBH.Nav` name is kept only as a deprecated compatibility alias.

```lua
DBH.Dev.Nav.Available()  -- true when enabled, resolved for this build, and not
                         -- switched off after an engine fault
DBH.Dev.Nav.FindPath(sx, sy, sz, ex, ey, ez [, profile])
  -- -> { status = n, length = metres, ms = engine solve time,
  --      points = { {x, y, z}, ... } }   or nil, reason
```

This is the engine's own navmesh route between two world positions. It moves
nobody. `points` runs from the start snapped onto the navmesh, through the
corners, to the snapped end, up to 128 points; `length` is horizontal.

Statuses:

- 0: route found (two points when the straight line is clear);
- 4: cut off at 127 polygons, with points;
- 8 / 9: the start / end is not on the navmesh;
- 10: different regions;
- 11: no route.

`profile` (0 to 4, default 2, the walking controller's) selects the engine's
area cost table. Errors (`nil` plus a reason): `six numbers required`,
`unavailable`, `AI service not created`, `no navmesh`,
`start not near the navmesh`, `engine fault; route query now off` (the query is
off for the session), `busy`. The navmesh anchors are located on the demo build
only; see [`hooks.md`](hooks.md) S7.5.

---

## 12. `DBH.Game`

`DBH.Game` is an event- and value-driven facade over traffic the engine already
generates. It does not guess at native getters:

- **Lifecycle events** come from the CppCall detour: `SceneStart/End`,
  `SubSceneStart/End`, `PauseStart/End`, `MindPalaceStart/End`, `Analyze`,
  `Reconstruct`. These are method names, not hardcoded service pointers.
- **Live scene** is the storyboard's own `SetVariableString` of its scene-label
  variable (`e0ceec34-3cc2-4ae8-b5b2-bd7477dc9fed` -> `"0301C Police Works"`).
  The detour caches it, so `GetSceneName()` names the running scene with no
  polling and no `CppCall` from Lua. This GUID is game data from the BigFile
  `GAME_OBJECT_GROUP` symbol bank (`GM strSceneName`, id `4fd306b86de1be9c`),
  written by the shipped `Detroit_Storyboard` script. It is not an executable
  anchor and not a mod probe; the name is target-build data, and the observer
  matches only the variable name, not the holder object.
- **Chapter/checkpoint identity** comes from the engine's own save-path strings
  written through `SetVariableString`: `Game/Chapters/<chapter>` and
  `Game/Checkpoints/<chapter>/<checkpoint>`. Those are the values the save
  system stores in `fInternalSave`. The bare `Game/Checkpoints/Checkpoint`
  autosave (no chapter segment) is ignored. The save path is written when the
  game *saves*, so it can lag the live scene by a whole chapter;
  `GetChapterId()` prefers the live label.

`DBH.Game` requires the CppCall hook (bit 32) and the frame dispatcher (bit 1).
With no `hook_mask` override the supported MinGW build installs the full set
(`kHookAll`, `0x1FF`) under the default config, so both are present by default;
optional hooks still depend on their anchors and switches (`no_mods`,
`audio_hook`, `seq_patch`). With CppCall disabled the read-only core has no
source and returns empty state.

### 12.1 `DBH.Game.Flow` and lifecycle events

```lua
DBH.Game.Flow.GetState()       -- fresh snapshot table (copy)
DBH.Game.Flow.GetSceneName()   -- live scene label, e.g. "0301C Police Works"; nil before one is published
DBH.Game.Flow.GetChapterId()   -- live label when known, else the last save-path chapter
DBH.Game.Flow.GetCheckpoint()  -- last saved checkpoint, e.g. "05C START SHELTER"
DBH.Game.Flow.IsSceneActive()  -- SceneStart/End

-- Canonical lifecycle event subscription:
DBH.Game.OnEvent(fn)
```

`DBH.Game.Flow` is the canonical read-only flow state. `DBH.Game` also keeps
`IsScanMode()` and `IsPaused()` as state accessors. `DBH.Flow`,
`DBH.Game.Flow.OnEvent`, and the old `DBH.Game.GetState`/`GetSceneName`/
`GetChapterId`/`GetCheckpoint`/`IsSceneActive` names are deprecated compatibility
aliases; existing mods keep working. All of them read a snapshot parsed once per
engine frame, with no engine call. Chapter loading (`LoadChapter`/`GetChapters`)
is intentionally not part of the surface.

Snapshot keys: `chapter`, `checkpoint`, `scene` (nil when unset),
`scene_active` (boolean), `scan` (boolean), `paused` (boolean), `subscene`
(index, -1 outside a subscene), `frame`, `generation`, `last_event` (string).
`GetChapterId()` is the live scene label when known and otherwise the last
save-path chapter, which can lag by a whole chapter; outside the story the
label is `MENU`. In this build the scene label *is* the chapter label; the finer
`FOODTRUCK_STREETS` / `02 - SHELTER` names are Lua chunk names and are not
exposed by `CppCall`. `GetCheckpoint()` is the last **saved** checkpoint, not a
live player position.

Events delivered to `OnEvent` are tables `{ type, frame, arg, arg2 }`, where
`type` is one of `scene_start`, `scene_end`, `subscene_start`, `subscene_end`,
`pause_start`, `pause_end`, `scan_start`, `scan_end`, `chapter`, `checkpoint`,
`scene`. `scene` carries the live label in `arg`; `chapter` and `checkpoint`
carry the save path in `arg`; `subscene_start` carries the index in `arg`.
`arg`/`arg2` are nil when empty.

Mods that write into a chapter's variable container must not do it while the
container is being rebuilt. `scene_start`/`scene_end`, `subscene_*`, `pause_*`,
`chapter` and `checkpoint` all fire around those rebuilds, and a checkpoint
loaded from the pause menu keeps the same `scene` label - so key a settle window
off the events, not off the scene string alone.

### 12.2 `DBH.Game.Vars`

Generic typed access to `GC_VARIABLE_CONTAINER`, keyed by `(GUID, object)`. This
is a different store from `GS_GLOBAL_VARIABLES` (`DBH.Game.GetGlobal*` /
`DBH.Game.SetGlobal*`, S2.3): that one is keyed by human-readable names, while
`GC_VARIABLE_CONTAINER` is keyed by GUID plus holder object and supports float,
int, bool and string.

```lua
DBH.Game.Vars.GetFloat(guid, obj)
DBH.Game.Vars.GetInt(guid, obj)
DBH.Game.Vars.GetBool(guid, obj)
DBH.Game.Vars.GetString(guid, obj)
DBH.Game.Vars.Get(guid, obj)           -- tries float, int, bool, string in that order

DBH.Game.Vars.SetFloat(guid, obj, value)
DBH.Game.Vars.SetInt(guid, obj, value)
DBH.Game.Vars.SetBool(guid, obj, value)
DBH.Game.Vars.SetString(guid, obj, value)
DBH.Game.Vars.Set(guid, obj, value)    -- integral numbers become Int; use SetFloat for scores
```

`obj` is a holder handle (`QDScript.GO_<hash>[""]`), a `QDScript` global name
such as `"GO_c368f8ca69bd9565"`, or a raw handle. At the engine boundary getters
take `(guid, obj)` while setters take `(guid, value, obj)`; the wrappers keep
the `(guid, obj, value)` order shown above. Setters return `true`, or
`false, reason`.

`DBH.Game.Vars` stays generic and carries no game-specific relationship
policy. Named relationships (the eight-script registry: `connor_hank`,
`connor_amanda`, `connor_deviance`, `kara_alice`, `kara_luther`, `markus_josh`,
`markus_north`, `markus_simon`, plus short aliases) are available through the
optional helper [`mods/relations.lua.off`](../mods/relations.lua.off): rename
it to `relations.lua` to define `DBH.Game.Relations` with `Entries`,
`RelationIds`, `GetEntry`, `GetRelation`, `SetRelation`, `AddRelation` and
`GetRelationInfo`; unloading removes it again. Those helpers use the generic
`Vars` calls underneath. Every relationship score lives on
`GO_15d77ed32e94a855`; the per-character threshold/tier holder and shared bool
holder (`GO_9494ac0ff3da2456`) are recorded in the helper's `Entries`. The
dynamic `game_object` mirror (`d30194a5-ba08-4495-a382-890c6c04378a`) and shared
bookkeeping ints/strings are not writable because their object is not
statically addressable.

Writes to variables are safe during gameplay and from the pause menu, but
should not be issued while a chapter or scene is loading: the engine rebuilds
the variable container during that transition, and a write that lands inside it
can fault (or be dropped). Reads are safe at any time after the first frame.

`DBH.Game.Vars` resolves the container and holder globals lazily on each call,
so the first call works as soon as the `QDScript.GO_*` globals exist. It must
be called from `DBH.OnFrame` / `DBH.Game.OnEvent`, **not from a mod's top-level
chunk**. During mod load the wrappers refuse - getters return `nil`, setters
return `false, 'not available during mod load'` - and log one warning.

### 12.3 `DBH.Game.Camera`

```lua
DBH.Game.Camera.IsReady()             -- validated 4003/-1 viewport + 4204/named director
DBH.Game.Camera.GetViewportInfo()     -- { GetName, GetType, GetID } or nil
DBH.Game.Camera.GetDirectorInfo()     -- { GetName, GetType, GetID } or nil
DBH.Game.Camera.GetBehavior()
DBH.Game.Camera.SwitchNext()
DBH.Game.Camera.SwitchPrev()
DBH.Game.Camera.GetCamFOV()
DBH.Game.Camera.GetCameraPosition()
DBH.Game.Camera.GetCameraBehavior()
DBH.Game.Camera.SetBehavior(index)
```

`SetFreeCam`/`IsFreeCam` are **not** part of `DBH.Game.Camera`. The parked
experimental commands live under `DBH.Dev.Camera` (see below).

The 4003 viewport and the 4204 director are separate objects. The shipped
options script resolves the director with `opts:GetCameraDirector(1)`, but a
non-nil result is not enough: at a chapter load the engine returned a non-nil
wrapper for the `GM Display` viewport (`view name='GM Display', type=4003,
id=-5`; director identity `nil/nil/nil`). The 0.12.3 gate accepted it and
`ViewportGetCamFOV` faulted at `exe+0x857de5` (read `0x19c`). The wrapper now
validates the gameplay identity pair and caches it per frame: `view` must be
type 4003 / id -1, and `dir` must be type 4204 with a non-empty name
(`CameraDirector_1`). The wrapper compares against named constants
`CAM_VIEW_TYPE=4003`, `CAM_VIEW_ID=-1`, `CAM_DIRECTOR_TYPE=4204`, matching the
mapped `DISPLAY`/`CAMERA_DIRECTOR` identities in `docs/com-instance-methods.md`.
`IsReady()` returns that validated result, and every viewport method requires
it. The viewport methods are **not** covered by the `CppCall` fault guard: a
missing camera context faults at `exe+0x84130d` (freecam, read `0x1f0`) or
`exe+0x857de5` (FOV, read `0x19c`), and `pcall` cannot catch it. Do not call
them directly; use the `DBH.Game.Camera` methods, which resolve and validate the
pair first. Set methods return `false, reason` when called during mod load.

**Experimental freecam under `DBH.Dev.Camera`.** `DBH.Game.Camera` is read-only;
the parked freecam commands are `DBH.Dev.Camera.SetFreeCam(enabled)` and
`DBH.Dev.Camera.IsFreeCam()`, using the same validation gate. A bounded live
experiment called `ViewportMakeFreeCam(1, GetCameraBehavior())` 15 times on the
validated gameplay pair: every call returned without a Lua error or fault, but
`GetBehavior`/`GetCamFOV` were unchanged and there was no visual change. The
path appears to be a photo/debug-camera context, not a gameplay toggle, so the
Dev commands remain parked/inert until proven live. The shipped
`mods/freecam.lua` is a working memory-based freecam: it writes camera node
fields directly through `DBH.Mem`, not through these commands. The read-only
camera API and `DBH.Input` remain supported.

---

## 13. Removed and deferred scope

There are no promised planned namespaces beyond the implemented surface above.
The following were cut from the public/planned API because they need unsafe
native state or would mirror engine methods 1:1:

- `DBH.Game.Choices` / `DBH.Game.QTE` — require native user-action/Mpar/timing
  internals; no safe mapped state.
- `DBH.Game.Flow.GetChapters` / `LoadChapter` — save-affecting chapter loading;
  `Flow` is read-only.
- `DBH.Game.Actors` (`GetLocal`, `SetNoclip`) — no proven tested operation yet.
- `DBH.GameManager`, `DBH.Class(name)`, `DBH.Settings` — broad facades are not
  promised; targeted helpers can be added later only if they earn their place.
- `DBH.Perf.GetCppCallCount` / `GetModPollTimeMs` — not implemented.

Use raw `CppCall`/mapped COM metatable methods only as an advanced escape hatch
from `OnFrame`/event callbacks, not as a per-frame substitute for curated
wrappers. `DBH.Dev` is implemented for diagnostics, experimental and legacy
helpers.

---

## 14. Scope decisions

- **Layering:** read-only first, then one typed validated action per operation,
  then experimental or risky native operations behind `DBH.Dev` or plugin-only
  APIs - not in the public `DBH.Game` surface.
- **Design rule:** a DBH wrapper earns its place only if it adds validation,
  boot/object guards, per-frame caching, consistent failure returns, lifecycle
  ownership/cleanup, events/hooks, a non-COM capability, or a stable
  compatibility contract. Do not add wrappers just because a COM method exists.
- **Compatibility:** old top-level owner helpers, `DBH.Flow`, legacy
  `DBH.Game` getters, `DBH.Nav`, `DBH.GlobalVariable` (int-only alias of
  `GetGlobalInt`)/`DBH.SetGlobalVariable` (alias of `SetGlobal`) and
  `DBH.Game.Flow.OnEvent` remain functional aliases with the canonical names
  documented above. New code should use the canonical names and `DBH.Dev` for
  diagnostics.
- **Write gating (open):** whether mutating `DBH.Game` calls need an explicit
  opt-in flag, or whether clear submodule names and documentation are enough.
- **Mod-loader timing and the closed scan-mode report** are covered in
  [`hooks.md`](hooks.md) S8 and S10.

---

## 15. Provenance

- Native audio path, verified block and shipped filter:
  [`audio-hooks.md`](audio-hooks.md), `src/DBHook/src/audio/audio.{h,cpp}`,
  `src/DBHook/src/audio/audio_events.h`, `src/DBHook/src/audio/music_events.h`,
  `src/DBHook/src/asm/thunks.S`, `src/DBHook/src/core/hooks.cpp`
  (`InstallHooks`), and `FilterPostComSoundEvent` in
  `src/DBHook/src/audio/audio.cpp`.
- Audio event generator: `tools/gen_audio_events.py` (BigFile
  `COM_SOUND_EVENT` metadata).
- Lua surface: `src/DBHook/lua/boot.lua` (embedded at build time by
  `tools/embed_lua.cmake` as `kBootSrc`), with native bindings in
  `src/DBHook/src/lua/lua_api.inc` and `src/DBHook/src/lua/lua_bridge.cpp`.
- Earlier state-read probe: `mods/archive/gamestate.lua`.
