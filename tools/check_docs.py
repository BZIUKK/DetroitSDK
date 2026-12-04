#!/usr/bin/env python3
"""Doc drift check for DetroitSDK.

Flags documentation that has drifted from the code:

  * the current DBH version (from src/DBHook/src/core/dbh_version.h) is newer than the
    newest version any doc mentions, or is missing from docs/status.md;
  * a `src/`/`docs/`/`tools/`/`mods/`/`third_party/` path referenced in a doc or
    a tool's Python docstring does not exist in the tree;
  * the non-ASCII section sign glyph (U+00A7) appears in a doc (use "S25").

Exit code is non-zero if anything is flagged. Read-only: it never touches a
target binary or executes game code.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
VERSION_HEADER = REPO / "src" / "DBHook" / "src" / "core" / "dbh_version.h"
STATUS_DOC = REPO / "docs" / "status.md"

# Top-level directories whose relative paths a doc may cite.
PATH_ROOTS = ("src", "docs", "tools", "mods", "third_party")
# Only validate refs that look like a concrete file of a known kind.
PATH_RE = re.compile(
    r"\b(?:" + "|".join(PATH_ROOTS) + r")/[A-Za-z0-9_./-]+\.(?:md|cpp|h|S|py|txt|ps1|js|json|cmake)\b"
)
VERSION_RE = re.compile(r"\b(\d+)\.(\d+)\.(\d+)\b")
GLYPH = "\u00a7"

# Directories never scanned / never treated as repo paths.
SKIP_DIRS = {".git", "build", "out", "game", "__pycache__", ".vs"}


def code_version() -> str:
    text = VERSION_HEADER.read_text(encoding="utf-8", errors="replace")
    m = re.search(r'DBHOOK_VERSION_STRING\s+"([^"]+)"', text)
    if not m:
        sys.exit(f"error: could not read DBHOOK_VERSION_STRING from {VERSION_HEADER}")
    return m.group(1)


def doc_files() -> list[Path]:
    files: list[Path] = []
    for p in sorted(REPO.rglob("*.md")):
        parts = set(p.relative_to(REPO).parts)
        if parts & SKIP_DIRS:
            continue
        files.append(p)
    return files


def py_files() -> list[Path]:
    files: list[Path] = []
    for p in sorted((REPO / "tools").rglob("*.py")):
        parts = set(p.relative_to(REPO).parts)
        if parts & SKIP_DIRS:
            continue
        files.append(p)
    return files


def main() -> int:
    version = code_version()
    vtuple = tuple(int(x) for x in version.split("."))
    findings: list[str] = []

    newest_doc_version = (0, 0, 0)
    newest_doc_where = ""
    status_has_version = False
    status_text = STATUS_DOC.read_text(encoding="utf-8", errors="replace") if STATUS_DOC.exists() else ""
    if version in status_text:
        status_has_version = True

    for path in doc_files():
        rel = path.relative_to(REPO).as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")
        lines = text.splitlines()

        if GLYPH in text:
            for i, line in enumerate(lines, 1):
                if GLYPH in line:
                    findings.append(f"{rel}:{i}: uses the '{GLYPH}' glyph; use 'S<number>'")

        for i, line in enumerate(lines, 1):
            for ref in PATH_RE.findall(line):
                if not (REPO / ref).exists():
                    findings.append(f"{rel}:{i}: references missing path '{ref}'")

        for m in VERSION_RE.finditer(text):
            t = (int(m.group(1)), int(m.group(2)), int(m.group(3)))
            if t > newest_doc_version:
                newest_doc_version = t
                newest_doc_where = rel

    for path in py_files():
        rel = path.relative_to(REPO).as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")
        for i, line in enumerate(text.splitlines(), 1):
            for ref in PATH_RE.findall(line):
                if not (REPO / ref).exists():
                    findings.append(f"{rel}:{i}: references missing path '{ref}'")

    if not status_has_version:
        findings.append(f"{STATUS_DOC.relative_to(REPO).as_posix()}: does not mention the current version {version}")
    if newest_doc_version < vtuple:
        have = ".".join(str(x) for x in newest_doc_version)
        findings.append(
            f"docs lag the code: code is {version} but the newest version any doc "
            f"mentions is {have} (in {newest_doc_where})"
        )

    if findings:
        print(f"FAIL: {len(findings)} doc-drift finding(s) (code version {version}):\n")
        for f in findings:
            print(f"  {f}")
        return 1

    print(f"OK: docs are consistent (code version {version}; no missing paths, no glyph, version current).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
