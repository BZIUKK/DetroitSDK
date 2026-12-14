# tools/

Offline helper tools:

- `pe_report.py` — dependency-free PE report (sections, data dirs, imports, TLS,
  Rich header). Read-only; never executes the target.
- `lua51_lundump.py` — moved to `tools/qdlua/` (same `Lundump`/`Proto` API)
- `lua51_disasm.py` — moved to `tools/qdlua/`; disassembler on parser above
  `GETGLOBAL`/`LOADK`/`GETTABLE` comments; `--filter`/`--path`/`--depth` select a
  subtree, so one runtime function (e.g. `--path 0.17`) can be read on its own.
- `tools/qdlua/lua51_decomp.py` — Lua 5.1 bytecode **decompiler** (clean-room, built on the
  parser above; no third-party decompiler code). Recovers statements, calls,
  table constructors, closures, `if`/`while`/`repeat`/`for`/`break`, and uses
  the chunk's debug info for real local names and `-- L<line>` annotations.
- `build_luac_float.ps1` — builds `build/luac-float/luac.exe` from the vendored
  `third_party/lua-5.1.5` sources with the engine's ABI (4-byte `lua_Number`,
  4-byte string lengths), so edited scripts compile to a chunk the VM accepts.
  The vendored tree is pristine; the script patches a copy.
- `frida_recon_phase2.js` — Frida recon script: observes when `DXGI_Helper.dll`
  loads and reads the live frame-dispatcher scheduler (evidence only).
- `install_proxy.ps1` — install/uninstall the `DXGI_Helper.dll` proxy into the
  game directory (`install` / `uninstall` / `status`). The script defaults to
  the retail Steam folder; pass `-GameDir` for the demo.
- `verify_anchors.cpp` — maps a game executable as an image (no execution) and
  resolves every version-DB anchor through the real DBHSDK path; prints RVA
  resolution and signature-fallback uniqueness. Built by CMake as
  `build/bin/verify_anchors.exe`:

  ```
  cmake --build build
  build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe
  ```

- `dumpinfo.py` — pulls the exception record, faulting-thread registers and stack
  out of the game's own minidumps (`<guid>.dmp` in the game directory).
- `dumpmem.py` — lists a minidump's captured memory ranges (`list`) and hex-dumps
  one (`read <addr> <len>`).
- `check_boot_chunk.py` — checks a generated Lua boot/owner chunk for balanced
  blocks/brackets before deploy (a broken chunk would silently kill the bridge).
- `probe_check.cpp` — standalone offline test of the variable-owner liveness
  probe against synthetic objects (the boundary that decides whether a cached
  owner pointer is safe to hand back). Not part of the DLL build:
  `g++ -O1 -o probe_check.exe tools/probe_check.cpp`.
- `check_docs.py` — doc-drift check. Flags docs that reference a path the tree no
  longer has, mention a DBH version older than the code, or use the non-ASCII
  section-sign glyph. Run `python tools/check_docs.py` (see `docs/status.md`,
  "Doc conventions").
- `qdlua/` — unified script toolchain (parser `lua51_lundump.py`, disassembler `lua51_disasm.py`, decompiler `lua51_decomp.py`, BigFile reader `bigfile.py`, script extractor `extract_lua.py`, static `CppCall` decoder `script_api.py`). `tools/qdlua/qdlua.py` is the CLI entry point that imports from `qdlua/`. The old `tools/bigfile/` duplicate directory has been removed; all script extraction lives under `qdlua/`. A full asset pipeline (audio/models/textures/motion) is out of scope.
- `ghidra/` — Ghidra headless post-script that dumps every COM-instance method
  registration site (class registrars, game-control framework registrars and
  variable declarations) to `ghidra_*.tsv`. `ghidra/merge_registrars.py` joins
  that export with the static call census into per-class method tables. See
  `tools/ghidra/README.md`.
- `scan_method_tables.py` — reads the same method registrations straight from
  the executable, without Ghidra, for the retail and demo builds, including the
  ones the compiler inlined. Writes `out/method_tables_<build>.tsv` (class ID,
  class, registrar, method, handler); `--check docs/com-instance-methods.md`
  compares it with the generated document, `--find NAME` looks a method up and
  `--selftest` runs without the game:
  `py -3 tools/scan_method_tables.py <DetroitBecomeHuman.exe>`.

Planned:

- `evidence/` — helpers to import REA/Ghidra evidence into `docs/`.
