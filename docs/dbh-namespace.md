# DBH namespace: Audio, Input, Perf, Mem, File, Game

Reference for the Lua surface exposed by `DBHook.dll`. Implemented namespaces are
documented in full; planned surfaces are marked **planned**. See
[`status.md`](status.md) for build state and [`audio-hooks.md`](audio-hooks.md)
for the audio implementation.

Implemented: `DBH.Audio`, `DBH.Perf` (partial), `DBH.Input`, `DBH.Mem`,
`DBH.File`, `DBH.Config`, `DBH.OnUnload`, `DBH.Sequence`, `DBH.Scripts`,
`DBH.Nav` (demo), and
`DBH.Game` (read-only core, `Vars`, `Flow` read half, `Camera`).

---

## 1. Why this shape

The native audio path reaches the engine's PostEvent wrapper without a Lua
`CppCall`, so it needed native code in `DBHook.dll`; the Lua side stays a typed
API rather than a wrapper around raw engine pointers. Game-state and
game-manipulation APIs are larger and riskier, so the namespace is split by
capability instead of becoming one `DBH.Game` object.

Address convention: image base `0x140000000`; runtime address is
`module_base + RVA`. Native claims are target-keyed; see [`status.md`](status.md).

---

## 2. `DBH.Audio`

### 2.1 Native hook

A version-keyed entry detour on the engine's PostEvent wrapper (`audio_post`,
RVA `0x6AECA0`) blocks by native event hash. The block set is native: Lua
supplies names or hashes and DBHook publishes a lock-free sorted list (max
1024) that the audio thread binary-searches. If the anchor does not resolve,
the hook is not installed and `IsAvailable()` returns false; the script filter
still works. Hashing, the Frida proof and the wrapper internals are in
[`audio-hooks.md`](audio-hooks.md).

### 2.2 Lua surface (implemented)

```lua
DBH.Audio.IsAvailable()

-- existing script-path filter (489 COM IDs)
DBH.Audio.SetScriptFilter(true)

-- native engine-path filter
DBH.Audio.SetNativeFilter(true)
DBH.Audio.SetNativePolicy("music-play") -- "music-play" | "custom" | "all-music"

-- convenience: native filter (script fallback) + generated music-play policy
DBH.Audio.SetMusicMuted(true)
DBH.Audio.IsMusicMuted()

-- custom per-chapter / per-event control (the default policy)
DBH.Audio.AddBlockedEvent("Music_Play_Hostage")
DBH.Audio.RemoveBlockedEvent("Music_Play_Hostage")
DBH.Audio.ClearBlockedEvents()

-- discovery
DBH.Audio.HashName("Music_Play_Hostage") --> "0x7F759221"
DBH.Audio.GetStats() --> { available, enabled, native_filter, script_filter,
                       --   muted, policy, owner, custom_count, posts, native_drops,
                       --   script_drops, lookup_misses, drain_lost,
                       --   last_hash, last_name }
DBH.Audio.GetRecentPosts(32) --> { {hash="0x...", id=..., frame=..., blocked=..., name=...}, ... }
DBH.Audio.OnPost(function(post) ... end)
```

The **default policy is `"custom"` with an empty list**: installing the hook is
inert until a mod adds a hash and calls `SetNativeFilter(true)`. No chapter-1
hash ships as a global mute.

`SetMusicMuted(true)` is the broad opt-in: it enables the native filter and the
generated `music-play` policy, falling back to the script filter only when the
native hook is unavailable. That policy includes the menu loop, the credits song
and diegetic cues, so it is not chapter-scoped and cannot stop an
already-playing instance. `"all-music"` is broader still; keep it opt-in.

Audio configuration is owned by the mod that made the call. When the last
audio-owning mod unloads or reloads, DBHook resets the filters, policy and mute
flag and clears the custom list, so a deleted mod cannot leave the session
muted. The mute is not retroactive. Hashes are returned as strings because the
engine's `lua_Number` is a 4-byte float.

### 2.3 Event delivery

The detour never calls Lua. It records posts into a fixed-size lock-free ring
(256 slots); `DBH._tick` drains up to 32 on the Lua thread and dispatches
`OnPost` before `OnFrame`, only when a subscriber exists. `GetRecentPosts(n)` is
the pull-based alternative. Records lost to ring overwrite are reported as
`drain_lost`.

### 2.4 Chapter scope

The verified event is chapter 1 only: `Music_Play_Hostage` (`12165`,
`0x7F759221`). Other chapters may use different names, state-driven music, or
mix-bus events. The default is custom-only with an empty list, not a hardcoded
chapter-1 hash; use `GetRecentPosts` plus `HashName` to discover exceptions.
The discovery recipe and the live chapter-1 proof are in
[`audio-hooks.md`](audio-hooks.md) S6-S7.

### 2.5 Threading and diagnostics

The list is a seqlock (sorted hashes, max 1024) with a Lua-side authoritative
vector; readers fail open. The 256-slot post ring is lock-free. Hook bit `128`
(`kHookAudio`) installs the detour by default when the anchor resolves and
`audio_hook` / `DBH_AUDIO_HOOK` is not disabled; it stays inert until the native
filter is enabled. Exports: `DBHook_AudioAvailable`,
`DBHook_AudioPostCount`, `DBHook_AudioNativeDropCount`,
`DBHook_AudioScriptDropCount`. The script filter works independently and counts
drops separately.

---

## 3. `DBH.Perf`

Small read-only helpers, useful for mod timing and performance work:

```lua
DBH.Perf.GetFrameTimeMs()   -- implemented: last frame length, from QPC
DBH.Perf.GetFps()           -- implemented: 1000 / GetFrameTimeMs()
DBH.Perf.GetTimeMs()        -- implemented: monotonic ms since bridge init
DBH.Perf.GetCppCallCount()  -- planned
DBH.Perf.GetModPollTimeMs() -- planned
```

`GetFrameTimeMs()` is measured at the top of the frame tick, before mods run, so
a mod that scales movement by it is frame-rate independent. It is clamped to
[1, 250] ms: a loading hitch or a debugger break must not teleport the camera.

`GetTimeMs()` is the clock for anything expressed in seconds rather than frames —
poll intervals, timed sequences, throttled logging. It is monotonic and does not
follow the frame rate, so `frame % 120` (two seconds at 60 fps, 0.8 s at 144 fps)
can be replaced by an interval. `lua_Number` is a 4-byte float here, so past
~4.6 hours of uptime it advances in 2 ms steps: fine for pacing, not for
measurement.

`DBH.LogRate(key, ms, fmt, ...)` logs through `DBH.Log` at most once per
interval. `key` separates call sites so two mods can throttle independently:

```lua
DBH.LogRate('freecam', 2000, 'pos=(%.2f,%.2f,%.2f)', x, y, z)
```

Keep this namespace read-only. Do not add frame-control or timing mutations
here.

---

## 3.5. `DBH.Input` (0.12.3)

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

Names are case-insensitive: single letters/digits, `F1`-`F12`, `NUMPAD0`-`NUMPAD9`,
arrows, `SPACE`, `ENTER`, `ESC`, `TAB`, `SHIFT`, `CTRL`, `ALT`, `MOUSE1`-`MOUSE5`,
and the other common keys in the boot map. `WasPressed`/`WasReleased` keep one
edge state per frame, so several mods can observe the same key without consuming
each other's press. Sample from `DBH.OnFrame` (or a `DBH.Game.OnEvent` callback),
not from a mod's top-level chunk.

Windows quirk worth knowing: **with NumLock ON**, holding Shift makes the pad
report as `UP`/`DOWN`/`LEFT`/`RIGHT` (and `HOME`/`END`/`PAGEUP`/`PAGEDOWN`)
instead of `NUMPAD8`/`2`/`4`/`6` (and `7`/`1`/`9`/`3`). Polling `NUMPAD8` then
reads false. `Twin(name)` names the other half and `Held(name)` accepts either;
`NumLock()` exposes the toggle (the low bit of `GetAsyncKeyState(VK_NUMLOCK)`,
which works from any thread, unlike the per-thread `GetKeyState` copy). A mod
that binds both halves to different actions keeps its own guard — freecam.lua
ignores a twin whose own bind belongs to another action, so one key never fires
two of them. Users who fly with the pad under Shift should keep NumLock off; the
pad then always reports the navigation keys, which `Held` resolves the same way.

`DBH.LogFlush()` drains the async logger synchronously. Use it before a native
call that can hard-fault, so the breadcrumb is on disk if the game dies.

---

## 3.6. `DBH.Mem` (0.12.6)

Read/write primitives for mods that follow engine pointers. Addresses are
lightuserdata (the engine's `lua_Number` is a 4-byte float, so a 64-bit pointer
would lose bits); offsets and floats are numbers.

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

- `Valid` is a `VirtualQuery` walk over the range: committed, not `PAGE_NOACCESS`,
  not `PAGE_GUARD`. Discovery code should use it instead of inferring liveness
  from a read that happened to fail, and re-check cached pointers with it after a
  scene change.
- `ScanQword` searches a **caller-bounded** range (capped at 64 MB, unmapped holes
  skipped) and returns the first address holding `value`. This is the bounded
  counterpart to `FindVtable`, which walks the whole private heap: a discovery
  pass should say how far it is willing to look.
- Every read re-checks the range, and every write re-checks it and restores the
  original page protection, so a stale pointer fails instead of faulting.
- `WriteMat4` exists for the per-frame case: with a persistent 16-float table it
  writes a matrix with no allocation and no `unpack` in the hot path.
- Numbers are 4-byte floats, so they are exact only up to 2^24 and, above that,
  only at the step the exponent allows (2 at 16-24 MB, 4 at 32-64 MB). Every RVA
  used in this repository is a multiple of 4, which is why `At(rva)` is safe;
  for arbitrary addresses use `Base()` plus `Add` with a lightuserdata operand.

---

## 3.7. `DBH.File` and `DBH.Config` (0.12.6)

Mods run in a bare environment with no `io`, so file access is native and limited
to paths inside `<game>\mods`. A path may contain subdirectories
(`MyMod/settings.cfg`) so a folder mod can keep data next to its chunk; every
component is validated (drive letters, absolute paths, `.`/`..` and the Windows
reserved characters are rejected) and reads are capped at 64 KB.

```lua
DBH.File.Read(name)            -- string|nil
DBH.File.Write(name, text)     -- true|false
DBH.File.Exists(name)
DBH.File.Delete(name)
```

`DBH.Config` is the shared implementation of what every mod was writing by hand:

```lua
local cfg, existed, used, seen = DBH.Config.Load('thing.cfg', DEFAULTS, HEADER)
DBH.Config.Save('thing.cfg', cfg, HEADER)
DBH.Config.Template(t)         -- sorted "key = value" text
```

`Load` starts from the defaults, parses `key = value` lines (comments and blanks
ignored), coerces each value to the **type of the default** (number, boolean,
string), and drops unknown keys, so a typo cannot silently change behaviour:

- number: `tonumber(v)`, default kept when unparseable
- boolean: `yes`/`true`/`1`/`on` are true, anything else false
- string: trimmed, default kept when empty

A missing file is written as `HEADER .. Template(defaults)`, which is what makes
a mod's config self-documenting and player-editable on first run. `existed`,
`used` (keys applied) and `seen` (keys found) are returned for logging.

---

## 3.8. `DBH.OnUnload` (0.12.6)

```lua
DBH.OnUnload(fn)
```

Registers teardown for the current mod, run when the mod changes or is
disabled: a loose file edited/renamed to `*.lua.off`/deleted, a folder file
edited/added/removed or the folder disabled via `<Folder>.off`, or all mods
disabled. This is the only safe place to
undo a patch: a reload drops the mod chunk and every function it defined, so an
undo written as top-level code would never run again.

Callbacks run in the mod environment with the usual CppCall fault recovery, while
`DBH._loading` still names the mod (so audio ownership and diagnostics are
attributed correctly). A failing callback is logged as
`DBH.OnUnload[<mod>] callback <n> error: ...` and does not stop the others.
`DBH._unload[<mod>]` is removed before the callbacks run, so a reload starts with
a clean list.

---

## 3.9. `DBH.Sequence` (0.13.0)

Mod-owned SEQUENCE load-path rules (type `0x10C0`). The fix runs in memory while
the engine streams the entry; the archive is never modified. See
`docs/sequence-patch.md` for the ring-buffer model and the 10168 offset facts.

```lua
DBH.Sequence.Subst(fromHex, toHex)                 -- pattern rule, any stream
DBH.Sequence.Patch(size, offset, fromHex, toHex)   -- offset rule, size-identified stream
DBH.Sequence.Clear()                               -- drop this mod's rules
DBH.Sequence.Stats()                               -- { rules = n, applied = n }
```

- `Subst` mirrors `seq_subst`: the byte run must arrive contiguously in one read.
- `Patch` works for any read granularity because it is anchored to a logical
  offset inside a stream whose total size equals `size`.
- Both verify the `from` bytes before writing, so a size collision cannot
  corrupt another resource.
- Limits: 16 rules per session, 256 bytes per pattern. Numbers are Lua 4-byte
  floats; pass a string (`"0x54C5"`) for exact values above 2^24.
- Ownership: rules are registered under `DBH._loading` and released by
  `SequenceReleaseOwner` in `ClearModCallbacks` on unload/reload. `Clear()`
  releases the calling mod's rules immediately.

```lua
-- ContentRestored/init.lua (0.13.x)
-- The shipped THANKS choice needs no SEQUENCE rule: its third slot already
-- reads Locked = (bHankHelpedInterrogation) == (false). Restore the choice by
-- writing that flag at run time, from Police Works, where its holder exists.
```

Slot order is Visible, Default, Locked; the per-slot byte is the fallback value
used when the slot has no expression, not a presence bit. Forcing slot C to
`== (true)` inverts the lock, and forcing slot A hides the choice whenever its
condition is false - both were bugs in the first version of this example.

`seq_patch=0` / `DBH_SEQ_PATCH=0` removes both SEQUENCE detours (kill switch);
there is no compiled-in rule since 0.13.0.

---

## 3.10. `DBH.Scripts` (0.13.0)

Mod-owned chunk replacement, the runtime counterpart of `script_subst`:

```lua
DBH.Scripts.Replace(match, path)   -- path relative to <game>\mods
```

`match` is a case-insensitive substring of the chunk's embedded source name
(`{tag}Human Name`); `path` points at a Lua binary chunk built by
`tools/build_luac_float.ps1` (for example `"SomeMod/some_script.luac"`). The
path is UTF-8. The file is loaded lazily on the first matching `lua_load`,
exactly like an ini rule; a failed load (missing file, bad header) is retried on
the next match, so writing the file while the game is running works. The rule is
owned by the calling mod and freed on unload/reload (`ScriptsReleaseOwner` in
`ClearModCallbacks`); owner names longer than 127 bytes are rejected so release
can always match exactly.

**Caution:** replacing a shipped script only works if the replacement chunk is
behaviourally equivalent to the original. A chunk rebuilt from
`tools/qdlua/lua51_decomp.py` output is *not* guaranteed equivalent: the
decompiler is lossy by construction, and a difference can silently break the
script rather than fail loudly. One such loss has been fixed (the
short-circuit initializer `local f = t[expr] or t.Default`, see
`docs/qdlua-tool.md` 13.6 and 13.7), but the general rule stands - never assume a
round-trip preserves behaviour. Validate the rebuilt chunk against the shipped
one with `py -3 tools/qdlua/qdlua.py verify <shipped.luac> <rebuilt.luac>` (13.9);
it reports every prototype whose code, constants, locals or upvalues differ.
Prefer observing engine state from `DBH.OnFrame` / `DBH.Game.Vars` when the goal
is to react to an existing event rather than to change script logic.

The ini form (`script_subst=match=path`) still works; ini and mod rules share one
table of 16 slots, matched in registration order.

## 3.11. `DBH.Plugins` (0.14.8)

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
that also names the sending mod (`DBH._loading`, `""` outside a mod).

Delivery is synchronous on the calling (game) thread. `Send` returns `true` once
at least one plugin received it, otherwise `false` plus a reason: no plugin
subscribed, an invalid channel, text over 64 KiB, or a plugin faulted while
handling it (the guard abandons that delivery). Plugins should copy the strings
and return; see `hooks.md` S7.2.

## 3.12. `DBH.Nav` (0.14.10, demo)

```lua
DBH.Nav.Available()  -- true when enabled, resolved for this build, and not
                     -- switched off after an engine fault
DBH.Nav.FindPath(sx, sy, sz, ex, ey, ez [, profile])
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
area cost table. Errors (`nil` plus a reason): unavailable, AI service not
created, no navmesh, start not near the navmesh, an engine fault (the query is
then off for the session), busy. Positions come from the mod. See `hooks.md`
S7.5.

---

## 4. `DBH.Game` (0.11.0 read-only core, 0.12.0 `Vars`, 0.14.1 live scene)

**Shipped in 0.11.0: the read-only core.** The runtime trace showed that
`CppCall` exposes no chapter/scene/choice/QTE getters — only lifecycle
notifications. `DBH.Game` therefore does not guess at native getters. It is an
event- and value-driven facade over the traffic the engine already generates:

- **Lifecycle events** come from the CppCall detour: `SceneStart/End`,
  `SubSceneStart/End`, `PauseStart/End`, `MindPalaceStart/End`, `Analyze`,
  `Reconstruct`. These are method names, not hardcoded service pointers.
- **Live scene** is the storyboard's own `SetVariableString` of its scene-label
  variable (`e0ceec34-3cc2-4ae8-b5b2-bd7477dc9fed` -> `"0301C Police Works"`).
  The detour caches it, so `GetSceneName()` names the scene that is running now
  with no polling and no CppCall from Lua. This GUID is game data from the
  BigFile `GAME_OBJECT_GROUP` symbol bank (`GM strSceneName`, id
  `4fd306b86de1be9c`), written by the shipped `Detroit_Storyboard` script. It is
  not an executable anchor and not a mod probe; the name is target-build data,
  and the observer matches only the variable name (not the holder object).
- **Chapter/checkpoint identity** comes from the engine's own save-path strings,
  written through `SetVariableString`:
  `Game/Chapters/<chapter>` and `Game/Checkpoints/<chapter>/<checkpoint>`.
  Those are the same values the save system stores in `fInternalSave`. The bare
  `Game/Checkpoints/Checkpoint` autosave (no chapter segment) is ignored. The
  save path is written when the game *saves*, so it can lag the live scene by a
  whole chapter; `GetChapterId()` therefore prefers the live label.

The implemented surface is deliberately small:

```lua
DBH.Game.GetSceneName()      -- live scene label, e.g. "0301C Police Works"; nil before one is published
DBH.Game.GetChapterId()      -- live scene label when known, else the last save-path chapter
DBH.Game.GetCheckpoint()     -- last saved checkpoint, e.g. "05C START SHELTER"
DBH.Game.IsSceneActive()     -- SceneStart/End
DBH.Game.IsScanMode()        -- MindPalaceStart/End
DBH.Game.IsPaused()          -- PauseStart/End (player pause, not cutscenes)
DBH.Game.GetState()          -- table snapshot of all of the above + subscene/frame/generation
                             -- subscene is -1 outside a subscene (including before the first one)
DBH.Game.OnEvent(fn)         -- lifecycle event subscription
```

`GetCheckpoint()` is the **last saved** checkpoint, not a live player position:
the engine writes the path when it saves. `GetSceneName()` is the live label the
storyboard published for the running scene; it is nil before the first write
(boot, between scenes). `GetChapterId()` returns that label when it is known and
falls back to the chapter of the last save path, which can lag by a whole
chapter; outside the story the label is `MENU`. In this build the scene label
*is* the chapter label; the finer `FOODTRUCK_STREETS` / `02 - SHELTER` names are
Lua chunk names and are not exposed by `CppCall`.

Events delivered to `OnEvent` are tables:
`{ type, frame, arg, arg2 }`, where `type` is one of `scene_start`,
`scene_end`, `subscene_start`, `subscene_end`, `pause_start`, `pause_end`,
`scan_start`, `scan_end`, `chapter`, `checkpoint`, `scene`. `scene` carries the
live label in `arg`; `chapter` and `checkpoint` carry the save path in `arg`;
`subscene_start` carries the index in `arg`.

`DBH.Game` requires the CppCall hook (bit 32) and the frame dispatcher (bit 1).
With no `hook_mask` override the supported MinGW build installs the full set
(`kHookAll`, `0x1FF`) under the default config, so both are present by default;
optional hooks still depend on their anchors and switches (`no_mods`,
`audio_hook`, `seq_patch`). With CppCall disabled the read-only core has no
source and returns empty state.

### 4.1 `DBH.Game.Flow` (0.14.1)

Chapter/scene/checkpoint identity as its own category, per the layering below.
`DBH.Flow` is a shortcut for the same table; the `DBH.Game.*` names remain as
compatibility aliases.

```lua
DBH.Game.Flow.GetSceneName()   -- live scene label
DBH.Game.Flow.GetChapterId()   -- live label when known, else the save-path chapter
DBH.Game.Flow.GetCheckpoint()  -- last saved checkpoint
DBH.Game.Flow.IsSceneActive()  -- SceneStart/End
DBH.Game.Flow.GetState()       -- full snapshot table
DBH.Game.Flow.OnEvent(fn)      -- lifecycle event subscription
```

`GetChapters()` / `LoadChapter(id)` remain planned: they need native chapter
selection, not a `CppCall` getter.

Mods that write into a chapter's variable container must not do it while the
container is being rebuilt. `scene_start`/`scene_end`, `subscene_*`, `pause_*`,
`chapter` and `checkpoint` all fire around those rebuilds, and a checkpoint
loaded from the pause menu keeps the same `scene` label — so key a settle window
off the events, not off the scene string alone.

### 4.2 `DBH.Game.Vars` (0.12.0)

GUID-keyed access to `GC_VARIABLE_CONTAINER`, the service the game's own scripts
use for relationship and deviance values. This is a different store from
`GS_GLOBAL_VARIABLES` (`DBH.GlobalVariable` / `DBH.SetGlobalVariable`): that one
is keyed by human-readable names and only has int/bool setters, while
`GC_VARIABLE_CONTAINER` is keyed by `(GUID, object)` and supports float, int,
bool and string.

The GUIDs and holder-object names are identifiers taken from the shipped
relation/deviance scripts. They are facts needed for interoperability, not
script source, so DBHook ships them as constants instead of discovering them at
runtime. No extracted script bodies or assets are part of the repository.

Generic surface. Typed getters are preferred; `Get` tries float, int, bool,
string in that order:

```lua
DBH.Game.Vars.GetFloat(guid, obj)
DBH.Game.Vars.GetInt(guid, obj)
DBH.Game.Vars.GetBool(guid, obj)
DBH.Game.Vars.GetString(guid, obj)
DBH.Game.Vars.Get(guid, obj)

DBH.Game.Vars.SetFloat(guid, obj, value)
DBH.Game.Vars.SetInt(guid, obj, value)
DBH.Game.Vars.SetBool(guid, obj, value)
DBH.Game.Vars.SetString(guid, obj, value)
DBH.Game.Vars.Set(guid, obj, value)   -- integral numbers become Int; use SetFloat for scores
```

`obj` is a holder handle (`QDScript.GO_<hash>[""]`), a `QDScript` global name
such as `"GO_c368f8ca69bd9565"`, or a raw handle. At the engine boundary getters
take `(guid, obj)` while setters take `(guid, value, obj)`; the wrappers keep the
`(guid, obj, value)` order shown above.

Named relationships, backed by the eight-script registry:

```lua
DBH.Game.Vars.RelationIds()          -- sorted ids
DBH.Game.Vars.GetRelation(id)        -- score float
DBH.Game.Vars.SetRelation(id, value) -- score + previous-score threshold
DBH.Game.Vars.AddRelation(id, delta) -- read-modify-write
DBH.Game.Vars.GetRelationInfo(id)    -- { id, score, threshold, tier, flag }
DBH.Game.Vars.GetEntry(id)           -- raw GUID/object entry
```

Ids: `connor_hank`, `connor_amanda`, `connor_deviance`, `kara_alice`,
`kara_luther`, `markus_josh`, `markus_north`, `markus_simon`; short aliases
`hank`, `amanda`, `deviance`, `alice`, `luther`, `josh`, `north`, `simon`.

Every relationship score lives on `GO_15d77ed32e94a855`. The per-character
threshold/tier holder and the shared bool holder are recorded in
`DBH.Game.Vars.Entries`. `SetRelation` also writes the threshold variable that
the scripts use for their UI delta. The dynamic `game_object` mirror
(`d30194a5-ba08-4495-a382-890c6c04378a`) and the shared bookkeeping ints and
strings are not writable through this surface because their object is not
statically addressable.

Writes are verified live (score round-trip `25 → -1 → 25`, threshold mirrored).
They are safe during gameplay and from the pause menu, but should not be issued
while a chapter or scene is loading: the engine rebuilds the variable container
during that transition, and a write that lands inside it can fault. Reads are
safe at any time after the first frame.

`DBH.Game.Vars` resolves the container and holder globals lazily on each call,
so the first call works as soon as the `QDScript.GO_*` globals exist. It must be
called from `DBH.OnFrame` / `DBH.Game.OnEvent`, **not from a mod's top-level
chunk**: mods load during DBH bootstrap (or a hot reload), both of which run
inside a DBHook detour, and issuing a `CppCall` from there wedges the Lua thread
(the game keeps rendering but never ticks). During mod load the wrappers refuse — getters return
`nil`, setters return `false, 'not available during mod load'` — and log one
warning.

`DBH.Game.Camera` and `DBH.Game.Flow` ship as noted below. The remaining
modules are **design notes, not shipped**:

```lua
DBH.Game.Choices          -- planned: active choices and timers
DBH.Game.Choices.GetActive()
DBH.Game.Choices.SetTimer(seconds)

DBH.Game.QTE              -- planned: QTE state and timing
DBH.Game.QTE.GetActive()
DBH.Game.QTE.SetWindow(seconds)

DBH.Game.Camera           -- implemented in 0.12.4
DBH.Game.Camera.IsReady()             -- validated 4003/-1 viewport + 4204 director
DBH.Game.Camera.GetViewportInfo()     -- { GetName, GetType, GetID } or nil
DBH.Game.Camera.GetDirectorInfo()
DBH.Game.Camera.GetBehavior()
DBH.Game.Camera.SwitchNext()
DBH.Game.Camera.SwitchPrev()
DBH.Game.Camera.GetCamFOV()
DBH.Game.Camera.GetCameraPosition()
DBH.Game.Camera.GetCameraBehavior()
DBH.Game.Camera.SetBehavior(index)
DBH.Game.Camera.SetFreeCam(enabled)   -- experimental; no-op (parked 2026-10-26)
DBH.Game.Camera.IsFreeCam()           -- last successful command
```

The 4003 viewport and the 4204 director are separate objects. The shipped
options script resolves the director with `opts:GetCameraDirector(1)`, but a
non-nil result is **not** enough: at a chapter load the engine returned a
non-nil wrapper for the `GM Display` viewport (`view name='GM Display', type=4003,
id=-5`; director identity `nil/nil/nil`). The 0.12.3 gate accepted it and
`ViewportGetCamFOV` faulted at `exe+0x857de5` (read `0x19c`). `cam_state()` now
validates the gameplay identity pair and caches it per frame: `view` must be
type 4003 / id -1, and `dir` must be type 4204 with a non-empty name
(`CameraDirector_1`). `IsReady()` returns that validated result, and every
viewport method and `SetFreeCam` require it. The viewport methods are **not**
covered by the `CppCall` fault guard: a missing camera context faults at
`exe+0x84130d` (freecam, read `0x1f0`) or `exe+0x857de5` (FOV, read `0x19c`),
and `pcall` cannot catch it. Do not call them directly; use the
`DBH.Game.Camera` methods, which resolve and validate the pair first.
`IsFreeCam()` reports the last successful command, not a live engine read, and
there is no automatic disable on scene changes.

**Parked (2026-10-26).** A bounded live experiment called
`ViewportMakeFreeCam(1, GetCameraBehavior())` directly 15 times on the validated
gameplay pair. Every call returned without a Lua error and without a fault, but
`GetBehavior` and `GetCamFOV` were unchanged before/after and there was no visual
change. The second argument bypasses the handler's null-argument early-out; it
does not activate a free camera. The path appears to be a photo/debug-camera
context (`CreateContext`/`Attach`/`ViewportStartFreeCamAttach`/
`ViewportMakeSpecificFreeCam`), not a gameplay toggle. The
`Camera.SetFreeCam`/`IsFreeCam` API is parked and inert. Separately, the shipped
`mods/freecam.lua` is a working memory-based freecam: it writes the camera node
fields directly through `DBH.Mem`, not through `SetFreeCam`. The parked API is
what "inert" refers to; do not disable the mod on that basis. The read-only
camera API and `DBH.Input` remain supported.

```lua

DBH.Game.Actors           -- planned: local player/NPCs, noclip, teleport
DBH.Game.Actors.GetLocal()
DBH.Game.Actors.SetNoclip(true)

DBH.Game.Flow             -- chapters, scenes, checkpoints (0.14.1: read-only half)
DBH.Game.Flow.GetSceneName()   -- shipped 0.14.1
DBH.Game.Flow.GetChapters()    -- planned
DBH.Game.Flow.LoadChapter(id)  -- planned
```

Layering:

1. **Read-only first.** Done in 0.11.0 for chapter/checkpoint/scene/scan/pause;
   `DBH.Game.Vars` added GUID-keyed reads and writes in 0.12.0. The remaining
   read-only pieces (choice/QTE state) need the native user-action and Mpar
   objects, not a new `CppCall` getter.
2. **Typed actions.** One documented function per operation, with validation
   and a clear failure return.
3. **Experimental native layer.** Keep risky or unrecovered operations behind
   `DBH.Dev` or plugin-only APIs, not in the public `DBH.Game` surface.

`DBH.SetGlobalVariable(name, value)` (0.10.0) remains the owner-less global
store writer (`GS_GLOBAL_VARIABLES`, int/bool only). It is separate from
`DBH.Game.Vars`, which targets `GC_VARIABLE_CONTAINER` by GUID.

`DBH.Game.Vars.SetRelation` is the relationship writer. Camera, noclip and
teleport belong under `Camera` / `Actors`. Choice timers and QTEs belong under
`Choices` / `QTE`. Chapters and checkpoints belong under `Flow`.

Do not add a generic `DBH.Native` or arbitrary native-call escape hatch yet.

---

## 7. Scope decisions

- **Default audio policy:** custom-only with an empty list. The generated
  `music-play` set is explicit opt-in (or part of `SetMusicMuted(true)`).
- **API scope:** `DBH.Audio`, `DBH.Perf` (partial), `DBH.Input`, `DBH.Game.Vars`,
  `DBH.Game.Flow` (read-only half) and `DBH.Game.Camera` are implemented; the
  remaining `DBH.Game` submodules (`Actors`, `Choices`, `QTE`, `GetChapters` /
  `LoadChapter`) are planned.
- **Write gating (open):** whether mutating `DBH.Game` calls need an explicit
  opt-in flag, or whether clear submodule names and documentation are enough.
- **Mod-loader timing and the closed scan-mode report** are covered in
  [`hooks.md`](hooks.md) S8 and S10.

---

## 8. Provenance

- Native path, verified block and shipped filter: `docs/audio-hooks.md`.
- Implementation: `src/DBHook/src/audio/audio.{h,cpp}`,
  `src/DBHook/src/audio/audio_events.h`, `src/DBHook/src/asm/thunks.S`,
  `src/DBHook/src/core/hooks.cpp` (`InstallHooks`), and
  `src/DBHook/src/audio/audio.cpp` (`FilterPostComSoundEvent`).
- Generator: `tools/gen_audio_events.py` (BigFile `COM_SOUND_EVENT` metadata).
- Lua surface: `src/DBHook/lua/boot.lua` (embedded at build time by
  `tools/embed_lua.cmake` as `kBootSrc`), with the native audio bindings in
  `src/DBHook/src/lua/lua_bridge.cpp` (`lua_api.inc`).
- Script filter: `src/DBHook/src/audio/audio.cpp:673`,
  `src/DBHook/src/audio/music_events.h:13`.
- Working read path for future `DBH.Game`: `mods/archive/gamestate.lua`.
