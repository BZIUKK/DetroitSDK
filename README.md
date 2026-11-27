# DetroitSDK

Tooling to mod **Detroit: Become Human** (Steam build, app 1222140) offline,
single-player only.

Three eventual products, built **hook-first**:

| Artifact | Role |
|---|---|
| `DBHook.dll` | Injection + signature scanner + hook engine + event bus + Lua bridge. The spine. |
| `DBHSDK` | Native C++ interface layer to recovered engine classes. Grows underneath DBHook. |
| `QDLuaTool` | Author-side script toolchain: extract the game's Luna scripts from `BigFile`, decompile to named `.lua`, recompile, inject. **Scripts only** — a full asset pipeline is out of scope (prior art covers it). **M1-M6 done**: extraction, decompilation, recompilation, load-path injection, and the first real mod (`unlock_fps.lua`); see `docs/qdlua-tool.md`. |

See `docs/status.md` for the current build and phase state, `docs/hooks.md` for
the hook framework, `docs/audio-hooks.md` for the script and native audio paths
(including the chapter-score proof), `docs/dbh-namespace.md` for the planned
`DBH.Audio` / `DBH.Perf` / `DBH.Game` surfaces, `docs/controller-glyphs.md` for
the `iControllerType` controller-glyph switch, `docs/DetroitSDK-Plan.md` for the plan
(decisions, target fingerprint, risks), `docs/phase0-baseline.md` for the tooling
baseline, `docs/script-model.md` for the scripting/frame model,
`docs/phase2-injection.md` for injection + bootstrap,
`docs/lua-api-surface.md` for the observed Lua-visible `CppCall`/engine API
surface, `docs/bigfile-scripts.md` for the shipped-script extraction,
`docs/qdlua-tool.md` for the script toolchain plan, and `docs/code-audit.md` for
the full-repository cleanup/dead-code audit.

**Status (2026-11-27):** build **DBH 0.14.0**. Phases 0-3 are complete and verified
live; the Lua bridge *infrastructure* (injection, the `DBH` namespace, the
per-frame callback, the loose and folder `mods` loaders and the boot-crash
quarantine) runs in the shipped Steam build, and the optional `lua_load`
script-load trace logs the name of every shipped script the engine loads when
enabled (the mod-author discovery surface; see `docs/qdlua-tool.md` S11). Phase
4's goal — a mapped, validated call/API surface — is **in progress**: the
`CppCall` census is not yet saturated and DBH's own read layer is thin, though
the engine-return harvest was verified live in 0.6.3. 0.13.0 makes
event-specific binary fixes mod-owned through `DBH.Sequence`, adds multi-file
folder mods and `DBH.Scripts` script replacement. Earlier releases added the
static-linked DXGI Helper proxy (0.10.2), mod-owned/self-cleaning audio
configuration (0.10.1), and `DBH.SetGlobalVariable` plus the PlayStation Buttons
mod (0.10.0, live-verified with an Xbox pad; see `docs/controller-glyphs.md`).
The game's own
Luna scripts are now extractable from `BigFile` via `tools/bigfile/` (18,258 Lua
chunks). Current state, open work, and limitations are tracked in `docs/status.md`.

## Legal / ethical scope

- Single-player, offline modding only. No multiplayer, no anti-cheat
  circumvention, no DRM bypass.
- Clean-room from **shipped artifacts** + public documentation. Do not read
  leaked proprietary sources.
- Third-party tools and prior art are credited, never vendored without license.
- **License: MIT** (the root `LICENSE` file is to be added). Third-party notices
  are kept — MinHook is BSD-2 (`third_party/minhook/LICENSE.txt`).
- **Game-derived data is never committed.** Extracted/decompiled scripts and any
  game assets stay under gitignored paths (`game/`, `out/`).

## Layout

```
docs/               Plan, baselines, recovered script model, injection notes
src/DBHook/         The injected DLL (spine): hooks, events, plugin host
src/DBHSDK/         Recovered engine interface library
src/DBHPluginSample/ A sample native plugin (consumes DBHook's event bus)
src/DBHLauncher/    Explicit injector (DBHLauncher.exe)
src/DBHProxy/       DXGI_Helper.dll proxy (seamless Steam launch)
third_party/        Vendored MinHook (BSD-2)
tools/              Offline tools + install_proxy.ps1 + verify_anchors + bigfile/
mods/               Lua mods authored against DBHook
analysis/           Local REA/Ghidra evidence and snapshots (gitignored)
game/               A local copy of the game used for static analysis (gitignored)
```

## Build

Toolchain-agnostic CMake (verified with MinGW-w64 UCRT; the MSVC path is retained
but not currently verified on this machine):

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Outputs in `build/bin/`:

| File | Purpose |
|---|---|
| `DBHook.dll` | The hook (version-keyed bootstrap + frame/script hooks + plugin host). |
| `DBHPluginSample.dll` | Sample native plugin (frame + script event consumer). |
| `DBHLauncher.exe` | Explicit injector: `--wait`, `--pid`, `--launch`, `--shutdown`. |
| `DXGI_Helper.dll` | Proxy for the game's own helper (seamless Steam launch). |
| `verify_anchors.exe` | Offline version-DB validation against a game executable. |
| `dbh_tests.exe` | Engine-independent unit tests (config, event bus, SEQUENCE, game state, version DB). |

## Tests

The engine-independent units build as `dbh_tests` and run under CTest:

```
ctest --test-dir build --output-on-failure
```

The same checks run in CI (`.github/workflows/ci.yml`) together with `luac -p`
over the embedded Lua sources, the native-binding cross-check
(`tools/check_boot_chunk.py`) and the documentation drift check
(`tools/check_docs.py`). `verify_anchors` needs a local copy of the game
executable, so CI builds it but does not run it.

## Running it (development)

Development (no game files touched):

```
build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe   # offline anchor check
build\bin\DBHLauncher.exe            # inject into the running game
build\bin\DBHLauncher.exe --wait 60  # wait for it, then inject
```

Native plugins are DLLs dropped in a `plugins\` folder next to `DBHook.dll`;
each exports `DBH_PluginInit` (see `src/DBHook/include/dbh/plugin_api.h`). To
try the sample plugin, copy `build\bin\DBHPluginSample.dll` into
`<game>\plugins\` before injecting.

Seamless (proxy; game must be closed to install):

```
powershell -ExecutionPolicy Bypass -File tools\install_proxy.ps1 install
```

`DBHook.log` (next to the DLL) gets a versioned banner, resolved anchors, a
`DBHook: online. N hook(s), M plugin(s), CFG=…` line, and the sample plugin's per-frame
summary. See `docs/hooks.md` for the hook set and evidence; injection
details are in `docs/phase2-injection.md`.
