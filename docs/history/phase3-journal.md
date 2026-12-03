# Hook framework journal (archived)

> **Historical record.** This is the chronological engineering journal for the
> hook framework (Phase 3 onward): dated sessions, live-run evidence, incidents,
> and findings that were later superseded. It is kept for provenance, not as a
> day-to-day reference.
>
> - Current reference (hook set, detour mechanics, guard, plugin ABI, mod
>   loader, Lua surface): `docs/hooks.md`.
> - Current status and open work: `docs/status.md`.
>
> Section numbers (S1-S26) are stable and cited from other docs; they are not
> renumbered here.

Status at the close of Phase 3 (historical): **Phase 3 complete (verified live)** — DBHook installs version-keyed
detours on the frame loop and the script-event primitive, publishes typed
events, and loads native plugins through a stable C ABI. A sample plugin
subscribes to a frame event and a script event; the frame and per-task hooks
were observed firing on the live Steam build with zero guard faults.

Date: 2026-10-15
Target SHA-256: `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`
Address convention: image base `0x140000000`; every runtime address is
`module_base + RVA` (the build is ASLR-relocated).

See `docs/script-model.md` S3.4/S4 for how the hook points were recovered and
`docs/history/phase2-injection.md` for the injection/bootstrap that this phase builds on.

---

## 1. Exit criterion

> a sample native plugin subscribes to a frame event and a script event.

Reached: `DBHPluginSample.dll` (built from `src/DBHPluginSample/`) registers
handlers for `DBH_EVENT_FRAME_BEGIN` and `DBH_EVENT_SCRIPT_EVENT` (plus
per-task and script-system-ready) through the plugin ABI and logs a throttled
summary.

---

## 2. What was added

| Component | Files | Role |
|---|---|---|
| AOB scanner | `src/DBHSDK/src/aob.cpp`, `include/dbhsdk/aob.h` | IDA-style pattern parse/scan over a mapped module image |
| Version DB | `src/DBHSDK/src/version_db.cpp`, `include/dbhsdk/version_db.h` | `exe sha256 → {rva, aob, aob_offset}` anchors; RVA-verify then scan fallback |
| Runtime resolver | `src/DBHook/src/runtime.{h,cpp}` | resolves every anchor once; reads the live scheduler |
| Hook engine | `src/DBHook/src/hook_engine.{h,cpp}` | MinHook wrapper; CFG-aware; tracks installed hooks |
| Detours | `src/DBHook/src/hooks.{h,cpp}` | the Phase 3 hook set (below) |
| Assembly thunks | `src/DBHook/src/asm/thunks.S` | mid-function / arity-agnostic detours |
| Event bus | `src/DBHook/src/event_bus.{h,cpp}` | allocation-free typed pub/sub |
| Crash guard | `src/DBHook/src/guard.{h,cpp}` | first-chance VEH scoped to DBHook.dll |
| Plugin ABI + host | `src/DBHook/include/dbh/plugin_api.h`, `src/plugin_host.{h,cpp}` | C ABI; loads `plugins\*.dll` next to DBHook.dll |
| Sample plugin | `src/DBHPluginSample/` | consumes frame + script events |
| Anchor verifier | `tools/verify_anchors.cpp` | offline version-DB validation |
| Vendor | `third_party/minhook` | MinHook (BSD-2) built as static lib `minhook` |

Nothing executes target code during resolution or scanning; all reads are
validated (`IsReadable`) before use.

---

## 3. Version database & anchor verification

Every anchor carries the Ghidra-derived RVA **and** a byte signature. Resolution
prefers the RVA: `candidate = module_base + rva`, and the signature must match at
`candidate - aob_offset`. If the RVA does not validate (a drifted/unknown
rebuild) the scanner searches the mapped image, but only accepts an
**unambiguous** match — several recovered signatures recur (standard large-frame
prologues), and hooking the wrong site is worse than not hooking at all.

`tools/verify_anchors.exe <exe>` maps the executable as an image and exercises
the real resolution code. The block below is the **Phase-3 ten-anchor snapshot**
(historical). Phase 4 added the four Lua 5.1 C API anchors (S14.5), and the
Phase-4 recon then added the 83 table-driven `NamedAnchor` rows
(`docs/script-model.md` S3.5), so the database now holds **97 anchors** and
`verify_anchors` resolves all of them with 0 failures. Result on the keyed
Steam build at the end of Phase 3:

```
frame_dispatcher             rva=0x005C40A0 -> OK
frame_task_advance           rva=0x005C41AF -> OK
gcp_script_event_registrar   rva=0x0045E8A0 -> OK
gcp_script_event_accessor    rva=0x004341B0 -> OK
cpp_call_handler             rva=0x00549E90 -> OK
send_event                   rva=0x00549C30 -> OK
runtime_context              rva=0x02A171E8 -> OK
luna_vm_manager              rva=0x02A14978 -> OK
gs_vm_service                rva=0x02A14110 -> OK
gcp_script_event             rva=0x02A14358 -> OK

signature-only fallback (RVA forced to 0):
  frame_dispatcher           unique (matches RVA)
  frame_task_advance         unique (matches RVA)
  cpp_call_handler           unique (matches RVA)
  gcp_script_event_registrar ambiguous (refused, by design)
  gcp_script_event_accessor  ambiguous (refused, by design)
  send_event                 ambiguous (refused, by design)
```

All ten Phase-3 anchors resolve by RVA. At the end of Phase 3 the three
hook-driving signatures (registrar, accessor, `SendEvent`) were deliberately
RVA-only because their *wildcarded* prologues were not unique in this image;
`frame_dispatcher`, `frame_task_advance` and `CppCall` already self-located. The
four `.data` globals are RVA-only by nature (no code signature), and the four
Phase-4 Lua anchors (`lua_tolstring`, `lua_pushcclosure`, `lua_load`,
`lua_pcall`) resolve and self-locate (S14.5).

**Phase-4 recon update (2026-10-17).** The registrar/accessor/`SendEvent`
signatures are hardened to exact image-unique prefixes (34/28/40 bytes; S3.5 of
`docs/script-model.md`), and 83 named anchors (40 engine C functions + 43
`GAME_ENGINE_SERVICE` methods) were added. `verify_anchors` now reports **97/97
resolve, 93/93 signature-bearing anchors `sig-unique`, failures 0** (4 data
globals are RVA-only).

---

## 4. Hook points

| # | Hook | Address (RVA) | Kind | Event |
|---|---|---|---|---|
| 0 | frame dispatcher `FUN_1405c40a0` | `0x5C40A0` | function entry | `kEventFrameBegin`, `kEventFrameEnd` |
| 1 | task advance `INC dword ptr [RDI]` | `0x5C41AF` | mid-function | `kEventFrameTask` (144×/frame) |
| 2 | Luna `SendEvent` `FUN_140549c30` | `0x549C30` | function entry | `kEventScriptEvent` |
| 3 | `GCP_SCRIPT_EVENT` registrar `FUN_14045e8a0` | `0x45E8A0` | function entry | `kEventScriptSystemReady` |
| 4 | Luna `CppCall` `0x140549e90` | `0x549E90` | function entry (bare pointer target) | counted only (`HookCppCallCount`) |

Facts that shaped the design (from `docs/script-model.md` S3.4):

- The dispatcher is entered with the runtime **scheduler** pointer in `RCX`
  (`mov rdi, rcx`). `scheduler[0]` is the current-task index; the frame counter
  is the dword at `+0x5590` (index `0x1564`). It iterates 144 task slots per
  pass and is driven once per pump iteration by `FUN_1401352b0`.
- The task-advance site is `INC dword ptr [RDI]` (2 bytes) followed by
  `MOV EAX,[RDI]` (2) and `CMP EAX,0x90` (5): a clean 9-byte, entirely
  position-independent window — ideal for a mid-function hook.
- `SendEvent` is a Lua C function: `int SendEvent(lua_State* L)`; it is the
  native script-event send primitive. The event name is decoded from the Lua
  stack (payload inspection is Phase 4; Phase 3 publishes the `lua_State*`).

---

## 5. How the detours are built

MinHook replaces the bytes at the target with a jump to the detour and keeps the
displaced instructions in a **trampoline**. Two detour shapes are used:

**Function-entry C detours** (dispatcher, `SendEvent`). The arguments arrive in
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

**Assembly thunks** (`thunks.S`). A mid-function hook — and any hook whose
argument arity we do not want to depend on — cannot be a C detour: calling the
trampoline would push an extra return address and the trampoline would "return"
into the wrong place. Instead the thunk:

1. saves the caller's volatile registers,
2. allocates 32 bytes of shadow space and calls a C observer,
3. restores the registers, and
4. **jumps** to the trampoline, which replays the displaced instructions and
   resumes the original code with the pristine caller frame.

Details that matter:

- **Alignment.** The task thunk is entered mid-function at `RSP % 16 == 0`, so
  it pushes eight registers; the registrar thunk is entered at a function entry
  (`RSP % 16 == 8`) and pushes seven. Both then `sub rsp, 0x20`.
- **Shadow space.** The `sub rsp, 0x20` places the observer's shadow space
  *below* the saved registers; without it the observer would be free to
  overwrite them (the callee owns that region).
- **Flag/XMM safety.** No flags are saved: the displaced instructions define
  flags before they are read, and no XMM register is live across the loop
  control point (the loop body makes virtual calls that clobber XMM).

---

## 6. Event bus

`dbh::EventsPublish(Event)` is a fixed-capacity (64) pub/sub table. Subscriber
lists are snapshotted under a critical section and invoked **outside** it, so a
handler may subscribe/unsubscribe or publish reentrantly without deadlocking.
Handlers are invoked inside `GuardRun` (below). The event value is POD and
layout-identical to the plugin-visible `DBH_Event` (asserted with `static_assert`):

| Field | Meaning |
|---|---|
| `type` | `kEvent*` |
| `task` | FP task/slot index (task events) |
| `frame` | engine frame counter (0 when unknown) |
| `data` | `scheduler` (frame events) / `lua_State*` (script events) |

Events published per second (60 fps): 1×begin + 1×end + 144×task ≈ 8,760/s.

---

## 7. Crash guard

`GuardInstall()` registers a first-chance vectored exception handler scoped to
DBHook.dll's image range. `GuardRun(body, ctx)` arms a per-thread recovery frame;
if the body faults inside DBHook, the handler logs it and rewinds `RIP`/`RSP` to
the recovery point, and `GuardRun` reports failure. Every event publish runs
under `GuardRun`, so a faulty subscriber is abandoned instead of taking the game
down.

**Scope.** The guard traps faults whose faulting `RIP` is inside **DBHook.dll**,
not inside plugin modules. A plugin that faults in its own code is *not* caught
by this design (Phase 5 hardening). It also restores `RIP`/`RSP` only, not the
full unwind state — a best-effort net, not a substitute for correct code.

---

## 8. Plugin ABI and host

`plugins\*.dll` next to DBHook.dll are loaded after the hooks are live. Each may
export:

```c
int  DBH_PluginInit(const DBH_Api* api);   // return non-zero on success
void DBH_PluginShutdown(void);             // optional
```

`DBH_Api` (see `src/DBHook/include/dbh/plugin_api.h`) exposes `subscribe`,
`unsubscribe`, `published_count`, `total_published`, `log`, `sdk_version` and
`target_label`. The plugin never sees an engine address. Plugins are shut down
in reverse load order; modules are intentionally **not** unloaded, which keeps
shutdown safe under the loader lock.

`DBHPluginSample.dll` subscribes to the frame/task/script events and logs a
throttled summary, e.g. `sample: frames=600 tasks=86400 scriptEvents=12 ...`.

---

## 9. Build & test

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

`DBHook.dll` exports a diagnostics surface for tooling: `DBHook_HookCount`,
`DBHook_FrameEventCount`, `DBHook_TaskEventCount`, `DBHook_ScriptEventCount`,
`DBHook_CppCallCount`, `DBHook_EventCount(type)`, `DBHook_SubscriberCount`,
`DBHook_GuardFaultCount`, `DBHook_PluginCount`, `DBHook_GetFrameCounter`,
`DBHook_TargetLabel`, `DBHook_SdkVersion`, `DBHook_RequestShutdown`,
`DBHook_SetHookMask(mask)`, `DBHook_HookMask`.

---

## 10. Live evidence

Two injection runs against the live Steam build (attach via `DBHLauncher`; the
Steam directory was left untouched — `DBHook.dll` was injected by absolute path
and the `plugins\` folder sat next to it in `build\bin\`):

Run A injected mid-session (engine frame ~3204); Run B injected at engine frame
0 via `--wait`. Both loaded `DBHPluginSample.dll`.

```
DBHook: online. 4 hook(s), 1 plugin(s), CFG=off.
plugin: sample: online (host sdk 0.3.0, target '… ICE 8.0.4.Fix retail')
plugin: sample: first frame (engine frame=0)
…
DBHook: shutting down (frames=74 tasks=10725 scriptEvents=0 faults=0).
plugin: sample: frames=75 tasks=10725 scriptEvents=0 frameEvents=75
```

| Metric | Run A | Run B |
|---|---|---|
| dispatcher passes (frame events) | 199 | 74 |
| task events (mid-function thunk) | 28,579 | 10,725 |
| tasks / pass | 143.6 | 144.9 |
| script events | 0 | 0 |
| guard faults | 0 | 0 |

Findings:

- The **dispatcher detour** fires and the plugin receives frame events
  (`frameEvents` == passes).
- The **task thunk** fires **~144× per pass** — the mid-function hook, the
  register save/restore and the shadow-space handling are correct, and the game
  ran stably for both sessions.
- **Zero guard faults.** `--shutdown` removed the hooks and closed the log
  cleanly; the game process was then closed normally.
- No Luna `SendEvent` fired. **Correction (2026-10-16):** the session below was
  not title/menu — it was the **entire first chapter played through**. `SendEvent`
  therefore never fires in normal play: the registered global is effectively
  unused by the game's scripts, so it is a dead observation point (the anchor is
  still correct; see S13). The `GCP_SCRIPT_EVENT` registrar had already run
  before injection even at frame 0, so that one-shot needs an earlier capture
  point.
- The engine's runtime scheduler appeared to tick only ~1 Hz. That was **not**
  window throttling: it was the hot-path memory-validation overhead described in
  S11 (once fixed, the same title/menu runs at ~60 fps).

---

## 11. Frame-time overhead: symptom, root cause, fix

Once the hooks were live against real play, the game ran at **~1.2 fps** instead
of ~60. A live bisect (toggle each detour and the guard at runtime via
`DBHook_SetHookMask`) isolated it:

| mask | config | fps (before fix) | fps (after fix) |
|---|---|---|---|
| `0x0` | none | 60 | 59.4 |
| `0x10` | guard only | 61 | 59.3 |
| `0x4` | send only | 61 | 59.2 |
| `0x2` | task only | 61 | 59.4 |
| `0x1` | dispatcher only | **30** | 59.5 |
| `0x1f` | all | **35** | 59.2 |

Root cause: `process_util`'s `SafeReadU32`/`SafeReadPtr` validated every read
with `VirtualQuery`. On the hot path that is one query per task — **144× per
frame** — plus three more in the dispatcher. The guard, task and send detours
that do not read the scheduler measured free, which is why only the dispatcher
(and, before the fix, the per-task read) showed the cost. Each hot-path
`VirtualQuery` stalled for milliseconds during play (address-space-lock
contention with the engine's own memory churn); an isolated single-threaded
probe measures only ~0.5 µs, so this is a runtime-contention effect rather than
an intrinsic per-call cost.

Fix:

- `process_util` keeps a small **per-thread cache of validated readable
  regions**; a read whose address already falls in a cached region does no
  `VirtualQuery`. The frame loop re-reads two fixed scheduler addresses, so after
  the first pass every hot read is a cache hit.
- The per-task detour reads a **cached frame counter** published by the
  dispatcher detour instead of re-reading (and re-validating) the scheduler.

Verification (all four hooks enabled, `mask=0x1f`): a ~12 minute session — **the
entire first chapter, played live** — held **~59 fps throughout** (`+591/10s`),
`tasks` steady at `144/frame`, `faults=0` — no measurable cost versus un-hooked.
That same run is the strongest evidence that `SendEvent` never fires: a full
chapter of gameplay produced `scriptEvents=0`.

Tooling added for this investigation: `DBHook_SetHookMask(mask)` /
`DBHook_HookMask` exports, `DBHLauncher --pid <n> --hookmask <m>`, and `mask=` /
`faults=` tags on the `frame-watch` heartbeat. Bits: `1` dispatcher, `2` task,
`4` send, `8` registrar, `16` guard, `32` cpp-call.

---

## 12. Limitations & hand-off to Phase 4

- **`SendEvent` never fires in normal play.** A full first chapter produced
  `scriptEvents=0`, so the registered global is a dead observation point. The
  real script traffic must be found on another path (`CppCall`, the
  `GCP_SCRIPT_EVENT` machinery, or a storyboard/sequence driver) — S13 adds the
  probe. The one-shot registrar is not caught because it runs before injection.
- **Script-event payloads are still opaque.** `kEventScriptEvent` carries the
  `lua_State*`; extracting names/arguments needs a verified `lua_tolstring`
  (Phase 4).
- **Three signatures were not unique** (registrar, accessor, `SendEvent`); their
  signature fallback was refused by design. **Fixed in the Phase-4 recon**
  (2026-10-17): each is hardened to an exact image-unique prefix, so all three
  now self-locate (S3.5 of `docs/script-model.md`).
- **CFG is not enforced on this build** (`GuardCFFunctionTable = 0`), but the
  engine still calls `SetProcessValidCallTargets` when the mitigation reports
  enforcement, as policy.
- **Guard covers DBHook only** — plugin faults in plugin code are not trapped.
- **The read cache assumes long-lived regions.** A validated region stays cached
  (8 entries per thread) until evicted, so a region the engine frees and reuses
  could in principle be mis-read. The scheduler lives for the process lifetime,
  so this is safe today; revisit before caching transient pointers.
- **`frame_watch`** remains as a redundant 1 Hz liveness sampler; the dispatcher
  detour is now the authoritative per-frame signal.

---

## 13. Diagnostic pass — where script traffic actually flows (2026-10-16)

The full-chapter acceptance run settled the open question from Phase 3: the Luna
`SendEvent` global is **never called during gameplay**. The anchor is correct
(registration-site evidence in `docs/script-model.md` S3.4), but it is a dead
observation point, so the next step is to find where the game's script→engine
traffic really goes.

Decision (plan S7): **stay minimal and take the lay of the land** before building
the `DBH` namespace. This pass adds two read-only probes; it does not yet touch
the Lua C API.

### 13.1 `CppCall` invocation counter (hook #4)

`CppCall` (`0x140549e90`) is the Lua→C++ service bridge: the game's controllers
call engine services through it. It is registered exactly like `SendEvent`
(`lua_pushcclosure(...); lua_setfield(..., "CppCall")`), but its entry is a *bare
pointer target* — Ghidra reports it as **not in a procedure** and its first bytes
are a register shuffle (`mov rdx, rcx; mov rcx, [global]`), i.e. a
context-injecting thunk. The only inbound reference is the registration
(`0x140544f7f`), so it is reached solely via Lua's indirect call (RSP % 16 == 8
at entry) — the same condition as `SendEvent` — so it takes the same plain
**function-entry C detour**. The detour counts invocations and forwards to the
trampoline; it does **not** decode arguments yet (that needs a verified
`lua_tolstring`; Phase 4).

Hook bit: `kHookCppCall = 1u << 5` (`mask=0x20`). Surfaced as `cpp=` in the
`frame-watch` heartbeat and via the `DBHook_CppCallCount` export.

### 13.2 Lua VM capture (read-only)

The `luna_vm_manager` global (`0x2A14978`) holds a **pointer** to the manager
object — confirmed from `VM::CreateState` (`FUN_140545380`): `rdi = [0x142a14978]`,
`cmp [rdi+0x54], 0x32`, `inc [rdi+0x54]`, `mov [rdi+rbx*8+0x58], rsi`:

```
manager = *(base + 0x2A14978)
count   = *(uint32_t*)(manager + 0x54)           // luna_vm_state_count_offset
states  = *(uintptr_t*)(manager + 0x58 + i*8)    // luna_vm_state_array_offset
```

`ReadLuaStates()` samples this from the `frame-watch` worker thread (read-only) and
logs each `lua_State*` once the VM exists; bootstrap probes it too. These are the
handles the Phase 4 bridge will bind the Lua C API to. Both offsets are now
version-DB fields (`luna_vm_state_count_offset`, `luna_vm_state_array_offset`), so
no magic offsets live in code.

### 13.3 Result (live run, 2026-10-16)

Deployed via the `DXGI_Helper.dll` proxy into the Steam install and played ~7
minutes of the first chapter. `DBHook.log` (written next to the DLL, i.e. in the
Steam dir):

| Metric | Observed |
|---|---|
| frames | 24,692 (~59 fps, `+592/10s`) |
| `cpp` (`CppCall` invocations) | **764,228** (~31/frame, ~1,800/s) |
| `scriptEvents` | 0 |
| guard faults | 0 |
| `lua_State*` captured | 2 — `0x84da0020`, `0x84da0290` (live before frame 0) |

Conclusions:

- **`CppCall` is live and busy** — the Lua→C++ bridge is the real script path
  (~31 engine calls/frame). Phase 4 should instrument it next.
- **`SendEvent` is dead** — reconfirmed across gameplay, not just the menu.
- **Two `lua_State`s** exist and are captured; the bridge argument `L` will tell
  us which one is primary.
- **No measurable overhead** — gameplay held ~59 fps with the counter enabled.

### 13.4 `CppCall` argument decode (2026-10-16)

With `CppCall` confirmed as the live path, the detour now decodes the Lua
arguments it receives and builds a census of the distinct call signatures.

The embedded Lua is stock Lua 5.1, whose ABI is stable, so no extra reverse work
was needed beyond one function:

- `lua_tolstring` — RVA `0x6B2FE0` (verified shape: `index2adr`, then
  `tt==LUA_TSTRING` fast path). Its fast path returns **`TString+0x18`** and
  reads the length from **`TString+0x10`** — which pins the layouts we read.
- `lua_State.top` @ `+0x10`, `.base` @ `+0x18` (verified from the `CppCall`
  dispatcher body at `0x54A030`, which computes `(top-base)/16` as the arg
  count).
- `TValue` = 16 bytes, type tag at `+8`; `LUA_TSTRING = 4`.

`ProbeCppCall` therefore reads the stack slots `1..(top-base)/16` **directly**
(no call back into game Lua; every read goes through the guarded `SafeRead*`
helpers) and renders each slot as a string or a `<tN>` type tag. It samples
**1 call in 16** to stay off the hot path, collects up to 400 distinct
signatures, logs each one once as `cppcall[n]: …`, and the frame watch prints
the 12 most frequent every 30 s (`cppcall census:`).

Key addresses (RVA, version-keyed or Lua-ABI constants):

| Item | Location | Note |
|---|---|---|
| `CppCall` thin entry | `0x549E90` | registered Lua C function |
| `CppCall` real body | `0x54A030` | `(manager, L)`, dispatcher |
| `lua_tolstring` | `0x6B2FE0` | string args; used to pin layout |
| Lua ABI constants | — | `top=+0x10 base=+0x18 TValue=16 tt=+8 TString.len=+0x10 TString.data=+0x18` |

### 13.5 `CppCall` method surface (live run, 2026-10-16)

Second play session (~5 min, 19:05–19:10). The decoder populated and the
heartbeat held ~59 fps with `faults=0` — the 1-in-16 sampler is free.

**Argument shape.** Every captured call is:

```
<lightuserdata> | "MethodName" | <args…>
```

i.e. `CppCall(service, "Method", …)`. The first argument is a **raw pointer**
(`LUA_TLIGHTUSERDATA`, rendered `<t2>`) — the target service/object; the second
is the **method name**; the rest are arguments (`<t3>` = number, `<t1>` =
boolean, `<t2>` = another lightuserdata/object handle, strings shown inline).

**Coverage.** The distinct-signature table saturated (400 distinct, then 7,423
"new but uncaptured") because the signature includes argument *values* (UUIDs,
object ids), which are unique per object. Within the 400 captured, **49 distinct
methods** were seen; the true method count is a little higher.

**Method families** (gameplay variable / object / script-event layer):

| Family | Methods |
|---|---|
| Variables (instance) | `GetVariable{Int,Bool,Float,String,ComInstance,GameObject}`, `SetVariable{Int,Bool,Float,String,ComInstance,GameObject}`, `AddVariable{Int,String,Float}`, `HasVariable`, `OutputVariables` |
| Variables (global) | `GetGlobalVariableInt`, `SetGlobalVariableInt`, `HasGlobalVariable` |
| Objects | `RegisterObject`, `UnregisterObject`, `RegisterObjectMapping`, `InstantiateObjectPack`, `ActivateObject`, `DeactivateObject`, `Activate`, `Deactivate`, `GetObjectID`, `GetRootController`, `GetCI` |
| Script events | `RegisterScriptEventOverride`, `UnregisterScriptEventOverride`, `FirstScriptEventOverride`, `NextScriptEventOverride`, `GetCurrentScriptEventOverrideFunction`, `GetCurrentScriptEventOverrideObjectContext` |
| Control | `Start`, `Stop`, `Evaluate`, `DispatchMessage`, `CallFunctionAdvanced`, `CallFunctionWithVariables`, `SetEntry`, `Initialize` |

Example named arguments seen: `Initialize` → `"CUSA00717_00"` (PS4 content id) +
a 40-hex digest; `SetVariableBool "LockFrameRate"`; `AddVariableInt
"iKeyBinding_Cross_Choice"` / `"iKeyBinding_Square_Choice"`; `AddVariableInt
"iDifficultySet"`; `SetVariableString … "Reload last Checkpoint"` / `"Savegame"`.
Script-object globals are namespaced `_Luna_gobjs_<uuid>` / `_Luna_goCpt_<uuid>`;
script-event overrides read like `<uuid>::On` / `<uuid>::Cl` and QDR object
refs `QDR.<uuid>`.

**Refinement (implemented, S13.6).** The census was re-keyed on **(service
pointer, method, arg-type pattern)** — dropping argument *values* — so the
surface is **bounded** (argument values are gone), service objects can be grouped,
and each call is attributed to a `lua_State`. It is bounded but not yet *saturated*;
see the correction under S13.6.

### 13.6 Full `CppCall` inventory (live run, 2026-10-16)

Third session: **the entire first chapter, ~13 min** (19:35:48–19:48:53).

| Metric | Observed |
|---|---|
| frames | 45,976 (~59 fps, `+584–594/10s`) |
| `cpp` | 1,912,005 |
| `scriptEvents` | 0 |
| guard faults | **0** |
| distinct signatures | **278** (0 overflow — that session) |
| distinct methods | **77** (0 overflow — that session) |

**Correction (2026-10-17): the census is a running measurement, not a saturated
surface.** These counts are one session's snapshot. A later full-chapter run
(`docs/history/phase3-journal.md` S24) reached **428 signatures / 76 methods** and was still
climbing when the log ended; `0 overflow` only means the current cap was not hit,
not that the surface is complete. Read "complete" here as "complete for this
chapter".

**Argument shape (confirmed).** `CppCall(<receiver>, "Method", <args…>)`. Arg 1
is a `LIGHTUSERDATA` pointer — the **engine object the method runs on**; arg 2 is
the method name; args 3+ are typed (`str`/`num`/`bool`/`lud`/`ud`/`tbl`).

**Receiver = engine object.** Shared subsystem objects carry most calls; the
variable/object manager dominates:

| Receiver | Methods |
|---|---|
| `0x83460760` | variable system: `GetVariable{Int,Bool,Float,String,ComInstance,GameObject}`, `SetVariable{Int,Bool,Float,String,ComInstance,GameObject,Vector4X,Vector4Z}`, `AddVariable{Bool,String}`, `HasVariable`, `OutputVariables`, `Duplicate` |
| `0x859006a0` | object + globals + events: `RegisterObject`, `UnregisterObject`, `ActivateObject`, `DeactivateObject`, `DestroyObject`, `GetGlobalVariableInt`, `SetGlobalVariableInt`, `AddGlobalVariableInt`, `HasGlobalVariable`, `Register/UnregisterScriptEventOverride` |
| `0x802683f0` | display/quality: `GetDisplayMode`, `GetDisplayResolutionWidth`, `SetFrameRateLimit`, `SetTextureFiltering`, `SetDepthOfField`, `SetAmbientOcclusion`, `StartBenchmark`, `DumpBenchmarkResults` |
| `0x8589e970` | camera/difficulty/input: `SetCameraSphereSmoothDuration`, `SetCameraRelativeSpeedIco`, `SetCameraRemoveRollIco`, `SetCameraMouseSensibilityX`, `SetCameraInertiaIco`, `SetDifficultyMashFrequencyFactor_1`, `SetDifficultyParTimerFactor_1`, `SetInputVibrationEnabled` |
| `0x83461b10` | script events: `FirstScriptEventOverride`, `NextScriptEventOverride`, `GetCurrentScriptEventOverrideFunction`, `GetCurrentScriptEventOverrideObjectContext`, `InstantiateObjectPack` |
| `0x83461de0` | `Evaluate` (expression evaluation) |
| `0x8346e2c0` | `CallFunction`, `CallFunctionAdvanced`, `CallFunctionWithVariables` |
| `0x83464270` | `Start`, `SetFile`, `SetDebugName` |
| `0x83b95ca0` | `AddVariableInt`, `GetVariableInt`, `SetVariableBool`, `SetVariableInt` |
| `0x802688b0` | `SceneStart`, `SceneEnd`, `Analyze`, `LogStringEx` |

`GetCI` (**181 distinct receivers**) and `GetLabel` (**13**) are **polymorphic** —
called on per-object instances, not a shared service. So arg 1 is a genuine
engine object handle and `<receiver, method>` is the dispatch pair.

**`lua_State` attribution.** Calls come overwhelmingly from the main state:

```
cppcall state[0] = 0x84da0020 : 119341 calls
cppcall state[1] = 0x1770763a0 :     76 calls
cppcall state[2] = 0x1c1544e20 :     84 calls
```

So **`0x84da0020` is the game VM**; the other two are incidental (coroutine
threads / auxiliary contexts). `SendEvent` remained at 0 all run.

**Method inventory (77).** Variable/object layer: `GetVariable*`, `SetVariable*`,
`AddVariable*`, `HasVariable`, `HasGlobalVariable`, `OutputVariables`,
`Get/Set/AddGlobalVariableInt`, `Duplicate`, `Register/UnregisterObject`,
`Activate/Deactivate/DestroyObject`, `RegisterObjectMapping`,
`ClearObjectMapping`, `ActivateObjectMappings`, `InstantiateObjectPack`.
Script control: `Start`, `Stop`, `Evaluate`, `Analyze`, `GetLabel`, `GetCI`,
`GetObjectID`, `GetRootController`, `DispatchMessage`, `CallFunction`,
`CallFunctionAdvanced`, `CallFunctionWithVariables`, `SetEntry`, `Initialize`,
`SetFile`, `SetDebugName`, `Register/UnregisterScriptEventOverride`,
`First/NextScriptEventOverride`, `GetCurrentScriptEventOverride{Function,ObjectContext}`.
Scene: `SceneStart`, `SceneEnd`, `ActivateDevices`, `ApplyShaderController`.
Settings/camera: `SetFrameRateLimit`, `SetTextureFiltering`, `SetDepthOfField`,
`SetAmbientOcclusion`, `GetDisplayMode`, `GetDisplayResolutionWidth`,
`SetCamera{SphereSmoothDuration,RelativeSpeedIco,RemoveRollIco,MouseSensibilityX,InertiaIco}`,
`SetDifficulty{MashFrequencyFactor_1,ParTimerFactor_1}`, `SetInputVibrationEnabled`,
`SetVariableVector4{X,Z}`. Debug: `LogStringEx`, `StartBenchmark`,
`DumpBenchmarkResults`.

This is the scripting surface `DBH.*` should mirror.

## 14. The DBH Lua bridge (Phase 4)

The `CppCall` surface (S13.6) showed where scripts talk *to* the engine; S14 is
the reverse direction — a `DBH` namespace the engine's Lua can call.

### 14.1 Injection point

The VM is only safe to touch from the Lua thread, so the bridge is driven from the
**`CppCall` detour** (`hooks.cpp`), which runs at the *entry of a Lua C function*:
the `lua_State` is live, `L->base`/`L->top` are consistent, and the stack can be
pushed and restored without disturbing the caller.

* **First call** — bootstrap. A Lua chunk (below) is compiled with
  `lua_load` (through our own reader) and run with `lua_pcall`; it receives the
  `DBH.Log` C function
  as its vararg. Then every `<dll_dir>\mods\*.lua` is loaded and run, each
  isolated in its own `lua_pcall`.
* **Later calls** — `DBH._tick`. When the frame counter (`HookFrameCount`)
  advances, a one-line chunk `if DBH and DBH._tick then DBH._tick(<frame>) end` is
  compiled and run, invoking the callback registered via `DBH.OnFrame(fn)`.

The stack is saved (`LuaGetTop`) and restored (`LuaSetTop`) around every call, so
the game's own `CppCall` never sees our pushes.

### 14.2 Why a Lua chunk instead of raw API calls

Only four Lua C functions were needed, and all four were already identified in
S9/S13:

| function | RVA |
|---|---|
| `lua_tolstring` | `0x6B2FE0` |
| `lua_pushcclosure` | `0x6B3690` |
| `lua_load` | `0x6B4750` |
| `lua_pcall` | `0x6B4640` |

Defining the namespace in a Lua chunk (rather than hand-rolling `lua_newtable` /
`lua_setfield` / `lua_setglobal`) drops the need to anchor those functions and
keeps policy in Lua, where it is easier to extend. The four functions share
near-identical prologues, so their AOB patterns extend past the register-save
block; all four verify uniquely (S10).

**Correction (found live at the first run).** `0x6B4750` is
**`lua_load(L, reader, data, chunkname)`**, *not* `luaL_loadbuffer`. The game
inlines `luaL_loadbuffer` at its call sites: the registration routine builds a
lauxlib `LoadS { const char* s; size_t size; }` on the stack and calls `lua_load`
with lauxlib's `getS` reader (RVA `0x6B60B0` - reads `s`/`size`, then zeroes
`size` to signal EOF). Calling it as `luaL_loadbuffer(L, buff, sz, name)` passed
the source *string* where a reader *function* was expected, so `lua_load` jumped
into data and the game died at the first `CppCall` (log ended at `cppmethod[1]`).
The bridge now supplies its own reader (`DbhChunkReader`) over a `LoadS`,
reproducing `luaL_loadbuffer`'s behaviour. `lua_tolstring`, `lua_pushcclosure`
and `lua_pcall` were re-verified against their call sites in the registration
routine and the `AOB`/disassembly.

### 14.3 Surface (v0.4.0)

```lua
DBH.Log(...)          -- writes to DBHook.log ("[lua] ...")
DBH.OnFrame(fn)       -- fn(frame) once per game frame
DBH.version           -- "0.4.0"
```

`DBH.Log` stringifies each argument via `lua_tolstring` (numbers print too) and
clamps non-printables. The frame callback is dispatched from the `CppCall` path,
so it depends on the `CppCall` hook being enabled (mask bit `1<<5`).

### 14.4 Mods

`<dll_dir>\mods\*.lua` are scanned once at bootstrap and run. A load or run error
is caught by the `lua_pcall` and logged — it never reaches the game. The sample
`mods/hello.lua` logs at load and then a heartbeat every 300 frames.

### 14.5 Provenance / exports

* Version DB anchors added: `lua_tolstring`, `lua_pushcclosure`, `lua_load`,
  `lua_pcall` (RVA + unique AOB); `verify_anchors` reports 0 failures.
* Phase-4 recon (2026-10-17): 83 named anchors (`NamedAnchor[]`) for the 40
  engine C functions and 43 `GAME_ENGINE_SERVICE` methods, plus hardened
  registrar/accessor/`SendEvent` signatures; `verify_anchors` reports 97/97
  resolve with every signature-bearing anchor unique (`docs/script-model.md`
  S3.5).
* New export `DBHook_LuaBridgeReady()` -> 1 once `DBH` is injected.
* The DBHook version is a single constant
  (`src/DBHook/src/core/dbh_version.h`, `DBHOOK_VERSION_STRING`) read by both the
  startup banner (`DBHook loaded. version=... sdk=... target=...`) and
  `DBH.version`, so the log and the script-visible version cannot drift apart.
* Lua ABI constants factored into `src/DBHook/src/lua/lua_abi.h` (shared with the
  `CppCall` probe).

### 14.6 Live verification (2026-10-16)

One launch, ~5.5 min of play (`20:16:30`–`20:21:58`): 19,055 frames (~59 fps),
`cpp` 784,108, `scriptEvents` 0, **`faults=0`**.

```
lua_bridge: DBH namespace injected (lua_State=0x84da0020)
lua_bridge: mod 'hello.lua' loaded (565 bytes)
lua_bridge: scanned mods folder: 1 file(s).
[lua] hello from the mod sandbox (DBH 0.4.0)
[lua] heartbeat: frame=1194 ticks=300
...
[lua] heartbeat: frame=19055 ticks=13800
```

That is the Phase 4 loop end to end: the C++ hook injected a `DBH` table into the
game's Lua 5.1 VM, the loader ran a mod from `mods/`, the mod logged through C++,
and the per-frame event drove a Lua callback (13,800 dispatches). No bridge error
of any kind was logged.

Two notes for the next slice:

* **Ticks < frames (~72%).** The tick rides `CppCall`, so spans with no script
  calls (loading, some cutscenes — note the flat `cpp=407391` stretch around
  `20:19:2x`) dispatch nothing. A dedicated frame source will remove this
  dependency.
* **Load-once mods.** `mods/*.lua` run once at bootstrap; hot-reload is not yet
  wired.

### 14.7 Frame source decoupled (2026-10-16)

`DBH.OnFrame` no longer rides `CppCall`. The tick now runs from the frame
dispatcher (`DetourFrameDispatcher`, S13.1), which fires every frame regardless
of script activity. Bootstrap still happens on the first `CppCall`; the frame
dispatcher then takes over, with the `CppCall` path kept as a fallback until the
frame source proves it runs on the Lua thread.

One launch, ~5 min (`20:34:34`–`20:39:35`), 17,550 frames (~59 fps), `faults=0`:

```
lua_bridge: DBH namespace injected (lua_State=0x84da0020, thread=18172)
lua_bridge: frame-event source online (thread 18172).
[lua] heartbeat: frame=300 ticks=300
[lua] heartbeat: frame=600 ticks=600
...
[lua] heartbeat: frame=17400 ticks=17400
```

`ticks == frame` exactly — the callback now fires on **every** frame (was ~72%),
including spans where `cpp` is flat. The thread guard did not trip; no bridge
errors; no frame-rate cost.

The tick lives under the existing frame-dispatcher hook bit (`mask & 0x1`);
clearing it reverts to the `CppCall` cadence with no rebuild.

## 15. The Lua-visible API surface (introspection, 2026-10-16)

Motivation: now that we can run a mod, ask the VM what it can *see* instead of
inferring it from `CppCall` traffic. `mods/archive/introspect.lua` enumerates
`_G` from inside the VM and reports through `DBH.Log`; it is read-only and calls
no native function. `_G` holds 428 entries:

| kind | count |
|---|---|
| native C functions (`what=C`) | 67 |
| Lua functions (`what=Lua`) | 347 |
| data tables / strings | 14 |

27 of the 67 C functions are the stock Lua 5.1 standard library, so **40 are the
engine's own**. Of the 347 Lua functions, 335 are `SCRIPT_EXPRESSION_0x<64-bit
id>` and 12 are small helpers (`NewVector`, `CompareCI`, `try`, `catch`,
`get_event`, `ShowTable`, `_ALERT`, ...).

Environment: **`debug` is present**; `io`, `os`, `package`, `bit` are absent.
`print` is stubbed to a no-op (`print = function (txt) end`) - the engine logs
through `QDT_Error` / `QDT_Warning`.

### 15.1 The 40 engine C functions

* **Script debugger (live):** `AddBreakpoint`, `RemoveBreakpoint`,
  `GetBreakpointCount`, `GetBreakpointInfo`, `ForceBreak`,
  `SetForceBreakOnAssert`, `ErrorHandler`.
* **Engine bridge:** `CppCall`, `SendEvent`, `GetGameManager`, `GetFunc`.
* **Luna type system:** `NewSimpleType`, `NewSimpleTypeFromBuffer`,
  `GetSimpleTypeBuffer`, `GetRegMetatable`, `SetUserDataMetatable`, `HasHandle`,
  `IsCompatible`, `Retrieve`, `RetrieveByName`, `bitmask`,
  `GetDbIdFromTypeAndName`, `GetDbTypeFromName`.
* **Controllers / objects:** `CreateController`, `DestroyController`, `NewOS`,
  `TryNewOS`, `GetLuaMem`.
* **Dynamic communicators / events:** `RegisterDynCommunicator`,
  `UnRegisterDynCommunicator`, `CreateDynCommunicator`, `AddDynAction`,
  `AddDynAttribute`, `AddDynEvent`, `AddDynEventParam`.
* **FX:** `InvokeFXEvent`.
* **File I/O:** `ReadBufferFromFile`, `WriteBufferToFile` - the sandbox keeps a
  file channel even without `io`.
* **Logging:** `QDT_Error`, `QDT_Warning`.

### 15.2 The data globals

* `QDScript` - **2,872 class descriptors**, named `GC_*` (game classes) plus
  services (`GAME_ENGINE_SERVICE`, `AI_CORE_SERVICE`, `GCTRL_INPUT`, ...). This
  is the complete script-side class registry, and it matches the RE side
  (`GAME_ENGINE_SERVICE` is the `FUN_140490a10` anchor).
* `QDR` - the runtime root: `QDR.Luna`, `QDR.GameManager` (**userdata**),
  `QDR.FX`, `QDR.__goCpt`, plus a UUID-keyed entry.
* `QDT` / `QDTmp` - logging and formatting tables.
* `controllerMT` - the controller metatable.
* `_sCtx` - a string (context name).

### 15.3 What this changes

The bridge was built around a single function (`CppCall`). The VM actually hands
mods a full API: a class registry (`QDScript`), a runtime root with a live
`GameManager` userdata (`QDR`), a script debugger, and file I/O. `mods/archive/introspect2.lua`
(pass 2) dumps the registry and the internals of the key classes.

One limitation to keep in mind: Lua 5.1 does not expose the *address* of a C
function (`tostring` yields the `CClosure`, `debug.getinfo` yields `what=C`), so
this surface complements the version DB rather than replacing it.

### 15.4 Pass 2: the structures (`mods/archive/introspect2.lua`)

`QDScript` - all 2,872 entries are tables, and every one has exactly the same
shape:

```
QDScript.<CLASS> = { [""] = <userdata>, __count__ = <number> }
```

Each class descriptor carries a **singleton/default instance** under the key `""`
plus a live instance count. The engine therefore hands Lua a *name-addressed
object registry*: reaching an engine object needs no pointer capture at all.

`QDR.GameManager` is a userdata whose metatable carries **168 methods** - the
engine's own getters/setters, including `GetVariableInt/Float/Bool/String`,
`HasVariable`, `DumpVariables`, `FullDump`, `GetDifficultyLevel`,
`GetCurrentStoryBoard`, `GetWorld`, `GetNbrActiveMpars`, `AddLocalVariable*`,
`FrameRecorder*`, `AddOnScreenDebugOutput`. These are exactly the calls the
game's scripts make, so a mod can read game state directly, with no `CppCall`
plumbing. (Pass 2 listed 80 of the 168; pass 3 lists all.)

`debug` is the **full Lua 5.1 debug library** (14 functions, incl. `sethook`,
`getregistry`, `setupvalue`, `getinfo`).

`QDR.Luna` exposes the template system (`_create_template`,
`_create_template_instance`, `_get_template`, `_get_template_instance`);
`QDT` holds 634 type descriptors (used by the `NewSimpleType` /
`GetSimpleTypeBuffer` path), and `controllerMT.__index` is a function.

Net effect: `DBH` is a *convenience* namespace, not the API. Mods already have
the game's own script API because they run in the game's global environment.

## 16. Phase 4 exit criterion met: live game-state reads (2026-10-16)

`mods/gamestate.lua` reads real engine state every 300 frames, and
`mods/archive/classmap.lua` resolves engine addresses to class names. Together with
`DBH.OnFrame`, the Phase 4 exit criterion is met.

**Note (2026-10-17).** "Exit criterion met" is narrower than "Phase 4 done". The
reads here go through the engine's *own* API (`QDR.GameManager`,
`QDScript.<CLASS>[""]`), not through a DBH-mapped surface. The phase's mapping and
correct-usage work is still in progress; see S24.

### 16.1 Results

One session of chapter play: 16,983 frames (~59 fps), `tasks` 2,445,573,
`cpp` 1,220,334, `scriptEvents` 0, **`faults=0`**, no errors.

```
hello from the mod sandbox (DBH 0.5.0)
GS: GetName = GameManager        GS: GetType = 4216
GS: KernelVersion = 8.0.4 SP52   <- matches the version-DB entry
GS: Difficulty = 2
GS: state difficulty=2 ... containers=0 actors=1 characters=1
```

### 16.2 Bug found and fixed

`DBH.OnFrame` kept a single callback (`DBH._tick = fn`), so the second mod to
load silently replaced the first (`hello.lua` overwrote `gamestate.lua`, which is
why the first attempt produced no `GS: state` lines at all). `OnFrame` now
appends to a list; the tick runs each callback in its own `pcall` and reports a
failing one **once per session** rather than once per frame. `DBH.version` -> 0.5.0.

### 16.3 The census receivers now have names

`mods/archive/classmap.lua` maps `QDScript.<CLASS>[""]` -> address at runtime (all 2,872
classes carry a singleton, all distinct). Joining that map with the census's
`svc=0x...` lines names the previously anonymous pointers:

| receiver | class |
|---|---|
| `GetVariable*`, `SetVariable*`, `AddVariable*` | `GC_VARIABLE_CONTAINER` |
| `Get/SetGlobalVariableInt`, `HasGlobalVariable` | `GAME_ENGINE_SERVICE` |
| `Register/UnregisterScriptEventOverride` | `GAME_ENGINE_SERVICE` |
| `First/NextScriptEventOverride`, `InstantiateObjectPack` | `GC_SCRIPT_CONTEXT` |
| `GetRootController` | `GC_ROOT_CONTROLLER` |
| `DispatchMessage` | `MESSAGE_SERVICE` |
| `SetDisplayMode`, `SetHDR`, `SetVSync`, `SetShadowQuality`, ... | `GS_3D_ENGINE` |

74 methods across 29 named classes in that run (the rest of the receivers are
`GO_<hash>` object instances). The full tables - 40 engine C functions, 168
`QDR.GameManager` methods, and the class/method map - are in
`docs/lua-api-surface.md`.

### 16.4 Consequences

* Mods reach the engine through the game's own API (`QDR.GameManager`,
  `QDScript.<CLASS>[""]`), not through `CppCall`. The bridge's job is to *get Lua
  running*; past that the engine API is simply there.
* `CppCall` remains the reliable bootstrap point and the fallback tick source.
* Notable surfaces now known: the **script debugger**
  (`AddBreakpoint`/`ForceBreak`/`GetBreakpointInfo`), **file I/O**
  (`ReadBufferFromFile`/`WriteBufferToFile`), the **graphics settings** API
  (`GS_3D_ENGINE`: display mode/resolution, HDR, VSync, shadow/particle/texture
  quality, FPS limit), `GS_TELEMETRY`, and the GUI classes (`GC_GUI_2D/3D`,
  `GS_GUI`).

## 17. Phase 4 follow-up: variable names and the real call convention (2026-10-16)

Two probes ran together: a C-side variable-name capture (bounded, deduped,
sampled 1-in-4) and `mods/deepapi.lua`, which tried to reach the class
singletons' methods. Session: 25,622 frames, ~58 fps, **`faults=0`**, no errors.

```
cppcall census: 198 sigs (0 overflow), 68 methods (0 overflow), 512 var names (72377 overflow)
```

### 17.1 Game "variable names" are mostly compiler-minted GUIDs

Of the first 512 unique names captured, only **19 are human-readable**:

```
iDifficultySet, LockFrameRate, TSDone, QDF_initAllStates,
iKeyBinding_{Cross,Cross_Choice,L1,R1,Square,Square_Choice,Move_Forward,Move_Left},
iKeybinding_Switch_Cam
```

Everything else is `_Luna_goCpt_<uuid>`, `_Luna_gobjs_<uuid><uuid>`, or a bare
GUID — the script compiler mangles a script's own variables into UUIDs, and the
engine registers each component/object under a UUID-keyed variable. 72,377 more
unique names went past the cap in one chapter.

So the variable layer is *not* a friendly named API, with the exception of the
engine's own settings/flags (`iDifficultySet`, `iKeyBinding_*`, `LockFrameRate`,
`TSDone`). The capture now **drops** GUID/`_Luna_` names (they would swamp the
table) and keys what remains by the service pointer, so the table stays small and
says *which container* a name lives on.

### 17.2 The class singletons are bare handles

`getmetatable(QDScript.<CLASS>[""])` is **nil** for all 16 classes probed, so
`handle:Method()` fails (`attempt to index upvalue 'obj' (a userdata value)`).
Methods are not reachable through the singleton. The game's own scripts call

```lua
CppCall(handle, "Method", ...)
```

directly. `QDR.GameManager` is the exception: it carries its own 168-method
metatable, so named variable access should go through it.

### 17.3 The census doubles as a signature oracle

Because we sample `CppCall`, the census tells us each method's real arity. That
is how a mod can call an engine method correctly without guessing:

```
svc=0x802683f0 "GetFrameRateLimit"                 <- no args at all
svc=0x83460760 "GetVariableInt" (str,lud)          <- name, then owner
svc=0x83460760 "SetVariableInt" (str,num,lud)      <- name, value, owner
```

### 17.4 Receiver addresses: fixed arena vs heap

Receivers below ~`0x90000000` are engine service singletons allocated from a
deterministic arena and are **stable across runs** (`GC_VARIABLE_CONTAINER`
`0x83460760`, `GAME_ENGINE_SERVICE` `0x859006A0`, `GS_3D_ENGINE` `0x802683F0`,
`GC_SCRIPT_CONTEXT` `0x83461B10`, ...). Heap receivers (usually `> 0x100000000`,
and the `...F8` component instances) move with ASLR, so only 17 of 146 receivers
repeated between runs. **Class resolution must therefore happen inside the run**
(`mods/archive/classmap.lua`), never from a stored address.

Resolved from the class map on the next run: `0x83B95CA0` = **`GS_GLOBAL_VARIABLES`**
(the ownerless container holding `iKeyBinding_*`, `iDifficultySet`, `iControllerType`,
`bIs*`), `0x83461DE0` = **`GC_SCRIPT_EXPRESSIONS`** (`Evaluate(str,lud)`),
`0x8346E2C0` = **`GC_GUI_2D`** (the `CallFunction`/`CallFunctionWithVariables`
registry - the class name does not describe what it does), `0x8589E970` =
**`GS_GAME_CONFIG`**, `0x859E0170` = **`GS_INPUT`**, `0x859E0020` =
**`MESSAGE_SERVICE`**, `0x85A20020` = **`GS_GUI`**, `0x80268780` = `GS_REPLAY`,
`0x83465080` = `GC_FIND_LAST_MODIFIED_SAVE_CONTROLLER`. `GS_3D_ENGINE` turned out to
carry 19 zero-argument getters (`GetDisplayMode`, `GetBrightness`,
`GetResolutionScaling`, `GetCASSharpen`, `GetModelQuality`, `GetVolumetricLighting`,
`GetBloom`, `StartBenchmark`, ...).

## 18. Incident: a probe killed the game, and the safety net against a repeat (2026-10-16)

### 18.1 What happened

The owner-matrix probe called `GC_VARIABLE_CONTAINER:HasVariable("LockFrameRate",
<the container handle>)`. The census pattern is `HasVariable(str,lud)`: the `lud` is
the **owner game object** the variable hangs off, and the probe passed a *service*
handle in that slot. The engine dereferenced it as an object and the process died
about four seconds into startup, immediately after the section header:

```
22:54:14.571 [lua] DA: === GC_VARIABLE_CONTAINER: owner matrix ===
<end of log>
```

`pcall` cannot catch this: an access violation inside an engine call is not a Lua
error. Everything before it in that run had worked, including the bridge and both
other mods.

### 18.2 The rule for probes

Only call an engine method with an arity the census has **observed the game itself
use**, and never invent a value for a slot that carries a `lud`. Those positions are
*object* handles, not handles we may borrow. The variable probe now records the
owner pointer (`owner=0x...`) for every variable call, so real owners can be read
from the class map instead of guessed.

### 18.3 The safety net

A crashing mod must not be able to make the game unstartable, so the loader now
carries three independent escapes:

| mechanism | effect |
|---|---|
| `mods\.dbh_state` (automatic) | stamped with the mod being run, `ok` once all have loaded. A stamp that is not `ok` on the next launch means that mod killed the previous session; it is skipped and logged. Delete the file to clear. |
| `mods\disabled` (file) or `DBH_NO_MODS` (env var) | no mods load at all |
| `mods\<name>.lua.off` | that mod alone is skipped (the loader globs `*.lua`) |

This is detection-at-boot, not sandboxing: a mod that faults mid-game still takes
the game down. Phase 5's per-mod `setfenv` will isolate *state*, not crashes.

### 18.4 What the crashed run still proved

Before it died, the probe established two more things:

* The handles resolve as expected: `QDScript.GS_GLOBAL_VARIABLES[""]` =
  `0x83B95CA0`, `GC_VARIABLE_CONTAINER[""]` = `0x83460760`,
  `GC_SCRIPT_CONTEXT[""]` = `0x83461B10`, `GS_3D_ENGINE[""]` = `0x802683F0`.
* `GS_GLOBAL_VARIABLES:GetVariableInt(name)` - the owner-less reader - returned
  **nil for every name**, including `iControllerType` and `bStress`, which the census
  shows being *set* on that container. So the plain `GetVariableInt` on that service
  is not the reading door either; the owner recorded by the probe is the next clue.

## 19. A hang during play, and the breadcrumb that will localise the next one (2026-10-16 23:06)

### 19.1 Observation

A 4-minute session played normally and then, in the middle of gameplay, the frame
counter stopped dead:

```
23:06:08  frame=14589 (+591/10s) curTask=21 tasks=2100837 (+85104/10s) cpp=237959
23:06:18  frame=14881 (+292/10s) curTask=19 tasks=2142883 (+42046/10s) cpp=243862
23:06:28  frame=14881 (+0/10s)   curTask=19 tasks=2142883 (+0/10s)     cpp=243862
23:06:38  frame=14881 (+0/10s)   ... (+0/10s)
23:06:48  frame=14881 (+0/10s)   ... (+0/10s)      <- end of log
```

`tasks` and `cpp` froze with the frame counter, i.e. the **main thread** stopped
advancing while the watchdog thread (a DBHook thread) kept logging for another 30 s.
Windows then classified it as a **hang, not a crash**:

```
Application Hang   event 1002   23:06:53
WER  AppHang_DetroitBecomeHum_e9d3d67c...  (EventType=AppHangB1, Hang Signature "feed")
```

No `DBHook.crash.log` entry, no application-error event, `faults=0`, and
`mods\.dbh_state` reads `ok` - so the loader and all mods had completed normally,
and this was not our usual fault mode (an access violation, which the guard turns
into a crash log).

### 19.2 Why it is not attributable from the report

WER collects **no dump for a hang**, so there is no stack, no faulting module, and
the "feed" signature is a placeholder. The three plausible causes - the game's own
engine, the GPU driver (this host runs AMD: `amdvlk64.dll`/`d3d12.dll` are loaded),
or our hooks - all produce exactly this signature.

Our one structural exposure: `LuaBridgeOnFrame` is dispatched **inside**
`DetourFrameDispatcher`, *before* the original dispatcher runs (S14.7). Mods making
engine calls from that callback - `gamestate.lua` does, every 300 frames - are
therefore calling into the engine from inside its own frame dispatch. That has held
for tens of thousands of frames across four sessions, but it is a reentrancy window
that a rare timing could close badly. It is unproven, so it is not being changed
blind.

### 19.3 What was added instead: a main-thread breadcrumb

The watchdog cannot walk the stack, so the main thread now publishes a one-line
description of what it is doing, and the watchdog reports the last one once frames
stop moving:

| field | meaning |
|---|---|
| `frame` | engine frame at the time |
| `kind` | `frame-dispatcher`, `task-advance`, `cpp-call`, `variable-probe`, `send-event`, `script-event-registrar` |
| `svc`, `method` | the service and method, for the sampled `CppCall`/variable probes |

Published by the hooks themselves: a couple of relaxed stores on the frame and
task paths (144/frame), and the method-name copy only on the sampled paths.
Single writer / single reader - the writer fills the idle slot and then publishes
the index, so the reader never reads a slot being written; the watchdog copies the
name with a bounded loop, since a torn `%s` would run off the end.

After 4 s without frame progress the watchdog logs:

```
frame-watch: frame counter frozen for 4s - main thread stuck. last action:
             cpp-call frame=14881 svc=0x83460760 method="GetVariableBool" (breadcrumbs=183421)
```

That sentence is the diagnosis. `cpp-call` or `variable-probe` means the main thread
stopped inside our hook or a mod; `frame-dispatcher` alone - with no later
breadcrumb - means it stopped in the engine's own dispatch, after our callback
returned, which points the finger elsewhere. Repeats every 30 s while stuck.

### 19.4 Probe results from that session

The reduced, owner-less probe (`deepapi.lua`) ran to completion (634 `QDT` keys,
`probe end`), and closed out the variable question for this route:

```
GES.HasGlobalVariable(<name>)     -> false   (all 25 names)
GES.GetGlobalVariableInt(<name>)  -> nil     (all 25 names)
GV.GetVariableInt(<name>)         -> nil     (all 25 names)
G3D.GetFrameRateLimit()           -> 1       G3D.GetVSync() -> true
```

So neither `GAME_ENGINE_SERVICE`'s global-variable accessors nor
`GS_GLOBAL_VARIABLES:GetVariableInt` expose the names the census sees being written;
the owning-object route (S17.4 / S18.2) is the remaining lead.

## 20. Variable owners and a verified read path (2026-10-16)

### 20.1 The 23:20 session

An 11-minute session ran clean and the S19 hang did not recur:

```
23:20:15  frame-watch online
23:20:16  DBH injected, 3 mods loaded, 0 quarantined, .dbh_state = ok
23:31:05  frame=38067 (+590/10s)  tasks=5481669  cpp=1071892  faults=0  mask=0x3f
```

38,067 frames at ~59.4 fps, `faults=0`, no stall report, no crash log, no Windows
error. That is consistent with the 23:06 hang having been transient (driver/OS
rather than DBHook). Two things the session did show:

* **The census cap was too small.** `400 sigs (105 overflow)` - the old
  `kMaxCppSigs = 400` was reached in a long, varied session and signatures were
  being silently dropped. Raised to 2048. Because that table is also the oracle
  for "which arity does the game itself use", the snapshot in
  `LogCppCallCensus` is now `static` rather than a ~390 KB stack array.
* **`GetCI` dominates gameplay traffic** (`svc=0xe8e7daf8`, `0x1436bb9f8`,
  `0x1436bbcf8`: ~10k calls), and the script-call rate separates menu from
  gameplay cleanly (`cpp` ~45,000/10s in play vs ~900/10s in a menu, with frames
  steady at 59 fps throughout).

### 20.2 Correction: the owner-less route was not called wrongly

S19.4 concluded that the owner-less probes failed because they passed `nil` where
an object was expected. The census signature list shows that is too broad. The
variable family actually splits in two:

| service | shape | owner? |
|---|---|---|
| `0x83460760` `GC_VARIABLE_CONTAINER` | `GetVariableX(str,lud)`, `SetVariableX(str,<v>,lud)`, `HasVariable(str,lud)` | **yes** |
| `0x83b95ca0` `GS_GLOBAL_VARIABLES` | `GetVariableInt(str)`, `Add/SetVariableInt(str,num)`, `Add/SetVariableBool(str,bool)` | no |
| `0x859006a0` `GAME_ENGINE_SERVICE` | `HasGlobalVariable(str)`, `Get/Set/AddGlobalVariableInt(str,...)` | no |

So the global-store probes had the *right* arity all along. They returned nothing
because they ran at boot: `cppvar[55]: svc=0x83b95ca0 "AddVariableInt" =
iDifficultySet` does not appear until the **end** of the session. The variables did
not exist yet. Timing, not shape - which is the opposite of the S19.4 reading, and
worth remembering before treating a probe result as a dead end.

The owner is still the key for the container family, and it is where all the
traffic is (14,580 `GetVariableFloat`, 11,340 `GetVariableBool`, 8,099
`SetVariableFloat`, ... per session).

### 20.3 The mechanism: record the owner, hand it back

`Get/Set*Variable*` on the container takes the name *and* an owner object, and
S18.2 forbids inventing one. So DBHook does not invent one:

1. **Record.** `ProbeVarName` already extracted the trailing lightuserdata; it now
   stores it in a `(service, name) -> owner` table (`g_var_owners`), with the method
   it was seen with and a hit count. A binding only exists once the game has
   actually used it.
2. **Publish.** Lua cannot be handed a table of pointers - returning one from a C
   function needs the `createtable`/`setfield` half of the API, which the version
   DB does not carry. So the bindings are published the same way the namespace is:
   as generated Lua source. Every ~10 s (and whenever the version counter moves),
   `PublishOwnerTable` emits `DBH._owners[svcHex][name] = {owner=<hex>, ...}` and
   loads it with the same `lua_load`/`lua_pcall` path as the bootstrap.
3. **Hand back.** `DBH.Handle(hex)` and `DBH.OwnerFor(svcHex, name)` convert those
   addresses into handles. The bridge needs the engine's own *lightuserdata*
   shape, and the four pinned API entries do not include `lua_pushlightuserdata`,
   so it is hand-rolled: one `TValue` write (`value` at `+0`, `tt` at `+8`) plus a
   `top` bump. Only ever called from inside a C function - where Lua guarantees
   `LUA_MINSTACK` free slots - and on the Lua thread.

The Lua API (`DBH.version` **0.6.0**):

```lua
DBH.Handle(hex)                 -- service address -> handle
DBH.OwnerFor(svcHex, name)      -- the owner the engine itself used -> handle
DBH.OwnerOf(name)               -- svcHex, ownerHex, method, hits (or nil)
DBH.GetVariable(name)           -- value, svcHex, methodUsed   (or nil, reason)
DBH.HasVariable(name)           -- bool
DBH.SetVariable(name, value)    -- bool, methodUsed
DBH.GlobalVariable(name)        -- owner-less global store
```

`GetVariable` tries the getter *derived from the observed method* first
(`SetVariableBool` -> `GetVariableBool`), then Int/Bool/Float/String, so a bool
variable is not read through an int getter. `SetVariable` picks the setter from the
Lua value's type and uses only arities the census saw the game use
(`(str,bool,lud)`, `(str,num,lud)`, `(str,str,lud)`). Every one of these calls
planes through an owner recovered from a call the game made.

### 20.4 Ground truth: harvest the engine's own reads

A read that we perform ourselves is only as good as the owner behind it, so the
engine's own reads are meant to be logged too: `DetourCppCall` captures `ret`
after the trampoline and `ProbeCppReturn` reads the result, whose intended form is

```
cppret[12]: svc=0x83460760 "GetVariableBool" = TSDone -> true
```

**Correction (2026-10-17): no such line was ever produced.** This section
originally assumed the arguments stay on the stack beneath the results and read the
result at `base + nargs*16`; the engine's handler collapses the stack instead, so
the harvest bailed on its first call and logged nothing (S21.9, S23.2). The
corrected harvest (results are the top `ret` slots) shipped as DBH 0.6.3 and is
still **unverified live** (S23.4) - no session has run it. Until it does, there is
no ground-truth comparison for the read path, which is the open prerequisite for
`DBH.Settings` over the verified getters.

First sight always logs; afterwards only the first 16 changes per key, capped at
1024 lines, so a continuously varying float cannot flood the log. Comparing a
`cppret` line with a `DBH.GetVariable` line for the same name in the same frame
remains the acceptance test for the read path - once the harvest runs.

### 20.5 New mod

`mods/vars.lua` sweeps a fixed list of interesting names every 300 frames, logs a
line whenever a value *changes* (never once per frame), and re-probes the
owner-less global store each sweep - since S20.2 showed those variables appear
long after boot. It is read-only; `DBH.SetVariable` exists but nothing calls it.

### 20.6 Deployment

`DBHook.dll` `B881F02E...`, `mods/vars.lua` (2392 bytes) added beside the existing
three mods. The generated boot chunk and `vars.lua` are both checked for balanced
blocks/brackets by `tools/check_boot_chunk.py` before deploy - a broken boot chunk
would kill the bridge silently.

## 21. The 00:07 crash was ours: a cached owner went stale (2026-10-17 00:00-00:08)

### 21.1 Observation

Three launches in one log (00:00:37, 00:01:34, 00:03:33). The last one ended at
00:07:52.947, immediately after `heartbeat: frame=15000`, mid-stream, at a steady
~59 fps with `faults=0` - and with no stall report, so the main thread had not
stopped. The user reported the game crashing as the storyboard/flowchart loaded
after a chapter completed.

Windows recorded nothing at all: no Application Error, no `Windows Error
Reporting` 1001, no AppHang, no `%LOCALAPPDATA%\CrashDumps` entry.

### 21.2 Why nothing was recorded: the game writes its own minidumps

The game installs its own unhandled-exception handler and writes a minidump into
the game directory as `<guid>.dmp`, so the fault never reaches WER. Two dumps
correspond to these sessions:

```
00:01:14  e845e768-95a1-4699-bd13-73de5001dbb1.dmp   (session 1)
00:07:53  f1979084-32fd-43c3-bfac-9d26477d562c.dmp   (session 3 - the crash)
```

Our own guard is not a fallback either: `guard.cpp` only recovers a fault whose
RIP is inside DBHook's own module range (`InSelf`), and a fault inside the engine
is deliberately left to propagate. So `DBHook.crash.log` stayed at 20:09.

`tools/dumpinfo.py` (new) pulls the decisive facts out of these dumps: the
exception record, the faulting thread's registers, and the stack.

### 21.3 The dump

```
EXCEPTION : code=0xc0000005  addr=DetroitBecomeHuman.exe + 0x54a5c5  thread=17128
AV        : read at 0x147b23400  -> not in any module
```

Thread `17128` is the main/Lua thread (every `[lua]` and census line in the log
carries it). `0x54a5c5` is RVA `0x54a5c5`; the exe's preferred base was
`0x7ff7f7fb0000`, matching the `base=` line of every earlier crash log.

### 21.4 The fault site

```
14054a588:  call 0x1406b2590      ; lua: read the value at stack index edi
14054a592:  mov  0x8(%rax),%ecx   ; its Lua type tag
14054a595:  cmp  $0x2,%ecx        ; 2 = LIGHTUSERDATA
14054a59a:  cmp  $0x7,%ecx        ; 7 = USERDATA (adds 0x30 to the payload)
14054a5ac:  mov  (%rax),%rcx      ; the raw pointer carried by the lightuserdata
14054a5c1:  add  $0x8,%rcx
14054a5c5:  mov  (%rcx),%rax      ; <-- faulted here: *(lud + 8)
14054a5c8:  lea  0x10(%rbp),%rdx
14054a5cc:  call *0x8(%rax)       ; virtual call through what it found
```

So this is `CppCall`'s object-argument marshaller: it takes the pointer inside a
lightuserdata argument, reads the pointer at `+8`, and calls through `+8` of
that. The `AV read` address is the operand address, i.e. `lud + 8`, which makes
`lud = 0x147b23400 - 8 = 0x147b233f8`.

### 21.5 The arithmetic that names us

From this session's own log:

```
00:04:38.920  cppvar[49]: svc=0x83460760 "SetVariableFloat" = Listener_NearbyDistance owner=0x147b233f8
00:04:53.229  cppvar[50]: svc=0x83460760 "GetVariableFloat" = Listener_NearbyDistance owner=0x147b233f8
```

`0x147b233f8` is exactly the owner we had recorded for `Listener_NearbyDistance`.
The call chain is:

1. `vars.lua` sweeps every 300 frames; frame 15000 is a sweep.
2. `DBH.GetVariable` is registered last of the four mods, so its sweep runs right
   after `hello.lua`'s heartbeat - which is the last line in the log.
3. It resolves `Listener_NearbyDistance` through `DBH.OwnerFor`, gets the cached
   `0x147b233f8`, and calls
   `CppCall(0x83460760, 'GetVariableFloat', 'Listener_NearbyDistance', owner)`.
4. The chapter had ended a moment earlier, so the object behind that pointer had
   been destroyed and its pages released. The engine's marshaller dereferenced it
   and faulted.

No hang, no error, 59 fps to the end - exactly what an instantaneous access
violation on a freed pointer looks like. The other three names in the sweep that
still had owners (`TSDone`, `SceneStart`, ... on `0xe28806f8`) were last used two
seconds before the crash, so they were fine; `Listener_NearbyDistance` had not
been touched for ~3 minutes (~10,800 frames).

### 21.6 The rule that was missing

S18.2 said: never *fabricate* a value for a `lud`. It did not say: never *reuse*
a stale one. A pointer the engine handed us is only valid while the engine is
still using the object behind it - and an owner cache that outlives the scene it
was captured in is the same class of mistake as an invented handle.

### 21.7 The fix (DBH 0.6.1)

Two layers, both in `hooks.cpp`, so nothing about the engine's behaviour changes:

* **Freshness.** `VarOwner` carries `last_frame` (stamped in `RecordVarOwner`,
  which runs ~1 in 4 engine variable calls) and a binding is refused when it is
  older than `kOwnerTtlFrames` (1800 frames, ~30 s). A refused lookup logs one
  line - `cppvar: owner for "X" is N frames old (ttl 1800); read refused` - so the
  log says why a read stopped resolving.
* **Liveness.** Before a pointer is handed back it is probed for the same shape
  the engine needs: the object's own page must be committed and readable *right
  now* (a fresh `VirtualQuery` - `IsReadable`'s positive region cache can outlive
  the object), then `*(owner+8)` must be a mapped pointer whose `+8` is module
  code (`MEM_IMAGE`), because that is what `call *0x8(%rax)` is about to execute.
  The probe runs inside `GuardRun`, since it reads memory that could be torn down
  between the query and the read.

Both `HookVarOwnerLookup` (the path a mod reads through) and `HookVarOwnerAt`
(the path the owner table is published through) apply the filter, so a name that
is no longer usable also disappears from `DBH._owners` - `DBH.GetVariable` now
reports `unknown variable (no live observed owner)` rather than attempting the
call. Because the published table can lose entries as bindings age out, the
republish condition in `LuaBridgeOnFrame` now fires on a live-count change as well
as on a version change.

Finally, `LuaDbhOwnerFor` logs one `lua_bridge: owner handout svc=... name=...
owner=0x...` line per (service, variable, owner) it hands to Lua. If a session
ever faults inside `CppCall` again, the log now says whether a pointer of ours
was involved and which object it was.

Deployed as `DBHook.dll` `A1207A35...` (`DBH.version = '0.6.1'`); the game exe hash
is unchanged (`ECF52321...`).

### 21.8 Offline test

The probe's boundary is the one thing worth testing without the game, because its
failure modes are asymmetric (accepting a freed owner crashes the session,
rejecting a live one only costs a read). `tools/probe_check.cpp` mirrors the
criterion against synthetic objects:

```
ok    released object (the 0.6.0 crash)              expect=dead  got=dead
ok    live object, code target in a module           expect=live  got=live
ok    null                                           expect=dead  got=dead
ok    tiny address                                   expect=dead  got=dead
ok    unmapped high address                          expect=dead  got=dead
ok    mapped object with junk at +8                  expect=dead  got=dead
ok    reused block pointing at cold data             expect=dead  got=dead
ok    reused block pointing at a data page           expect=dead  got=dead
```

Build: `g++ -O1 -o probe_check.exe tools/probe_check.cpp`. Not part of the DLL
build.

### 21.9 The ground-truth harvest produced nothing

Comparing a `DBH.GetVariable` result with the engine's own read for the same name
is the acceptance test for the read path (S20.4), but that session's log contains
**zero** `cppret` lines across all three launches, while the surrounding probes
worked (`cppvar` 146, `cppcall` 388, `cppmethod` 190, `VAR:` 73).

Two explanations fit and could not be separated after the fact:

* the deployed build `B881F02E...` was written at 23:50:49, while the commit that
  added the harvest (`8c80e0d`) is stamped 23:52:35 - so the session may simply
  have run a binary built before the harvest existed. The old binary has since
  been overwritten and no copy exists, so this can no longer be checked; or
* the harvest derived its argument count from the call's return value
  (`nargs = slots - ret`). That is only correct if `ret` is the number of results,
  and it fails *silently* when it is not.

Either way the dependency is gone: the argument count is now read from `top-base`
*before* the call, exactly as the census does (`CppCallArgCount`), so the two
agree by construction, and the first result-bearing call reports itself:

```
cppret: first result-bearing call: nargs=4 ret=1
```

or, when there is no result slot above the arguments:

```
cppret: first call seen with nargs=4 but no result slot above it (ret=0, ...)
```

That line settles the question on the next session rather than leaving it open.

### 21.10 What the next session should show

* `variable-owner table published: N binding(s) of M recorded, ... ttl 1800
  frames, ... refused X old / Y dead` after the ~10 s publish interval.
* `lua_bridge: owner handout ...` for each name that resolves.
* `VAR:` lines from `vars.lua` for names the engine is currently using, and
  `unresolved (nil)` (not a crash) for names whose owner has aged out.
* If *every* name is refused, the liveness criterion is too strict and should be
  relaxed - the counters in the publish line make that visible immediately.

### 21.11 Other dumps in the game directory, and what they are not

| dump | fault | reading |
|---|---|---|
| 20:09:02 / 20:09:26 / 20:09:40 | AV *execute* at `DBHook.dll + 0x42db0` | the S18 fabricated-handle incident, already fixed |
| 22:53:39 / 22:54:14 | read `0x400000003d` at `exe + 0x46ed18`; a CppCall-region frame and several DBHook frames on the stack | unclassified, needs its own look |
| 00:01:14 | read `0x0` at `exe + 0x4775c3`, thread 7200 (not the Lua thread), no DBHook or Lua frames | game-internal null deref on a worker thread |
| 12.10 15:20 | write into `exe + 0x1df2a0f` | predates this work |

`exe + 0x4775c3` is a plain `mov (%rcx),%eax` on a table entry that was null, and
`exe + 0x46ed18` is reached by a `cmp %rbp,%rbp; je` (i.e. always). Neither is the
`CppCall` object-argument path, so neither is this bug.

### 21.12 Follow-ups

* **Mods can still kill the process with a bad handle.** Mods call the global
  `CppCall` directly, so any wrong argument faults the engine outside our guard.
  Extending the guard to recover faults that occur during a *mod-issued*
  `CppCall` (and return a Lua error) is the general fix, and belongs with the
  Phase 5 hardening work.
* The 22:53/22:54 pair deserves the same dump treatment; a CppCall-region frame
  is on that stack.
* `exe + 0x46ed18` and `exe + 0x4775c3` should be recorded in the version DB so a
  future dump localises faster.

---

## 22. The 00:36:49 crash: an engine null handle under a script-driven `CppCall` (2026-10-17)

### 22.1 Observation

Session `00:36:07` - `00:36:49` (pid 15324, Lua/main thread `18760`, ~59 fps,
`faults=0`). The game booted to the menu, the user selected a chapter, and the
process died while the chapter loaded. `DBHook.log` ends mid-stream right after a
burst of chapter-load script traffic. The dump is

```
2d929bb9-2978-4f95-8cb9-0152d46c2cdc.dmp
EXCEPTION : code=0xc0000005  addr=DetroitBecomeHuman.exe + 0xb1d044  thread=18760
AV        : read at 0x0
```

This one is **not** the owner bug of S21: the new gate refused nothing
(`variable-owner table published: 3 binding(s) of 3 recorded, ... refused 0 old /
0 dead`), the single handout of the session (`TSDone -> 0xe28606f8`) read back
correctly (`VAR: TSDone = true`), and no mod callback was running at the time
(last mod activity `heartbeat: frame=2100` at `00:36:46.582`; the next 300-frame
sweep was still ~2.4 s away).

### 22.2 Tool fix: the fault context, and a memory reader

`tools/dumpinfo.py` had been reading the thread-list `ThreadContext`, which is the
*crash handler's* frame, not the fault's. It now reads the
`MINIDUMP_EXCEPTION_STREAM`'s own `ThreadContext` (descriptor at +160, RVA at
+164), and the stream constants were corrected
(`MemoryListStream = 5`, `Memory64ListStream = 9`). With the right context the
registers line up with the disassembly exactly - `Rsp = 0x216fbaec10` is inside
the faulting frame, `Rbp = 0x216fbaeca9` is a local pointer in that same frame,
and `[rsp+0x50]` holds `0x10000004b`, the value the function stored into it.

`tools/dumpmem.py` (new) lists the ranges a dump captured
(`list`) and hex-dumps one of them (`read <addr> <len>`). For this dump that is
202 ranges / 209 980 bytes: the thread stacks plus the page holding the faulting
code - **no Lua heap**, so the arguments of the faulting call cannot be read
back from the dump.

### 22.3 The fault

`exe + 0xb1d044` is in the engine's Lua/script-binding path: the function reads
the same `0x142a14978` "luna VM manager" global that `lua_pcall` uses.

```
mov  %rdi,0x6f(%rbp)      ; the argument is saved into a stack local
lea  0x6f(%rbp),%rdx
lea -0x69(%rbp),%rcx
call 0x14055e900          ; resolve helper, writes its result through rdx
mov  0x6f(%rbp),%rax      ; reload the local
mov  (%rax),%ecx          ; <-- fault: the helper left it 0
shr  $0x1d,%ecx           ; QD tagged-handle check (bit 29)
test $0x1,%cl
```

A resolve step returned null and the caller dereferenced it without a null check.
The neighbouring dumps are the same family:

| dump | fault | reading |
|---|---|---|
| 22:53:39 / 22:54:14 | read `0x400000003d` at `exe + 0x46ed18` | dereferences a *raw tagged* handle (`rdi = 0x4000000015`) instead of untagging it first; reached via a `cmp %rbp,%rbp; je` no-op branch |
| 00:01:14 | read `0x0` at `exe + 0x4775c3` | `mov (%rcx,%rdx,8),%rcx; mov (%rcx),%eax` - a null element in a pointer table; thread 7200, *not* the Lua thread, with no DBHook and no Lua frames |
| 00:36:49 | read `0x0` at `exe + 0xb1d044` | this section |

So the engine has several latent null/tagged-handle derefs, at least one of which
(`0x4775c3`) is reachable with DBHook nowhere on the stack.

### 22.4 The call chain

The live stack, read outward from RSP (module-tagged pointers in address order),
is one coherent chain:

```
fault                     exe + 0xb1d044
  (this frame's locals)
[rsp+0x098]  DBHook.dll + 0x938e    return past `call *g_cpp_call_trampoline`
                                    inside DetourCppCall
[rsp+0x0f8]  exe + 0x6b6cce ...     script-VM frames; 0x6b6cce is the instruction
                                    after the VM's `call *0x20(%rax)` at
                                    0x6b6ccb, i.e. the call into the hooked
                                    CppCall entry
[rsp+0x4b8]  exe + 0x6b4630/0x6b46f0  lua_pcall internals
[rsp+0x538]  exe + 0x54a42a          return past `call 0x1406b4640` (lua_pcall) at
                                     0x54a425, in the CppCall handler body
  ...        engine frames (0x444a8b, 0x478fd4, 0x599b83, ...)
```

Read as a sequence:

1. an outer `CppCall` runs a Lua function of its own (`call lua_pcall` at
   `0x54a425` - the handler invokes script code as part of dispatch);
2. that script calls `CppCall` again, into the hooked entry (`anchor 0x549E90`);
3. our `DetourCppCall` runs (return slot `0x938e` is the trampoline call), the
   engine body continues, and
4. dispatch tail-jumps (`jmp *%rcx` sites exist at `0x54a555`, `0x54a794`,
   `0x54a94b` in that function) to code at `0xb1d044`, which faults.

The decisive detail is that there is **no return address below `rsp+0x98`**: the
faulting function was tail-dispatched out of the handler, so its return address
is still our detour's `0x938e`. And the innermost DBHook frame is the detour's
own trampoline call - not our `Tick`/publish path, which is what the 00:07 stack
of S21 showed.

### 22.5 Why this is not (visibly) ours

* Our detour does not write to the engine or the Lua state. `ProbeCppCall` and
  `ProbeVarName` only `SafeReadPtr`/`ReadTag`/`ReadStringValue` from `L`; the
  writes are to DBHook's own tables and the log.
* The ABI is preserved: the detour saves/restores the registers it uses, keeps
  `rsp % 16 == 0` before each call, and forwards the trampoline's `eax` return.
* The owner gate refused nothing in this session.
* No mod callback was executing, and all four mods are read-only and
  `local`-scoped (checked: no mod assigns a non-local global).
* The census (1-in-16) did catch `cppcall[59]: <nil> "GetCI"` 116 ms before the
  fault - the game passing a **nil receiver** to a method the engine then
  resolves. Slot 0 carrying the nil tag means the game really did call
  `CppCall(nil, "GetCI", ...)`. That is a plausible trigger for a
  resolve-then-deref crash, but it is a *sample*: the census does not prove it
  was the faulting call.

### 22.6 What would settle it

The crash cannot be attributed from the dump alone, because the arguments of the
faulting call live in the Lua heap, which this dump does not capture. Two tests,
in order of cost:

1. Re-run the same chapter with the mods disabled (`DBH_NO_MODS=1` env var, or
   `mods\disabled`). If it dies the same way, no mod is involved. Re-running with
   `DBHook.dll` not loaded at all (rename it, and `DXGI_Helper.dll` back to its
   original) separates "engine" from "engine + DBHook".
2. Make the next crash self-describing: record the last `CppCall`
   (service handle, method string, argument count, frame number) on every call
   and log it from the guard's vectored handler when a fault arrives whose RIP is
   *not* inside DBHook. That names the faulting call instead of leaving it to
   stack archaeology. Cheap: it is a few stores per call plus one log line.

### 22.7 Follow-ups

* Implement the crash breadcrumb of 22.6(2) - **done, see 22.8** - then re-run and
  read the log.
* Re-run the same chapter (see 22.6(1)) with the breadcrumb in place: the `crash:`
  line names the call, whether it is the game's or a mod's.
* Record `exe + 0xb1d044`, `0x54a42a`, `0x46ed18` and `0x4775c3` in the version
  DB so the next dump localises immediately.
* The Phase 5 guard extension (S21.12) remains valid and orthogonal: a fault
  inside a *mod-issued* `CppCall` should be recovered and returned to Lua as an
  error rather than killing the process. It would not have caught this fault,
  which the game's own script drove.

### 22.8 The crash breadcrumb (DBH 0.6.2)

`GuardNoteCall` (`guard.h`) records the service handle, method name, argument
count and frame of the call the detour is about to make - plain stores bracketed
by an odd/even sequence, so the reader either sees a consistent record or none.
`NoteCrashCall` (`hooks.cpp`) does the small stack read that fills it, from
`CppCallArgCount`'s argument count and the two stack slots, *immediately before*
the trampoline call: at that moment the record is the call that is running.

The guard's handler now calls `ReportForeignFault` for an access violation whose
RIP is outside DBHook (previously a bare `CONTINUE_SEARCH`), and logs:

```
crash: fault 0xc0000005 read at 0x0, rip=exe+0xb1d044 (0x7ff7f8b1d044)
  thread=18760; last cppcall svc=0x802688b0 "SceneStart" nargs=1 frame=2254
  (this rip seen 1, foreign faults 1)
```

Behaviour and limits:

* Only access violations are reported. C++ exceptions and debug prints are
  ordinary first-chance traffic and would flood the log.
* Stack growth also raises an access violation, just below the stack pointer;
  those are filtered out (`addr < rsp <= addr + 0x2000`) because they are not
  crashes.
* A RIP is logged on first sight and then at every power of two, the log is
  touched only while no other thread is reporting, and the fault is still left to
  propagate - the game's own handler and dump are unchanged.
* The detour's trampoline return address moves with the build: it was
  `DBHook.dll + 0x938e` in the 0.6.1 binary of the 00:36 session, and it is
  `+0x998f` in 0.6.2 now that `NoteCrashCall` sits before that call. Read the live
  stack, not this document.

Deployed as `DBHook.dll`
`8A550961B23FC9D310FCE111651E65A0C7D39B822BA7556302C664D7E3DAE3D6`
(`DBH.version = '0.6.2'`; the Lua surface is unchanged from 0.6.1, the version
string moved only so a session's log identifies its binary).

What the next session should show: `guard: crash breadcrumb armed - a fault
outside DBHook logs the last cppcall.` immediately before `hooks: N hook(s)
installed.`; then, if a fault arrives, the `crash:` line. For a fault the engine's
own script drove, that line names the game's call - which is the answer 22.6(2)
was after.

---

## 23. A clean 11-minute run, and the harvest bug behind the missing ground truth (2026-10-17 01:03)

### 23.1 Observation

Session `01:03:12` - `01:14:03` (pid 4276): 11 minutes, frames `0 -> 37822` at a
steady ~59 fps, **`faults=0` and no minidump written at all** - including the
chapter load that killed the 00:36 session of S22. So that crash is not
deterministic, which is itself the most useful thing this run says about it.

The 0.6.2 breadcrumb armed (`guard: crash breadcrumb armed - a fault outside
DBHook logs the last cppcall.`) and never had a reason to fire: a
diagnostics-only build that changes nothing when nothing goes wrong.

The owner gate of S21 behaved exactly as designed:

```
01:03:31  owner handout svc=0x83460760 name="SceneStart" owner=0xe28a06f8
01:03:31  VAR: SceneStart = true   [0x83460760 GetVariableBool]
01:03:46  VAR: SceneStart = false
01:04:27  cppvar: owner for "SceneStart" is 2100 frames old (ttl 1800); read refused
01:04:27  VAR: SceneStart = unresolved (unknown variable (no live observed owner))
01:13:47  owner handout svc=0x83460760 name="TSDone" owner=0xe28a06f8
01:13:47  VAR: TSDone = true
01:14:03  variable-owner table published: 9 binding(s) of 11 recorded, version 12,
          ttl 1800 frames, overflow 0, refused 1 old / 0 dead
```

One stale owner was refused - the exact S21 case, now a log line instead of a
crash - and every other read agreed with the engine's own. The mods ran to the
end: `heartbeat: frame=37800 ticks=37800`, `GS: live.Difficulty = 2`,
`live.Storyboard = userdata: 000000008530C4D0`, `Actors = 1`, `Characters = 1`.

Two counters are worth remembering because they stayed flat in *both* sessions:
`script=0` in every `frame-watch` line (the script-event hook sees no gameplay
traffic at all - S19), and `frameEvents` = the frame number (one frame event per
frame, as expected).

### 23.2 The ground truth we were still missing: the harvest never ran

The previous session's one-shot line was the whole story:

```
cppret: first call seen with nargs=3 but no result slot above it
        (ret=1, top-base=16); nothing to harvest
```

`top - base = 16` bytes is **one** Lua slot, while the call had gone in with
three arguments. The harvest looked for the result at `base + nargs * 16` - "the
arguments stay on the stack, the results go above them" - but this engine's
handler *collapses* the stack, so nothing was there, and because the diagnostic
is a one-shot it gave up permanently on its first attempt. That single line
explains why S20/S21 have no `cppret[...]` evidence in any session.

The assumption was wrong about Lua as well. In 5.1 a C function's results are
taken from the *top* of the stack - `luaD_poscall(L, L->top - n)` - so they are
the top `ret` slots, whatever the function did to the arguments. The comment
above the harvest already said this ("the first result sits at `top - ret`"); the
code below it did something else.

### 23.3 The fix (DBH 0.6.3)

* Results are the top `ret` slots, so the first result is at `top - ret * 16`.
  For the observed `ret=1, top-base=16` that is the single slot above `base`, and
  the harvest reads it instead of bailing.
* The arguments are captured *before* the call (`CaptureCppArgs`, on the same
  1-in-4 window as `ProbeVarName`), because the handler may overwrite or drop
  those slots: the name now comes from the snapshot, the value from the result.
* A bounded diagnostic (`cppstack[1..8]`) logs the real shape of the first eight
  variable-shaped calls - method, `nargs`, `ret`, the slots inside `top`, and the
  slots at/above them - so the rule can be checked against the engine instead of
  trusted. If `ret` turns out not to be a result count at all, it will show as the
  "value" reading back the variable name.

Deployed as `DBHook.dll`
`D24263043339D8CC146A4D23CD46BECBBC442E29DCE961EF74E93595A405D400`
(`DBH.version = '0.6.3'`).

**Status (2026-10-17): deployed and exercised live.** The 13:16 session (pid
5152, 36,000 frames, `faults=0`, no minidump) ran 0.6.3 and the corrected harvest
produced real output - the block below is what it *did* emit (S25 records the
observed lines). The read path is now validated against the engine's own return
values.

### 23.4 What the harvest showed (0.6.3, confirmed live - see S25)

```
cppret: harvesting (nargs=4 ret=1 slots=1 first-result=0)
cppstack[1]: "GetVariableBool" nargs=4 ret=1 slots=1
cppstack[1]:   in-top   : [0]=bool true
cppstack[1]:   at/above : [0]=lud 0x83460760 [1]="GetVariableBool" [2]="SceneStart" [3]=lud 0x...
cppret[1]: svc=0x83460760 "GetVariableBool" = SceneStart -> true
```

The `cppstack` block is the one that matters: it either confirms the rule (result
in `in-top`, arguments still legible above it) or shows where the result really
lives. With the harvest working, `DBH` gains a way to check any read of ours
against what the engine itself saw for the same name in the same frame - the
prerequisite for `DBH.Settings` over the verified getters.

**Confirmed live on the 2026-10-17 13:16 session - see S25 for the observed
output.** The rule held: the result is the single `top` slot (`slots=1`) and the
arguments are still above it.

---

## 24. Reconciliation against the on-disk game logs (2026-10-17)

The docs had drifted ahead of the artifacts in a few places. This section records
an audit of the **actual game install**
(`…\Steam\steamapps\common\Detroit Become Human\`) against what the text claims,
and lists the corrections applied. Nothing here changes the code; it corrects the
record.

### 24.1 Artifacts read

| File | Session | Note |
|---|---|---|
| `DBHook.prev.log` | 2026-10-17 00:07 | the S21 stale-owner crash |
| `DBHook.0036.log` | 00:36 | the S22 chapter-load crash |
| `DBHook.0103.log` | 01:03 | the clean 11-minute run (S23) |
| `DBHook.log` | 00:36, 01:03 **and** 13:16 | the live append log (it is not truncated on load), so it holds every session's lines |
| `DBHook.crash.log` | 2026-10-16 20:08–20:09 | the S18 fabricated-handle incident (3 launches) |
| `DBHProxy.log` | all sessions | proxy installed, `IsWindowsSupportHDR` forwarded from `DXGI_Helper_orig.dll` |
| `mods\` | — | `hello.lua`, `gamestate.lua`, `vars.lua`, `deepapi.lua`; `.dbh_state` = `ok` |
| `plugins\` | — | `DBHPluginSample.dll` |

Everything the earlier sections claim about *infrastructure* is corroborated:
the version-keyed bootstrap resolves every anchor, the detours install
(`hooks: 5 hook(s) installed`), the plugin loads, the `DBH` namespace is injected,
mods load, the boot-crash quarantine writes `ok`, and every session ends at a
steady ~59 fps with `faults=0`.

### 24.2 What the logs change

1. **The census is not saturated (S13.6 correction).** During the 01:03
   chapter the census grew monotonically and was still climbing at the log's last
   line:

   ```
   01:10:13  cppcall census: 278 sigs (0 overflow), 69 methods, 51 var names
   01:13:43  cppcall census: 428 sigs (0 overflow), 76 methods, 58 var names
   ```

   So S13.6's "278 / 77 complete" is one session's snapshot, not a finished
   surface. The plan's Phase 4 "77 methods, complete" was corrected accordingly.

2. **The engine-return harvest had never run (as of this 13:03 audit).** Across
   every session on disk *then*, `cppret` appeared exactly twice and both were the
   bail-out:

   ```
   cppret: first call seen with nargs=3 but no result slot above it (ret=1, top-base=16); nothing to harvest
   ```

   `cppstack` appeared **zero** times. S20.4's `cppret[12]: … = TSDone -> true` was
   an *intended* line, not an observed one. So at the time of the audit there was
   **no ground truth** for DBH's own reads. **Superseded by S25:** the 13:16
   session (after this audit) ran 0.6.3 and produced both `cppstack` and `cppret`;
   the bail-out above is the pre-0.6.3 behaviour that S23.3 fixed.

3. **The DBH-owned read layer is thin and unstable.** The owner table flaps across
   a single chapter and most sweeps resolve nothing:

   ```
   01:03:25  published: 5 binding(s) of 5
   01:03:56  published: 1 binding(s) of 5
   01:04:37  published: 0 binding(s) of 6   (refused 1 old)
   01:14:03  published: 9 binding(s) of 11  (refused 1 old)
   ```

   The `VAR:` sweeps are overwhelmingly `unresolved (unknown variable (no live
   observed owner))`; the real successes are `TSDone` and `SceneStart`. The
   working game-state reads come from the engine's **own** API
   (`gamestate.lua` on `QDR.GameManager`: `difficulty=2`, class counts), not from
   `DBH.GetVariable`. S16 now says this explicitly.

4. **Status headings overclaimed.** "Phase 4 closed" (S16) and the plan's
   "Phases 0-4 done" were reduced to "exit criterion met / Phase 4 infra verified
   live, mapping in progress".

5. **Path drift.** `mods/classmap.lua` and `mods/introspect2.lua` moved to
   `mods/archive/`; the prose references were updated.

6. **Cosmetic:** the `DBHook.crash.log` of 20:09 still labels the `0x6B4750`
   anchor `luaL_loadbuffer`; it is `lua_load` (corrected in S14.2). Older logs keep
   their original labels; only the current build's labels should be trusted.

### 24.3 Corrected status

| Area | Status |
|---|---|
| Injection (proxy + launcher) | **Done, verified live** |
| Version DB + anchor resolution | **Done** (97 anchors: 14 fields + 83 recon; every signature unique - S3.5) |
| Hook framework + event bus + plugin ABI | **Done, verified live** |
| Lua bridge infrastructure (namespace, OnFrame, mods, quarantine) | **Done, verified live** |
| `CppCall` surface mapping | **In progress** — 428 sigs / 76 methods after one chapter, still growing |
| DBH-owned variable read/write (`DBH.GetVariable` et al.) | **Partial** — few bindings, age out; read path now validated by the engine (S25) |
| Engine-return harvest (ground truth) | **Verified live** (0.6.3, 2026-10-17 13:16 - S25) |
| Phase 5 hardening + distribution | **Not started** |

**Implication:** the novel and hard part (getting Lua running inside the shipped
game and driving it per-frame) is done and reproducible. The remaining Phase 4
work is data-gathering — mapping the surface and learning correct arity/owner
usage — which is why extracting the game's own Luna scripts from `BigFile` (plan
S7 item 2) is the highest-leverage next step: it states the answers the census is
reconstructing.

---

## 25. The 0.6.3 harvest, verified live (2026-10-17 13:16)

### 25.1 The session

The build that carries the S23.3 fix (`DBH.version = '0.6.3'`) was exercised for
the first time in a session from `13:16:58` to `13:27:18` (pid 5152, engine base
`0x7ff6ce0d0000`):

| Metric | Observed |
|---|---|
| frames | 36,000 (~59 fps, `+580–595/10s`) |
| duration | ~10.5 minutes |
| `cpp` (`CppCall` invocations) | 1,047,915 |
| `scriptEvents` | 0 (the `SendEvent` hook is still dead - S19) |
| guard faults | **0** |
| minidump written | **none** (the newest `.dmp` on disk is still `00:36:49`) |
| mods | 4 files, 0 quarantined; `GS: live.Difficulty = 2`, storyboard/actors/characters read |

The 0.6.2 breadcrumb armed as usual (`guard: crash breadcrumb armed …`) and had no
reason to fire - so this run also produced **no** repeat of the S22 chapter-load
crash (consistent with S23.1: it is intermittent). The census grew monotonically
and was still climbing at the last line (`cppcall census: 367 sigs, 78 methods,
54 var names`), reconfirming S13.6/S24.2: the surface is a running measurement,
not a saturated one.

### 25.2 The harvest produced output (the S23.4 prediction, confirmed)

The one-shot no longer bails - it harvests:

```
cppret: harvesting (nargs=3 ret=1 slots=1 first-result=0)
```

The `cppstack` block (the first eight variable-shaped calls) confirms the rule the
S23.3 fix encodes - the result is the single `top` slot (`slots=1`) and the
arguments are still legible *above* it:

```
cppstack[1]: "HasGlobalVariable" nargs=3 ret=1 slots=1
cppstack[1]:   in-top   : [0]=false
cppstack[1]:   at/above : [0]=false [1]="HasGlobalVariable" [2]="iKeyBinding_Cross_Choice"
```

`cppret[1..13]` then logged real engine return values:

```
cppret[7]:  svc=0x83b95ca0 "GetVariableInt"  = iControllerType -> 2
cppret[8]:  svc=0x83b95ca0 "GetVariableInt"  = iDifficultySet -> 2
cppret[9]:  svc=0x83460760 "GetVariableBool" = TSDone         -> true
cppret[10]: svc=0x83460760 "GetVariableBool" = TSDone         -> false
cppret[12]: svc=0x83460760 "GetVariableBool" = TSDone         -> true
cppret[13]: svc=0x83460760 "GetVariableBool" = SceneActivated -> true
```

### 25.3 The acceptance test passed

The S20.4 test - compare a `cppret` line with a `DBH.GetVariable` line for the
same name in the same frame - is met. At `13:17:31.830` both lines carry the same
millisecond and the same value:

```
[lua] VAR: TSDone = false  [0x83460760 GetVariableBool]
cppret[10]: svc=0x83460760 "GetVariableBool" = TSDone -> false
```

`SceneActivated` agrees the same way at `13:27:12.250` (`VAR: SceneActivated =
true` / `cppret[13]: … -> true`), and the owner handouts
(`lua_bridge: owner handout svc=0x83460760 name="TSDone" owner=0xe28406f8`) are on
the record for both.

The owner gate behaved exactly as S21.7 designed:

```
13:17:16  owner handout svc=0x83460760 name="TSDone" owner=0xe28406f8
13:17:16  VAR: TSDone = true   [0x83460760 GetVariableBool]
13:18:37  cppvar: owner for "TSDone" is 2100 frames old (ttl 1800); read refused
13:18:37  VAR: TSDone = unresolved (unknown variable (no live observed owner))
13:27:01  owner handout svc=0x83460760 name="LockFrameRate" owner=0xe28406f8
13:27:01  VAR: LockFrameRate = true
13:27:12  owner handout ... name="SceneActivated" owner=0xe28406f8
13:27:12  VAR: SceneActivated = true
```

Publishes flapped as before (`0-5 binding(s) of 4-9 recorded, refused 2 old / 0
dead`), and a stale owner became a log line rather than the S21 crash - which is
the point of 0.6.1+.

**Caveat.** The harvest does not tag whether a captured call is the engine's *own*
or a mod/DBH-issued `CppCall`; the agreement above is the engine returning the
value to our read, so it validates that DBH's read path surfaces the engine's
return value (the owner was accepted and the result slot was read correctly), not
an independently-sourced second measurement. Tagging the originator would be a
small follow-up if independent ground truth is wanted.

### 25.4 One new finding: `GetGlobalVariableInt` returns nothing

`cppstack[7]`/`[8]` captured `GAME_ENGINE_SERVICE.GetGlobalVariableInt` with
**`nargs=3 ret=0 slots=0`** - the call returns **no** result:

```
cppstack[7]: "GetGlobalVariableInt" nargs=3 ret=0 slots=0
cppstack[7]:   in-top   : (none)
cppstack[7]:   at/above : [0]=lud 0x859006a0 [1]="GetGlobalVariableInt" [2]="iKeyBinding_Cross"
```

That is the real cause of S19.4's `GES.GetGlobalVariableInt(<name>) -> nil` - it is
not a timing artefact, the method produces no value on this path. By contrast
`GS_GLOBAL_VARIABLES.GetVariableInt` (`0x83b95ca0`, the 2-arg `(str)` form) *does*
return values (`iControllerType -> 2`, `iDifficultySet -> 2` above). So the
owner-less reader to build `DBH` on is `GS_GLOBAL_VARIABLES.GetVariableInt`, not
`GAME_ENGINE_SERVICE.GetGlobalVariableInt`.

### 25.5 Status

The engine-return harvest is **verified live** and the DBH-owned read path is
**validated against the engine**. What remains unvalidated is *independence*
(S25.3) and the breadth of the read layer (the owner table is still thin and ages
out). With the harvest closed, the highest-leverage next move remains extracting
the game's own Luna scripts from `BigFile` (plan S7 item 2), since the shipped
scripts state the method names, arities, owners and variable names authoritatively.

## 26. Phase 5 hardening: mod isolation, hot reload, and mod-issued CppCall faults (DBH 0.7.0)

This section closes the Phase 5 hardening items. It is a *code* change, now
exercised in a live session (S26.6): the isolation, reload and fault-recovery
behaviour below is verified on a running game, single-player and offline.

### 26.1 Per-mod environments (`setfenv`)

Mods used to run in the real globals table. A mod that wrote a global could
clobber another mod or the engine's own script state. Each mod chunk is now run
in its own environment (`lua_bridge.cpp`, `kModEnvSrc`):

```lua
local env = setmetatable({}, { __index = _G })
setfenv(f, env)
```

Reads fall through to `_G` (so `DBH`, `math`, `tostring`, `CppCall` still
resolve), writes land in the mod's own table. The four shipped mods are
all-local and are unaffected.

The same environment carries the `CppCall` wrapper that makes S26.3 work:

```lua
env.CppCall = function(...)
  cppclear()
  local r = { real_call(...) }
  if cppfaulted() then cppclear(); error('DBH: CppCall faulted inside the engine', 2) end
  return unpack(r)
end
```

`real_call` is `_G.CppCall`; `cppclear`/`cppfaulted` are C functions
(`DBH._cpp_clear` / `DBH._cpp_faulted`).

### 26.2 Per-mod callback tables and hot reload

`DBH.OnFrame` now files callbacks under the *name of the mod that is loading*:
`DBH._mods[name] = { ... }`. `DBH._loading` is set to that name while the chunk
runs (`DBH._loading = 'name'`, generated source - the version DB has no
`lua_pushstring`). This is what lets a reload drop exactly one mod's callbacks.

`LuaBridgeOnFrame` polls `mods\*.lua` every `kModPollIntervalFrames` (~2 s at
60 fps, `ScanMods(L, false)`), keyed on each file's mtime and size:

- **added** → load;
- **changed** → `DBH._mods[name] = nil`, then load the new version;
- **removed** → `DBH._mods[name] = nil`;
- **unchanged** → left alone.

The crash-quarantine stamp (`mods\.dbh_state`) still applies. It is written
before each mod runs and cleared after, so a mod that hard-crashes the session
is still quarantined on the next launch.

### 26.3 The guard now recovers mod-issued CppCall faults

`pcall` cannot catch an access violation, so before this change a mod whose
CppCall reached a bad engine object took the process with it. Now:

1. `Tick`'s dispatch brackets every callback with `DBH._enter_mod()` /
   `DBH._leave_mod()`; a mod's top-level chunk is bracketed in C++ in
   `RunOneMod`. That maintains `g_mod_depth`.
2. `LuaBridgeInModCode()` reports `g_mod_depth > 0`.
3. `DetourCppCall` runs the engine call through
   `GuardRunRecoveringForeign(&RunCppCall, &body, LuaBridgeInModCode())`.
4. The guard's VEH handler, for a fault whose RIP is *outside* DBHook, now first
   looks for an armed frame that opted in (`recover_foreign`). If one exists and
   the fault is an access violation that is not stack growth, it rewinds
   RSP/RIP to that frame and returns `EXCEPTION_CONTINUE_EXECUTION`. Otherwise
   the old behaviour stands: `ReportForeignFault` + propagate.
5. On recovery `DetourCppCall` calls `LuaBridgeRecoveredCppCall(L)`: it arms
   `g_cpp_fault`, clears the Lua stack and pushes a single `nil` result (returning
   the count actually pushed - 1, or 0 if the push failed).
6. The mod environment's `CppCall` wrapper sees the flag and raises a real Lua
   error, which the enclosing `pcall` catches.

The engine's own script traffic is *not* recovered: `g_mod_depth == 0` there, so
a fault in the engine's own Lua still propagates exactly as before. The
`g_mod_cpp_faults` counter (logged at most 16 times) makes a mod-issued fault
visible without needing the dump.

### 26.4 D1: explicit one-time lock init

`EnsureLock()` in both `event_bus.cpp` and `log.cpp` is now
`std::call_once`-backed:

```cpp
std::once_flag g_lock_once;
void EnsureLock() {
  std::call_once(g_lock_once, [] { InitializeCriticalSection(&g_lock); g_lock_ready = true; });
}
```

The old lazy `bool` was not itself thread-safe, and the guard's exception
handler can log from an arbitrary thread. This makes the "initialized before any
writer" invariant explicit rather than incidental. (`code-audit.md` D1.)

### 26.5 The cppstack diagnostic de-duplicated

`LogStackShape` (`hooks.cpp`) had two problems: it printed the same slots twice
(the `in-top` line was a prefix of `at/above`, because both rendered from
`base`), and it logged a shape on every sampled call, so the eight allowed
`cppstack[]` lines were mostly repeats of the same common method. It now renders
each slot once on a single line, tagged `^` for an argument and `*` for a
result, and keeps a small (32-entry) set of shape keys so an identical shape is
not logged twice.

### 26.6 Status

Smoke-tested live with `mods/faulttest.lua` (single-player, offline). As of 0.7.2
all of it passes:

- **Hot reload: PASSED** (on 0.7.0). Touching `mods\hello.lua` mid-session
  produced `lua_bridge: mod 'hello.lua' reloaded.` + `mod 'hello.lua' loaded
  (565 bytes)` and re-ran the top-level chunk.
- **Fault recovery: PASSED** (on 0.7.2). Three of the five candidates faulted
  inside the engine and each surfaced as a catchable Lua error rather than taking
  the process down:

  ```
  faulttest[2/5]: GetVariableInt("TSDone", object-slot = GAME_ENGINE_SERVICE)
      -> ok=false err=faulttest.lua:36: DBH: CppCall faulted inside the engine
  faulttest[3/5]: HasVariable("LockFrameRate", object-slot = GC_VARIABLE_CONTAINER itself)
      -> ok=false err=faulttest.lua:41: DBH: CppCall faulted inside the engine
  faulttest[4/5]: GetVariableInt("TSDone", object-slot = GC_SCRIPT_CONTEXT)
      -> ok=false err=faulttest.lua:46: DBH: CppCall faulted inside the engine
  faulttest[5/5]: GetVariableComInstance(...) -> ok=true err=nil
  ```

  Candidates 2-4 faulted at `exe+0x5a4888` and `exe+0x46ed18` (the latter is one
  of the S22 variants, S22). Each recovery wrote exactly one
  `guard: foreign fault ... recovered to Lua` line, `frame-watch` reported
  `faults=3`, and the session carried on - frames advancing, mods ticking - so the
  logging is bounded and the game survives the fault.
- **Isolation:** the mods ran in their per-mod environments with no cross-talk.

Two bugs were found on the way, neither of them in the test: S26.7 is the
re-fault loop that hung 0.7.0, S26.8 the lost non-volatile register that crashed
0.7.1.

### 26.7 The recovery landing pad was mis-placed: a re-fault loop (DBH 0.7.1)

The first live run of the S26.6 fault test did not crash, but it did not
recover either: `mods/faulttest.lua` candidate 2 triggered the foreign fault
(`ERROR guard: foreign fault 0xc0000005 at rip=0x...4888 recovered to Lua`), and
then the same thread logged `guard: fault 0xc0000005 at rip=0x7ff9818643a3
recovered (rsp 0x...d70)` **13,406,929 times**, with the same RIP and RSP every
iteration, until the log reached 1.37 GB and the game hung (frame counter frozen).

`rip = DBHook.dll+0x43a3` is `dbh::GuardRunRecoveringForeign`'s `t_frame = &f`
store, and the loop was the guard recovering *itself* and resuming at the same
place forever.

**Root cause: an unusable recovery landing pad.** Recovery resumed at
`f->recovery`, which is the address of the `recovered:` label taken with
`&&recovered`. GCC 16.1.0 at `-O2/-O3/-Os` places the address of such a label in
the frame-*arming* sequence, before the `body(ctx)` call, and never emits the
`recovered:` block's own code:

```asm
; 0.7.0, RVA +0x4399 (the value stored in f.recovery)
347804399: lea    0x30(%rsp),%r8
34780439e: mov    %rdx,0x28(%rsp)
3478043a3: mov    %r8,0xa0(%rdx)   ; t_frame = &f   <- faults here, forever
3478043aa: call   *%rax            ; would re-run body()
```

The handler rewound `RSP` to `f.rsp` and `RIP` to `+0x4399`, so execution
re-armed the frame using `%rdx` as it stood in the *faulting* engine frame -
which is not the TLS block - and faulted on the very next store. A fall-through
restructure (putting `recovered:` on the normal exit path) was mis-placed the
same way, so `&&label` is simply unusable for this. `-O1` emitted it correctly;
`-O2`, `-O3` and `-Os` did not.

Two changes in `guard.cpp` / its `CMakeLists.txt`:

1. **No code label.** The handler now unwinds through the guarded frame's own
   frame pointer and returns straight to the guarded function's caller with the
   "faulted" result: `ContextRecord->Rax = 0` (so `GuardRun*` returns `false`),
   `Rip = [rbp+8]` (that caller's return address), `Rsp = rbp+16` (the stack it
   expects on return), and `t_frame = f->prev`. `guard.cpp` is built with
   `-fno-omit-frame-pointer`; `GuardRun` verifies `[rbp+8] ==
   __builtin_return_address(0)` before arming and disarms recovery (one warning
   line) if the layout ever stops holding, so a dropped flag degrades to the old
   propagate-a-fault behaviour rather than corrupting the stack.
2. **A recovery cap.** A single guarded call may be recovered at most
   `kMaxFrameRecoveries` (8) times, and only the first `kMaxRecoveryLogs` (3) of
   those are logged. Past the cap the fault propagates - dump plus one line -
   instead of spinning and flooding the log. Any future landing-pad bug now
   fails loudly in seconds instead of hanging the process on a 1.37 GB log.

Restoring `rbp` alone turned out not to be enough to hand the caller back a
usable context; the next live run recovered the fault and then died. That is
S26.8.

### 26.8 The unwind dropped the skipped frames' non-volatile registers (DBH 0.7.2)

With S26.7 in, 0.7.1 stopped hanging - and crashed instead, ~1.4 s after mods
loaded (the game's own reporter wrote `97ed7bcc-...dmp`):

```
EXCEPTION : code=0xc0000005  AV write at 0x8  (rax = 0)
fault in  : DBHook.dll + 0x10d93  ->  LuaBridgeRecoveredCppCall (inlined LuaPushNil)
Rip=+0x10d93  Rbx=0x859008f0  Rbp=0x84da0038  R14=0x802e0020  R13=exe+0x1def610
```

`LuaBridgeRecoveredCppCall` is `LuaSetTop(L, 0); LuaPushNil(L)`. It read
`L->base` (at `L+0x18`) as 0, so `L->top` became 0 and the nil-store at `top+8`
faulted - the `L` it was handed was not a Lua state.

`DetourCppCall` keeps `L` in **rbx** (`mov %rcx,%rbx`, and it stores the same
register into `CppCallBody.L`) and passes it to the recovery handler. The dump
pins the real state down twice over: `Rbp = 0x84da0038` is exactly
`L + lua::kBaseOffset`, so `L = 0x84da0020` - the state the DBH namespace was
injected into - while `Rbx`, `R13` and `R14` held engine pointers. Only `rbp` was
being restored.

That is a hole in the S26.7 reasoning, which claimed the other non-volatile
registers "already hold the caller's value" at the fault. They do not: the x64
ABI only promises a callee restores the non-volatile registers **when it
returns**, and every frame between the fault and the unwind target never
returned. `RunCppCall` shows it directly - `mov %rcx,%rbx`, it keeps `ctx` in rbx
- so even skipping that single DBHook frame loses it. `-ffixed-*` on `guard.cpp`
cannot help either: the clobbering happens *below* the guard.

The fix, mirroring what a normal prologue would have done:

- `TlsFrame` gains `nv[7]`: `rbx, rsi, rdi, r12, r13, r14, r15`.
- `CaptureCallerRegisters()` snapshots them with inline asm **before** `body(ctx)`
  runs. That is sound precisely because `guard.cpp` is built with
  `-ffixed-rbx/rsi/rdi/r12/r13/r14/r15`: the guarded function never writes those
  registers and, needing none of them, saves none either - so at capture time they
  still hold the *caller's* values.
- `UnwindToGuardCaller()` writes them back into `ContextRecord` (`Rbx 0x90`,
  `Rsi 0xA8`, `Rdi 0xB0`, `R12 0xD8`, `R13 0xE0`, `R14 0xE8`, `R15 0xF0`)
  alongside `Rax`/`Rbp`/`Rsp`/`Rip`.
- `-mgeneral-regs-only` keeps the guarded function off `xmm6-15`, which the unwind
  does not restore (`DetourCppCall` uses none of them either).

Verified by disassembly: the guarded body is still `push %rbp`-only, writes no
non-volatile GPR, uses no XMM, and captures the seven registers immediately
before `call *%r9`; the handler restores all seven plus `Rax`/`Rbp`/`Rsp`/`Rip`
before unlinking `t_frame`.

**Belt and braces.** Independently, `LuaGetTop`, `LuaSetTop`, `LuaPushNil`,
`LuaPushBool` and `LuaPushLightUserdata` now treat a zero `base`/`top` as
unusable. `SafeReadPtr` succeeding only means the field was *readable*, not that
the pointer it returned is one - which is exactly how a bogus `L` became
`*(top + 8) = 0` with `top == 0`. A bad handle now degrades to a no-op instead of
killing the process.

### 26.9 The recovery still handed back engine xmm6-15 (DBH 0.7.3)

S26.8 closed by claiming `-mgeneral-regs-only` "keeps the guarded function off
`xmm6-15`, which the unwind does not restore". The first half is true only of
`guard.cpp` itself. The guarded body runs in `hooks.cpp`, a different translation
unit that is *not* built with that flag, so the engine call `DetourCppCall` makes
is free to use `xmm6-15`. They are callee-saved on Windows x64 for exactly the
reason `rbx`/`rsi`/... are, so a frame the unwind skips - none of which returned -
leaves the caller looking at the engine's xmm values: the same hole S26.8 fixed
for the GPRs, left open for the SSE half.

The fix is the same shape:

- `TlsFrame` gains `alignas(16) XmmPair xmm[10]` (16-byte lane pairs, one per
  register), so the capture asm's output operands match the 16-byte `movups`
  stores rather than naming only the even lane of each register.
- `CaptureCallerRegisters()` snapshots `xmm6-15` with ten `movups` right after the
  seven GPR `movq`s, and `UnwindToGuardCaller()` copies all ten into
  `ContextRecord` with one `memcpy` to `&c->Xmm6` (the `CONTEXT` stores `Xmm6..15`
  contiguously as `M128A`, 16 bytes each).
- `movups` (unaligned) so no assembler-time alignment of the destination is
  assumed, and `guard.cpp` still carries `-mgeneral-regs-only` so its own code
  leaves xmm6-15 alone between entry and capture - the values read are the
  caller's. The flag no longer carries the load S26.8 implied for the *body*.

Verified by disassembly: the capture issues the seven `movq`s then ten `movups`,
and the handler's `memcpy` writes `Xmm6` through `Xmm15` before unlinking
`t_frame`.

**Also in 0.7.3.** The rest of the audit, none of which changes the Lua surface:

- `DBH.GlobalVariable` resolves its service handle from the engine's own class
  registry (`QDScript.GS_GLOBAL_VARIABLES`) at call time instead of the hardcoded
  absolute `0x83b95ca0`, which would silently return `nil` for every global if the
  image ever relocated.
- Owner bindings are handed to the bridge as a `HookVarOwnerView` copied under the
  owner lock (the strings were previously borrowed pointers into live table
  storage that `RecordVarOwner` may rewrite), the count/version/refusal accessors
  take that lock, and the S21 liveness predicate (`FreshReadable` /
  `OwnerLooksLiveRaw`) moved into `process_util` so `hooks.cpp` and the offline
  `probe_check` test share one accept/reject boundary.
- `LuaBridgeReady` reports the namespace as *injected* (`g_namespace_ok`) rather
  than merely attempted, `LuaBridgeRecoveredCppCall` returns the number of `nil`
  results it actually pushed, and a tripwire warns once if `CppCall` ever appears
  on a second thread (the guard breadcrumb seqlock and main-action slot assume a
  single writer).
- Offline hardening with no live effect: `PeExportRva` bounds-checks every header
  read and caps the file at 1 GiB, `EnsureRealHelperLoaded` tests its gate inside
  the lock, and `ScanModule` sizes its buffer to the chunk instead of the ~58 MB
  `.text` region.

The Phase-4 recon named anchors (~83 rows, ~10 KB of signature rodata) moved out
of `DBHook.dll` into `tools/recon_named_anchors.cpp`, linked only into
`verify_anchors`; nothing in DBHook read them.


