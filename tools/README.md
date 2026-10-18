# tools/

Offline helper tools:

- `pe_report.py` — dependency-free PE report (sections, data dirs, imports, TLS,
  Rich header). Read-only; never executes the target.
- `lua51_lundump.py` — Lua 5.1 bytecode parser (used for `@luna.lua` and the
  scripts extracted from `BigFile`). Exposes a `Lundump`/`Proto` parse API plus a
  CLI that prints a chunk's prototype tree and string/number constants.
- `lua51_disasm.py` — Lua 5.1 bytecode **disassembler** (clean-room, built on the
  parser above). Prints `pc OPCODE args` with resolved constants, upvalue names and
  `GETGLOBAL`/`LOADK`/`GETTABLE` comments; `--filter`/`--path`/`--depth` select a
  subtree, so one runtime function (e.g. `--path 0.17`) can be read on its own.
- `lua51_decomp.py` — Lua 5.1 bytecode **decompiler** (clean-room, built on the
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
  game directory (`install` / `uninstall` / `status`).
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
- `bigfile/` — read-only `QUANTICDREAMTABINDEX` (`BigFile_PC.idx`) reader scoped
  to **extracting the game's Luna scripts**. `bigfile.py` parses the index and
  reads/by-type-lists/scans resources; `extract_lua.py` walks the script
  containers, finds every embedded Lua 5.1 chunk and dumps or writes it;
  `script_api.py` builds the name index and decodes the static `CppCall`
  surface (method, arity, argument shape) for correlation against the live
  census. A full asset pipeline is out of scope. See `tools/bigfile/README.md`
  and `docs/bigfile-scripts.md`.

Planned:

- `evidence/` — helpers to import REA/Ghidra evidence into `docs/`.
