# DBHook — hook framework reference

What `DBHook.dll` installs, how the detours are built, and what the plugin / mod
surfaces look like. This is the **current** reference; the chronological history
(dated sessions, incidents, superseded findings) is in
`docs/history/phase3-journal.md`, and the current build/phase status is in
`docs/status.md`.

- **Target:** see [`status.md`](status.md) for the supported build, version key
  and toolchain.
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
| Runtime resolver | `src/DBHook/src/runtime/runtime.{h,cpp}` | resolves the 18 `TargetVersion` anchors once; reads the live scheduler |
| Hook engine | `src/DBHook/src/core/hook_engine.{h,cpp}` | MinHook wrapper; CFG-aware; tracks installed hooks |
| Detours | `src/DBHook/src/core/hooks.{h,cpp}` | the hook set (section 3) |
| Audio filter | `src/DBHook/src/audio/audio.{h,cpp}`, `src/DBHook/src/audio/audio_events.h` | native post blocklist, `DBH.Audio` state, lock-free post ring |
| Assembly thunks | `src/DBHook/src/asm/thunks.S` | mid-function / arity-agnostic detours |
| Event bus | `src/DBHook/src/event/event_bus.{h,cpp}` | allocation-free typed pub/sub |
| Crash guard | `src/DBHook/src/guard/guard.{h,cpp}` | first-chance VEH scoped to `DBHook.dll` plus registered plugin images |
| Plugin ABI + host | `src/DBHook/include/dbh/plugin_api.h`, `src/DBHook/src/plugin/plugin_host.{h,cpp}` | C ABI; loads `plugins\*.dll` next to `DBHook.dll` |
| Sample plugin | `src/DBHPluginSample/` | consumes frame + script events |
| Anchor verifier | `tools/verify_anchors.cpp` | offline version-DB validation |
| Vendor | `third_party/minhook` | MinHook (BSD-2) built as static lib `minhook` |

Nothing executes target code during resolution or scanning. Runtime/core reads
validate their pages (`IsReadable`/`FreshReadable`) before use; the SDK's pattern
scanner applies its own protection check.

---

## 2. Version database & anchor resolution

Every code anchor carries a Ghidra-derived **RVA** and a byte **signature**;
data globals are RVA-only.
Resolution prefers the RVA: `candidate = module_base + rva`, and the signature
must match at `candidate - aob_offset`. If the RVA does not validate (a
drifted/unknown rebuild) the scanner searches the mapped image, but only accepts
an **unambiguous** match — several recovered signatures recur (standard
large-frame prologues), and hooking the wrong site is worse than not hooking.

`tools/verify_anchors.exe <exe>` hashes the executable, selects the matching
`TargetVersion` entry, maps it as an image and exercises the real resolution
code (no execution). For retail it checks 30 named field anchors plus 83
table-driven `NamedAnchor` rows (the Phase-4 recon; the literal signature bytes
live in `tools/recon_named_anchors.cpp`). On 0.14.14 it resolves **108/108**
anchors, with **102/102 signature-bearing anchors `sig-unique`, 0 failures**
(the six `.data` globals are RVA-only by nature). For the demo it covers all 30
named field anchors and skips the retail-only recon table. The current run is
recorded in [`status.md`](status.md).

---

## 3. Hook set

| # | Hook | RVA | Kind | Event / output |
|---|---|---|---|---|
| 0 | frame dispatcher `FUN_1405c40a0` | `0x5C40A0` | function entry | `kEventFrameBegin`, `kEventFrameEnd` |
| 1 | task advance `INC dword ptr [RDI]` | `0x5C41AF` | mid-function | `kEventFrameTask` (144x/frame) |
| 2 | Luna `SendEvent` `FUN_140549c30` | `0x549C30` | function entry | `kEventScriptEvent` |
| 3 | `GCP_SCRIPT_EVENT` registrar `FUN_14045e8a0` | `0x45E8A0` | function entry | `kEventScriptSystemReady` |
| 4 | Luna `CppCall` `0x140549e90` | `0x549E90` | function entry | bridge/state/filter callbacks, crash breadcrumb, `HookCppCallCount`; no typed event |
| 5 | `lua_load` chunk loader | `0x6B4750` | function entry | script-load trace — logs each named shipped script (`docs/qdlua-tool.md` S11) |
| 6 | native audio post `FUN_1406aeca0` | `0x6AECA0` | function entry (GNU thunk) | `DBH.Audio` post ring + native-drop counter; no event-bus event |
| 7 | SEQUENCE detours: read primitive `FUN_1405A8040` + `SEQ_CHK` handler `FUN_14071BA10` | `0x5A8040` / `0x71BA10` | function entry | mod-owned `DBH.Sequence` rules; both share hook bit 256 (`docs/sequence-patch.md`) |
| 8 | `UI_MENU_RESOURCE` file add `FUN_140bbfff0` (demo RVA; retail `0xBBFED0`) | `0xBBFFF0` | function entry | plugin UI file filters (S7.3); hook bit 512 |
| 9 | movie bridge `FunctionHandler::Call` `FUN_140bc8530` (demo RVA; retail `0xBC8410`) | `0xBC8530` | function entry | plugin UI movie events (S7.4); hook bit 1024 |
| 10 | sequence event feed `FUN_140715de0` (demo RVA; retail `0x715CE0`) | `0x715DE0` | function entry | plugin sequence clip events (S7.6); hook bit 2048 |

`CppCall` has no typed event, but it is **not counted-only**: the detour also
drives the Lua bridge, game-state observer, script-path music filter, crash
breadcrumb, optional owner probe, and the debug return harvest.

The `CppCall` detour also carries the **script-path music filter**
(`FilterPostComSoundEvent`, `src/DBHook/src/audio/audio.cpp`): it drops
`PostComSoundEvent` calls whose `ComSoundEvent` ID is in `kMusicEventIds[]`
unless the name is a stop/mute/fade-out transition. It is a **mod-only opt-in**
(`DBH.Audio.SetScriptFilter`). Native Wwise posts, event hashing and the
verified chapter-1 block are in [`audio-hooks.md`](audio-hooks.md).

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
`64` script-load trace, `128` native audio post, `256` SEQUENCE detours, `512`
UI file substitution (S7.3), `1024` UI movie events (S7.4), `2048` sequence
clip events (S7.6). Bit
`256` is installed by default when the anchors resolve; with no rules it is just
a trampoline call, and mods can register `DBH.Sequence` rules later. Bit `128` is
installed by default when the anchor resolves but stays **inert** until a mod
enables the native audio filter. Bit `64` is installed by default while mods are
enabled (a mod may call `DBH.Scripts.Replace` after hooks install); the trace
itself stays opt-in (`trace_scripts=1`), and with `no_mods=1` and no substitution
rules the detour is not installed at all. The script-load trace is the primary
way a mod author discovers the name of a shipped script to edit
(`src/DBHook/src/event/script_trace.cpp`, `TraceScriptsEnabled`).

The same detour can also **substitute** a chunk (M5). Set
`DBH_SCRIPT_SUBST=<substring>=<path>[;<substring>=<path>]` to replace the bytes
the engine is about to load: at most 16 rules (including mod-owned ones), files
up to 64 MiB, each a Lua binary chunk (`\x1bLua`). Mods register the same kind
of rule with `DBH.Scripts.Replace(match, path)`; the path is relative to
`<game>\mods` and the rule is released on unload. Matching is case-insensitive
against the chunk's embedded source name (`{tag}Human Name`), the first match
wins, and substitution works with the trace off. Applied rules log
`subst: "<name>" bytes=<orig> -> <repl> (<path>)`.

This is **load-path** substitution: it fires when the engine actually loads a
matching script, so the target must be one the current session loads (read the
`scriptload` lines). `BigFile` is never modified. Proof and workflow:
[`qdlua-tool.md`](qdlua-tool.md) S14; Lua API:
[`dbh-namespace.md`](dbh-namespace.md) S9.

### Configuration (`DBHook.ini`)

Every startup setting can come from either an environment variable or a
`DBHook.ini` file next to the game executable (the folder DBHook.dll is injected
from, alongside `GraphicOptions.JSON`). The **environment variable wins** when
both are set, so a one-off run can override the file without editing it.

| key (`DBHook.ini`) | env var | default | effect |
|---|---|---|---|
| `log_level` | `DBH_LOG_LEVEL` | `info` | `error`/`warn`/`info`/`debug`/`trace` (or `0`-`4`); `off` disables the log |
| `log_flush_ms` | `DBH_LOG_FLUSH_MS` | `250` | writer idle-flush interval; warnings and errors flush immediately |
| `log_cppcalls` | `DBH_LOG_CPPCALLS` | `0` | CppCall signature census and the periodic top-N report (development only; the return harvest is Debug-only); owner tracking for `DBH.Dev.OwnerOf`/`GetVariable` (legacy top-level aliases) starts only when a mod requests an owner |
| `frame_watch` | `DBH_FRAME_WATCH` | `0` | 1 Hz scheduler heartbeat and stall reports; also calls the periodic CppCall census when `log_cppcalls=1` |
| `crash_diag` | `DBH_CRASH_DIAG` | `1` | last-action breadcrumb used by crash and stall reports |
| `perf_log` | `DBH_PERF_LOG` | `0` | per-frame p50/p95/p99/max summary and slow-frame warnings (diagnostic only) |
| `hook_mask` | `DBH_HOOK_MASK` | *(unset)* | optional detour bitmask for bisection; unset keeps the installed set |
| `trace_scripts` | `DBH_TRACE_SCRIPTS` | `0` | script-load trace on/off |
| `trace_script_filter` | `DBH_TRACE_SCRIPT_FILTER` | *(empty)* | trace only names containing this substring |
| `script_subst` | `DBH_SCRIPT_SUBST` | *(empty)* | substitution rules, `;`-separated `match=path` |
| `seq_patch` | `DBH_SEQ_PATCH` | `1` | SEQUENCE detour kill switch (`0` = no detours at all) |
| `seq_subst` | `DBH_SEQ_SUBST` | *(empty)* | extra SEQUENCE pattern rules, `;`-separated `from=to` hex |
| `no_mods` | `DBH_NO_MODS` | `0` | disable every mod (same as the `mods\disabled` file) |
| `mod_poll_ms` | `DBH_MOD_POLL_MS` | `1500` | mod-reload scan interval in ms (`0` disables polling) |
| `audio_hook` | `DBH_AUDIO_HOOK` | `1` | native audio entry thunk on/off |
| `ui_subst` | `DBH_UI_SUBST` | `1` | UI file substitution detour kill switch (`0` = not installed; S7.3) |
| `ui_subst_wait_ms` | `DBH_UI_SUBST_WAIT_MS` | `30000` | how long a startup file waits for plugins to load, in ms (1-120 s) |
| `ui_events` | `DBH_UI_EVENTS` | `1` | UI movie events detour kill switch (`0` = not installed; S7.4) |
| `nav_query` | `DBH_NAV_QUERY` | `1` | navmesh route query (`0` = `DBH.Dev.Nav` / legacy `DBH.Nav` unavailable; S7.5) |
| `seq_events` | `DBH_SEQ_EVENTS` | `1` | sequence clip events detour kill switch (`0` = not installed; S7.6) |

The file is `key = value`, one per line; `;` or `#` start a **whole-line**
comment (inline `;` and `#` are data — the substitution rules use `;` as a
separator, and values may contain `#`), keys are case-insensitive, and a boolean
is false when its first character is `0/f/F/n/N` and true otherwise. An empty
value counts as unset. The file is read once, lazily, at startup; the loader logs
`cfg: loaded N setting(s) from <path>` (or `cfg: no DBHook.ini ...; defaults in
effect`) (`src/DBHook/src/core/config.cpp`, `ConfigGet` / `ConfigGetBool` /
`ConfigGetInt`). `docs/DBHook.ini.example` is the commented reference file to
ship next to the game executable.

```ini
; DBHook.ini - startup configuration (environment variables override these).
log_level           = info
log_cppcalls        = 0
frame_watch         = 0
perf_log            = 0
crash_diag          = 1
trace_scripts       = 0
trace_script_filter =
script_subst        = 996ef6cbd0b1d38d=mods\opts\GM_fGestionOptions.mod.luac
no_mods             = 0
mod_poll_ms         = 1500
```

Diagnostics are opt-in by design: a default run installs the frame dispatcher,
the task/registrar thunks, `SendEvent`, the CppCall observers and the audio
thunk, and normally logs startup, mod, game-state, and error lines.
`trace_scripts=0` disables the trace logging but not, by itself, the detour:
`lua_load` is installed while mods are
enabled (the default) so a mod can register `DBH.Scripts.Replace` after hooks
install, and whenever `script_subst` is set. With `no_mods=1`, tracing off and no
substitution rules it is not installed. Turning a
category switch on is enough to see its lines at the default `log_level=info`;
`log_level=debug` only adds internals that have no switch of their own (the
startup read-cost probe).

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

**Assembly thunks** (`thunks.S`) — a mid-function hook, a function-entry hook
whose argument arity we do not want to depend on, and the audio entry hook
cannot be C detours: calling the trampoline would push an extra return address
and the trampoline would "return" into the wrong place. The thunk instead:

1. saves the caller's volatile registers (and `xmm0`-`xmm5`),
2. allocates shadow space and calls a C observer,
3. restores the registers, and
4. **jumps** to the trampoline, which replays the displaced instructions and
   resumes the original code with the pristine caller frame.

There are three thunks: `dbh_task_thunk` (mid-function task advance),
`dbh_registrar_thunk` (script-event registrar) and `dbh_audio_thunk` (native
audio post wrapper).

Details that matter:

- **Alignment.** The task thunk is entered mid-function at `RSP % 16 == 0`, so it
  pushes eight registers; the registrar thunk is entered at a function entry
  (`RSP % 16 == 8`) and pushes seven; the audio thunk is also an entry hook and
  pushes four. Task and registrar then `sub rsp, 0x20`; audio uses `0x28` (32
  bytes of shadow space plus 8 bytes of alignment padding, since four pushes
  leave `RSP % 16 == 8`). The task thunk's alignment depends on the
  dispatcher prologue (`mov [rsp+0x10],rsi; push rdi; sub rsp,0x20`) and is part
  of the anchor contract for new builds.
- **Shadow space.** The allocation places the observer's shadow space *below*
  the saved registers; without it the observer could overwrite them.
- **Flag/XMM safety.** No flags are saved: the displaced instructions define
  flags before they are read. `xmm0`-`xmm5` *are* saved (low 128 bits) because
  the observer may clobber them; no current site has live AVX upper state.
- **Unwind metadata.** Each thunk declares its frame with `.seh_*` directives so
  an exception propagating through it unwinds to the dispatcher's caller rather
  than being treated as a leaf frame. The observers are allocation-free and must
  not throw; the crash guard rewinds through its own `rbp` frame instead.
- `thunks.S` is **GNU-as only**; on MSVC those three hooks (task, registrar,
  audio) are skipped with an explicit warning (see limitations).

---

## 5. Event bus

`dbh::EventsPublish(Event)` publishes into a fixed-capacity (64) subscriber
list. Subscribe/unsubscribe build an immutable snapshot and publish it with one
atomic store; a publish loads that snapshot and invokes handlers without taking
the registry lock, so a handler may subscribe/unsubscribe or publish reentrantly
without deadlocking. The old snapshot stays alive until the last in-flight
publish finishes, and a handler added during a publish starts with the next
event. Each subscriber invocation runs inside `GuardRun` (section 6): a
faulting subscriber is abandoned, its return fails the publish, and later
subscribers for that event are skipped. `EventsBeginShutdown()` disables new
publishing and waits for active callbacks to drain before plugin shutdown. The
`Event` / `DBH_Event` pointer is valid only for the duration of the callback; a plugin
that needs the value later must copy its fields. The event value is POD and
layout-identical to the plugin-visible `DBH_Event` (asserted with
`static_assert`):

| Field | Meaning |
|---|---|
| `type` | `kEvent*` |
| `task` | FP task/slot index (task events) |
| `frame` | engine frame counter (0 when unknown) |
| `data` | `scheduler` (frame events) / `lua_State*` (script events) / `const DBH_ModMessage*` (mod messages) |

Events published per second (60 fps): 1x begin + 1x end + 144x task ~= 8,760/s.

---

## 6. Crash guard and fault recovery

`GuardInstall()` registers a first-chance vectored exception handler scoped to
`DBHook.dll`'s image range. `GuardRun(body, ctx)` arms a per-thread recovery
frame; if the body faults inside DBHook, the handler logs it and rewinds
`RIP`/`RSP` to the recovery point, and `GuardRun` reports failure. Every event
publish runs each subscriber under `GuardRun`, so a faulty subscriber is
abandoned instead of taking the game down. Guarded bodies used by the event
modules contain only plain reads and state writes: locks, logging,
destructors and other C++ cleanup stay outside the guarded frame because guard
recovery does not unwind C++ objects.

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

**Scope.** The guard traps faults inside `DBHook.dll` or a registered plugin
image under an ordinary `GuardRun`, plus opted-in foreign faults. The plugin host
registers each loaded module with `GuardAddCodeRange` before `DBH_PluginInit`, so
a plugin faulting in a hook/event callback is recovered. A plugin's own threads
and its init/shutdown run outside a guarded frame and are not covered.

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
`target_label`. The plugin never sees an engine address. Each module's image is
registered with the crash guard before its init runs, so faults in plugin
callbacks are recovered like DBHook code. Plugins are shut down in
reverse load order; modules are intentionally **not** unloaded, which keeps
shutdown safe under the loader lock.

### 7.1 Provider surface (schema 1)

The table is append-only. `DBH_PLUGIN_ABI_VERSION` stays `1`, so a plugin built
against the older header still loads; the new fields live after the base table
and are gated by `api->struct_size`. A consumer that wants them must check
`api->struct_size >= sizeof(DBH_Api)` (or compare against `DBH_API_CURRENT_SIZE`)
and `api->provider_schema_version == DBH_PROVIDER_SCHEMA_VERSION`.

Every provider returns a copy of state DBHook already observed on the game
thread. None of them calls the engine, so they are safe from a worker thread.
Return values are `DBH_PROVIDER_OK` (1), `DBH_PROVIDER_UNAVAILABLE` (0), or
`DBH_PROVIDER_INVALID` (-1).

- `capabilities()` — `DBH_CAP_*` bitmask. A bit is set only while the provider
  has a live source and publishable data.
- `flow_snapshot(DBH_FlowSnapshot*)` — chapter, checkpoint, live scene,
  `scene_active`, scan, paused, subscene, frame, generation, last event.
- `controller_type(int32_t*)` — last `iControllerType` value (0 PS4, 1 Xbox,
  2 keyboard, 3 mouse). Populated by observing `SetVariableInt`/`AddVariableInt`
  in the CppCall detour, with a global-variable fallback probe.
- `language_info(DBH_LanguageInfo*)` — text (GUI/subtitle) and audio language
  indices, polled from the live `QDR.GameManager` getters on the game thread and
  validated to `0..25`. Confirmed on the demo: `1` is English and `12` is
  Polish. The demo drives the interface and subtitles from one text-language
  setting, so `gui` and `subtitle` normally match; the system language is not
  exposed. The old settings-offset probe was removed because it did not
  validate.
- `audio_recent(DBH_AudioPost*, capacity)` — newest-first copy of the native
  audio post ring, with hash, COM id, frame, blocked flag and name. Returns the
  number copied.
- `vars_request(scope, type, name, holder)` — queue a variable read and return
  a request id (0 when the queue is full). `scope` is object/global, `type` is
  float/int/bool/string.
- `vars_result(id, DBH_VarValue*)` — copy the result, or report that it is
  still pending/unavailable.
- `vars_cancel(id)` — release the request slot.

Variable reads go through an asynchronous queue serviced by `DBH._tick` on the
game thread (`provnext`/`provreply` in the boot chunk), because `CppCall` is
game-thread-only. The Lua tick runs whenever a provider request is pending, even
if no mod registered a callback. The same tick polls the three language getters
every 60 frames (`provlang`) and runs when a poll is due, so the snapshot stays
fresh without a mod. Strings are fixed arrays and truncated; no pointer outlives
the call.

`DBHook_GetApi(uint32_t abi_version, uint32_t caller_struct_size)` returns the
same table for an in-process consumer that is not loaded from `plugins\`, or
null when the ABI or caller struct size is incompatible.

`DBHPluginSample.dll` subscribes to the frame/task/script events and logs a
throttled summary, e.g. `sample: frames=600 tasks=86400 scriptEvents=12 ...`.
It also prints a provider snapshot (`caps`, flow, controller, language, audio)
on the first frame and every 600 frames, and queues Connor's deviance score
through `vars_request` every 300 frames as a live exercise of the async path.

`DBHPluginFaultTest.dll` is the opt-in crash-guard probe, built only with
`-DDBH_BUILD_FAULT_TEST_PLUGIN=ON` and not shipped. It faults inside a frame
callback after 120 frames. Copy it into the game's `plugins\` folder and launch;
the log should show its guard range, then
`guard: fault 0xc0000005 ... recovered`, then
`fault-test: survived after fault`, with the game still running. Remove it
afterwards so a normal launch does not fault.

---

### 7.2 Mod messages (`DBH_EVENT_MOD_MESSAGE`, 0.14.8)

`DBH.Plugins.Send(channel, text)` in a Lua mod publishes event type 6 with
`data` pointing at a `DBH_ModMessage` (`struct_size`, `sender`, `channel`,
`text`, `text_len`). The ABI version is unchanged: the event is new, so older
plugins never subscribe to it, and `DBH_EVENT_TYPE_COUNT` is now 7.

Delivery happens synchronously on the game thread inside the mod's call, under
`GuardRun`, with owned NUL-terminated copies of all three strings
(`src/DBHook/src/plugin/mod_message.cpp`). Everything is valid only during the callback.
A subscriber should copy what it needs, ignore channels it does not own, and do
slow work on its own thread:

```c
static void on_message(const DBH_Event* ev, void* user) {
  const DBH_ModMessage* m = (const DBH_ModMessage*)ev->data;
  if (strcmp(m->channel, "speech") != 0) return;
  queue_copy(m->text, (size_t)m->text_len);  /* speak on a worker thread */
}
/* in DBH_PluginInit: api->subscribe(DBH_EVENT_MOD_MESSAGE, on_message, NULL); */
```

Limits: channel 1..63 bytes (`DBH_MOD_MESSAGE_MAX_CHANNEL`), text at most
64 KiB (`DBH_MOD_MESSAGE_MAX_TEXT`). Validation, delivery, termination,
size bounds and fault recovery are covered by `tests/test_mod_message.cpp`.

### 7.3 UI file substitution (`DBH_CAP_UI_FILES`, 0.14.9)

A plugin can replace a file of a `UI_MENU_RESOURCE` (type 18002) container in
memory as the engine loads it, without writing to the BigFile or shipping a
modified file. Typical use is a patched Scaleform movie: the plugin receives
the game's own movie bytes, checks them, and returns a patched copy.

**Load path (demo).** Each `MENU_RES` version has a reader (registered
alongside the type; v6 is `FUN_140bbfb00`). It reads the resource name, a font
dependency, a file count, then one raw file (the movie, uncompressed `GFX`) and
N zlib-compressed files (images), each with a u32 size. Every file, the
compressed ones after inflating, is passed to `FUN_140bbfff0(resource, name,
size, data)`, which wraps the buffer in a named in-memory file and appends it to
the resource. Ownership moves into that wrapper, which frees the buffer through
the engine allocator. The UI service installs its own Scaleform `FileOpener`
(state type 12). Its `OpenFile` first matches the requested URL against those
in-memory names, and only on a miss opens a real file. The resource's load
callback publishes its files to the opener, calls `Loader::CreateMovie` with the
resource name (for example `MENU_OPTIONS_PC.gfx`), and withdraws them again. So
Scaleform reads the movie by name from the reader's buffer, and the size passed
to `FUN_140bbfff0` is the length it sees. The options (`fileID` 217) and demo
main menu (`fileID` 218) containers parse exactly to their last byte with this
layout.

**Startup.** `ui_subst` is the first detour installed, before the executable is
hashed: hashing reads the whole file and can take seconds, and the engine does
not wait. For this one detour the build is recognised in memory
(`FindTargetVersionByAnchors`: every signature of exactly one version entry
matches at its RVA). The SHA-256 remains the version key, and the detour is
switched off again if it does not confirm the same entry. The engine loads its
boot movies on a loader thread while DBHook starts, and plugins register their
filters only after every hook is in, so until the host finishes loading
plugins the detour holds offered files for one shared startup window (at most
`ui_subst_wait_ms`; default 30 s, logged once). After the window expires or
plugins become ready, later files are forwarded without waiting again. Without
this, a movie loaded in that gap was never offered to any plugin.

**The detour.** `ui_subst` hooks `FUN_140bbfff0`. With no filter registered it
only calls the trampoline. Otherwise it offers the file (`DBH_UiFile`: name,
size, read-only data) to each filter in registration order. The first filter
that returns 1 with a valid `DBH_UiFileReplacement` (non-null, 1 byte to
`DBH_UI_FILE_MAX_SIZE`, and the whole source range readable) wins. DBHook copies the replacement into a new buffer
from the engine allocator (`FUN_1405a46c0` on the allocator in
`DAT_142a13c70`, the call the readers make), frees the original with
`FUN_1405a68c0` (what the wrapper's destructor reaches) and passes the new
buffer and size on. Ownership therefore stays exactly as the engine expects. A
faulting filter is abandoned under the guard, and a failed allocation leaves the
file unchanged; both are logged. Engine file names are copied into a validated
local buffer before filters or logs see them. Shutdown stops new offers, wakes
the startup gate, drains active offers and clears the filter table before
plugin shutdown callbacks run.

```c
static int patch_menu(const DBH_UiFile* f, DBH_UiFileReplacement* out, void* user) {
  if (strcmp(f->name, "MENU_OPTIONS_PC.gfx") != 0) return 0;
  if (!is_expected_original(f->data, f->size)) return 0;  /* e.g. SHA-256 */
  out->data = g_patched;       /* plugin-owned; must outlive the call */
  out->size = g_patched_size;  /* a movie's header length must match */
  return 1;
}
/* in DBH_PluginInit, after checking api->struct_size >= DBH_API_CURRENT_SIZE:
   api->ui_file_filter_add(patch_menu, NULL); */
```

Contract:

- Register before the menu loads (normally in `DBH_PluginInit`). A file the
  engine has already loaded is not offered again until it reloads it.
- The filter runs on whichever thread the engine reads the resource on. That
  thread has not been established and may not be the game thread. Keep filters
  quick and thread-safe, and do not call into the engine.
- Identify a file by name **and** content (a hash). The same name can carry
  different bytes in another build or language; return 0 for anything else.
- `DBH_CAP_UI_FILES` is set once the anchors resolved and the detour installed.
  The four anchors (`ui_file_add`, `engine_alloc`, `engine_free`,
  `engine_allocator`) are in both entries (retail since 0.14.14).
- Whether Scaleform accepts a given patched movie depends on the patch. DBHook
  only delivers the bytes.

The filter table, ordering, validation and the allocate/copy/free hand-over are
covered by `tests/test_ui_subst.cpp` with fake allocator functions.

Live (retail, 2026-12-14): 0.14.14 logged 34 in-memory UI file substitutions
with no guard faults or delivery errors.

### 7.4 UI movie events (`DBH_CAP_UI_EVENTS`, 0.14.10)

A plugin can observe the events Scaleform movies send to the engine with
ActionScript `QDF_SendEvent(name, data)`, whatever owns the movie. Lua sees
these events only for movies a Lua UI controller owns (they arrive at a
`GC_GUI_2D`/`GC_GUI_3D` `OnScriptEvent` or a `UI_CONTROLLER` `OnEvent`).
Movies owned by native services never reach Lua: on the demo,
`GM_GameManagerOnInit` hands the subtitle movie (resource 18002/49) to
`DIALOG_CONFIG_SERVICE:SetUiSubtitleResource` and the action prompt movie
(18002/89) to `USER_ACTION_CONFIG_SERVICE:SetUiResource`. Together with UI
file substitution (S7.3) this lets a plugin add an event to such a movie and
receive it.

**Call path (demo).** `QD_UI_DATA`, the base class of the game's movies, calls
`ExternalInterface.call("QDF_RegisterForScript", this)` in its constructor.
The engine answers by constructing a movie bridge (`FUN_140bc16e0`, vtable
`0x141E8DF30`, one per movie). Its registration (`FUN_140bc8ce0`, vtable
`+0x10`) creates numbered callback records with `FUN_140bc7990`. Each record
is a Scaleform function whose handler is the bridge and whose user data is the
record, set on the movie with `ObjectInterface::SetMember` (interface vtable
`+0x28`): `QDF_SendEventImpl` is record 0, then `QDF_PlayImpl`,
`QDF_PauseImpl`, `QDF_KillImpl`, `QDF_KeepAliveImpl`, ...,
`QDF_SetVariableImpl` (10), `QDF_SetInputExtendedImpl`, and so on.
`QDF_SendEvent` calls `QDF_SendEventImpl(name, data)`, which enters the
bridge's `FunctionHandler::Call(const Params&)` (`FUN_140bc8530`, vtable
`+8`). Call finds the record from `pUserData`'s first dword, checks the
argument count and types against the record (`QDF_SendEventImpl`: a string
and any value), then dispatches through the bridge's vtable `+0x20`, which
routes the event to the movie's owner. A second bridge class (vtable
`0x141E8DF08`, probably for `QD_VIDEO` objects) shares the same Call with its
own records numbered from 0 (`QDF_PlayImpl`, `QDF_PauseImpl`, `QDF_StopImpl`,
`QDF_SetFrameImpl`), so the vtable tells the two apart.

**The detour.** `ui_events` hooks `FUN_140bc8530`. With no subscriber it only
calls the trampoline. Otherwise, for a call whose handler has the movie bridge
vtable, whose record index is 0, with two arguments and a string first, it
matches the event name against the subscribed prefixes. A matching event is
offered to each matching subscriber in registration order as a `DBH_UiEvent`
(name, sequence). The original Call then runs with the same arguments, every
time: the detour observes and never changes the call. An event no prefix
matches is not read beyond its name. During the callback,
`ui_event_get_string` and `ui_event_get_number` read members of the event's
data object with the object's own `ObjectInterface::GetMember` (vtable
`+0x20`), the read the engine's handlers use. A managed result (a string) is
released through `ObjectRelease` (`+0x10`), as the engine's `GFx::Value`
destructor does. A faulting subscriber is abandoned under the guard, later
subscribers for that event are skipped, and it is logged. The first delivery of
each event name is logged as `ui_events: first delivery of "<name>"`. Shutdown
gates new observations, drains active deliveries and clears the subscriber
table before plugin shutdown.

```c
static void on_subtitle(const DBH_UiEvent* ev, void* user) {
  char text[1024];
  if (g_api->ui_event_get_string(ev, "sText", text, sizeof text, NULL) ==
      DBH_PROVIDER_OK) {
    queue_for_my_thread(text);  /* copy; do slow work elsewhere */
  }
}
/* in DBH_PluginInit, after checking api->struct_size >= DBH_API_CURRENT_SIZE:
   api->ui_event_subscribe("MYMOD_", on_subtitle, NULL); */
```

Contract:

- The callback runs on the thread that advances the movie, inside its
  ActionScript call. On the demo that was a single thread other than the
  game/Lua thread. Copy what you need and return quickly.
- Reads are valid only for the event being delivered on the calling thread;
  any other `DBH_UiEvent` pointer gets `DBH_PROVIDER_INVALID`.
- Subscribe with a prefix your own events use. The engine's own events (for
  example `UI_DATA_KILL`) pass through the same Call; a prefix that matches
  them makes DBHook read their names for you, nothing more.
- `DBH_CAP_UI_EVENTS` is set once both anchors (`ui_handler_call`,
  `ui_movie_bridge_vtable`) resolved and the detour installed. They are in both
  entries (retail since 0.14.14).
- The Value and `Params` layouts (`GFx::Value` is 0x30 bytes with a value
  tracking list node first) are this build's. `ui_events.h` asserts them.

The subscriber table, the recognition rules, member reads, release of managed
results and fault handling are covered by `tests/test_ui_events.cpp` with fake
Scaleform values and a fake `ObjectInterface`.

Live (Steam demo, 2026-12-06), with a plugin subscribed to its own prefix and
three patched movies: events from the natively owned subtitle and tutorial
movies, which no Lua handler receives, and from a Lua-owned card movie were
delivered, their string members read and spoken, with no guard faults,
warnings or errors.

Live (retail, 2026-12-14): 0.14.14 delivered eight distinct UI event names to a
subscribed plugin, including task, action, clue, breakout and choice events,
with no guard faults or delivery errors.

### 7.5 Navmesh route query (`DBH.Dev.Nav`, 0.14.10)

Unlike every other capability this one runs engine code on a mod's request.
It installs no detour. `DBH.Dev.Nav.FindPath(sx, sy, sz, ex, ey, ez [, profile])`
returns `{ status, length, ms, points = { {x, y, z}, ... } }`, the engine's
own navmesh route between two points, or `nil` plus a reason. It moves
nobody and keeps nothing between calls. `DBH.Dev.Nav.Available()` reports
whether it can run. The old `DBH.Nav` name is a deprecated compatibility alias.
This is demo/diagnostic surface; the retail anchors remain unresolved.

It repeats what the engine's own synchronous route query (`FUN_140764530` on
the demo) does:

1. Read the `AI_CORE_SERVICE` singleton (`DAT_142a1a210`, the value
   `FUN_1403c6f00` returns once created; nothing is created). Its navmesh
   manager is at `+0x160`.
2. Initialise two 0x990-byte path objects with `FUN_140c03850(path + 0x850)`,
   which builds two projection results inside each. One object holds the
   route. The other only hosts the start's projection, so no observer vtable
   or callback has to be built by hand.
3. Project the start: `FUN_140bfe000(manager + 0x1a0, &start, result, 0)`. It
   tries every navmesh instance with a search radius of 0.5 m, doubling up to
   8 m. It stores the instance at `result + 0x60` and registers the observer at
   `result + 0x30` with it. The solver context is `[instance + 0x50]`.
4. Write the start and end at path `+0x00` and `+0x10`, then solve:
   `FUN_140bfa340(context, &status, path, profile, -2)`. Region −2 means any
   region. The profile (0 to 4, default 2, the cost table the engine's walking
   controller uses) prices 13 navmesh area classes. Statuses:
   - 0: a route, or two points when the straight line is clear;
   - 4: cut off at 127 polygons, with points;
   - 8 / 9: the start / end is not on the navmesh;
   - 10: the start and end are in different regions;
   - 11: the search ran out of polygons.
5. Copy up to 128 points from path `+0x20` (count `+0x820`). A point within
   1 cm of the previous one is not repeated. The solve time in milliseconds is
   at `+0x980`. Release the four observers in the two objects with
   `FUN_1401adfe0`, as the engine's own teardown does.

Calls run on the Lua thread (Lua natives always do) and are never re-entered.
They run under `GuardRunRecoveringForeign`, so an engine fault becomes an
error instead of a crash. After any fault the query latches off for the
session, because a fault could leave a registration pointing into its
buffers. The engine itself runs this solver on its job workers, so solves are
designed to run concurrently with each other. Whether a navmesh rebuild or
unload can overlap a solve has not been established; nothing in the solver
locks against it.

Anchors: `nav_ai_core_service` (data), `nav_project`, `nav_path_init`,
`nav_path_solve`, `nav_observer_release`. All five are needed. They are in
the demo entry; retail is not located yet. Kill switch `nav_query=0`.
`tests/test_nav_query.cpp` drives it with fake entry points laid out like the
demo's. It checks the arguments the engine would see, the copied points,
every release, each early exit and the fault latch. See S7.5.

Live (Steam demo, 2026-12-07): about 50 queries from a test mod with
Connor's position, with no guard faults, warnings or errors.
- Single-point and two-point straight routes came back as expected.
- Two bending routes came back: 5 points and 6.54 m against a 6.5 m straight
  line, and 5 points and 15.72 m against 14 m.
- The five profiles gave identical routes everywhere tried.
- One query (profile 2) returned status 11 between two points the player had
  walked between. It was not reproduced.

### 7.6 Sequence clip events (`DBH_CAP_SEQUENCE_EVENTS`, 0.14.11)

A plugin can observe the engine starting and stopping the clips of cinematic
sequences, with the sequence and clip names. Every cutscene, scripted scene
and ambient loop is a named `SEQUENCE` whose named clips ("movies") start and
stop. Plugins such as audio description need to know which cinematic is
playing, including those with no dialogue.

**Call path (demo).** StartMovie (the function that holds the call site
`0x140824bd4`) and StopMovie (call site `0x14082601d`) both call the sequence
event feed `FUN_140715de0(feed, handle, event)` with `handle = movie + 0xD0`
and the event name `"StartMovie"` or `"StopMovie"`. The action result reporter
calls the same feed with other event names. The feed formats a line for the
Twitch integration and returns at once unless `feed + 0x1EC` is set, so it is
called on every clip start and stop whether Twitch is on or not.
`*handle` is a resource record. When bit 29 of the record's first dword is
set, the clip object is at `record + 0x30`, the pointer StartMovie itself
reads; otherwise the feed resolves the record through the engine's resource
resolver. From the clip object the feed reads the clip name as
`**(*(clip + 0x10) + 0x20)` and the sequence name as
`**(*(*(clip + 0x1B8) + 0x10) + 0x20)`.

**The detour.** `seq_events` hooks the feed's entry. With no subscriber it only
calls the trampoline. Otherwise, for `"StartMovie"` and `"StopMovie"` only, it
reads the two names with plain loads under the guard and offers a
`DBH_SequenceEvent` to every subscriber in registration order: the kind
(`DBH_SEQUENCE_CLIP_START` / `_STOP`), the movie object (to pair a start with
its stop; objects are pooled), a process-wide sequence number, and the names
copied into fixed arrays. It never calls the engine's resolver: a record
without the resident bit is delivered with `names_known` 0 and empty names. A
fault while reading also delivers the event unnamed. The original feed then
runs with the same arguments, every time. A faulting subscriber is abandoned
under the guard and later subscribers for that event are skipped. The first
named delivery and the first unnamed one are logged. Shutdown gates new
observations, drains active deliveries and clears the subscriber table before
plugin shutdown.

```c
static void on_clip(const DBH_SequenceEvent* ev, void* user) {
  if (ev->kind == DBH_SEQUENCE_CLIP_START && ev->names_known)
    queue_for_my_thread(ev->sequence, ev->clip);  /* copy; work elsewhere */
}
/* in DBH_PluginInit, after checking api->struct_size >= DBH_API_CURRENT_SIZE:
   api->sequence_event_subscribe(on_clip, NULL); */
```

Contract:

- The callback runs on the thread that runs the sequences, while the engine
  starts or stops the clip. Copy what you need and return quickly.
- Names are the engine's own strings, truncated to 159 and 63 bytes.
- `DBH_CAP_SEQUENCE_EVENTS` is set once the anchor (`seq_event_feed`) resolved
  and the detour installed. It is in both entries (retail since 0.14.14).
  Kill switch `seq_events=0`; hook bit 2048.

`tests/test_seq_events.cpp` covers it with a fake resource laid out like the
demo's: recognition of the two events, each link of the name chain on its own,
the resident bit, truncation, the movie id, faults while reading and in a
subscriber, and table capacity.

Live (Steam demo, 2026-12-10), with a plugin subscribed: from the main menu
into the first chapter (the lift intro, the landing, the hall, the mother, the
fish tank), 247 clip starts were delivered, every one with its names and none
unnamed, with no guard faults, warnings or errors. The sequence names are of
the form `DETROIT_0101_HOSTAGE_sIntro` with clips such as
`Performance_capture`. Ambient loops restart their clip about every half
second, so a subscriber should expect many repeats of the same pair.

Live (retail, 2026-12-14): 0.14.14 delivered 45 scene-clip events, including
`StartMovie`, to a subscribed plugin, with names populated and no guard faults
or delivery errors.

## 8. Mod loader and the `DBH` Lua surface

Mods are loaded from `<game>\mods\*.lua` (one file = one mod, identified by the
file name) and `<game>\mods\<Folder>\*.lua` (a folder = one mod named after the
folder; every `.lua` inside runs in lexical order under that one identity, up to
three levels deep). Each file is an independent entry point with its own Lua
environment, exactly like a loose mod; files share the mod identity (ownership
and callback grouping), not Lua globals. Enumeration is sorted, so load order is
deterministic even though `FindFirstFileW` order is not. Hot reload polls every
`mod_poll_ms` (default 1500 ms of wall-clock time): a loose file is keyed on its
mtime+size, a folder on the aggregate (newest mtime, total size), so
adding/removing/editing any file reloads the whole folder mod. Added -> load, changed -> drop + reload,
removed -> drop. The scan is wall-clock timed, so an uncapped frame rate no
longer turns it into a per-frame cost, and `mod_poll_ms=0` disables polling.
This is separate from the in-game scan-mode report, which is now closed as not
reproducible without the background Frida session. `DBH.OnFrame` groups
callbacks under the loader-owned mod identity, so a reload drops exactly one
mod.

Each mod runs in its **own environment** (`setfenv`, reads falling through to the
real globals via `__index = _G`), so a mod's globals cannot clobber another mod's
or the engine's. That environment also carries the `CppCall` wrapper used by
section 6.

Public surface (implemented): `DBH.Log`, `DBH.LogFlush`, `DBH.LogRate`,
`DBH.OnFrame`, `DBH.OnUnload`, read-only accessors `DBH.GetFrame`,
`DBH.IsBooting`, `DBH.GetCurrentMod`, and the namespaces `DBH.Audio`,
`DBH.Perf`, `DBH.Input`, `DBH.Mem`, `DBH.File`, `DBH.Config`, `DBH.Sequence`,
`DBH.Scripts`, `DBH.Plugins`, `DBH.Game` (`Flow` read-only state,
typed `GetGlobal*`/`SetGlobal*`, `Vars`, `Camera`, `OnEvent`) and `DBH.Dev`
(observed-owner diagnostics, `Nav`, experimental `Camera` freecam).
`DBH.version` is the build version string, read from the same
`DBHOOK_VERSION_STRING` macro as the `DBHook.log` startup banner.

Compatibility aliases remain functional but deprecated: top-level
`DBH.Handle`/`OwnerFor`/`OwnerOf`/`GetVariable`/`SetVariable`/`HasVariable`
(moved under `DBH.Dev`), `DBH.GlobalVariable` (alias of
`DBH.Game.GetGlobalInt`)/`SetGlobalVariable` (alias of `DBH.Game.SetGlobal`),
`DBH.Flow`/`DBH.Game.Flow.OnEvent` and
legacy `DBH.Game.Get*`/`IsSceneActive` (canonical `DBH.Game.Flow` read state and
`DBH.Game.OnEvent`), and `DBH.Nav` (now `DBH.Dev.Nav`). Loader/native plumbing
such as the internal owner table and callback lists is not public API.
`DBH.GameManager`, `DBH.Class(name)`, `DBH.Settings`, `Game.Choices`,
`Game.QTE` and chapter loading are intentionally not planned.
Kill switches: `mods\disabled` file or
the `DBH_NO_MODS` env var (all mods); renaming a loose mod to `<name>.lua.off`, or
a sibling `mods\<Folder>.off` for a folder mod (one mod); `mods\.dbh_state` (boot-crash
quarantine stamp, keyed on the mod name/folder aggregate).

---

## 9. Diagnostics exports and build

`DBHook.dll` exports: `DBHook_HookCount`, `DBHook_FrameEventCount`,
`DBHook_TaskEventCount`, `DBHook_ScriptEventCount`, `DBHook_CppCallCount`,
`DBHook_EventCount(type)`, `DBHook_SubscriberCount`, `DBHook_GuardFaultCount`,
`DBHook_PluginCount`, `DBHook_GetFrameCounter`, `DBHook_TargetLabel`,
`DBHook_SdkVersion`, `DBHook_LuaBridgeReady`, `DBHook_RequestShutdown`, `DBHook_SetHookMask(mask)`,
`DBHook_HookMask`, `DBHook_AudioAvailable`, `DBHook_AudioPostCount`,
`DBHook_AudioNativeDropCount`, `DBHook_AudioScriptDropCount`.

The shutdown log line reports `luaLoads=` (`HookLuaLoadCount()`), the number of
chunks seen by the `lua_load` detour, whether or not trace logging is enabled
(see `docs/qdlua-tool.md` S11). The default mods-enabled run installs the
detour, so this is normally nonzero even with `trace_scripts=0`; it is `0` when
no chunks were observed, typically because the detour was not installed (such
as `no_mods=1` with no substitution rules and tracing off).

Build, run and offline verification commands are in
[`../README.md`](../README.md); `build/bin/` contains `DBHook.dll`,
`DBHPluginSample.dll`, `DBHLauncher.exe`, `DXGI_Helper.dll` and
`verify_anchors.exe`.

---

## 10. Known limitations

- **`SendEvent` (hook #2) never fires in normal play.** A full first chapter
  produced `scriptEvents=0`, so the registered global is a dead observation
  point; the real script traffic flows through `CppCall` and the
  `GCP_SCRIPT_EVENT` machinery.
- **The `GCP_SCRIPT_EVENT` registrar is a one-shot** that runs before injection
  even at frame 0, so `kEventScriptSystemReady` needs an earlier capture point.
- **Plugin faults are only recovered inside a guarded frame.** Loaded plugin
  images are registered with the guard, but a plugin's own threads and its
  init/shutdown run outside `GuardRun`.
- **Direct ComInstance method calls bypass the guard.** The guard arms only in
  `DetourCppCall` (`src/DBHook/src/core/hooks.cpp`), so a userdata method that
  faults natively cannot be recovered by `pcall`. `DBH.Game.Camera` validates the
  viewport/director identity pair before the viewport methods for this reason;
  other direct engine-object calls need the same kind of state validation.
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
- **Mod reload is wall-clock timed.** `mod_poll_ms` (default `1500`, `0`
  disables polling) is checked against `GetTickCount64` in
  `LuaBridgeOnFrame` (`src/DBHook/src/lua/lua_bridge.cpp`), so an uncapped frame rate
  no longer turns the directory scan into a per-frame cost. A changed mod is
  still run synchronously on the game thread. The earlier scan-mode report is
  closed (not reproducible without the background Frida session); this loader
  cost is separate. See `docs/audio-hooks.md` S10.
