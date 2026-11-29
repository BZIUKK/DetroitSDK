# Phase 0 — Tooling & baseline

> **Historical document.** This baseline describes the project at the start of
> Phase 0 and is not current. See [`../status.md`](../status.md) for the current
> build and open work.

Status: **complete** (see `docs/status.md`)
Date: 2026-10-15
Target: Detroit: Become Human, Steam build, x64, offline single-player

This document records the verified Phase 0 baseline. Everything below is
**observed** on the developer machine unless marked inferred.

---

## 1. Version key (target fingerprint)

| Fact | Value |
|---|---|
| Executable | `game/DetroitBecomeHuman.exe` |
| Size | 57,986,328 bytes |
| **SHA-256** | `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF` |
| Title ID | `INTER_3` (`runtime.ini`) |
| Application version | `01.00` (`runtime.ini`) |
| Engine build path (from crash dump) | `D:\BuildAgent\work\3c4d2effe4c6ad00\Release\8.0.4.Fix\ICE\output\x64\Retail\DetroitBecomeHumanSteamRetail.pdb` |

The SHA-256 is the version key. All AOB signatures and RVA offsets in the SDK
are keyed to it (see `docs/status.md` for phase state).

`runtime.ini` languages: ENG;JPN;POL;RUS;FRE;ITA;GER;SPA;POR;ARA;BRA;MEX (text
adds DUT;DAN;FIN;NOR;SWE;GRE;CZE;HUN;TUR;CRO;CHI;KOR).

---

## 2. Machine toolchain inventory (verified)

| Tool | Status | Notes |
|---|---|---|
| REA (`rea-agents` 6.5.0) | ✅ CLI | Drives Ghidra headless; see S3 |
| Ghidra 12.1.4 | ✅ | `C:\ghidra_12.1.4_PUBLIC`, `analyzeHeadless.bat` present, native decompiler `win_x86_64` |
| JDK 25 (Temurin) | ✅ | `C:\Program Files\Eclipse Adoptium\jdk-25.0.4.101-hotspot` |
| Frida | ✅ | `local` device present; 80 processes visible |
| Python | ✅ 3.14.7 | `python` / `py -3` |
| CMake | ✅ | msys64 UCRT64 `cmake.exe` |
| Ninja | ✅ | `C:\msys64\ucrt64\bin\ninja.exe` |
| Git | ✅ | `C:\Program Files\Git\cmd\git.exe` |
| MinGW-w64 gcc/g++ | ✅ 16.1.0 | `C:\msys64\ucrt64\bin` |
| **Visual Studio 2022 / MSVC** | ❌ **absent** | no `cl.exe`, no `vswhere`, no VS install dirs |
| **Windows SDK** | ❌ **absent** | `C:\Program Files (x86)\Windows Kits` empty |
| **vcpkg** | ❌ absent | plan expected vcpkg deps |
| clang / LLVM | ❌ absent | |

> ⚠️ The original plan (`docs/history/DetroitSDK-Plan.md`) assumed VS 2022 + vcpkg.
> Neither is installed.
>
> **Decision (user, 2026-10-15): proceed with the installed MinGW-w64**
> (UCRT). No VS 2022 install. MinHook works on x64 under MinGW; the proxy-DLL
> ABI caveat is tracked in S6.

---

## 3. REA / Ghidra status

- `GHIDRA_INSTALL_DIR=C:\ghidra_12.1.4_PUBLIC` is set at the **User** scope.
- The **REA CLI** resolves Ghidra as **available** (version 12.1.4, all 9 checks
  green).
- The **REA MCP server** now also reports Ghidra **available** after re-probing.
  An explicit `environment` block (`GHIDRA_INSTALL_DIR`, `JAVA_HOME`,
  `REA_GHIDRA_STARTUP_TIMEOUT_MS`) was added to
  `~/.config/opencode/opencode.jsonc` so the setting is deterministic.
- **Timeout:** REA's default Ghidra deadline is **330 s**
  (`REA_GHIDRA_STARTUP_TIMEOUT_MS`). A 59 MB executable exceeds it and fails with
  `provider_timeout` / "Ghidra startup deadline elapsed" even though import
  succeeds. Raised to **3,600,000 ms (60 min)** for this target.
- Windows-Ghidra P0 supports read/xref/decompile/search operations, but
  **rejects annotation/database mutation** (`annotate_native_function`,
  `set_address_name`) as `unsupported_host`. Analyst notes therefore live in
  `docs/`, not in the Ghidra database.
- `inspect_binary_layout` is **not** a Ghidra operation; on this host it
  auto-selects the Linux-only `pwntools-elf` provider and fails for PE. Use
  Ghidra `list_segments` / `inspect_native_load_image` instead.

**Workflow in effect:** the first expensive Ghidra import+analysis is driven
through the REA CLI with a persistent snapshot at
`analysis/DBH_ECF52321.snapshot`; later opens load that snapshot instead of
re-analyzing.

### Observed exe imports (from Ghidra import log)

`STEAM_API64, WINHTTP, MSVCP140, MFC140, KERNEL32, USER32, GDI32, ADVAPI32,
SHELL32, SHLWAPI, OLE32, OLEAUT32, VCRUNTIME140, api-ms-win-crt-{*}, BINK2W64,
VULKAN-1, DINPUT8, WS2_32, LIBEXPAT, WINMM, LIBPAD, LIBSCEPAD, SETUPAPI,
CRYPT32, WLDAP32, NORMALIZ`.
Language auto-detected: `x86:LE:64:default:windows`. TLS callbacks present
(consistent with the plan's `.tls` note). `bink2w64.dll`, `libexpat.dll`,
`libpad.dll`, `libScePad.dll`, `steam_api64.dll` are in the game directory.

### Executable image layout (independent PE parse, `tools/pe_report.py`)

- PE32+, x64, **GUI** subsystem, image base `0x140000000`,
  entry point `0x14388e310`, 10 sections, MSVC Rich header.
- Sections: `.text` RX, `.rdata`, `.data` RW, `.pdata` (exceptions), **`.gfids`**,
  **`.tls`**, `_RDATA`, a large `.rsrc` (~11.6 MB), `.reloc`,
  `.bind` (RX — bound-imports table).
- Data dirs present: Import, Resource, Exception, BaseReloc, Debug, **TLS**,
  **LoadConfig** (SEH/CFG metadata), IAT. No Export dir.
- **Hardening (LoadConfig, observed):** `GuardFlags = 0x00000100`
  (`CF_INSTRUMENTED`) but **`GuardCFFunctionTable = 0`, `count = 0`** and
  `.gfids` is only 68 bytes (~13–17 entries), with `SEHandlerTable = 0`.
  *Interpretation:* the binary was linked `/guard:cf` but has no populated CF
  function table, so **CFG is not effectively enforced** for this module —
  indirect-call hooks are low-risk. `/GS` is on (`SecurityCookie = 0x1421df0c0`).
  Re-verify at runtime (Phase 2) before relying on it.
- **TLS callbacks:** `0x140d5fb44`, `0x140d5fba4` — code that runs before the
  entry point (Phase 2 must account for it).
- No delay-import table. `DXGI_Helper.dll` is **not** statically imported → it is
  loaded dynamically (the exe contains the string `DXGI_Helper`), consistent with
  HDR capability detection.

### DXGI_Helper.dll (proxy-DLL candidate, Phase 2)

- SHA-256 `6e5f80e98cfee7d8582f7cfc6a9be9152a7f4bbd53add68aaaa826871d6f2372`,
  11,264 bytes, x64.
- Imports `DXGI.DLL::CreateDXGIFactory`; exports `IsWindowsSupportHDR`.
- Tiny, single-purpose helper — inspect further in Phase 2 to confirm it is
  actually loaded by the game before considering a proxy DLL.


---

## 4. Container (for script extraction)

| File | Size |
|---|---|
| `BigFile_PC.idx` | 10,465,049 |
| `BigFile_PC.dep` | 26,030,856 |
| `BigFile_PC.dat` | 2,147,476,704 |
| `BigFile_PC.d01`–`.d29` | ≈ 2.0–2.15 GB each |

Both `.idx` and `.dep` begin with the 20-byte magic `QUANTICDREAMTABINDEX`
followed by a little-endian `u32` (`0x00000012` = 18). Filenames are not stored
in plaintext (ID/hash-addressed). Full parsing is deferred; the project's only
container scope is **extracting the game's Lua scripts** (see
`docs/history/DetroitSDK-Plan.md`).

---

## 5. Build baseline

Repository scaffold created (Phase 0 S4 exit criterion):

```
CMakeLists.txt          toolchain-agnostic (MinGW-w64 UCRT verified; MSVC path retained)
src/DBHook/             DBHook.dll — loader skeleton, writes DBHook.log
src/DBHSDK/             DBHSDK static lib + dbhsdk/version.h (holds version key)
tools/ mods/ docs/ analysis/ game/
third_party/minhook/    MinHook vendored (BSD-2) as a static library
```

> There is intentionally **no `vcpkg.json`**: MinHook is vendored under
> `third_party/`, and no other third-party dependency is used, so a package
> manager would only pull a conflicting second copy of MinHook.

**Verified build (MinGW-w64 UCRT, Release):**

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
→ build/bin/DBHook.dll  (754,601 bytes)
```

`DBHook.dll` currently only writes a versioned line to `DBHook.log` next to the
DLL. No hooks, signatures, or Lua yet.

---

## 6. Decisions (resolved)

1. **Build toolchain.** MSVC/VS 2022 and vcpkg are absent. **Decision:** proceed
   with the installed MinGW-w64 UCRT (user-approved, 2026-10-15); the CMake
   project keeps an MSVC path, but only MinGW is verified. The two
   assembly-thunk hooks in `thunks.S` are GNU-assembler only and are not built
   on MSVC.
2. **REA MCP Ghidra.** Resolved: after an opencode restart with the config
   `environment` block, both the REA CLI and MCP report Ghidra available.

---

## 7. Phase 0 checklist

- [x] Record exe SHA-256 as version key.
- [x] Confirm Frida dynamic path on Windows.
- [x] Scaffold repo; empty solution builds (`DBHook.dll`).
- [x] Confirm container magic.
- [x] Ghidra available in REA MCP (and CLI).
- [x] `open_binary` on exe via MCP/CLI; save analysis snapshot
      (`analysis/DBH_ECF52321.snapshot`).
