# DetroitSDK

Tooling to mod **Detroit: Become Human** offline, single-player only. Both
supported Steam builds are covered: retail (app 1222140) and the demo (app
1224230).

The project is built hook-first: a version-keyed DLL injects into a supported
game build, publishes a small event bus, and runs Lua mods from a `mods` folder.
The same tree contains the offline tools used to recover and rebuild the game's
own Luna scripts.

| Artifact | Role |
|---|---|
| `DBHook.dll` | Injection, signature scanning, hook engine, event bus, Lua bridge, mod loader. |
| `DBHSDK` | Native C++ layer: target version DB, AOB scanning and PE helpers. |
| `tools/qdlua` | Script toolchain: extract `BigFile` chunks, decompile, disassemble, recompile, verify. |
| `DBHLauncher.exe` | Explicit injector (`--wait`, `--pid`, `--launch`, `--shutdown`). |
| `DXGI_Helper.dll` | Proxy DLL for a seamless Steam launch. |
| `DBHPluginSample.dll` | Minimal native plugin consuming the event bus. |

## Status

- **Current build: DBH 0.14.12.** See [`docs/status.md`](docs/status.md) for the
  phase table, open work and limitations; [`CHANGELOG.md`](CHANGELOG.md) has the
  release history.
- Phases 0-3 (baseline, script model, injection, hook framework) are done and
  were verified live on both supported builds.
- Phase 4 (Lua bridge) infrastructure ships: the `DBH` namespace, per-frame
  callbacks, folder mods, hot reload, boot-crash quarantine and the script-load
  trace. Its goal - a fully mapped and validated engine call surface - is still
  in progress.
- Phase 5 (hardening and distribution) is in progress.
- **Two target builds are supported**, keyed by the executable SHA-256:
  - retail `DetroitBecomeHuman.exe`:
    `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`
  - Steam demo `DetroitBecomeHuman.exe`:
    `99383373FEA7B8086375BC100E212DC66296FE2A6402125F4CEBDE2AF7198FCF`

  Both are ICE `8.0.4.Fix`; retail is Steam app 1222140 and the demo is app
  1224230. Other builds load safely but the hooks stay inert. `verify_anchors`
  hashes the executable it is given and selects the matching entry. Adding a
  build is documented in
  [`docs/contributing-builds.md`](docs/contributing-builds.md).

## Legal / ethical scope

- Single-player, offline modding only. No multiplayer, no anti-cheat
  circumvention, no DRM bypass.
- Clean-room work from **shipped artifacts** and public documentation. Do not
  read leaked proprietary sources.
- **No game-derived data is committed.** Extracted or decompiled scripts and
  any game assets stay under gitignored paths (`game/`, `out/`). You need your
  own copy of the game for static analysis and live testing.
- **License: MIT** - see [`LICENSE`](LICENSE). Third-party notices are kept;
  MinHook is BSD-2 (`third_party/minhook/LICENSE.txt`).

## Layout

```
src/DBHook/          The injected DLL: core hooks, guard, audio, Lua bridge, plugins
src/DBHSDK/          Recovered engine interface library + version DB
src/DBHPluginSample/ Sample native plugin
src/DBHLauncher/     Explicit injector
src/DBHProxy/        DXGI_Helper.dll proxy
tools/               Offline tools: qdlua, comui, anchor verification, install scripts
tools/qdlua/         BigFile extraction, Lua 5.1 decompiler/disassembler, verifier
tools/comui/         Read-only UI/ABC tooling (COM_CONT, menu patching experiments)
mods/                Shipped Lua mods; mods/archive/ holds probes and retired mods
docs/                Living docs, reference docs, and docs/history/
tests/               Engine-independent unit tests (dbh_tests)
third_party/         Vendored MinHook (BSD-2) and Lua 5.1.5 sources
analysis/            Local reverse-engineering evidence (gitignored)
game/                Local game copy for analysis (gitignored)
```

## Build

Toolchain-agnostic CMake. Verified with MinGW-w64 UCRT (gcc/g++ 16.1.0); the
MSVC path is retained but not currently verified on this machine.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Outputs in `build/bin/`:

| File | Purpose |
|---|---|
| `DBHook.dll` | The hook: version-keyed bootstrap, frame/script hooks, Lua bridge, plugin host. |
| `DBHPluginSample.dll` | Sample native plugin. |
| `DBHLauncher.exe` | Explicit injector. |
| `DXGI_Helper.dll` | Steam-launch proxy. |
| `verify_anchors.exe` | Offline anchor/version-DB validation against a game executable. |
| `dbh_tests.exe` | Unit tests for config, event bus, SEQUENCE, game state and the version DB. |

## Tests

```
ctest --test-dir build --output-on-failure
```

CI (`.github/workflows/ci.yml`) runs the unit tests, the Lua syntax check over
the embedded sources and the shipped mods, the qdlua self-test (including
bytecode round-trips), the native-binding cross-check
(`tools/check_boot_chunk.py`) and the documentation drift check
(`tools/check_docs.py`). `verify_anchors` needs a game executable, so CI builds
it but does not run it.

## Running it

### Normal install

Close the game first. In the game folder:

1. Rename the game's `DXGI_Helper.dll` to `DXGI_Helper_orig.dll`.
2. Copy `build\bin\DXGI_Helper.dll` and `build\bin\DBHook.dll` into the game
   folder.
3. Create a `mods` folder for Lua mods and a `plugins` folder for native plugin
   DLLs.
4. Copy the mods you want from the repository's `mods\` folder into `mods\`.
   A file ending in `.lua.off` stays disabled until you rename it to `.lua`.
5. Optionally copy `build\bin\DBHPluginSample.dll` into `plugins\`, and
   `docs\DBHook.ini.example` to the game folder as `DBHook.ini`.
6. Launch the game from Steam.

The installed layout is:

```
<game>\
  DetroitBecomeHuman.exe
  DXGI_Helper.dll          # this build's proxy
  DXGI_Helper_orig.dll     # the game's original helper, renamed
  DBHook.dll               # loaded by the proxy
  DBHook.ini               # optional; next to the game executable
  DBHook.log               # created next to DBHook.dll
  DBHProxy.log             # created next to DXGI_Helper.dll
  mods\                    # Lua mods; next to DBHook.dll
  plugins\                 # native plugins; next to DBHook.dll
```

The proxy loads `DBHook.dll` from its own folder and forwards the game's
`IsWindowsSupportHDR` call to `DXGI_Helper_orig.dll`. Keep the renamed original:
without it the hook still loads, but HDR detection degrades.

To remove the install: delete `DBHook.dll`, rename `DXGI_Helper_orig.dll` back
to `DXGI_Helper.dll`, and delete the logs and folders you added.

### Development attach

Launch the game from Steam, then inject into the running process:

```
build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe   # offline anchor check
build\bin\DBHLauncher.exe --wait 60                        # inject after launch
```

`DBHLauncher.exe` injects `DBHook.dll` from next to itself by default (`--dll`
overrides). In this mode `DBHook.log`, `mods\` and `plugins\` are next to
`DBHook.dll` - normally `build\bin\`. `DBHook.ini` is still next to the game
executable.

`DBHLauncher --launch` is not reliable for the Steam build: Steam DRM
re-launches the executable when it is started outside Steam, so the injected
process may exit. Use the proxy install above, or launch from Steam and attach
with `--wait`.

Native plugins export `DBH_PluginInit` (see
`src/DBHook/include/dbh/plugin_api.h`). `DBHook.log`, next to the DLL, gets a
versioned banner, resolved anchors, a `DBHook: online. N hook(s), M plugin(s)`
line, and any mod or plugin output.

### Where files go

| File / folder | Location |
|---|---|
| `DBHook.dll` | Game folder in a proxy install; wherever it is injected from in launcher mode. |
| `DXGI_Helper.dll` | Game folder (proxy). |
| `DXGI_Helper_orig.dll` | Game folder; the original helper, kept for HDR forwarding. |
| `DBHook.ini` | Next to the **game executable**, not next to `DBHook.dll`. |
| `mods\` | Next to `DBHook.dll`. |
| `plugins\` | Next to `DBHook.dll`. |
| `DBHook.log` | Next to `DBHook.dll`. |
| `DBHProxy.log` | Next to `DXGI_Helper.dll` (game folder). |

### Troubleshooting

- `DBHProxy.log` says `could not load ...\DXGI_Helper_orig.dll (err=126); HDR
  check degraded`: the original helper was overwritten instead of renamed.
  Verify the game files in Steam, rename the restored `DXGI_Helper.dll` to
  `DXGI_Helper_orig.dll`, then copy `build\bin\DXGI_Helper.dll` back in.
- `DBHook.log` says `no mods folder` or `no plugin folder`: the folder is not
  next to `DBHook.dll`.
- `DBHook.log` has no `cfg: loaded ... from ...\DBHook.ini`: the ini is not next
  to the game executable.
- `DBHook.log` says `unknown target`: the executable hash is not in the version
  DB; run `build\bin\verify_anchors.exe "<game exe>"`.
- If attach mode fails under `Program Files`, run the launcher elevated.

## Mods

Mods are plain Lua files or folders dropped in the `mods` folder next to
`DBHook.dll` (the game folder in a proxy install, or `build\bin` when using the
launcher). The shipped set is the best starting point;
[`docs/modding.md`](docs/modding.md) explains the
lifecycle, the API categories, and the pitfalls, and points at each mod (and at
`mods/archive/` for probes and retired experiments).

## Contributing

Contributions are welcome as pull requests - bug reports, docs fixes, mods, and
especially support for additional game builds. See
[`CONTRIBUTING.md`](CONTRIBUTING.md) for the build/test loop and
[`docs/contributing-builds.md`](docs/contributing-builds.md) for the version-DB
process. Security issues: [`SECURITY.md`](SECURITY.md).

## Documentation

Start at [`docs/README.md`](docs/README.md), which indexes the living,
reference and historical sets. The core current-state documents are
[`docs/status.md`](docs/status.md), [`docs/hooks.md`](docs/hooks.md) and
[`docs/modding.md`](docs/modding.md). Dated plans, audits and the engineering
journal live under [`docs/history/`](docs/history/) and are not current.
