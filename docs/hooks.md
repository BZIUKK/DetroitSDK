# DBHook — hook framework reference

What `DBHook.dll` installs, how the detours are built, and what the plugin / mod
surfaces look like. This is the **current** reference; the chronological history
(dated sessions, incidents, superseded findings) is in
`docs/archive/phase3-journal.md`, and the current build/phase status is in
`docs/status.md`.

- Target SHA-256: `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`
  (`game/DetroitBecomeHuman.exe`, 57,986,328 bytes, Steam app 1222140, ICE
  `8.0.4.Fix` retail).
- Address convention: image base `0x140000000`; every runtime address is
  `module_base + RVA` (the build is ASLR-relocated).
- Version keying: resolution is keyed on the exe SHA-256, so an unknown/drifted
  build is a **safe no-op** — nothing is hardcoded to an absolute address.

---

## 1. Components

| Component | Files | Role |
|---|---|---|
| AOB scanner | `src/DBHSDK/src/aob.cpp`, `include/dbhsdk/aob.h` | IDA-style pattern parse/scan over a mapped module image |
| Version DB | `src/DBHSDK/src/version_db.cpp`, `include/dbhsdk/version_db.h` | `exe sha256 -> {rva, aob, aob_offset}` anchors; RVA-verify then scan fallback |
| Runtime resolver | `src/DBHook/src/runtime.{h,cpp}` | resolves every anchor once; reads the live scheduler |
| Hook engine | `src/DBHook/src/hook_engine.{h,cpp}` | MinHook wrapper; CFG-aware; tracks installed hooks |
| Detours | `src/DBHook/src/hooks.{h,cpp}` | the hook set (section 3) |
| Audio filter | `src/DBHook/src/audio.{h,cpp}`, `src/DBHook/src/audio_events.h` | native post blocklist, `DBH.Audio` state, lock-free post ring |
| Assembly thunks | `src/DBHook/src/thunks.S` | mid-function / arity-agnostic detours |
| Event bus | `src/DBHook/src/event_bus.{h,cpp}` | allocation-free typed pub/sub |
| Crash guard | `src/DBHook/src/guard.{h,cpp}` | first-chance VEH scoped to `DBHook.dll` |
| Plugin ABI + host | `src/DBHook/include/dbh/plugin_api.h`, `src/DBHook/src/plugin_host.{h,cpp}` | C ABI; loads `plugins\*.dll` next to `DBHook.dll` |
| Sample plugin | `src/DBHPluginSample/` | consumes frame + script events |
| Anchor verifier | `tools/verify_anchors.cpp` | offline version-DB validation |
| Vendor | `third_party/minhook` | MinHook (BSD-2) built as static lib `minhook` |

Nothing executes target code during resolution or scanning; all reads are
validated (`IsReadable`) before use.

---

## 2. Version database & anchor resolution

Every anchor carries a Ghidra-derived **RVA** and a byte **signature**.
Resolution prefers the RVA: `candidate = module_base + rva`, and the signature
must match at `candidate - aob_offset`. If the RVA does not validate (a
drifted/unknown rebuild) the scanner searches the mapped image, but only accepts
an **unambiguous** match — several recovered signatures recur (standard
large-frame prologues), and hooking the wrong site is worse than not hooking.

`tools/verify_anchors.exe <exe>` maps the executable as an image and exercises the
real resolution code (no execution). The Phase-3 ten-anchor snapshot: frame
dispatcher `0x5C40A0`, task advance `0x5C41AF`, GCP registrar `0x45E8A0`, GCP
accessor `0x4341B0`, `CppCall` `0x549E90`, `SendEvent` `0x549C30`, runtime context
`0x2A171E8`, Luna VM manager `0x2A14978`, GS VM service `0x2A14110`,
`GCP_SCRIPT_EVENT` `0x2A14358`.

The database now holds **99 anchors** (the Phase-4 recon added the Lua 5.1 C API
anchors and 83 table-driven `NamedAnchor` rows — the literal signature bytes live
in `tools/recon_named_anchors.cpp`; 0.8.0 added `lua_pushlstring` at `0x6B3440`
and the native audio wrapper `audio_post` at `0x6AECA0`). `verify_anchors` reports
**99/99 resolve, 95/95 signature-bearing anchors `sig-unique`, 0 failures** (the
four `.data` globals are RVA-only by nature).

---

## 3. Hook set

| # | Hook | RVA | Kind | Event / output |
|---|---|---|---|---|
| 0 | frame dispatcher `FUN_1405c40a0` | `0x5C40A0` | function entry | `kEventFrameBegin`, `kEventFrameEnd` |
| 1 | task advance `INC dword ptr [RDI]` | `0x5C41AF` | mid-function | `kEventFrameTask` (144x/frame) |
| 2 | Luna `SendEvent` `FUN_140549c30` | `0x549C30` | function entry | `kEventScriptEvent` |
| 3 | `GCP_SCRIPT_EVENT` registrar `FUN_14045e8a0` | `0x45E8A0` | function entry | `kEventScriptSystemReady` |
| 4 | Luna `CppCall` `0x140549e90` | `0x549E90` | function entry | counted only (`HookCppCallCount`) |
| 5 | `lua_load` chunk loader | `0x6B4750` | function entry | script-load trace — logs each named shipped script (`docs/qdlua-tool.md` S11) |
| 6 | native audio post `FUN_1406aeca0` | `0x6AECA0` | function entry (GNU thunk) | `DBH.Audio` post ring + native-drop counter; no event-bus event |

The `CppCall` detour also carries the **script-path music filter**
(`FilterPostComSoundEvent`, `src/DBHook/src/hooks.cpp:1329`): it drops
`PostComSoundEvent` calls whose `ComSoundEvent` ID is in `kMusicEventIds[]`
(`src/DBHook/src/music_events.h:12`) unless the name is a stop/mute/fade-out
transition. The script filter is independently gated by
`AudioScriptFilterEnabled()` and its drops are counted separately. Native Wwise
posts (including the chapter score) now reach the optional entry hook, which
drops them only after a mod enables the native filter. The native path, event
hashing, and the verified chapter-1 block are documented in
`docs/audio-hooks.md`.

Facts that shaped the design:

- The dispatcher is entered with the runtime **scheduler** pointer in `RCX`
  (`mov rdi, rcx`). `scheduler[0]` is the current-task index; the frame counter
  is the dword at `+0x5590` (index `0x1564`). It iterates 144 task slots per pass
  and is driven once per pump iteration by `FUN_1401352b0`.
- The task-advance site is `INC dword ptr [RDI]` (2 bytes) + `MOV EAX,[RDI]` (2)
  + `CMP EAX,0x90` (5): a clean 9-byte, position-independent window — ideal for a
  mid-function hook.
- `SendEvent` is a Lua C function `int SendEvent(lua_State*)`; it is the native
  script-event send primitive. **It never fires in normal play** (see
  limitations).

Hook bits (used by `DBHook_SetHookMask` / `--hookmask`):
`1` dispatcher, `2` task, `4` send, `8` registrar, `16` guard, `32` cpp-call,
`64` script-load trace, `128` native audio post. Bit `128` is installed by
default when the anchor resolves but stays **inert** until a mod enables the
native audio filter. Bit `64` is **on by default** and part of `kHookAll`: the
script-load trace is the primary way a mod author discovers the name of a shipped
script to edit, so it ships enabled and can be turned off with
`DBH_TRACE_SCRIPTS=0` (or `--hookmask` without bit 64)
(`src/DBHook/src/hooks.cpp` `InstallHooks` -> `TraceScriptsEnabled`).

The same detour can also **substitute** a chunk (M5). Set
`DBH_SCRIPT_SUBST=<substring>=<path>[;<substring>=<path>]` to replace the bytes
the engine is about to load: at most four rules, files up to 64 MiB, each must
be a Lua binary chunk (`\x1bLua`). The substring is matched case-insensitively
against the chunk's embedded source name (`{tag}Human Name`), the first match
wins, and substitution works with the trace switched off. Each applied rule logs
`subst: "<name>" bytes=<orig> -> <repl> (<path>)`; each loaded file logs
`subst: loaded "<path>" (<n> bytes) for pattern "<pat>".`; startup reports
`hooks: lua_load detour enabled (trace=..., subst=...)`.

This is **load-path** substitution: it fires when the engine actually loads a
matching script, so the target must be one the current session loads (read the
`scriptload` lines). `BigFile` is never modified; the archive bytes on disk stay
untouched (`docs/qdlua-tool.md` S14).

### Configuration (`DBHook.ini`)

Every startup setting can come from either an environment variable or a
`DBHook.ini` file next to the game executable (the folder DBHook.dll is injected
from, alongside `GraphicOptions.JSON`). The **environment variable wins** when
both are set, so a one-off run can override the file without editing it.

| key (`DBHook.ini`) | env var | default | effect |
|---|---|---|---|
| `trace_scripts` | `DBH_TRACE_SCRIPTS` | `1` | script-load trace on/off |
| `trace_script_filter` | `DBH_TRACE_SCRIPT_FILTER` | *(empty)* | trace only names containing this substring |
| `script_subst` | `DBH_SCRIPT_SUBST` | *(empty)* | substitution rules, `;`-separated `match=path` |
| `no_mods` | `DBH_NO_MODS` | `0` | disable every mod (same as the `mods\disabled` file) |
| `audio_hook` | `DBH_AUDIO_HOOK` | `1` | native audio entry thunk on/off; the script filter is independent |

The file is `key = value`, one per line; `;` or `#` start a **whole-line**
comment (an inline `;` is data — the substitution rules use it as a separator),
keys are case-insensitive, and a boolean is false when its first character is
`0/f/F/n/N` and true otherwise. An empty value counts as unset. The file is read
once, lazily, at startup; when it yields at least one setting the loader logs
`cfg: loaded N setting(s) from <path>` (`src/DBHook/src/config.cpp`,
`ConfigGet` / `ConfigGetBool`).

```ini
; DBHook.ini - startup configuration (environment variables override these).
trace_scripts       = 1
trace_script_filter =
script_subst        = 996ef6cbd0b1d38d=mods\opts\GM_fGestionOptions.mod.luac
no_mods             = 0
```

---

## 4. How the detours are built

MinHook replaces the bytes at the target with a jump to the detour and keeps the
displaced instructions in a **trampoline**. Two detour shapes are used.

**Function-entry C detours** (dispatcher, `SendEvent`) — arguments arrive in
registers and the return is a register value, so the detour is an ordinary C
function that observes, calls the trampoline, and forwards its result:

```cpp
extern "C" void* DetourFrameDispatcher(void* scheduler) {
  Publish(kEventFrameBegin, scheduler);
  void* ret = trampoline(scheduler);
  Publish(kEventFrameEnd, scheduler);
  return ret;
}
```

**Assembly thunks** (`thunks.S`) — a mid-function hook, and any hook whose
argument arity we do not want to depend on, cannot be a C detour: calling the
trampoline would push an extra return address and the trampoline would "return"
into the wrong place. The thunk instead:

1. saves the caller's volatile registers,
2. allocates 32 bytes of shadow space and calls a C observer,
3. restores the registers, and
4. **jumps** to the trampoline, which replays the displaced instructions and
   resumes the original code with the pristine caller frame.

Details that matter:

- **Alignment.** The task thunk is entered mid-function at `RSP % 16 == 0`, so it
  pushes eight registers; the registrar thunk is entered at a function entry
  (`RSP % 16 == 8`) and pushes seven. Both then `sub rsp, 0x20`.
- **Shadow space.** The `sub rsp, 0x20` places the observer's shadow space
  *below* the saved registers; without it the observer could overwrite them.
- **Flag/XMM safety.** No flags are saved: the displaced instructions define
  flags before they are read, and no XMM register is live across the loop control
  point (the loop body makes virtual calls that clobber XMM).
- `thunks.S` is **GNU-as only**; on MSVC those two hooks are skipped with an
  explicit warning (see limitations).

---

## 5. Event bus

`dbh::EventsPublish(Event)` is a fixed-capacity (64) pub/sub table. Subscriber
lists are snapshotted under a critical section and invoked **outside** it, so a
handler may subscribe/unsubscribe or publish reentrantly without deadlocking.
Handlers are invoked inside `GuardRun` (section 6). The event value is POD and
layout-identical to the plugin-visible `DBH_Event` (asserted with
`static_assert`):

| Field | Meaning |
|---|---|
| `type` | `kEvent*` |
| `task` | FP task/slot index (task events) |
| `frame` | engine frame counter (0 when unknown) |
| `data` | `scheduler` (frame events) / `lua_State*` (script events) |

Events published per second (60 fps): 1x begin + 1x end + 144x task ~= 8,760/s.

---

## 6. Crash guard and fault recovery

`GuardInstall()` registers a first-chance vectored exception handler scoped to
`DBHook.dll`'s image range. `GuardRun(body, ctx)` arms a per-thread recovery
frame; if the body faults inside DBHook, the handler logs it and rewinds
`RIP`/`RSP` to the recovery point, and `GuardRun` reports failure. Every event
publish runs under `GuardRun`, so a faulty subscriber is abandoned instead of
taking the game down.

**Recovering mod-issued `CppCall` faults.** `pcall` cannot catch an access
violation, so a mod whose `CppCall` reached a bad engine object used to take the
process with it. `GuardRunRecoveringForeign(body, ctx, allow_foreign)` extends
recovery to a fault whose `RIP` is *outside* DBHook, but **only** for frames that
opted in (`allow_foreign`). `DetourCppCall` arms it exactly when a mod is on the
stack (`LuaBridgeInModCode()` = `g_mod_depth > 0`), so:

1. the fault is recovered, the Lua stack is cleared, and a single `nil` is pushed;
2. the mod environment's `CppCall` wrapper raises a real Lua error, which the
   enclosing `pcall` catches.

The engine's own script traffic is **not** recovered (`g_mod_depth == 0`), so a
fault in the engine's own Lua propagates exactly as before. Recovery is bounded:
a single guarded call may be recovered at most `kMaxFrameRecoveries` (8) times and
only the first `kMaxRecoveryLogs` (3) are logged, so a landing-pad bug fails
loudly instead of spinning.

**Unwind correctness.** The recovery unwinds straight to the guarded function's
caller (via the guarded frame's `rbp`; `guard.cpp` is built
`-fno-omit-frame-pointer`), and it restores the skipped frames' non-volatile
state: `rax`, `rbp`, `rsp`, `rip`, the seven non-volatile GPRs
(`rbx/rsi/rdi/r12-r15`, captured before `body()` runs), and `xmm6-15`.
`guard.cpp` carries `-ffixed-rbx/rsi/rdi/r12/r13/r14/r15` and
`-mgeneral-regs-only` so the capture reads the *caller's* values. See the journal
sections S26.7-S26.9 for the three bugs that produced this design.

**Scope.** The guard traps faults inside `DBHook.dll` under an ordinary
`GuardRun`, plus opted-in foreign faults. A native plugin that faults in its own
module is still **not** caught (see limitations).

---

## 7. Plugin ABI and host

`plugins\*.dll` next to `DBHook.dll` are loaded after the hooks are live. Each
may export:

```c
int  DBH_PluginInit(const DBH_Api* api);   // return non-zero on success
void DBH_PluginShutdown(void);             // optional
```

`DBH_Api` (see `src/DBHook/include/dbh/plugin_api.h`) exposes `subscribe`,
`unsubscribe`, `published_count`, `total_published`, `log`, `sdk_version` and
`target_label`. The plugin never sees an engine address. Plugins are shut down in
reverse load order; modules are intentionally **not** unloaded, which keeps
shutdown safe under the loader lock.

`DBHPluginSample.dll` subscribes to the frame/task/script events and logs a
throttled summary, e.g. `sample: frames=600 tasks=86400 scriptEvents=12 ...`.

---

## 8. Mod loader and the `DBH` Lua surface

Mods are loaded from `<game>\mods\*.lua` at bootstrap and hot-reloaded while the
game runs (polled every 120 frames, keyed on each file's mtime+size): added ->
load, changed -> drop + reload, removed -> drop. That is ~2 s at 60 fps, but it
is a frame counter, so an uncapped frame rate makes the scan much more frequent
and can cause mod-loader hitches; see `docs/audio-hooks.md` S10. This is separate
from the in-game scan-mode hitch. `DBH.OnFrame` files callbacks under the name of
the loading mod (`DBH._mods[name]`), so a reload drops exactly one mod.

Each mod runs in its **own environment** (`setfenv`, reads falling through to the
real globals via `__index = _G`), so a mod's globals cannot clobber another mod's
or the engine's. That environment also carries the `CppCall` wrapper used by
section 6.

Public surface (implemented): `DBH.Log`, `DBH.OnFrame`, `DBH.version`,
`DBH.GetVariable`, `DBH.SetVariable`, `DBH.HasVariable`, `DBH.GlobalVariable`,
`DBH.Handle`, `DBH.OwnerFor`, `DBH.OwnerOf`. Internal plumbing:
`DBH._cpp_clear`, `DBH._cpp_faulted`, `DBH._enter_mod`, `DBH._leave_mod`.

`DBH.Audio` (implemented in 0.8.0) exposes the native post filter and a
read-only post feed:

- `IsAvailable()` — true only when the version anchor resolved and the entry
  thunk installed. `GetStats()` returns a table with `available`, `enabled`,
  `native_filter`, `script_filter`, `muted`, `policy`, `custom_count`, `posts`,
  `native_drops`, `script_drops`, `lookup_misses`, `drain_lost`, `last_hash` and
  `last_name`.
- `HashName(name)` — FNV-1 lowercase hash as a string (`nil, error` on failure;
  Lua numbers are 4-byte floats, so hashes stay strings).
- `AddBlockedEvent(nameOrHash)`, `RemoveBlockedEvent`, `ClearBlockedEvents` —
  the custom list (max 1024). The list is empty by default.
- `SetScriptFilter(on)`, `SetNativeFilter(on)`,
  `SetNativePolicy("custom" | "music-play" | "all-music")`.
- `SetMusicMuted(on)` / `IsMusicMuted()` — explicit opt-in; true enables both
  filters and the `music-play` policy. That policy includes the menu loop
  (`Play_DT_MENU_PGW_BACKGROUND_LP`), the credits song and diegetic cues, so it
  is not chapter-scoped. False restores native off, policy custom, script on.
- `GetRecentPosts(n)` — newest-first records
  `{hash, id, frame, blocked, name}`; `OnPost(fn)` subscribes to the live feed,
  which `DBH._tick` drains (cap 32) before `OnFrame`, only when a subscriber
  exists. Callbacks run on the Lua thread.

`DBH.GameManager`, `DBH.Class(name)` and `DBH.Settings` are **not implemented
yet** (planned — see `docs/status.md`). `DBH.Audio` is implemented; the planned
`DBH.Perf` / `DBH.Game` surfaces and implementation order are in
`docs/dbh-namespace.md`.
Kill switches: `mods\disabled` file or
the `DBH_NO_MODS` env var (all mods); `mods\<name>.lua.off` (one mod);
`mods\.dbh_state` (boot-crash quarantine stamp).

---

## 9. Diagnostics exports and build

`DBHook.dll` exports: `DBHook_HookCount`, `DBHook_FrameEventCount`,
`DBHook_TaskEventCount`, `DBHook_ScriptEventCount`, `DBHook_CppCallCount`,
`DBHook_EventCount(type)`, `DBHook_SubscriberCount`, `DBHook_GuardFaultCount`,
`DBHook_PluginCount`, `DBHook_GetFrameCounter`, `DBHook_TargetLabel`,
`DBHook_SdkVersion`, `DBHook_RequestShutdown`, `DBHook_SetHookMask(mask)`,
`DBHook_HookMask`, `DBHook_AudioAvailable`, `DBHook_AudioPostCount`,
`DBHook_AudioNativeDropCount`, `DBHook_AudioScriptDropCount`.

The shutdown log line reports `luaLoads=` (`HookLuaLoadCount()`), the number of
chunks the script-load trace saw (see `docs/qdlua-tool.md` S11); it is `0` only
when the trace is turned off with `DBH_TRACE_SCRIPTS=0`.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Outputs in `build/bin/`: `DBHook.dll`, `DBHPluginSample.dll`, `DBHLauncher.exe`,
`DXGI_Helper.dll`, `verify_anchors.exe`.

Offline verification (no game, no execution):

```
build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe
```

Live test:

```
mkdir <game>\plugins            # optional
copy build\bin\DBHPluginSample.dll <game>\plugins\
build\bin\DBHLauncher.exe --wait 120
type DBHook.log                 # look for "DBHook: online." and "plugin: sample: ..."
```

---

## 10. Known limitations

- **`SendEvent` (hook #2) never fires in normal play.** A full first chapter
  produced `scriptEvents=0`, so the registered global is a dead observation
  point; the real script traffic flows through `CppCall` and the
  `GCP_SCRIPT_EVENT` machinery.
- **The `GCP_SCRIPT_EVENT` registrar is a one-shot** that runs before injection
  even at frame 0, so `kEventScriptSystemReady` needs an earlier capture point.
- **The guard does not cover plugin-module faults** — extending `InSelf` to
  registered plugin image ranges is open work.
- **The read cache assumes long-lived regions.** A validated region stays cached
  (8 entries per thread) until evicted, so a region the engine frees and reuses
  could in principle be mis-read. The scheduler lives for the process lifetime, so
  this is safe today; revisit before caching transient pointers.
- **`thunks.S` is GNU-as only.** On MSVC the task, registrar and native audio
  hooks are skipped (with a warning); only the MinGW-w64 path is verified.
- **The frame counter read is cached** by the dispatcher detour; the per-task
  detour consumes that cached value rather than re-reading the scheduler.
- **The script-load trace assumes the `getS` reader.** It reads the loader's
  `data` argument as `LoadS{const char* s; size_t size}` (true for the engine and
  for DBHook's own bridge), guarded so a bad pointer is trapped; a future loader
  that passes a different reader would need the trace to detect it.
- **Native Wwise posts are filtered only opt-in.** The 0.8.0 entry hook catches
  native posts (including `Music_Play_Hostage`), but its custom list is empty by
  default, so nothing is dropped until a mod calls `AddBlockedEvent` and
  `SetNativeFilter(true)` (or `SetMusicMuted(true)`). It cannot stop an
  already-playing instance, and chapters 2+ still need per-chapter discovery and
  regression testing. See `docs/audio-hooks.md`.
- **Hot reload is frame-timed, not wall-clock.** `kModPollIntervalFrames` is
  120 frames (`src/DBHook/src/lua_bridge.cpp:754`). At high FPS the loader
  enumerates `mods\*.lua` and runs changed mods synchronously on the game thread
  many times per second, causing mod-loader hitches. This is not the in-game
  scan-mode hitch. See `docs/audio-hooks.md` S10 for the measurement and
  proposed fix.
