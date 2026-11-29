# DetroitSDK

Tooling to mod **Detroit: Become Human** (Steam build, app 1222140) offline,
single-player only.

The project is built hook-first: a version-keyed DLL injects into the retail
game, publishes a small event bus, and runs Lua mods from a `mods` folder. The
same tree contains the offline tools used to recover and rebuild the game's own
Luna scripts.

| Artifact | Role |
|---|---|
| `DBHook.dll` | Injection, signature scanning, hook engine, event bus, Lua bridge, mod loader. |
| `DBHSDK` | Native C++ layer over recovered engine structures and the target version DB. |
| `tools/qdlua` | Script toolchain: extract `BigFile` chunks, decompile, disassemble, recompile, verify. |
| `DBHLauncher.exe` | Explicit injector (`--wait`, `--pid`, `--launch`, `--shutdown`). |
| `DXGI_Helper.dll` | Proxy DLL for a seamless Steam launch. |
| `DBHPluginSample.dll` | Minimal native plugin consuming the event bus. |

## Status

- **Current build: DBH 0.14.2.** See [`docs/status.md`](docs/status.md) for the
  phase table, open work and limitations; [`CHANGELOG.md`](CHANGELOG.md) has the
  release history.
- Phases 0-3 (baseline, script model, injection, hook framework) are done and
  were verified live on the supported build.
- Phase 4 (Lua bridge) infrastructure ships: the `DBH` namespace, per-frame
  callbacks, folder mods, hot reload, boot-crash quarantine and the script-load
  trace. Its goal - a fully mapped and validated engine call surface - is still
  in progress.
- Phase 5 (hardening and distribution) is in progress.
- **One target build is supported**: `DetroitBecomeHuman.exe` SHA-256
  `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`
  (Steam app 1222140, ICE `8.0.4.Fix` retail). Other builds load safely but the
  hooks stay inert. Adding a build is documented in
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

## Running it (development)

```
build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe   # offline anchor check
build\bin\DBHLauncher.exe                                  # inject into the running game
build\bin\DBHLauncher.exe --wait 60                        # wait, then inject
```

Native plugins are DLLs in a `plugins\` folder next to `DBHook.dll`; each
exports `DBH_PluginInit` (see `src/DBHook/include/dbh/plugin_api.h`).

Seamless launch (close the game first):

```
powershell -ExecutionPolicy Bypass -File tools\install_proxy.ps1 install
```

`DBHook.log`, next to the DLL, gets a versioned banner, resolved anchors, a
`DBHook: online. N hook(s), M plugin(s)` line, and any mod or plugin output.
`DBHook.ini.example` documents the runtime switches.

## Mods

Mods are plain Lua files or folders dropped in `<game>\mods`. The shipped set
is the best starting point; [`docs/modding.md`](docs/modding.md) explains the
lifecycle, the API categories, and the pitfalls, and points at each mod (and at
`mods/archive/` for probes and retired experiments).

## Contributing

Contributions are welcome as pull requests - bug reports, docs fixes, mods, and
especially support for additional game builds. See
[`CONTRIBUTING.md`](CONTRIBUTING.md) for the build/test loop and
[`docs/contributing-builds.md`](docs/contributing-builds.md) for the version-DB
process. Security issues: [`SECURITY.md`](SECURITY.md).

## Documentation

Start at [`docs/README.md`](docs/README.md). The living set is
[`docs/status.md`](docs/status.md), [`docs/modding.md`](docs/modding.md),
[`docs/hooks.md`](docs/hooks.md), [`docs/dbh-namespace.md`](docs/dbh-namespace.md)
and [`docs/qdlua-tool.md`](docs/qdlua-tool.md). Dated plans, audits and the
engineering journal live under [`docs/history/`](docs/history/) and are not
current.
