# Status — DetroitSDK

Single source of truth for **what is built right now** and **what is open**.
Everything here is derived from the code; if this file disagrees with the code,
the code wins — and `tools/check_docs.py` will flag it. Release history lives in
[`../CHANGELOG.md`](../CHANGELOG.md); the document index is
[`README.md`](README.md).

- **Current build: DBH `0.14.16`** (`src/DBHook/src/core/dbh_version.h`, macro
  `DBHOOK_VERSION_STRING`).
- **Targets:** `game/DetroitBecomeHuman.exe`, ICE `8.0.4.Fix`, x64, offline
  single-player — retail (Steam app 1222140) and Steam demo (app 1224230).
- **Version keys (SHA-256):**
  - retail: `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`
  - demo: `99383373FEA7B8086375BC100E212DC66296FE2A6402125F4CEBDE2AF7198FCF`
- **Toolchain:** MinGW-w64 UCRT (gcc/g++ 16.1.0) verified; the MSVC path is
  retained but unverified.
- **License:** MIT — see [`LICENSE`](../LICENSE).

---

## Phase status

| Phase | State | Where |
|---|---|---|
| 0 — Tooling & baseline | **Done** | `docs/history/phase0-baseline.md` |
| 1 — Script-model fingerprint | **Done** | `docs/script-model.md` |
| 2 — Injection & bootstrap | **Done** | `docs/history/phase2-injection.md` |
| 3 — Core hook framework | **Done** | `docs/hooks.md` |
| 4 — Lua bridge | **Infra done; surface mapped** | `docs/hooks.md`, `docs/history/phase3-journal.md` S13-S25 |
| 5 — Hardening & distribution | **In progress** | `docs/history/phase3-journal.md` S26 |

Phase 3 is complete and verified live on both supported builds: version-keyed
detours on the frame loop and the script-event primitive, a typed event bus, a
crash guard, and a native plugin ABI. `verify_anchors` resolves 108/108 anchors,
102/102 signature-bearing anchors `sig-unique`, 0 failures on retail. The four
UI-substitution anchors (0.14.9), the two UI movie event anchors (0.14.10) and
the sequence clip event anchor (0.14.11) are now located there as well; the five
navmesh route query anchors (0.14.10) are still not located on retail. On the
demo it resolves all 30 named field anchors (0 failures)
and skips the 83 retail-only recon anchors.

The demo live smoke test (2026-12-04) selected the demo entry, loaded 9 hooks
and two Lua mods (`freecam`, `no_music`), reached the `MENU DEMO` and `0101
Hostage` scenes, logged 213 distinct `CppCall` signatures / 77 named methods,
and produced no guard recoveries. Pause/resume kept the chapter loaded; a manual
checkpoint reload was not re-tested.

The retail live smoke test (2026-12-14) selected the retail entry at the
documented SHA-256, resolved the seven UI/sequence anchors added in 0.14.14,
installed 12 hooks, logged 34 in-memory UI file substitutions, delivered eight
distinct UI movie event names and 45 sequence clip events to a subscribed
plugin, and produced no guard faults or delivery errors. The only warnings were
the five expected unresolved navmesh route query anchors.

Phase 4's *infrastructure* ships (the `DBH` namespace, per-frame callbacks, the
`mods/*.lua` loader, boot-crash quarantine, the script-load trace) and its *goal*
— a mapped, validated call/API surface — is **met**: the direct `CppCall` census
is saturated, `GetCI`'s COM classes, class IDs and 25,604-site method census are
mapped in [`com-instance-surface.md`](com-instance-surface.md), and the three
native registration APIs are documented. Further per-class parsing is optional
depth, not an open goal (item 1 below).

## Open work and recent closures

1. **Native method-table completeness** (optional; not a Phase 4 blocker). The
   script-facing surface is closed: the direct census is saturated at 344,793
   static sites / 183 methods; `GetCI` is a generic `GC_COM_INSTANCE` accessor,
   not a single handler; all five direct `GetCI` classes are named (including
   `0x0FE8` `ADDRESS`); the `FUN_140588FB0` registry is fully resolved (481 named
   classes); CI method arity is fixed per name from the static call census; and
   the three registration APIs — `FUN_140558350`, `FUN_14059E0D0` and
   `FUN_1405CA7B0` — are documented, which covers the `GC_*`/`GS_*`/`GCP_*`
   framework classes.
   The native side is mapped too, and mechanically: `tools/ghidra/ExportMethodTables.java`
   dumps every registration site from a Ghidra database and
   `tools/ghidra/merge_registrars.py` joins it into the exhaustive table shipped as
   [`com-instance-methods.md`](com-instance-methods.md) — 2,268 registration
   functions, 3,078 method rows with 3,077 native handlers, 315 classes, and 129
   of the 150 CI method names the scripts call, which is **99.7% of CI call
   sites**. The remaining twenty-one names are traffic-manager setters whose
   strings are absent from the executable, so they are not native method names.
   Open depth: 61 registration functions (433 method rows, mostly game-control
   framework registrars reached from setup functions) still have no class
   attribution.
2. **Mod-facing API** — trimmed to the small curated lifecycle/state layer in
   [`dbh-namespace.md`](dbh-namespace.md): core utilities, `DBH.Game` (`Flow`
   read-only state/events, generic typed `Vars`, named globals, validated
   read-only `Camera`) and `DBH.Dev` diagnostics/experimental helpers. Broad
   facades (`DBH.GameManager`, `DBH.Class(name)`, `DBH.Settings`) and
   `Game.Choices`/`Game.QTE`/`Flow.LoadChapter` are no longer planned; legacy
   names remain as documented compatibility aliases.
3. **Plugin-module fault guard** — done in 0.14.3: loaded plugin images are
   registered with the guard and faults in guarded callbacks are recovered.
   Plugin-owned threads and init/shutdown remain outside that scope.
4. **Script override** — answered and done (M5): shipped `BigFile` scripts load
   fresh through `lua_load`, and `DBH_SCRIPT_SUBST` replaces a chunk at that
   path without modifying the archive. See [`qdlua-tool.md`](qdlua-tool.md) S11
   and S14.
5. **Phase 5 remainder** — a mod manager and a live smoke test of the 0.7.4
   quarantine / reentrant shutdown request. Releases are not published; tags
   are version markers only.
6. **Script-level modding** — QDLuaTool (extract, decompile, recompile) is
   complete through M6; script substitution works through `DBH_SCRIPT_SUBST`,
   while the `qdlua inject` CLI is still a planned stub. The shipped
   `mods/archive/unlock_fps.lua` raised the runtime frame-rate cap live without
   script substitution. Details and the remaining menu work are in
   [`qdlua-tool.md`](qdlua-tool.md).
7. **UI-resource tooling (`UI_MENU_RESOURCE`)** — the options-screen control
   definitions live in the binary BigFile resource `#373743` (fileID 217),
   format `COM_CONT` v6. The FPS control is the static binding
   `$GUI_MENU_OPTIONS_VIDEO_FPSLIMIT` + `30` + `60` + key `iFPS`; scripts can
   only read/write existing keys, and the sole script-settable choice list is
   `strAllResolutions`. `tools/comui` has the read-only parser and a patcher for
   fileID 217. The runtime load path is now mapped on the demo and plugin-level
   hooks exist: `DBH_UI_SUBST` (0.14.9, [`hooks.md`](hooks.md) S7.3) for file
   substitution and `DBH_CAP_UI_EVENTS` (0.14.10, [`hooks.md`](hooks.md) S7.4)
   for movie events. Plugins replace container files in memory and observe
   events from natively-owned movies, on both builds. Open: a live demo run with
   a patched movie, and whether a Lua-level or file-based rule front end is
   wanted.
8. **Public distribution** — `LICENSE` (MIT), third-party notices and community
   files are in place, and no game-derived data is tracked. The tag-triggered
   release workflow was removed; no release artifacts are published.
9. **Native audio score filter** — integrated in 0.8.0 as a version-keyed hook
   plus a separate native-hash list. The custom list is empty by default, so no
   chapter-1 hash ships as a global mute. Remaining: per-chapter discovery and a
   full SFX/dialogue/UI/pause regression with a list enabled. See
   [`audio-hooks.md`](audio-hooks.md) S7.
10. **Mod hot-reload timing** — done in 0.9.0: the fixed 120-frame poll is now
    the wall-clock `mod_poll_ms` (default 1500 ms, `0` disables). Directory
    enumeration still runs on the game thread; moving it to a worker is open.
11. **In-game scan-mode hitch** — closed / not reproducible: it stopped
    appearing once the background Frida session was removed. Reopen only if it
    returns without an external debugger attached.
12. **Language provider** — closed in 0.14.7: `language_info` is fed by the
    live `QDR.GameManager` getters polled from `DBH._tick` every 60 frames and
    validated to `0..25`. The demo confirmed `1` = English and `12` = Polish;
    GUI and subtitles are one text-language setting, and the OS system language
    is not used. The candidate settings anchor and its 80/255/123 probe were
    removed. Only a complete name table for the remaining `0..25` indices is
    still unknown, and the provider does not need it.

## Known limitations

The authoritative list is [`hooks.md`](hooks.md) S10. In brief: `SendEvent`
never fires in normal play; the guard recovers plugin-module faults only while
the plugin runs inside a guarded hook/event callback, and never catches native
userdata method calls (only `CppCall` traffic is covered); the per-thread read
cache assumes long-lived regions; `thunks.S` is GNU-as only (the MSVC build
skips the task, registrar and audio thunk hooks); the native audio filter is
inert until a mod enables it.
