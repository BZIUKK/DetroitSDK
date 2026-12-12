# Documentation index

Three kinds of documents live here. Read the **living** set for how the project
works today; treat **reference** docs as lookup tables; **history** is kept for
provenance and is not current.

## Start here

| Document | For |
|---|---|
| [`../README.md`](../README.md) | what the project is, build, run, mods |
| [`status.md`](status.md) | current build, phase state, open work, limitations |
| [`modding.md`](modding.md) | writing, debugging and installing mods (points at the shipped mods) |
| [`contributing-builds.md`](contributing-builds.md) | adding another game build to the version DB |

## Living documents

| Document | For |
|---|---|
| [`hooks.md`](hooks.md) | hook framework: hook set, detours, guard, plugin ABI, mod loader |
| [`audio-hooks.md`](audio-hooks.md) | audio paths: script filter, native post hook, event hashing |
| [`qdlua-tool.md`](qdlua-tool.md) | QDLuaTool: extract, decompile, disassemble, recompile, inject |
| [`sequence-patch.md`](sequence-patch.md) | mod-owned SEQUENCE patches |
| [`controller-glyphs.md`](controller-glyphs.md) | `iControllerType` glyph switch and the PlayStation Buttons mod |
| [`freecam-freeze.md`](freecam-freeze.md) | freecam freeze note |

## Reference

| Document | For |
|---|---|
| [`dbh-namespace.md`](dbh-namespace.md) | the `DBH` Lua API reference |
| [`lua-api-surface.md`](lua-api-surface.md) | observed Lua-visible `CppCall`/engine API surface |
| [`com-instance-surface.md`](com-instance-surface.md) | `GetCI`/COM instance classes, IDs and CI method census |
| [`script-model.md`](script-model.md) | recovered scripting/frame model and name-to-RVA tables |
| [`bigfile-scripts.md`](bigfile-scripts.md) | `BigFile` format and shipped-script extraction |
| [`DBHook.ini.example`](DBHook.ini.example) | runtime configuration keys |

## History (not current)

| Document | For |
|---|---|
| [`history/DetroitSDK-Plan.md`](history/DetroitSDK-Plan.md) | original plan, decisions, target fingerprint, risks |
| [`history/phase0-baseline.md`](history/phase0-baseline.md) | tooling baseline at the start of the project |
| [`history/phase2-injection.md`](history/phase2-injection.md) | injection paths + Phase 2 bootstrap snapshot |
| [`history/code-audit.md`](history/code-audit.md) | full-repository audit from an earlier revision |
| [`history/phase3-journal.md`](history/phase3-journal.md) | dated engineering journal (S1-S26) |
| [`history/qdlua-defect-journal.md`](history/qdlua-defect-journal.md) | dated QDLuaTool decompiler defect analyses (S13.x) |

## Conventions

- **Cite the code.** A behavioural claim must name a symbol or a `path:line`
  that exists under `src/`. Binary claims carry the target SHA-256 from
  [`status.md`](status.md).
- **Section refs are ASCII.** Use `S25` or `S3.4`, never the section-sign glyph.
- **State vs history.** Current state goes in `status.md`; dated sessions and
  superseded findings go under `history/`.
- **Run the drift check:** `python tools/check_docs.py` (`py -3` on Windows)
  flags docs that mention a version, `docs/` path, or `src/` path the tree no
  longer has.
