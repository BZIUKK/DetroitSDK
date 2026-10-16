# Detroit: Become Human — SDK / Script Hook — Project Plan

Status: v0.9 (Phases 0-4 done - hook framework + Lua bridge verified live; DBH 0.6.1 fixes a self-inflicted crash caused by a stale cached owner; DBH 0.6.2 adds the crash breadcrumb that names the faulting call; DBH 0.6.3 fixes the return-value harvest (results are the top `ret` slots); Phase 5 next)
Date: 2026-10-16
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
3. **DBMod** — asset/mod loader + BigFile toolkit (follow-on phase, see §5).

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
      and decode the `CppCall(<receiver>, "Method", …)` surface — full inventory
      in `docs/phase3-hooks.md` §13.6 (77 methods, complete).
- [x] Expose a `DBH` namespace to Lua: `DBH.Log`, `DBH.OnFrame`, `DBH.version`.
      Injected from the `CppCall` detour via a Lua chunk (`lua_load` + `lua_pcall`);
      verified live — see `docs/phase3-hooks.md` §14.6.
- [x] Load and run `mods/*.lua` with `pcall` isolation; multiple mods get their own
      frame callback (`DBH.OnFrame` is a list since 0.5.0 - §16.2).
      _(hot-reload and formal locking still pending.)_
- [x] **Exit:** sample Lua mod reads a game value and reacts to a game event.
      _(met 2026-10-16: `GS: state` reads difficulty/storyboard/containers per
      frame - §16.)_

### Phase 5 — Hardening, tooling, distribution
- Mod isolation, structured logging, crash tolerance, version/DRM checks.
- Optional mod manager GUI; GitHub release pipeline; docs + example mods.
- **Exit:** public, reproducible release; a third party can write a Lua mod from docs alone.

### Follow-on (after hook ships)
- Grow **DBHSDK** breadth (more recovered classes/singletons).
- **DBMod**: loose-file override by hooking the engine's file resolution (keyed on asset
  ID/hash) + `.idx`/`.dep` reader-writer + catalog builder. Complements the existing
  index-rewrite approach and avoids repacking 60 GB.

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

_(Phases 0-4 complete and verified live. The Lua bridge is proven end to end, the
frame event is decoupled from `CppCall`, and mods read real game state; the API
surface is documented in §15/§16 and `docs/lua-api-surface.md`. The named-variable
read path runs on owners the engine itself passed (§20). The 00:07 crash was that
path reusing a *stale* owner after the scene changed; §21 documents the dump
evidence, the freshness + liveness gate that fixes it, and the fact that the
`cppret` acceptance harness produced no output. 0.6.1 has since run live: the gate
published 3/3 bindings and refused 0, and the session ended in an *unrelated*
engine-side fault - §22 documents that dump, the call chain, and why it is not
ours.)_

1. **Verify the owner gate live (0.6.1 ran; 0.6.3 is deployed).** Expect
   `lua_bridge: owner handout ...` lines, `VAR:` values that agree with the
   engine's own reads, `unresolved (nil)` (not a crash) for names whose owner
   aged out, `cppstack[1..8]` plus `cppret[...]` lines (the 0.6.3 harvest), and
   the one-shot `cppret: harvesting ...` line. If every name is refused, the
   liveness criterion is too strict - the `refused X old / Y dead` counters in
   the publish line say which. The 0.6.1 run published 3/3 bindings and refused
   0; the clean 01:03 run (§23) published 9/11 with one stale owner refused
   (a log line, not a crash). _(Never guess a value for a `lud` slot - S18.2 -
   and never reuse a stale one - S21.)_
2. **Make mods unable to kill the process.** A mod calling the global `CppCall`
   with a wrong handle faults the engine outside our guard (S21.11). Extend the
   guard to recover faults that occur during a mod-issued `CppCall` and return a
   Lua error instead. This is the general fix and belongs with the rest of
   Phase 5 hardening.
3. **Phase 5 - hardening.** Give each mod its own environment via `setfenv` (a mod
   currently runs in the game's globals and can stomp `DBH._mods` or another
   mod's names), add hot-reload for `mods/*.lua`, and keep the loader
   single-threaded. Boot-crash quarantine and the `mods\disabled` kill switches are
   already in (S18.3).
4. **The 00:36:49 chapter-load crash (S22) - engine-side, not the gate.** The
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
5. **Mod-facing API.** Wrap the verified pieces as `DBH.GameManager`,
   `DBH.Class(name)`, `DBH.Settings` (the 19 ownerless `GS_3D_ENGINE` getters
   already read real values), and a live-state helper.
6. **Recon.** Map the 40 engine C functions (and key `QDScript` class methods) to
   RVAs in the version DB so the Lua surface and the binary are cross-referenced;
   strengthen the three non-unique signatures (registrar, accessor, `SendEvent`).
   `QDT` (634 type descriptors with `New`/`NewPlaced`/`_MT`) is the documented entry
   point for the object model. `GetCI` is the hottest gameplay call (S20.1) and is
   still unexplained.
7. Keep the version DB keyed on exe SHA-256 (`ECF52321…19C1CF`); the build
   relocates (ASLR) - always `module_base + RVA`.
