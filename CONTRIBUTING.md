# Contributing

Thanks for taking a look. Bug reports, documentation fixes, mods and support for
additional game builds are all welcome as pull requests or issues.

## Before you start

- Read [`docs/status.md`](docs/status.md) for the current state and known
  limitations, and [`docs/modding.md`](docs/modding.md) if you are writing a mod.
- **Do not include game-derived data** in an issue or PR: no game executable,
  no extracted or decompiled scripts, no asset dumps. Keep those under the
  gitignored `game/` and `out/` folders.
- Security issues go through [`SECURITY.md`](SECURITY.md), not the public issue
  tracker.

## Build and test

The verified toolchain is MinGW-w64 UCRT with CMake and Ninja:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Before opening a PR, also run the checks CI runs:

```
python tools/check_boot_chunk.py
python tools/check_docs.py
python tools/qdlua/qdlua.py selftest
bash tools/check_lua_syntax.sh
```

On Windows, use `py -3` in place of `python`.

`check_lua_syntax.sh` needs `luac` from the vendored Lua 5.1.5 build; the
`qdlua` self-test needs the float-ABI `luac` (`tools/build_luac_float.ps1` on
Windows, or set `DBH_LUAC` to a path). See [`docs/qdlua-tool.md`](docs/qdlua-tool.md).

If you change C++ behaviour, add or update a test in `tests/`. If you change the
Lua API, update [`docs/dbh-namespace.md`](docs/dbh-namespace.md) and
`docs/status.md`; `check_docs.py` will flag stale versions and paths.

## Code style

Match the surrounding code. The repository uses LF line endings, UTF-8, and the
existing formatting (2 spaces for Lua and C++). Keep engine addresses
version-keyed: no hardcoded VAs, no build-specific constants outside the version
DB.

## Pull requests

- One logical change per PR when practical.
- Say what you tested and on which game build (SHA-256 from `DBHook.log`).
- Include `DBHook.log` excerpts for behaviour changes, not whole files unless
  asked.
- Note any documentation or version bump you made.

## Supporting another game build

This is the highest-value contribution right now. The process is in
[`docs/contributing-builds.md`](docs/contributing-builds.md): hash the
executable, run `verify_anchors`, add a `TargetVersion` entry, test live, and
send the PR with the verification output. Use the "New game build" issue
template if you want help before the entry is complete.

## Mods

Mods live in `mods/` and are plain Lua. The shipped mods and `mods/archive/` are
the examples; there is no separate example project. New mods should be
self-contained (one file or one folder), documented in `mods/README.md`, and
must not require game files to be committed.

## License

By contributing you agree that your contribution is licensed under the MIT
License in [`LICENSE`](LICENSE).
