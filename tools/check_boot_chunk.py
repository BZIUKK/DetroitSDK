"""Structurally validate the embedded Lua chunks.

Checks the things that would actually break the bridge: unbalanced block
keywords and unbalanced brackets/quotes outside strings and comments. Not a
full Lua parser - a tripwire for a mistyped chunk - so it runs without a Lua
toolchain. CI additionally runs `luac -p` on the same files.

Also cross-checks the native binding list: every `get('name')` in boot.lua
must have an `X(name, fn)` entry in lua_api.inc, and vice versa.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_CHUNKS = [
    ROOT / "src" / "DBHook" / "lua" / "boot.lua",
    ROOT / "src" / "DBHook" / "lua" / "mod_env.lua",
]
API_INC = ROOT / "src" / "DBHook" / "src" / "lua" / "lua_api.inc"

BLOCK_OPEN = {"function", "if", "for", "while"}


def strip_code(line):
    """Remove comments and string bodies so keyword scanning is safe."""
    res = []
    j = 0
    while j < len(line):
        c = line[j]
        if c == "-" and line[j:j + 2] == "--":
            break
        if c in "\"'":
            q = c
            j += 1
            while j < len(line) and line[j] != q:
                if line[j] == "\\":
                    j += 1
                j += 1
            j += 1
            res.append("STR")
            continue
        res.append(c)
        j += 1
    return "".join(res)


def check_chunk(path, chunk):
    lines = chunk.split("\n")
    depth = 0
    issues = []
    expect_close = []

    for ln, raw in enumerate(lines, 1):
        code = strip_code(raw)
        for tok in re.findall(r"[A-Za-z_]+|[(){}\[\]]", code):
            if tok in "(){}[]":
                depth += 1 if tok in "({[" else -1
                if depth < 0:
                    issues.append(f"line {ln}: unbalanced '{tok}'")
                    depth = 0
            elif tok in BLOCK_OPEN:
                expect_close.append((ln, tok))
            elif tok == "end":
                if not expect_close:
                    issues.append(f"line {ln}: 'end' with nothing open")
                else:
                    expect_close.pop()
            elif tok == "repeat":
                expect_close.append((ln, "repeat"))
            elif tok == "until":
                if expect_close and expect_close[-1][1] == "repeat":
                    expect_close.pop()

    print(f"{path.name}: {len(chunk)} bytes, {len(lines)} lines")
    print(f"  bracket depth at EOF: {depth} (want 0)")
    if expect_close:
        print("  UNCLOSED blocks:")
        for ln, kw in expect_close:
            print(f"    line {ln}: {kw}")
    else:
        print("  blocks: balanced")
    for x in issues:
        print("  ISSUE:", x)
    return depth == 0 and not expect_close and not issues


def check_api_bindings(boot_path):
    """Every get('x') in boot.lua has an X(x, fn) entry, and vice versa."""
    boot = boot_path.read_text(encoding="utf-8")
    wanted = set(re.findall(r"get\('([^']+)'\)", boot))
    declared = set(re.findall(r"^X\(([A-Za-z0-9_]+),", API_INC.read_text(encoding="utf-8"),
                              flags=re.MULTILINE))
    missing = sorted(wanted - declared)
    unused = sorted(declared - wanted)
    print(f"api bindings: {len(wanted)} requested, {len(declared)} declared")
    if missing:
        print("  MISSING from lua_api.inc:", ", ".join(missing))
    if unused:
        print("  DECLARED but not requested:", ", ".join(unused))
    return not missing and not unused


def main():
    paths = [Path(arg) for arg in sys.argv[1:]] or DEFAULT_CHUNKS
    ok = True
    for path in paths:
        chunk = path.read_text(encoding="utf-8")
        ok = check_chunk(path, chunk) and ok
    if not sys.argv[1:]:
        ok = check_api_bindings(DEFAULT_CHUNKS[0]) and ok
    print("RESULT: OK" if ok else "RESULT: FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
