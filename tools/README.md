# tools/

Offline helper tools:

- `pe_report.py` — dependency-free PE report (sections, data dirs, imports, TLS,
  Rich header). Read-only; never executes the target.
- `lua51_lundump.py` — Lua 5.1 bytecode parser (used for `@luna.lua`).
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

Planned:

- `bigfile/` — `QUANTICDREAMTABINDEX` (`BigFile_PC.idx`/`.dep`) reader, scoped to
  **extracting the game's Luna scripts** (to learn the engine's intended API and
  whether scripts can be overridden). A full asset pipeline is out of scope; see
  `docs/DetroitSDK-Plan.md` §4 Follow-on.
- `evidence/` — helpers to import REA/Ghidra evidence into `docs/`.
