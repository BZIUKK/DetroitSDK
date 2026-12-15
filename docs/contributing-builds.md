# Adding a game build

DBHook is keyed on the SHA-256 of `DetroitBecomeHuman.exe`. A build that is not
in the version database is **safe but inert**: the DLL loads, logs the unknown
hash, resolves no engine anchors and does nothing. Supporting another build means
adding a `TargetVersion` entry and testing it.

Contributions for new builds are especially welcome - the retail build and the
Steam demo are supported today.

## What you need

- The game executable from the build you want to support (retail Steam app
  1222140, demo app 1224230).
- A Windows machine that can build the repo and run the game.
- The build/test loop from the [README](../README.md).
- Optionally, REA or Ghidra for recovering anchors that moved. The existing
  tables in [`docs/script-model.md`](script-model.md) are the reference.

## 1. Identify the build

In PowerShell:

```
Get-FileHash game\DetroitBecomeHuman.exe -Algorithm SHA256
```

Run the game once with DBHook installed and confirm the log:

```
bootstrap: host sha256=<your hash>
bootstrap: unknown target (expected ECF52321...)
bootstrap: no version-database entry for this build; no engine anchors resolved (safe no-op).
```

If the hash matches an existing entry, no work is needed.

## 2. See what resolves

```
build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe
```

The tool hashes the executable, selects the matching `TargetVersion` entry and
prints each anchor with its RVA and signature result. It exits `0` only when
every anchor resolves by RVA and every signature is unique. With an unknown
build it prints `unknown target: no version-database entry for sha256=...` and
exits `1` - add an entry, then re-run to get the list of anchors that need work.
`verify_anchors` needs a local exe; CI builds it but does not run it.

## 3. Add the entry

Entries live in `src/DBHSDK/src/version_db.cpp`, in the `kTargets[]` array
(`constexpr TargetVersion kTargets[]`, around line 32). Copy the existing entry
and change:

- `sha256_hex` - the executable's SHA-256 hex (lookup is case-insensitive).
- `label` - a human-readable build label, shown in the DBHook banner.
- The `Anchor` values - each has `rva`, an IDA-style `aob` signature (`48 8B ??
  ...`) and `aob_offset` (bytes from the start of the match to the anchor).
  Data globals have no code signature; leave `aob` null and rely on `rva`.
- The numeric offsets (`runtime_scheduler_field_offset`,
  `luna_vm_state_count_offset`, `luna_vm_state_array_offset`, ...) when the
  structures moved.

Keep the existing entry. The table can hold several builds; `FindTargetVersion`
selects by hash, so a user with either build gets the matching anchors.

Rules that matter:

- **Prefer unique signatures.** If a signature matches more than once, the
  resolver returns `0` and the hook is skipped - hooking the wrong site is worse
  than not hooking. Extend the signature until it is unique.
- **Anchors are optional where the code says so.** For example `audio_post` and
  `seq_chunk_handler` may be absent; the corresponding feature then reports
  unavailable instead of failing the whole session.
- **Do not hardcode VAs.** Everything is `module_base + RVA`.
- **Thunk alignment is part of the anchor contract.** The mid-function
  `frame_task_advance` anchor (`dbh_task_thunk`) is entered by a jump with
  `RSP % 16 == 0`; that assumes the dispatcher prologue is
  `mov [rsp+0x10],rsi; push rdi; sub rsp,0x20`. The registrar and audio thunks
  are entered at function entries with `RSP % 16 == 8` and save seven and four
  registers respectively. If a new build changes one of those prologues
  (different pushes or `sub rsp`), the thunk will misalign the observer call and
  corrupt the stack - inspect the prologue in the disassembly before shipping
  the entry. The thunks declare their frames with `.seh_*` unwind metadata;
  keep it in sync if you change them.

## 4. Rebuild and verify

```
cmake --build build
build\bin\verify_anchors.exe game\DetroitBecomeHuman.exe
```

Aim for exit code `0`: every anchor resolved by RVA and every signature unique.
The 83 recon anchors are validated only for the default retail entry; for any
other build the tool prints `recon named anchors: skipped` and the named field
anchors are the acceptance set. Then run the game with the rebuilt DLL and check
`DBHook.log` for the new `bootstrap: using version entry '<label>'` line and a
healthy `DBHook: online. N hook(s), M plugin(s)` line.

Live checks worth doing before submitting:

- The mods load (`lua_bridge: scanned mods folder: ...`).
- `DBH.Game.Flow.GetSceneName()` reports the live scene in the log
  (`gamestate: live scene '...'`).
- A checkpoint loads from the pause menu and the game stays in the chapter.
- With `log_cppcalls=1`, engine calls are visible and no `guard:` recovery lines
  appear.

## 5. Named anchors (optional)

The 83 Phase-4 recon anchors (Lua C functions and `CppCall` targets) are not part
of `TargetVersion`; they are compiled into `verify_anchors` only, from
`tools/recon_named_anchors.cpp`, and are reached through `ReconNamedAnchors()`.
They drive no hooks. The table is retail-only, so `verify_anchors` skips it for
other entries. Update it only if you are also refreshing the reference tables; a
build entry does not require it.

## 6. Submit

Open a pull request containing:

- the `TargetVersion` entry (and any `version.h` change if the default target
  moved - usually it should not),
- the `verify_anchors` output (paste the summary),
- the `DBHook.log` banner and the live checks above,
- a note on which features you could and could not test.

Use the "New game build" issue template if you want help recovering anchors
before you have a complete entry. Include the exe SHA-256, the Steam build
number/date, the log banner and the `verify_anchors` output.

## Notes

- Unsupported builds are never destructive: the DLL resolves nothing and the
  game runs unmodified.
- A build with a different executable name or storefront needs more than a hash
  entry; open an issue first.
- Keep game files out of the PR. Do not attach the executable or extracted
  scripts.
