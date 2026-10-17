# Detroit: Become Human — SDK / Script Hook — Project Plan

Status: v0.10. **Phases 0-3 are complete and verified live.** Phase 4 (Lua bridge)
**infrastructure** is verified live: the `DBH` namespace, the per-frame callback,
the `mods/*.lua` loader and the boot-crash quarantine all run inside the shipped
game. The Phase 4 **goal** — a *mapped and validated* call/API surface — is **in
progress, not complete**: the `CppCall` census was still growing at the end of a
whole chapter (428 signatures / 76 methods on 2026-10-17) and is not saturated,
and DBH's own variable read/write layer is thin (it resolves only a handful of
names and ages them out). The engine-return harvest (DBH 0.6.3) **has now been
exercised live** (2026-10-17 13:16 session): the corrected harvest emits
`cppstack`/`cppret` and DBH's reads agree with the engine's own return values -
see §7 item 1 and `docs/phase3-hooks.md` §25. `docs/phase3-hooks.md` §24 holds
the earlier reconciliation of these docs against the on-disk game logs, and
`docs/lua-api-surface.md` holds the surface itself.
Date: 2026-10-17
Target: Detroit: Become Human, **Steam** (single build), x64, offline single-player only

See `docs/phase0-baseline.md` (tooling/version-key baseline),
`docs/script-model.md` (scripting/frame model), `docs/phase2-injection.md`
(injection + bootstrap), `docs/phase3-hooks.md` (hook framework) and
`docs/code-audit.md` (full-repository audit) for live findings.

---

## 1. Locked decisions

| Decision | Choice |
|---|---|
| First usable milestone | **Runtime Script Hook** (SDK core grown minimally as its backbone) |
| Scripting runtime exposed to mods | **Reuse the game's embedded Lua 5.1** |
| Platform scope | **Steam build only** (app 1222140); version-key everything to this exe |
| Distribution / ethics | Single-player, offline, free/open tooling; no anti-cheat bypass, no multiplayer |

---

## 2. Target fingerprint (observed)

**Engine:** Quantic Dream in-house **ICE** engine.
Evidence: crash dump `game\ea23ec4f-205b-452e-9b5f-c2fdbd206a2a.dmp` embeds
`D:\BuildAgent\work\3c4d2effe4c6ad00\Release\8.0.4.Fix\ICE\output\x64\Retail\DetroitBecomeHumanSteamRetail.pdb`.

**Executable:** `game\DetroitBecomeHuman.exe`
- x64 PE (`machine=0x8664`), 57,986,328 bytes, 10 sections, Rich header present.
- **Not packed.** No Denuvo / VMProtect / Themida / SteamStub / EAC / BattlEye.
- Steam DRM only (`steam_api64.dll` present, `steam_api64.pdb` path in dump).
- **Control Flow Guard is ON** (`.gfids` section) — indirect-call hooks must be CFG-aware.
- `.tls` section present → TLS callbacks run early; a proxy DLL loads *after* some init.
- Version marker: `runtime.ini` → `ApplicationVersion=01.00`, `TitleID=INTER_3`.

**Subsystems present (from exe string census):**

| Subsystem | Evidence |
|---|---|
| Lua 5.1 | `Lua 5.1`, `lua_debug>`, `LUA_dummynode`, `@luna.lua`, `Immediate.lua`, `runScript`, `scriptFile`, `scriptName` |
| Scaleform GFx (AS2/AS3) | `scaleform.gfx.*`, `flash.display.*`, `ActionScript`, SWF loaders |
| Havok (physics/anim/behavior, reflection) | `hke::VisualScript*`, `hknp*`, `hcl*`, `hctAttributeDescription`, `hkReflect`, `VersionBundle` |
| ICE component/reflection model | `COM_INSTANCE`, `COM_ATTRIBUTE_CONTAINER/VECTOR/DLIST`, `COM_RESOURCE`, `COM_SERVICE` |
| Script/event layer | `QDScript`, `GenericScriptOwner`, `GCP_SCRIPT_EVENT`, `ScriptEventOverrides`, `ScriptToRestore`, `GS_SAVE_SERVICE::SetScriptVersion` |
| Frame pipeline (~190 stages) | `FP_GAMEMANAGER`, `FP_WORLD`, `FP_SEQUENCE`, `FP_STORYBOARD`, `FP_GAMEPLAY`, `FP_POSTSCRIPT`, `FP_SCRIPT*`, `FP_LUA_LISTENER`, `FP_LUALOG`, `FP_EVENTMANAGER`, `FP_INPUT`, … |

**RTTI reality:** 787 distinct MSVC RTTI names exist, but **only for third-party libs**
(Havok `hk*`, PlayFab, jsoncpp, spirv_cross, `std`). **ICE engine classes have no RTTI** —
expect manual reversing plus use of the engine's own `COM_*` reflection metadata.

**Container:** `BigFile_PC.*`, magic `QUANTICDREAMTABINDEX`.
`.idx` 10.4 MB, `.dep` 26 MB, `.dat` 2 GB, `.d01`–`.d29` ≈ 2 GB each (~60 GB total).
**Filenames are NOT stored in plaintext** — ID/hash-addressed index.

**Prior art (verified):**
- `Ekey/QD.BIG.Tool` — C# BigFile unpacker (Detroit supported, no debug names).
- `BLiNXthetimesweeperGOD/Detroit-Become-Human-Randomizer` — Python; **rewrites `BigFile_PC.idx`
  in place** to swap assets (no repack). Uses a 112,033-line `AssetList.txt`
  (`Asset Type, IDX offset`; types `ANIMDATA`, `GMK_ANIM`, `HumanModel`, `AndroidModel`,
  `Voice`, `VIDEO`, `MENU_RES`). Model names from `deadray.com/detroit/`.
- `fmil95/santamonica` — decompilation of *Fahrenheit* (older QD engine), reference only.
- ⚠️ `data-dungeon/qdengine` is **leaked** proprietary source → **do not use** (clean-room policy).

**Key inference:** filenames are hashed, and gameplay logic likely splits across
data-driven storyboard/sequence/script-controllers (engine C++) plus Lua glue. Phase 1 must
confirm *what* actually drives gameplay before designing hook points.

---

## 3. Architecture

```
DetroitBecomeHuman.exe
  └─[inject]─ DBHook.dll  (proxy/loader)
        ├─ Core:     AOB signature scanner · version DB · hook engine (MinHook) · exception guard
        ├─ Events:   frame tick · script events · input · save · choice/menu · UI(Scaleform)
        ├─ SDK:      recovered singletons/classes (grown incrementally)
        └─ LuaHost:  binds to the game's lua_State (Lua 5.1), exposes `DBH.*` API, runs mods/*.lua
              └─ mods:  Lua scripts  (+ optional native DLL plugins)
```

Three eventual products, but **built hook-first**:
1. **DBHook** — injection + event API + Lua bridge (this project's spine).
2. **DBHSDK** — growing native C++ interface layer that DBHook depends on.
3. **DBMod (script access)** — a `BigFile` reader scoped to extracting (and
   possibly overriding) the game's Lua scripts. A full asset pipeline is explicitly
   out of scope; see §4 Follow-on.

---

## 4. Phases

### Phase 0 — Tooling & baseline
- [x] `GHIDRA_INSTALL_DIR=C:\ghidra_12.1.4_PUBLIC` set; REA CLI **and** MCP both
      report Ghidra available (12.1.4, all checks green). Also raised
      `REA_GHIDRA_STARTUP_TIMEOUT_MS` to 60 min (default 330 s is too short for
      a 59 MB exe).
- [x] `open_binary` on `DetroitBecomeHuman.exe`: **SHA-256 recorded**
      (`ECF52321…19C1CF`); Ghidra import+analysis **complete** into
      `analysis/DBH_ECF52321.snapshot` (93,979 procedures, 40,166 strings).
- [x] Dynamic path confirmed: REA **Frida**, `local` device, 80 processes.
- [x] Scaffold repo: `docs/`, `src/DBHook/`, `src/DBHSDK/`, `tools/`, `mods/`,
      `analysis/`; CMake + Ninja. **Deviation:** no VS 2022/MSVC/vcpkg on the
      machine — building with **MinGW-w64 UCRT** (user-approved);
      `build/bin/DBHook.dll` builds green.
- **Exit:** Ghidra available ✅; exe opened + hash ✅ (snapshot finishing); empty
  solution builds ✅. See `docs/phase0-baseline.md`.

### Phase 1 — Script-model fingerprint (static + dynamic)
- [x] Static (byte/string + Lua-bytecode scan): full `FP_*` pipeline (145),
      `GS_*` services, `COM_*` reflection inventory, and the embedded **Luna**
      Lua runtime (`@luna.lua`, 13.5 KB) recovered.
- [x] Static (Ghidra): located the native Lua host (**Luna VM**,
      `FUN_140545380` owns the `lua_State*` array at `[DAT_142a14978+0x58]`),
      `GS_VM_SERVICE` (`DAT_142a14110`), the `CppCall` handler (`0x140549e90`),
      the `GAME_ENGINE_SERVICE` registrar (`FUN_140490a10`), the
      `GCP_SCRIPT_EVENT` carrier (`DAT_142a14358`) and the FP stage-name builder
      (`FUN_1401310c0` / `DAT_142b45a00`). See `docs/script-model.md` §3.4.
- [x] Ghidra + Frida: located the **frame dispatcher** `FUN_1405c40a0`
      (144 task slots; `scheduler = *(*(base+0x2A171E8)+8)`), driven once per
      pump iteration by `FUN_1401352b0`. Confirmed dynamically via a Frida
      write-watch on the scheduler's current-task dword.
- [x] Dynamic (Frida): used to pin the dispatcher (spawn→attach on the Steam
      build; write-watch on `[[base+0x2A171E8]+8]` → `0x1405c41af`).
- [x] Deliverable: `docs/script-model.md` — string/bytecode model complete and
      function-level model recorded (§3.4), incl. the confirmed dispatcher.
- **Exit:** name+locate the Lua state ✅ (`DAT_142a14978+0x58`); frame tick ✅
      (`FUN_1405c40a0`). **Phase 1 complete.**

### Phase 2 — Injection & bootstrap
- [x] Evaluated and chose injection methods (trade-offs in `docs/phase2-injection.md`):
      **both** a proxy DLL (`DXGI_Helper.dll`) for seamless Steam launches and a
      launcher (`DBHLauncher.exe`) for development.
- [x] Getting a DLL to load reliably: verified via **both** paths on the live
      Steam build (proxy auto-loads at startup; launcher injects on demand).
      Bootstrap is version-keyed (exe SHA-256 → RVA table), so nothing is
      hardcoded to an absolute address; unknown builds are a safe no-op.
- [x] Logging: `DBHook.log` (versioned banner, host hash, resolved anchors,
      frame-watch progress); proxy writes `DBHProxy.log`.
- [x] Unload cleanly: `DLL_PROCESS_DETACH` and `DBHLauncher --shutdown` both
      stop the worker thread and close the log; the proxy restore is verified
      byte-for-byte.
- [x] Frame-touch proof: read-only watch on the dispatcher scheduler
      (`*(*(base+0x2A171E8)+8)`) samples the frame counter + current FP task,
      and matches an independent Frida read of the same object.
- **Exit:** `DBHook.dll` loads on game start, writes a versioned log line, exits
      clean ✅. See `docs/phase2-injection.md`.

### Phase 3 — Core hook framework
- [x] AOB **signature scanner** (`dbhsdk/aob.*`) + version DB (`exe sha256 → {rva, aob}`
      anchors): nothing is hardcoded by absolute address. Resolution verifies the
      RVA against the signature and only falls back to a scan when it finds a
      *unique* match.
- [x] Hook engine (`src/DBHook/src/hook_engine.*`): vendored **MinHook** (BSD-2)
      with safe install/uninstall, an SEH/VEH **crash guard** (`guard.*`),
      CFG-aware trampolines, and a tracked hook list. Assembly thunks
      (`thunks.S`) implement the mid-function and arity-agnostic detours.
- [x] Event bus (`event_bus.*`) with the first hook points — frame tick
      (`FUN_1405c40a0` → begin/end), per-task tap (`0x5C41AF`, 144/frame), Luna
      script events (`FUN_140549c30`) and `GCP_SCRIPT_EVENT` ready
      (`FUN_14045e8a0`). All are version-keyed (`module_base + RVA`).
- [x] Native plugin ABI (`include/dbh/plugin_api.h`) + host (`plugin_host.*`)
      loading `plugins\*.dll`; a **sample plugin** (`src/DBHPluginSample/`)
      subscribes to a frame event and a script event.
- [x] Offline validation: `tools/verify_anchors` resolves all 10 anchors by RVA
      against the real image.
- [x] **Live validation** (Steam build, attach via the launcher): 4 hooks
      installed; the dispatcher and per-task hooks fired (~144 tasks/pass) with
      **0 guard faults**; the sample plugin received frame events; clean
      `--shutdown` and process close.
- [x] **Frame-time overhead fixed**: a hot-path `VirtualQuery` per read
      (144/frame) had dropped gameplay to ~1.2 fps. A live per-hook bisect
      (`DBHook_SetHookMask`) isolated it to the dispatcher read path; a
      per-thread validated-region cache plus a cached frame counter restored a
      steady ~59 fps with **all** hooks enabled (12-minute acceptance run). See
      `docs/phase3-hooks.md` §11.
- **Exit:** sample native plugin subscribes to a frame event and a script
      event ✅. See `docs/phase3-hooks.md`.

### Phase 4 — Lua bridge (reuse game's Lua 5.1)
- [x] **Diagnostic pass (minimal).** A full first chapter produced
      `scriptEvents=0`, so the Luna `SendEvent` global is a dead observation
      point. Added a read-only `CppCall` invocation counter (hook #4) and a live
      `lua_State*` capture (`ReadLuaStates`), to find where script traffic
      actually flows and to prove the VM is reachable. See
      `docs/phase3-hooks.md` §13.
- [x] Hook the game's Lua VM: capture the `lua_State*` (via the Luna VM manager)
      and decode the `CppCall(<receiver>, "Method", …)` surface — inventory in
      `docs/phase3-hooks.md` §13.6 (77 methods *in that session*; the census was
      still growing to 428 sigs / 76 methods at the end of a later chapter run, so
      it is a running measurement, not a saturated surface — §24).
- [x] Expose a `DBH` namespace to Lua: `DBH.Log`, `DBH.OnFrame`, `DBH.version`.
      Injected from the `CppCall` detour via a Lua chunk (`lua_load` + `lua_pcall`);
      verified live — see `docs/phase3-hooks.md` §14.6.
- [x] Load and run `mods/*.lua` with `pcall` isolation; multiple mods get their own
      frame callback (`DBH.OnFrame` is a list since 0.5.0 - §16.2).
      _(Per-mod `setfenv` environments and hot-reload landed in 0.7.0 - §26;
      the `EnsureLock` formal-locking item landed as `std::call_once`.)_
- [x] **Exit:** sample Lua mod reads a game value and reacts to a game event.
      _(met 2026-10-16: `GS: state` reads difficulty/storyboard/containers per
      frame - §16.)_
      The exit criterion is met **through the game's own API** (`QDR.GameManager`,
      `QDScript.<CLASS>[""]`), not through a DBH-mapped surface. The phase's
      remaining work — mapping the `CppCall` surface and learning its correct
      arity/owner usage, and validating DBH's own read path against the engine —
      is **in progress** (see the plan status line and §24).

### Phase 5 — Hardening, tooling, distribution
- Mod isolation, structured logging, crash tolerance, version/DRM checks.
- Optional mod manager GUI; GitHub release pipeline; docs + example mods.
- **Exit:** public, reproducible release; a third party can write a Lua mod from docs alone.

**In progress (DBH 0.7.0, §26):** per-mod `setfenv` environments, hot-reload of
`mods/*.lua` (~2 s poll), and recovery of mod-issued `CppCall` faults (the guard
now recovers a foreign fault for a frame that opts in; the mod environment's
`CppCall` wrapper turns it into a Lua error). D1 (`std::call_once` lock init) is
closed; the `cppstack` diagnostic is de-duplicated. Still open: a live smoke test
of reload and fault recovery, a mod manager, and the release pipeline.

### Follow-on (after hook ships)
- Grow **DBHSDK** breadth (more recovered classes/singletons).
- **Script access via `BigFile` (scoped to scripts).** Extract the game's Luna
  scripts to see how the shipped code names and calls the engine surface (this is
  the authoritative answer to the mapping Phase 4 is doing by hand), and study
  whether scripts can be overridden - at runtime by hooking the engine's script
  load path, or by rewriting the `.idx` in place. This is **scripts only**.
  **Spike done (2026-10-17):** `tools/bigfile/` parses the index and extracts the
  whole Lua bundle (18,258 chunks across `SCRIPT_COLLECTION`, plus `SEQUENCE` and
  `DATA_CONTAINER`); the scripts confirm the `CppCall` surface and object model,
  and `script_api.py` now builds the name index and correlates the script
  `CppCall` sites against the live census. See `docs/bigfile-scripts.md` §7-§8.
  Remaining: the one live experiment that closes the override question (hook the
  script-load path and confirm the engine reads a script fresh from `BigFile`).
- **Asset pipeline: explicitly out of scope.** Loose-file asset override / full
  `.idx`/`.dep` reader-writer / catalog building is a large effort that prior art
  already covers (QD.BIG.Tool unpacking, the `.idx`-rewrite randomizer); not a goal
  of this project. Revisit only if a concrete mod needs it.

---

## 5. Risks & mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| No engine RTTI | Slow class recovery | Lean on `COM_*` reflection + manual Ghidra work; annotate & snapshot |
| Gameplay logic is data-driven (storyboard), not script code | Wrong hook points | Phase 1 dynamic verification before committing to hooks |
| Hashed asset names | Mod loader needs IDs | Runtime name recovery via hooking engine path resolution + community catalog |
| CFG enabled | Hook crashes | CFG-aware hooking; verify indirect targets; test early |
| `.tls` + early init | DLL loads too late | Choose/layer injection time; verify in Phase 2 |
| Version drift | Signatures break | Hash-keyed version DB from day one |
| Fragmented community tools | Duplicated effort | Consolidate on prior art; credit authors; keep OSS |

---

## 6. Legal / ethical guardrails

- Single-player, offline modding only. No multiplayer, no anti-cheat circumvention, no DRM bypass.
- Clean-room from **shipped artifacts** + public docs. Do **not** read leaked sources
  (e.g. `qdengine`).
- Keep tooling free/open; credit prior art (`QD.BIG.Tool`, the randomizer, deadray catalog).

---

## 7. Immediate next actions

_(Phases 0-3 complete and verified live. The Lua bridge *infrastructure* is proven
end to end: the `DBH` namespace is injected, the frame event is decoupled from
`CppCall`, and mods run and read real game state. But Phase 4 is **not closed**:
the `CppCall` surface is still being mapped (the census grew to 428 signatures /
76 methods across one chapter and was still climbing at the end), and DBH's own
variable read/write layer resolves only a handful of names before they age out.
The engine-return harvest (DBH 0.6.3) was exercised live on 2026-10-17 13:16: the
corrected harvest emits `cppstack`/`cppret`, and DBH's reads now agree with the
engine's own return values (§25), so the read path is validated - though the
harvest does not yet tag whether a captured call is the engine's own or ours. The
00:07 crash was the read path reusing a *stale* owner (§21); the freshness +
liveness gate fixed it and 0.6.1-0.6.3 ran clean. See `docs/phase3-hooks.md` §24
for the reconciliation against the on-disk game logs and §25 for the harvest run.)_

1. **Verify the 0.6.3 harvest live - done (2026-10-17 13:16 session).** A
   ~10.5-minute run (36,000 frames, ~59 fps, `faults=0`, no minidump) exercised
   DBH 0.6.3. The harvest no longer bails: it logged the one-shot
   `cppret: harvesting (nargs=3 ret=1 slots=1 first-result=0)`, the `cppstack[1..8]`
   shape block (confirming the result sits **in `top`**, with the arguments still
   legible above it), and `cppret[1..13]` engine return values. The acceptance
   test passed: `VAR: TSDone = false [0x83460760 GetVariableBool]` and
   `cppret[10]: ... "GetVariableBool" = TSDone -> false` landed in the same
   millisecond, and `SceneActivated -> true` likewise. The owner gate worked as
   designed (handouts for `TSDone`/`LockFrameRate`/`SceneActivated`; one stale
   owner refused after `ttl` and reported `unresolved`, a log line not a crash).
   Full detail is in `docs/phase3-hooks.md` §25.
   **Caveat:** the harvest does not tag whether a captured call is the engine's
   own or a mod/DBH-issued `CppCall`, so it validates the *plumbed return value*
   rather than providing an independent second source. _(Never guess a value for
   a `lud` slot - S18.2 - and never reuse a stale one - S21.)_
2. **Extract the game's own scripts from `BigFile` - the highest-leverage mapping
   move. Done (2026-10-17); see `docs/bigfile-scripts.md`.** The shipped Luna
   scripts state authoritatively what the `CppCall` census is reconstructing by
   brute force: real method names with their correct arity and argument roles, the
   variable names and the owners they hang off, and the event/override patterns.
   `tools/bigfile/` now parses the index (`QUANTICDREAMTABINDEX`, v18, 373,748
   entries) and extracts the whole script bundle - **18,258 Lua chunks** from
   `SCRIPT_COLLECTION` (plus Lua in `SEQUENCE` and `DATA_CONTAINER`) - and
   `tools/lua51_lundump.py` dumps each chunk's prototypes and constants. The two
   caveats below held and are handled: the index is id-addressed (no plaintext
   names, so a name index is the next tool), and the **nonstandard Lua 5.1 header**
   (`lua_Number` 4-byte) is already handled by the existing parser. Scope stayed
   **scripts only** - no asset pipeline.
   **Also done (2026-10-17):** `tools/bigfile/script_api.py` builds the **name
   index** (18,258 chunks / 8,593 names with their tag + template uuid) and
   decodes the static `CppCall` surface (**344,793 sites, 183 methods**),
   correlated against the live census: **54 of 74 §4 methods confirmed with their
   arities**, 129 script-only, 20 census-only (engine-`@luna.lua`-driven). The
   **override-feasibility question is decided** (no spare padding + an undecoded
   `QZIP`/`SBCHK` container check ⇒ hook the load path, not the archive). See
   `docs/bigfile-scripts.md` §7-§8.
3. **Make mods unable to kill the process.** A mod calling the global `CppCall`
   with a wrong handle faults the engine outside our guard (S21.11). Extend the
   guard to recover faults that occur during a mod-issued `CppCall` and return a
   Lua error instead.
   **Done (DBH 0.7.0, §26.3):** `GuardRunRecoveringForeign` + an opted-in guard
   frame on the CppCall detour; the mod environment's `CppCall` wrapper raises a
   real Lua error. A live smoke test is still outstanding.
4. **Phase 5 - hardening.** Give each mod its own environment via `setfenv` (a mod
   currently runs in the game's globals and can stomp `DBH._mods` or another
   mod's names), add hot-reload for `mods/*.lua`, and keep the loader
   single-threaded. Boot-crash quarantine and the `mods\disabled` kill switches are
   already in (S18.3).
   **Done (DBH 0.7.0, §26.1-§26.2):** per-mod `setfenv` environments and a ~2 s
   hot-reload poll (`ScanMods`); callbacks are grouped per mod name so a reload
   drops exactly one mod. `EnsureLock` is now `std::call_once` (D1).
5. **The 00:36:49 chapter-load crash (S22) - engine-side, not the gate.** The
   injection point, the detour and the guard's blind spot are settled in §22.3
   and the chain is read in §22.4: the game's own script drives it
   (`CppCall` -> `lua_pcall` -> script -> `CppCall` -> tail dispatch -> null
   deref at `exe + 0xb1d044`), with the owner gate refusing nothing and no mod
   callback running. Three steps:
   a. **Crash breadcrumb - implemented (S22.8, DBH 0.6.2).** The detour records
      the last `CppCall` (service handle, method, arg count, frame) on every
      call, and the guard's VEH logs it when an access violation arrives whose
      RIP is outside DBHook. That names the faulting call; the Lua heap is not in
      these dumps, so it cannot be recovered after the fact.
   b. **Re-run the same chapter mods-off** (`DBH_NO_MODS=1`, then with
      `DBHook.dll` not loaded at all) to separate "engine" from "engine + DBHook".
      Note the clean 01:03 run (S23.1): the same chapter loaded fine with the
      hook and the mods loaded, so the crash is *intermittent*, not deterministic -
      which makes the breadcrumb the only route to it without guessing.
   c. Record `exe + 0xb1d044`, `0x54a42a`, `0x46ed18`, `0x4775c3` in the version
      DB so the next dump localises immediately.
6. **Mod-facing API.** Wrap the verified pieces as `DBH.GameManager`,
   `DBH.Class(name)`, `DBH.Settings` (the 19 ownerless `GS_3D_ENGINE` getters
   already read real values), and a live-state helper. The §25 harvest settled one
   route: `GAME_ENGINE_SERVICE.GetGlobalVariableInt` returns **no** result
   (`ret=0`), so the owner-less reader is `GS_GLOBAL_VARIABLES.GetVariableInt`
   (`0x83b95ca0`, 2-arg form, returns a value).
7. **Recon - done (2026-10-17).** The 40 engine C functions (§1 of
   `docs/lua-api-surface.md`) and the 43 `GAME_ENGINE_SERVICE` methods are
   mapped to RVAs and carried as a table-driven `NamedAnchor[]` in the version
   DB; the three non-unique signatures (registrar, accessor, `SendEvent`) are
   hardened to exact image-unique prefixes. `tools/verify_anchors` proves 97/97
   anchors resolve and 93/93 signature-bearing anchors self-locate uniquely
   (failures 0). Full evidence and the name→RVA tables are in
   `docs/script-model.md` §3.5. `QDScript` class-method mapping and `GetCI`
   (the hottest gameplay call, S20.1) remain **unresolved** and were left out of
   this slice: `GetCI` is seen only on per-object `GO_*` receivers with no
   single statically-readable handler. `QDT` (634 type descriptors with
   `New`/`NewPlaced`/`_MT`) is still the documented entry point for the object
   model.
8. Keep the version DB keyed on exe SHA-256 (`ECF52321…19C1CF`); the build
   relocates (ASLR) - always `module_base + RVA`.
