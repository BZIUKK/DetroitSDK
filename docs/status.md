# Status — DetroitSDK

Single source of truth for **what is built right now** and **what is open**.
Everything here is derived from the code; if this file disagrees with the code,
the code wins — and `tools/check_docs.py` will flag it.

- **Current build: DBH `0.14.5`** (`src/DBHook/src/core/dbh_version.h`, macro
  `DBHOOK_VERSION_STRING`).
- **Target:** `game/DetroitBecomeHuman.exe`, Steam app 1222140, ICE `8.0.4.Fix`
  retail, x64, offline single-player.
- **Version key (SHA-256):**
  `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`.
- **Source structure:** DBHook `src/` reorganized into domain subfolders (`core/`, `guard/`, `audio/`, `lua/`, `event/`, `plugin/`, `runtime/`, `asm/`) — flat layout eliminated.
- **Toolchain:** MinGW-w64 UCRT (gcc/g++ 16.1.0) verified; the MSVC path is
  retained but unverified.
- **License:** MIT — see [`LICENSE`](../LICENSE).

---

## Phase status

| Phase | State | Where |
|---|---|---|
| 0 — Tooling & baseline | **Done** | `docs/history/phase0-baseline.md` |
| 1 — Script-model fingerprint | **Done** | `docs/script-model.md` |
| 2 — Injection & bootstrap | **Done** | `docs/phase2-injection.md` |
| 3 — Core hook framework | **Done** | `docs/hooks.md` |
| 4 — Lua bridge | **Infra done; goal in progress** | `docs/hooks.md`, journal S13-S25 |
| 5 — Hardening & distribution | **In progress** | `docs/history/phase3-journal.md` S26 |

- **Phase 3** is complete and verified live: version-keyed detours on the frame
  loop and the script-event primitive, a typed event bus, a crash guard, and a
  native plugin ABI. `verify_anchors` resolves 101/101 anchors, 97/97
  signature-bearing anchors `sig-unique`, 0 failures.
- **Phase 4**'s *infrastructure* runs in the shipped build (the `DBH` namespace,
  the per-frame callback, the `mods/*.lua` loader, boot-crash quarantine). Its
  *goal* — a mapped, validated call/API surface — is **not complete**: the
  `CppCall` census is not saturated and DBH's own read layer is thin.
- **Phase 5** hardening landed across 0.7.0-0.7.4 (below).

## Releases

See [`../CHANGELOG.md`](../CHANGELOG.md) for the version history.

## Open work

1. **Map the `CppCall` surface** and validate DBH's read path against the engine
   (Phase 4 goal). `GetCI` (the hottest call, 60,061 static sites) remains
   unresolved — no single statically-readable handler.
2. **Mod-facing API** — `DBH.GameManager`, `DBH.Class(name)` and `DBH.Settings`
   remain **planned**. The live-state helper is shipped as `DBH.Game` (0.11.0)
   with `DBH.Game.Vars` (0.12.0).
3. **Plugin-module fault guard** — **done in 0.14.3**: `GuardAddCodeRange` /
   `GuardCoversAddress` (`src/DBHook/src/guard/guard.cpp`) include every loaded
   plugin image, registered by `plugin_host.cpp` before `DBH_PluginInit`. Faults
   in plugin code are recovered when the plugin runs inside an armed `GuardRun`
   (event callbacks); a plugin's own threads and its init/shutdown remain outside
   that scope. The real VEH/unwind path is covered by `tests/test_guard.cpp`, and
   an opt-in `DBHPluginFaultTest.dll` recovered a deliberate callback fault live
   on the Steam build (2026-12-01).
4. **Script override question** — **answered and done** (M2 + M5): shipped
   `BigFile` scripts load **fresh through `lua_load`** at load time (a boot burst;
   `docs/qdlua-tool.md` S11), and that detour now substitutes a chunk with one
   built by our compiler. A live run replaced
   `{75dc9c228091bed9}Fake Progress Bar` (1,384 -> 1,273 bytes) and the engine
   registered the edited template (`docs/qdlua-tool.md` S14). The archive is
   never modified.
5. **Phase 5 remainder** — a mod manager and a live smoke test of the 0.7.4
   quarantine / reentrant shutdown request during bootstrap. The release
   pipeline exists (`.github/workflows/release.yml`) and the first release tag
   (`v0.14.3`) is cut locally; publishing it remains a push step.
6. **Script-level modding (`docs/qdlua-tool.md`)** — **QDLuaTool**, the author-side
   toolchain: extract -> decompile -> named `.lua` -> recompile -> inject, sequenced
   **add-first** (add a new script before replacing a shipped one). **M1 done**
   (`docs/qdlua-tool.md` S10): the PC video-options UI is the BigFile script
   `{996ef6cbd0b1d38d}GM fGestionOptions`, which drives engine getters/setters via
   `CppCall` (`SetFrameRateLimit`, `SetVSync`, `SetHDR`, ...); the values persist in
   `game/GraphicOptions.JSON`. **M2 done** — a live run confirmed the shipped
   scripts load fresh through `lua_load` (`docs/qdlua-tool.md` S11.1). **M4 done**
   (`docs/qdlua-tool.md` S12) — a DBHook-added script template registers through
   `QDR.Luna._create_template`, instantiates on a live game object, and its
   `OnRegistered`/`OnInit`/`OnUnregistered` handlers execute through Luna's own
   dispatch, with clean teardown. **M3 done** (`docs/qdlua-tool.md` S13):
   `tools/qdlua/lua51_decomp.py` turns a shipped chunk back into readable Lua, using
   the chunk's debug info for real local names and line annotations, validated
   against the exe's `@luna.lua`. **M5 done** (`docs/qdlua-tool.md` S14):
   `DBH_SCRIPT_SUBST` substitutes a chunk at the load path, proven live with a
   chunk built by the vendored Lua 5.1.5 compiler. **M6 (first real mod) - done and
   verified live**: `mods/archive/unlock_fps.lua` is a *plain* mod (no substitution) that
   raises the runtime frame-rate cap. A live session logged the game's own setting
   as `0` (30 fps) before the mod ran and `4` for the rest of the run (86 samples,
   **133-1286 fps** with VSync off), with the pause menu intact - it never calls
   `UnlockFrameRate()`, which shares machinery with the pause state
   (`docs/lua-api-surface.md` S5.2). The *scripted* menu version, and the next mod
   ("New Options": an FPS "OFF" row, more volume sliders, and menu theming if the
   colours turn out to be data rather than textures), is **blocked on new tooling**
   (item 7).
7. **UI-resource tooling (`UI_MENU_RESOURCE`)** — the options screen's control
   definitions (choice lists, widget keys) are **not** in Lua: they live in the
   binary BigFile resource `#373743` (fileID 217), format `COM_CONT` v6 with
   1-byte length-prefixed strings. The FPS control is the static binding
   `$GUI_MENU_OPTIONS_VIDEO_FPSLIMIT` + `30` + `60` + key `iFPS` (an int index);
   the script can only read/write existing keys, and the sole script-settable
   choice list anywhere is `strAllResolutions`. Adding an FPS choice or a new
   volume row therefore needs a `UI_MENU_RESOURCE` substitution hook (the
   analogue of `DBH_SCRIPT_SUBST`; no BigFile writer exists). The offline side is
   partly built: `tools/comui` has a read-only `COM_CONT` parser, a full ABC
   reader/writer, and `modui.py`, which patches fileID 217's
   `MENU_OPTIONS_PC.gfx`. `modui.py` expects a future `DBH_UI_SUBST` hook; that
   hook does not exist in `src/` yet. The runtime load path for
   `UI_MENU_RESOURCE` / `COM_CONT` is still unknown territory and has not been
   reverse-engineered.
   Target mod: **"New Options"** - separate from Unlock Frame Rate - showing an FPS
   "OFF"/Unlimited row, additional volume sliders, and (open question) menu
   theming / dark mode **if the menu colours are data values rather than textures**;
   that must be settled once the `COM_CONT` parser exposes the style data.
   Controller **glyphs** are a separate, simpler path and do **not** need this
   tooling: the UI already ships and selects the PS4 set from the
   `iControllerType` global (`docs/controller-glyphs.md`).
8. **Public release** — `LICENSE` (MIT), the third-party notices (MinHook is
   BSD-2) and the community files (`CONTRIBUTING.md`, `SECURITY.md`, issue
   templates) are in place, and no game-derived data is tracked. `v0.14.3` is
   tagged locally; remaining is pushing the tag so `release.yml` can publish the
   first release artifact.
9. **Native audio score filter** — **integrated in 0.8.0** as a version-keyed
   hook plus a separate native-hash list (`src/DBHook/src/audio/audio.cpp`,
   `audio_events.h`). The custom list is empty by default, so no chapter-1 hash
   ships as a global mute. A live chapter-1 run blocked 25 native posts end to
   end. Remaining: per-chapter discovery and testing (chapters 2+), and a full
   regression pass for SFX/dialogue/UI/pause/scan mode with a list enabled.
   No native audio-volume slider setter has been found; the planned "New Options"
   volume rows are UI-side work, not a recovered audio control.
   `docs/audio-hooks.md` records the original Frida proof and the discovery
   recipe.
10. **Mod hot-reload timing** — **done in 0.9.0**: the fixed 120-frame poll is
    now the wall-clock `mod_poll_ms` (default 1500 ms, `0` disables) checked with
    `GetTickCount64` in `LuaBridgeOnFrame` / `LuaBridgeTick`. Directory enumeration
    still runs on the game thread; moving it to a worker remains open.
11. **In-game scan-mode hitch** — **closed / not reproducible**: the delay stopped
    appearing and could not be reproduced once the background Frida session was
    removed. It is treated as an artifact of that live session, not a DBHook
    defect. Reopen only if it returns without an external debugger attached.
See `docs/history/DetroitSDK-Plan.md` for decisions, the target fingerprint, risks, and
the legal/ethical scope; `docs/history/phase3-journal.md` for the full history.

---

## Known limitations

The authoritative list is `docs/hooks.md` section 10. In brief: `SendEvent` never
fires in normal play; the guard recovers plugin-module faults only while the
plugin runs inside a guarded hook/event callback, and never catches native
userdata method calls (only `CppCall` traffic is covered); the per-thread
read cache assumes long-lived regions; `thunks.S` is GNU-as only (the MSVC build
skips the task, registrar and audio thunk hooks); the native audio filter is
inert until a mod enables it.

---

## Documentation map

| Read this | For |
|---|---|
| [`README.md`](../README.md) | what the project is, install, build, first mod |
| [`docs/README.md`](README.md) | the doc index (living vs reference vs history) |
| `docs/status.md` (this file) | current build, phase state, open work |
| `docs/modding.md` | writing and debugging mods (points at the shipped mods) |
| `docs/contributing-builds.md` | adding a game build to the version DB |
| `docs/hooks.md` | hook framework: hook set, detours, guard, plugin ABI, mod loader |
| `docs/audio-hooks.md` | audio paths: script filter, native post hook, event hashing |
| `docs/dbh-namespace.md` | the `DBH` Lua API reference |
| `docs/controller-glyphs.md` | `iControllerType` glyph switch; PlayStation Buttons |
| `docs/script-model.md` | recovered scripting/frame model + name->RVA tables |
| `docs/lua-api-surface.md` | observed Lua-visible `CppCall`/engine API surface |
| `docs/bigfile-scripts.md` | `BigFile` format + shipped-script extraction |
| `docs/qdlua-tool.md` | QDLuaTool: extract / decompile / recompile / inject |
| `docs/phase2-injection.md` | injection paths + Phase 2 bootstrap snapshot |
| `docs/sequence-patch.md` | mod-owned SEQUENCE patches |
| `docs/freecam-freeze.md` | freecam freeze note |
| `docs/history/` | dated plans, audits and the engineering journal (not current) |

## Doc conventions

- **Cite the code.** Any factual claim about behaviour must name a symbol or
  `path:line` that exists under `src/`. Claims about the binary must carry the
  exe SHA-256 above.
- **Section refs are ASCII.** Use `S25`/`S3.4`, never the section-sign glyph
  (U+00A7) — it mangles in Windows tooling and breaks copy/paste.
- **State vs history.** Put current state in `docs/status.md`; put dated
  sessions and superseded findings under `docs/history/`.
- **Run the drift check:** `python tools/check_docs.py` flags docs that mention a
  version, `docs/` path, or `src/` path the tree no longer has.
