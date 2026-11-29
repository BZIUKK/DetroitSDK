# Code audit — DetroitSDK

> **Historical document.** This audit describes an earlier revision and is not
> current. See [`../status.md`](../status.md) for the current build and open work.

Status: **complete** (findings applied; build + anchor verification green; restructuring complete; version 0.12.4)
Date: 2026-10-16 (corrected 2026-10-25: rows 4-5 re-marked kept; new defect #4 added)
Target SHA-256: `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`
Scope: the whole repository — `src/` (DBHook, DBHSDK, DBHLauncher, DBHProxy,
DBHPluginSample), `tools/`, `third_party/minhook`, build/config, and `docs/`.

This document records the audit performed after Phases 0–3. It lists what was
changed, what was deliberately left alone, and the residual risks worth watching
as Phase 4 (the Lua bridge) is built.

---

## 1. Method

Read every `docs/` file and every hand-written source/build file. Cross-checked
docs against code, grepped for dead symbols, and rebuilt the tree. All
behavioural changes were verified with:

```
cmake --build build
build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe
```

Both pass after the changes (10/10 anchors resolve by RVA; 0 failures). No hook
behaviour was altered — the fixes are correctness hardening, dead-code removal
and documentation repair.

Severity legend: **H** = real defect, **M** = drift / latent risk, **L** =
polish. ✅ = fixed in this pass, ⏸ = deferred with a recommendation.

---

## 2. Findings

### 2.1 Defects (code)

| # | Sev | Location | Finding | Status |
|---|---|---|---|---|
| 1 | H | `src/DBHook/src/guard/guard.cpp` (`VehHandler`) | `g_faults` was incremented for **every** in-DBHook fault *before* searching for an armed `GuardRun` frame. Under MSVC the GNU recovery frame is never armed, so the VEH incremented, returned `CONTINUE_SEARCH`, and the SEH `__except` incremented again — **double-counting** every recovered fault. | ✅ increment moved inside the frame-found branch (counts only genuinely recovered faults) |
| 2 | H | `src/DBHook/src/core/hooks.cpp` (`InstallHooks`) | The per-task and registrar detours are assembly thunks (`thunks.S`, GNU-as only). On MSVC the whole install block is `#if defined(__GNUC__)` with no `#else`, so those two hooks were **silently skipped** while the log still printed `N hook(s) installed` — a misleading capability claim. | ✅ explicit `#else` warning added |
| 3 | H | `src/DBHSDK/src/aob.cpp` (`ModuleImageSize`) | After reading `e_lfanew` the code dereferenced up to `e_lfanew + 0x54` (optional-header `SizeOfImage`) while only proving `e_lfanew <= RegionSize - 0x40`. A header placed near a region boundary could read ~0x14 bytes past it. | ✅ window tightened to `e_lfanew + 0x60 <= RegionSize` |
| 4 | H | `src/DBHook/src/guard/guard.cpp` (`__except`) | MSVC `__except(EXCEPTION_EXECUTE_HANDLER)` in `GuardRun` and `GuardRunRecoveringForeign` counted **every** exception (stack-growth AV, C++ exceptions the engine raises, debug breaks) — not just recoverable AVs, so `g_faults` inflated on MSVC. Filter `IsRecoverableFault()` added to match VEH path. | ✅ filter applied; only recoverable AVs counted |

### 2.2 Dead code removed

| # | Sev | Symbol / path | Finding | Status |
|---|---|---|---|---|
| 4 | L | `hook_engine.{h,cpp}` | `HookEnabledBits()` declared, defined, and **used** by `HookMask()` (hooks.cpp:571). Kept for mask-reporting correctness. | ⏸ kept — needed for `HookMask()` output; audit claim of removal was premature |
| 5 | L | `guard.{h,cpp}` | `GuardEnabled()` declared, defined, and **used** by `HookMask()` (hooks.cpp:572) to include `kHookGuard` in the applied mask. | ⏸ kept — required by `HookMask()`; audit claim of removal was premature |
| 6 | L | `log.{h,cpp}` | `LogPath()` declared, defined, never called. | ✅ removed |
| 7 | L | `dbhsdk/version.h` | `kPreferredImageBase` constant never used — every address in the codebase is already stored as an RVA. | ✅ removed |
| 8 | L | `dbhsdk/sha256.{h,cpp}` | `Sha256Hex()` convenience wrapper never called; redundant with `Sha256()` + hex. | ✅ removed (`Sha256()` kept as the primitive) |
| 9 | L | `src/DBHook/src/guard/guard.cpp` | Duplicated PE `SizeOfImage` parsing (byte-for-byte the same logic as `dbhsdk::ModuleImageSize`). | ✅ now calls `dbhsdk::ModuleImageSize` (DBHook already links DBHSDK) |
| 10 | L | `analysis/logs/` (9 files) | One-off ad-hoc scan scripts (`scan.py`…`scan5.py`, `guard.py`, `pe_exports.py`), a duplicate of `tools/frida_recon_phase2.js` (byte-identical), and a binary `analyze.log`. Superseded by `tools/pe_report.py` and the Ghidra snapshot; the directory is gitignored. | ✅ directory removed |
| 11 | L | `vcpkg.json` | Declared `minhook` (already vendored under `third_party/` → a package manager would pull a **conflicting second copy**) and `spdlog` (used nowhere). vcpkg is not installed and CMake never references it. | ✅ removed |
| 12 | H | `src/DBHook/src/guard/guard.cpp` (`__except`) | MSVC `__except(EXCEPTION_EXECUTE_HANDLER)` in `GuardRun` and `GuardRunRecoveringForeign` counted **every** exception (stack-growth AV, C++ exceptions the engine raises, debug breaks) — not just recoverable AVs, so `g_faults` inflated on MSVC. | ✅ filter applied; only recoverable AVs counted |

### 2.3 Configuration / documentation drift

| # | Sev | Location | Finding | Status |
|---|---|---|---|---|
| 12 | M | `README.md`, `CMakeLists.txt` | Both claimed the tree was "verified with MSVC 2022 and MinGW", but `docs/history/phase0-baseline.md` records MSVC/VS 2022 as **absent** and MinGW as the user-approved toolchain. | ✅ corrected to "MinGW verified; MSVC path retained but unverified" |
| 13 | M | `docs/history/DetroitSDK-Plan.md` | Executable size stated as `58,986,328`; the real file is `57,986,328` (matches `phase0-baseline.md`). | ✅ corrected |
| 14 | M | `docs/history/phase0-baseline.md` | Status still "in progress"; checklist had `[~]`/`[ ]` items; S6 "Open decisions" described a resolved choice; S5 referenced the now-removed `vcpkg.json`. | ✅ status → complete, checklist closed, S6 → "Decisions (resolved)", scaffold corrected |
| 15 | M | `.gitignore` | `analysis/logs/` rule stale after #10. | ✅ removed |
| 16 | L | `tools/README.md` | `frida_recon_phase2.js` present but undocumented. | ✅ documented |

---

## 3. Deferred findings (recommendations, not applied)

| # | Sev | Location | Observation | Recommendation |
|---|---|---|---|---|
| D1 | M | `event_bus.cpp` / `log.cpp` (`EnsureLock`) | Lazy `InitializeCriticalSection` is not itself thread-safe. Currently safe because `EventsInit()`/`LogInit()` run once on the bootstrap thread *before* any hook or plugin can publish, but the invariant is implicit. | ✅ done (DBH 0.7.0): both `EnsureLock()`s are now `std::call_once`-backed, so the "initialized before any writer" invariant is explicit - which matters because the guard's exception handler can log from an arbitrary thread. |
| D2 | L | `hooks.cpp` (`DetourFrameDispatcher`) | Reads the frame counter and current-task dword twice per frame (begin + end). Negligible (2 reads/frame) but could reuse the begin values. | Leave unless profiling asks; semantics may depend on the end-of-frame value. |
| D3 | L | `event_bus.cpp` (`EventsPublish`) | Every publish (≈8,760/s) takes the registry lock and copies matching subscribers into a fixed 64-entry stack snapshot, even when a type has no subscribers. | Optionally add an atomic subscriber-count fast-path for `kEventFrameTask`. The Phase 3 bisect already showed no measurable cost; low priority. |
| D4 | M | `guard.cpp` | The crash guard traps faults whose RIP is inside **DBHook** only; a plugin faulting in its own module is not caught (documented limitation). | **Partly done (DBH 0.7.0):** a frame can now opt into recovering a fault *outside* DBHook (`GuardRunRecoveringForeign`), and the CppCall detour arms this for mod-issued engine calls, so a mod that reaches a bad engine object gets a Lua error instead of a crash. A native plugin faulting in its own module under an ordinary `GuardRun` is still not recovered; extending `InSelf` to registered plugin image ranges remains open. |
| D5 | L | `src/DBHLauncher/src/main.cpp` (`PeExportRva`) | Reads the whole DLL into memory and does unaligned casts with minimal bounds checking; a malformed PE could read past the buffer. | Dev tool only; harden if it ever parses untrusted files. |
| D6 | L | `dbhsdk/sha256.h` | `Sha256()` retained despite being unused because it is the natural primitive behind `Sha256FileHex`. | Keep; remove too if the public SDK surface should be trimmed to exactly what DBHook uses. |
| D7 | L | `analysis/` | Removing `analysis/logs/` discards the historical scan scripts. The equivalent evidence remains in `docs/script-model.md`, `analysis/luna_lundump.txt`, and the Ghidra snapshot. | Recreate on demand from `tools/pe_report.py` if needed. |

---

## 4. What was verified

```
$ cmake --build build
[8/10] ... Linking CXX shared library bin\DBHook.dll      # clean, no warnings

$ build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe
frame_dispatcher             rva=0x005C40A0 -> ...  OK
frame_task_advance           rva=0x005C41AF -> ...  OK
gcp_script_event_registrar   rva=0x0045E8A0 -> ...  OK
gcp_script_event_accessor    rva=0x004341B0 -> ...  OK
cpp_call_handler             rva=0x00549E90 -> ...  OK
send_event                   rva=0x00549C30 -> ...  OK
runtime_context              rva=0x02A171E8 -> ...  OK
luna_vm_manager              rva=0x02A14978 -> ...  OK
gs_vm_service                rva=0x02A14110 -> ...  OK
gcp_script_event             rva=0x02A14358 -> ...  OK

signature-only fallback (RVA forced to 0):
  frame_dispatcher             unique (matches RVA)
  frame_task_advance           unique (matches RVA)
  gcp_script_event_registrar   ambiguous (refused, by design)
  gcp_script_event_accessor    ambiguous (refused, by design)
  cpp_call_handler             unique (matches RVA)
  send_event                   ambiguous (refused, by design)

failures: 0
```

No live (in-game) test was performed in this pass: the changes are
correctness/dead-code/config only and do not touch the detour logic or the
hot path. A live smoke test with `DBHLauncher` remains worthwhile before Phase 4
hooks land.

---

## 5. Things that are correct and should stay

These were reviewed and found sound; they are noted so future passes do not
"clean them up" by mistake:

- **RVA-first resolution with an ambiguity-refusing scan fallback**
  (`version_db.cpp` / `ResolveAnchor`) — the deliberate refusal to hook an
  ambiguous signature match is the right call.
- **`static_assert` layout pinning** between `dbh::Event` and the plugin-visible
  `DBH_Event` (`plugin_host.cpp`).
- **Per-thread readable-region cache** in `process_util.cpp` — the documented fix
  for the ~1.2 fps regression; the caveat about transient regions is recorded in
  `docs/history/phase3-journal.md` S12.
- **Signals-only shutdown** (`bootstrap.cpp` `RequestShutdown` via
  `std::atomic` exchange) and the `DllMain` rule to only tear down on explicit
  unload.
- **Thunk stack discipline** in `thunks.S` (alignment, shadow space, jump-not-call
  into the trampoline) — matches the Phase 3 live evidence (`tasks ≈ 144/pass`,
  0 faults).
N o t e   ( p o s t - f i x   2 0 2 6 - 1 0 - 2 9 ) :   a u d i t   c o v e r a g e   e x t e n d e d   t o   a u d i o _ e v e n t s . h   d a t a   i n t e g r i t y   ( g a r b l e d   e v e n t   n a m e   c o r r e c t e d )   a n d   d o c s / s t a t u s . m d   f o r m a t t i n g   c o r r u p t i o n   ( c l e a n e d ) ;   n o   l i v e   s m o k e   t e s t   p e r f o r m e d   f o r   t h e s e   d a t a - o n l y   f i x e s ;   h o o k   b e h a v i o u r   u n c h a n g e d ;   H o o k E n a b l e d B i t s / G u a r d E n a b l e d / H o o k M a s k   p r e s e r v e d .  
 