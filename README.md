# DetroitSDK

Tooling to mod **Detroit: Become Human** (Steam build, app 1222140) offline,
single-player only.

Three eventual products, built **hook-first**:

| Artifact | Role |
|---|---|
| `DBHook.dll` | Injection + signature scanner + hook engine + event bus + Lua bridge. The spine. |
| `DBHSDK` | Native C++ interface layer to recovered engine classes. Grows underneath DBHook. |
| `DBMod` | Script access via BigFile (extract / possibly override the game's Luna scripts). **Scripts only** — a full asset pipeline is out of scope (prior art covers it). **Extraction spike done** (see `docs/bigfile-scripts.md`). |

See `docs/DetroitSDK-Plan.md` for the full plan, `docs/phase0-baseline.md` for
the tooling baseline, `docs/script-model.md` for the scripting/frame model,
`docs/phase2-injection.md` for injection + bootstrap, `docs/phase3-hooks.md`
for the hook framework, `docs/lua-api-surface.md` for the observed Lua-visible
`CppCall`/engine API surface, `docs/bigfile-scripts.md` for the shipped-script
extraction, and `docs/code-audit.md` for the full-repository cleanup/dead-code
audit.

**Status (2026-10-17):** Phases 0-3 are complete and verified live. The Lua bridge
*infrastructure* (injection, the `DBH` namespace, the per-frame callback, the
`mods/*.lua` loader and the boot-crash quarantine) runs in the shipped Steam build.
Phase 4 is **not closed** - the `CppCall` surface is still being mapped and the
census is not yet saturated - but the **engine-return harvest (0.6.3) was verified
live** in the 13:16 session and DBH's own variable read path now agrees with the
engine's return values. On the mapping front, the **game's own Luna scripts are now
extractable** from `BigFile`: `tools/bigfile/` pulls 18,258 Lua chunks out of
`SCRIPT_COLLECTION` and the shipped scripts state the intended API directly (see
`docs/bigfile-scripts.md`). See `docs/phase3-hooks.md` §25 (harvest run) and §24
(the earlier reconciliation against the on-disk game logs).

## Legal / ethical scope

- Single-player, offline modding only. No multiplayer, no anti-cheat
  circumvention, no DRM bypass.
- Clean-room from **shipped artifacts** + public documentation. Do not read
  leaked proprietary sources.
- Third-party tools and prior art are credited, never vendored without license.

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
summary. See `docs/phase3-hooks.md` for the hook set and evidence; injection
details are in `docs/phase2-injection.md`.
