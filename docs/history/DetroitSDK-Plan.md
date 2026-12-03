# Detroit: Become Human — SDK / Script Hook — Project Plan

> **Historical document.** This is the original plan; it is not current. See
> [`../status.md`](../status.md) for the current build and open work.

**Current status and phase state live in `docs/status.md`.** This document holds
the things that do not change session to session: the locked decisions, the
target fingerprint, the architecture, the risks, and the scope boundaries.

Date: 2026-10-17
Target: Detroit: Become Human, **Steam** (single build, app 1222140), x64,
offline single-player only.

Doc map: `docs/status.md` (current state), `docs/hooks.md` (hook framework),
`docs/history/phase0-baseline.md` (tooling/version-key baseline), `docs/script-model.md`
(scripting/frame model), `docs/history/phase2-injection.md` (injection + bootstrap),
`docs/lua-api-surface.md` (observed Lua surface), `docs/bigfile-scripts.md`
(shipped-script extraction), `docs/qdlua-tool.md` (script toolchain plan),
`docs/history/code-audit.md` (repository audit), and
`docs/history/phase3-journal.md` (the chronological engineering journal).

---

## 1. Locked decisions

| Decision | Choice |
|---|---|
| First usable milestone | **Runtime Script Hook** (SDK core grown minimally as its backbone) |
| Scripting runtime exposed to mods | **Reuse the game's embedded Lua 5.1** |
| Platform scope | **Steam build only** (app 1222140); version-key everything to this exe |
| Distribution / ethics | Single-player, offline, free/open tooling; no anti-cheat bypass, no multiplayer |
| License | **MIT** |
| Script modding | **QDLuaTool** author toolchain; add a script before replacing one (substitution at the engine load path, not archive rewrite) |

---

## 2. Target fingerprint (observed)

**Engine:** Quantic Dream in-house **ICE** engine.
Evidence: crash dump `game\ea23ec4f-205b-452e-9b5f-c2fdbd206a2a.dmp` embeds
`D:\BuildAgent\work\3c4d2effe4c6ad00\Release\8.0.4.Fix\ICE\output\x64\Retail\DetroitBecomeHumanSteamRetail.pdb`.

**Executable:** `game\DetroitBecomeHuman.exe`
- x64 PE (`machine=0x8664`), 57,986,328 bytes, 10 sections, Rich header present.
- **Not packed.** No Denuvo / VMProtect / Themida / SteamStub / EAC / BattlEye.
- Steam DRM only (`steam_api64.dll` present, `steam_api64.pdb` path in dump).
- **Control Flow Guard is nominal** (`.gfids` present, but `GuardCFFunctionTable = 0`)
  — indirect-call hooks are low-risk here. The engine still calls
  `SetProcessValidCallTargets` as policy.
- `.tls` section present -> TLS callbacks run early; a proxy DLL loads *after*
  some init.
- Version marker: `runtime.ini` -> `ApplicationVersion=01.00`, `TitleID=INTER_3`.
- **Version key (SHA-256):**
  `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`.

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
`.idx` 10.4 MB, `.dep` 26 MB, `.dat` 2 GB, `.d01`-`.d29` ~= 2 GB each (~60 GB total).
**Filenames are NOT stored in plaintext** — ID/hash-addressed index.

**Prior art (verified):**
- `Ekey/QD.BIG.Tool` — C# BigFile unpacker (Detroit supported, no debug names).
- `BLiNXthetimesweeperGOD/Detroit-Become-Human-Randomizer` — Python; **rewrites `BigFile_PC.idx`
  in place** to swap assets (no repack). Uses a 112,033-line `AssetList.txt`
  (`Asset Type, IDX offset`; types `ANIMDATA`, `GMK_ANIM`, `HumanModel`, `AndroidModel`,
  `Voice`, `VIDEO`, `MENU_RES`). Model names from `deadray.com/detroit/`.
- `fmil95/santamonica` — decompilation of *Fahrenheit* (older QD engine), reference only.
- WARNING: `data-dungeon/qdengine` is **leaked** proprietary source -> **do not use** (clean-room policy).

**Key inference:** filenames are hashed, and gameplay logic likely splits across
data-driven storyboard/sequence/script-controllers (engine C++) plus Lua glue.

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
1. **DBHook** — injection + event API + Lua bridge (this project's spine); runs
   runtime Lua mods (`mods/*.lua`) through its LuaHost.
2. **DBHSDK** — growing native C++ interface layer that DBHook depends on.
3. **QDLuaTool** — the author-side toolchain: extract the game's Luna scripts,
   decompile them to named `.lua`, recompile, and inject. Plan:
   `docs/qdlua-tool.md`.

---

## 4. Phases

| Phase | Goal |
|---|---|
| 0 — Tooling & baseline | Record the version key; get REA/Ghidra and a buildable scaffold. |
| 1 — Script-model fingerprint | Name and locate the Lua state and the frame tick (static + dynamic). |
| 2 — Injection & bootstrap | Load DBHook reliably (proxy + launcher), version-keyed and cleanly unloadable. |
| 3 — Core hook framework | Version-keyed detours, event bus, crash guard, native plugin ABI. |
| 4 — Lua bridge | Reuse the game's Lua 5.1: expose `DBH.*`, run `mods/*.lua`, map the `CppCall` surface. |
| 5 — Hardening & distribution | Mod isolation, structured logging, crash tolerance, release pipeline. |

Phase-by-phase state, evidence, and open work: **`docs/status.md`**.

### Scope boundaries

- **Script access via `BigFile` is in scope** — extract the game's Luna scripts
  (the authoritative statement of the `CppCall` surface), decompile them to named
  source, and determine whether a script can be **added or overridden** at runtime
  by hooking the engine's load path. Delivery tool: **QDLuaTool**, sequenced
  **add-first** (register a new script before substituting a shipped chunk). The
  decompiler is **our own** (MIT-clean, correct for the engine's 4-byte
  `lua_Number`), not a GPL tool. See `docs/bigfile-scripts.md` and
  `docs/qdlua-tool.md`.
- **A full asset pipeline is out of scope.** Loose-file asset override / a full
  `.idx`/`.dep` reader-writer / catalog building is a large effort prior art
  already covers (QD.BIG.Tool unpacking, the `.idx`-rewrite randomizer). Revisit
  only if a concrete mod needs it.
- **Growing DBHSDK breadth** (more recovered classes/singletons) is follow-on.

---

## 5. Risks & mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| No engine RTTI | Slow class recovery | Lean on `COM_*` reflection + manual Ghidra work; annotate & snapshot |
| Gameplay logic is data-driven (storyboard), not script code | Wrong hook points | Dynamic verification before committing to hooks |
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
- **MIT-licensed** repository. Keep third-party notices (`third_party/minhook` is
  BSD-2); do not bundle GPL/copyleft tooling.
- **No game assets or script bodies in the repository.** Extracted/decompiled
  output stays under gitignored paths (`game/`, `out/`). Identifiers needed for
  interoperability (GUIDs, variable names, object hashes, labels) are facts, not
  expressive content: ship them as constants in our own code rather than
  reverse-engineering them at runtime.
