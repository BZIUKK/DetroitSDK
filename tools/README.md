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

Planned:

- `bigfile/` — `QUANTICDREAMTABINDEX` (`BigFile_PC.idx`/`.dep`) reader, and
  later a catalog builder for the deferred DBMod asset loader.
- `evidence/` — helpers to import REA/Ghidra evidence into `docs/`.
