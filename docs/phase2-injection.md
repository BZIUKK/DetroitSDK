# Phase 2 — Injection & bootstrap

Status: **complete** (both injection paths verified live)
Date: 2026-10-15
Target SHA-256: `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`
Build: MinGW-w64 UCRT (gcc 16.1.0) + CMake + Ninja, `DBHSDK 0.2.0`

> **Current-state note:** the injection paths below are still current. The
> bootstrap, logging and shutdown details in section 4 and the Phase 2 sample
> logs in section 7 describe `DBHSDK 0.2.0` and are historical. Current runtime
> behaviour is in [`hooks.md`](hooks.md) and [`status.md`](status.md).

This document records how `DBHook.dll` gets into the game, the trade-offs behind
the two supported injection paths, and the evidence that both work on the
shipped Steam build. Nothing here hooks game code — Phase 2 only proves the
loader path and reads live engine state.

---

## 1. Deliverables

| Artifact | Path | Role |
|---|---|---|
| `DBHook.dll` | `build/bin/DBHook.dll` | The hook DLL: version-keyed bootstrap + optional read-only frame watch. |
| `DBHLauncher.exe` | `build/bin/DBHLauncher.exe` | Explicit injector (attach / launch / shutdown). |
| `DXGI_Helper.dll` | `build/bin/DXGI_Helper.dll` | Proxy for the game's own helper; seamless Steam launch. |
| `tools/install_proxy.ps1` | | Installs/uninstalls the proxy into the game directory. |

Build:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

---

## 2. Injection decision

Two mechanisms are built and verified. They are complementary, not redundant.

| | **Proxy DLL** (`DXGI_Helper.dll`) | **Launcher** (`DBHLauncher.exe`) |
|---|---|---|
| Trigger | Game loads `DXGI_Helper.dll` during startup | Explicit `CreateRemoteThread`+`LoadLibraryW` |
| User effort | None (launch from Steam as usual) | Run the launcher, or `--wait` then play |
| Touches game install | Yes (renames + drops 2 files in the game dir) | No |
| Timing | At the game's own HDR/display init | Fully caller-controlled |
| Admin rights | Needed if the install is under `Program Files` | No (same-user process) |
| Best for | Release / end users | Development & iteration |

**Chosen:** implement **both**. The launcher is the primary path during
development (no game files touched, instant re-inject after a rebuild); the
proxy is the shipping path (seamless for players). The plan's Phase 2 prompt
(proxy vs. launcher) is therefore answered: *proxy for users, launcher for us.*

---

## 3. Target facts (observed this phase)

### 3.1 The real install directory

A Steam launch runs the executable from the **Steam library**, not from the
repo's analysis copy:

| Path | SHA-256 of `DetroitBecomeHuman.exe` |
|---|---|
| `C:\Program Files (x86)\Steam\steamapps\common\Detroit Become Human\` | `ECF5…19C1CF` |
| `…\DetroitSDK\game\` (repo copy, used for Ghidra) | `ECF5…19C1CF` (**identical**) |

Both are the same build, so the version key covers either. **The proxy must be
installed into the Steam directory** (that is what a Steam launch loads);
`tools/install_proxy.ps1` resolves that path from the registry and falls back to
`…\game`.

### 3.2 `DXGI_Helper.dll` is loaded at startup (proxy viability)

Frida (REA, `local` device, attach to the live game) enumerated modules a few
seconds after launch:

```
dxgiHelperAlreadyLoaded: true
DXGI_Helper.dll @ 0x7ff9e8830000   (also steam_api64, mfc140, bink2w64, …)
```

So the helper is loaded during startup, before the first rendered frame — early
enough for a proxy to install the hook before gameplay. Its statically-observed
shape (Phase 0) is confirmed:

- one export: `IsWindowsSupportHDR`, ordinal 0 (by name only);
- imports `DXGI.DLL::CreateDXGIFactory`.

`objdump` disassembly of the export at RVA `0x1000` shows it takes **one**
integer argument (`mov %ecx,%edi`, later used as an adapter index in a
`CreateDXGIFactory` → `EnumAdapters` path) and returns `0/1`
(`movzbl %bl,%eax`). The proxy therefore forwards
`extern "C" int IsWindowsSupportHDR(unsigned int)`.

---

## 4. The bootstrap (DBHook, Phase 2 snapshot)

`DllMain` only spawns a worker thread; all work happens off the loader lock:

1. Truncate and open `DBHook.log` next to the DLL (one file per run; the Phase 2
   logger flushed per line).
2. Resolve the host module base and path (`GetModuleHandleW(nullptr)`).
3. Stream-hash the host executable (SHA-256) and look it up in the version DB.
   - Unknown hash → log a warning and stay idle (a safe no-op) — nothing is
     ever hardcoded to an absolute address.
4. At Phase 2, log `module_base + RVA` for each anchor
   (`base+0x5C40A0` etc.); current builds log the absolute resolved address and
   a `bootstrap: resolved anchors:` header.
5. At Phase 2, start the read-only **frame watch**: resolve
   `scheduler = *(*(base+0x2A171E8)+8)` and sample `scheduler[0]` (current FP
   task) and `scheduler[0x1564]` (frame counter) once a second. Current builds
   start it only when `frame_watch` / `DBH_FRAME_WATCH` is enabled (default off).
6. Expose `DBHook_RequestShutdown`, `DBHook_GetFrameCounter`, `DBHook_SdkVersion`
   for the launcher.

Addressing is always `module_base + RVA`; the runtime base (observed
`0x7ff760170000` on this machine) is never assumed.

### Version DB (`dbhsdk/version_db.h`)

First entries, keyed on the exe SHA-256:

| Anchor | RVA | Meaning |
|---|---|---|
| frame dispatcher | `0x5C40A0` | `FUN_1405c40a0` — 144-slot per-frame dispatcher |
| runtime ctx global | `0x2A171E8` | `DAT_142a171e8`; scheduler at `+0x8` |
| luna vm manager | `0x2A14978` | `DAT_142a14978`; `lua_State*` array at `+0x58` |
| gs vm service | `0x2A14110` | `DAT_142a14110` |
| gcp script event | `0x2A14358` | `DAT_142a14358` |
| cppcall handler | `0x549E90` | Luna `CppCall` dispatcher |

Phase 3 extends this with AOB signatures so entries tolerate small rebuilds.

---

## 5. Launcher usage

```
DBHLauncher                       # inject DBHook.dll into the running game
DBHLauncher --name <exe>          # pick a different image name
DBHLauncher --pid <n>             # inject into a specific pid
DBHLauncher --wait 60             # wait for the game, then inject
DBHLauncher --launch <game.exe>   # start suspended, inject, resume
DBHLauncher --shutdown <pid>      # ask DBHook to stop cleanly
DBHLauncher --list                # list processes
```

It resolves `LoadLibraryW` in the *target* by combining the remote
`kernel32.dll` base with the local export offset, and reads the local DLL's
export RVA straight from the file (no load) for `--shutdown`.

> Note: `--launch` spawns the game process itself, but this title's Steam DRM
> re-launches itself when started outside Steam, so the injected process may
> exit. For the Steam build prefer `--wait` (launch from Steam, inject on
> appearance) or the proxy.

---

## 6. Proxy install / uninstall

```
# game must be closed
powershell -ExecutionPolicy Bypass -File tools\install_proxy.ps1 install
powershell -ExecutionPolicy Bypass -File tools\install_proxy.ps1 uninstall
powershell -ExecutionPolicy Bypass -File tools\install_proxy.ps1 status
```

`install` renames the original `DXGI_Helper.dll` → `DXGI_Helper_orig.dll`,
drops in the proxy, and copies `DBHook.dll` alongside. `uninstall` restores the
original byte-for-byte (verified: SHA-256 returns to
`6E5F80E9…6F2372`).

---

## 7. Evidence (live, Phase 2)

**Launcher path (Phase 2 sample)** — inject into a running game (`pid 15144`), `DBHook.log`:

```
DBHook loaded. sdk=0.2.0 target=DetroitBecomeHuman.exe
DBHook: pid=15144 base=0x7ff760170000
bootstrap: host sha256=ecf52321921387e683904e089082d76b973326fc093af14e524056715519c1cf
bootstrap: using version entry 'DetroitBecomeHuman.exe Steam 01.00 (ICE 8.0.4.Fix retail)'
  frame dispatcher      : base+0x5C40A0 = 0x7ff7607340a0
  runtime ctx global    : base+0x2A171E8
  ...
DBHook: online (frame watch running; hooks land in Phase 3).
frame-watch: online. scheduler=0x80021c80 frame=3671 curTask=21
```

**Independent cross-check:** the Frida recon read the same scheduler object from
outside (`sched=0x80021c80`) and confirmed the frame counter advances
(`frameCount 981 → 1215 → … → 2478`). DBHook's frame watch and Frida agree on
the object identity.

**Proxy path** — install into the Steam dir, launch from Steam. Modules loaded:
`DXGI_Helper.dll` (proxy), `DBHook.dll`, `DXGI_Helper_orig.dll`.

`DBHProxy.log`:

```
DXGI_Helper proxy attached (pid=8024)
DXGI_Helper proxy: loaded …\DBHook.dll @ 00007ff95eba0000
forwarding IsWindowsSupportHDR -> …\DXGI_Helper_orig.dll @ 00007ff9e68f1000
```

`DBHook.log`: host SHA matched (no "unknown target" warning) and the frame watch
came online (`frame=… curTask=21`).

**Clean exit (Phase 2):** a normal game close triggered `DLL_PROCESS_DETACH` →
`DBHook: shutting down.`; an explicit `DBHLauncher --shutdown <pid>` produced
`frame-watch: stopped cleanly.` + `DBHook: shutting down.` Current builds
deliberately do nothing on `DLL_PROCESS_DETACH`; teardown runs only through
`DBHook_RequestShutdown` / `DBHLauncher --shutdown`, and the shutdown line now
includes the hook/event statistics.

**Install restored:** after the test, the Steam directory was returned to its
original state (original `DXGI_Helper.dll` hash confirmed, no `DBHook.dll`,
no logs).

### Phase 2 exit criterion

> `DBHook.dll` loads on game start, writes a versioned log line, exits clean.

Met via **both** paths (proxy = "on game start"; launcher = on demand), with a
version-keyed bootstrap and a clean shutdown. ✅

---

## 8. Limitations & hand-off to Phase 3

- **No hooks yet.** The frame watch is read-only polling; the dispatcher is not
  patched. Real frame/event taps (MinHook, CFG-aware) are Phase 3.
- **Frame watcher is a polling sampler.** `curTask` is a snapshot, not every
  task visit; it proves liveness, not ordering. Phase 3's dispatcher hook
  supplies per-task events.
- **Proxy timing is confirmed for this build only.** It rests on
  `DXGI_Helper.dll` being loaded at startup, observed once. Re-check on any exe
  change (the version DB is the guard).
- **Admin for Program Files.** If the Steam library lives under `Program Files`,
  installing the proxy needs an elevated shell.
- **CFG.** `GuardCFFunctionTable = 0` (Phase 0) — CFG is not effectively
  enforced, but Phase 3 still uses CFG-aware trampolines as a matter of policy.
- **`--launch` is unreliable for this title** because Steam DRM re-launches the
  process; use `--wait`/attach or the proxy.
