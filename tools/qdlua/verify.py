#!/usr/bin/env python3
"""verify - prove that a rebuilt Lua chunk is equivalent to the shipped one.

Two checks, both needed before a chunk is shipped through script substitution:

`verify ORIGINAL.luac REBUILT.luac`
    Parses both chunks, flattens the prototype tree and pairs prototypes:
    first by identical instruction stream, then by shape
    `(numparams, is_vararg, nups, len(code))` in tree order. For each pair it
    compares code, constants, local-variable names/ranges, upvalues and header
    fields. Source names, line tables and constant-table order are not
    semantic, so they are reported separately.

    Exit code: 0 by default (the report is the output). `--strict` returns 1
    when any prototype differs or cannot be paired, which is the right mode
    when the recompile is supposed to be instruction-identical.

`roundtrip CHUNK.luac [--out DIR]`
    Decompiles the chunk, recompiles the source with the game's float-ABI
    `build/luac-float/luac.exe`, decompiles again and diffs the two sources.
    A clean round trip is the practical test that the decompiler is faithful
    enough to rebuild a shipped script. Exit code 1 on any diff.

Usage:
    py -3 tools/qdlua/verify.py verify orig.luac rebuilt.luac
    py -3 tools/qdlua/verify.py verify orig.luac rebuilt.luac --strict
    py -3 tools/qdlua/verify.py roundtrip mods/SomeMod/chunk.luac
    py -3 tools/qdlua/verify.py roundtrip chunk.luac --json
"""
from __future__ import annotations

import argparse
import difflib
import json
import os
import subprocess
import sys
import tempfile

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
for _p in (_HERE, _REPO):
    if _p not in sys.path:
        sys.path.insert(0, _p)

from lua51_lundump import Lundump, Proto    # noqa: E402
from lua51_disasm import OPCODES, disasm    # noqa: E402

_CLOSURE = next(i for i, (name, _mode) in enumerate(OPCODES) if name == "CLOSURE")
_CALL = next(i for i, (name, _mode) in enumerate(OPCODES) if name == "CALL")

LUAC_CANDIDATES = (
    os.path.join(_REPO, "build", "luac-float", "luac.exe"),
    os.path.join(_REPO, "build", "luac-float", "luac"),
    os.path.join(_REPO, "build", "luac", "luac.exe"),
    os.path.join(_REPO, "build", "luac", "luac"),
)


# ---------------------------------------------------------------- chunk model

def load(path: str) -> Proto:
    with open(path, "rb") as f:
        data = f.read()
    root = Lundump(data, 0).parse()
    # Shipped game chunks are wrapped in `CLOSURE 0 0; CALL 0 1 1; RETURN`
    # (the loader executes the closure). luac-float emits the main function
    # directly, so strip the wrapper before comparing the two trees. The CALL
    # must be checked too: `local function g() ...` compiles to a short main
    # chunk that also starts with CLOSURE.
    code = root.code
    if (root.protos and 3 <= len(code) <= 4
            and (code[0] & 0x3F) == _CLOSURE
            and (code[1] & 0x3F) == _CALL
            and ((code[1] >> 6) & 0xFF) == 0):
        root = root.protos[0]
    return root


def flatten(root: Proto):
    """Every prototype with a stable tree path (`root`, `root.0`, ...), in
    definition order (the compiler keeps nested prototypes in source order)."""
    out = []

    def walk(proto: Proto, path: str):
        out.append((path, proto))
        for i, child in enumerate(proto.protos):
            walk(child, f"{path}.{i}")

    walk(root, "root")
    return out


def signature(proto: Proto):
    return (proto.numparams, proto.is_vararg, proto.nups, len(proto.code))


def pair_prototypes(orig, rebuilt):
    """Align the two prototype lists by encouraging equal signatures.

    Added/removed functions (a mod's helper closure) shift the tree, so a
    positional zip is wrong. `difflib` on the signature sequence finds the
    common subsequence and leaves edited functions inside `replace` blocks,
    which are then paired in order.
    """
    sig_a = [signature(p) for _path, p in orig]
    sig_b = [signature(p) for _path, p in rebuilt]
    matcher = difflib.SequenceMatcher(None, sig_a, sig_b, autojunk=False)

    pairs = []
    only_a = []
    only_b = []
    for tag, i1, i2, j1, j2 in matcher.get_opcodes():
        if tag == "equal":
            for k in range(i2 - i1):
                pa, pb = orig[i1 + k], rebuilt[j1 + k]
                how = "code" if pa[1].code == pb[1].code else "shape"
                pairs.append((pa[0], pa[1], pb[0], pb[1], how))
            continue
        if tag == "delete":
            only_a.extend(orig[i1:i2])
            continue
        if tag == "insert":
            only_b.extend(rebuilt[j1:j2])
            continue
        # replace: pair in order, leftover prototypes are unmatched
        n = min(i2 - i1, j2 - j1)
        for k in range(n):
            pa, pb = orig[i1 + k], rebuilt[j1 + k]
            pairs.append((pa[0], pa[1], pb[0], pb[1], "shape"))
        only_a.extend(orig[i1 + n:i2])
        only_b.extend(rebuilt[j1 + n:j2])

    pairs.sort(key=lambda item: _natural(item[0]))
    return pairs, only_a, only_b


def _natural(path: str):
    return [int(part) if part.isdigit() else part for part in path.split(".")]


# ---------------------------------------------------------------- comparisons

def const_view(proto: Proto):
    return [f"{kind}:{value}" for kind, value in proto.consts]


def compare(pair, show_diff):
    path_a, a, path_b, b, how = pair
    diffs = []

    for field in ("numparams", "is_vararg", "nups", "maxstack"):
        va, vb = getattr(a, field), getattr(b, field)
        if va != vb:
            diffs.append(f"{field}: {va} -> {vb}")

    if a.code != b.code:
        diffs.append(f"code: {len(a.code)} -> {len(b.code)} instructions")

    ca, cb = const_view(a), const_view(b)
    if ca != cb:
        if sorted(ca) == sorted(cb):
            diffs.append(f"consts: same {len(ca)} values, different order")
        else:
            diffs.append(f"consts: {len(ca)} -> {len(cb)} entries "
                         f"({len(set(ca) - set(cb))} removed, {len(set(cb) - set(ca))} added)")

    la = [name for name, _s, _e in a.locvars]
    lb = [name for name, _s, _e in b.locvars]
    if la != lb:
        diffs.append(f"locvars: names {len(la)} -> {len(lb)}")

    if a.upvalues != b.upvalues:
        diffs.append(f"upvalues: {a.upvalues} -> {b.upvalues}")

    if sorted(la) == sorted(lb) and la == lb and a.locvars != b.locvars:
        # same names, shifted pc ranges: a consequence of inserted instructions
        diffs.append("locvars: same names, shifted pc ranges")

    text = None
    if show_diff and a.code != b.code:
        da = disasm(a)
        db = disasm(b)
        text = list(difflib.unified_diff(da, db,
                                         fromfile=f"{path_a} (original)",
                                         tofile=f"{path_b} (rebuilt)",
                                         lineterm="", n=3))
    return {"original": path_a, "rebuilt": path_b, "matched_by": how,
            "diffs": diffs, "diff": text}


# ---------------------------------------------------------------- commands

def luac_path():
    override = os.environ.get("DBH_LUAC")
    if override:
        return override
    for candidate in LUAC_CANDIDATES:
        if os.path.exists(candidate):
            return candidate
    return None


def cmd_verify(args) -> int:
    orig = flatten(load(args.original))
    rebuilt = flatten(load(args.rebuilt))
    pairs, only_a, only_b = pair_prototypes(orig, rebuilt)

    results = [compare(p, args.diff) for p in pairs]
    changed = [r for r in results if r["diffs"]]
    by_shape = [r for r in results if r["matched_by"] == "shape"]

    print(f"original : {args.original}  ({len(orig)} prototypes)")
    print(f"rebuilt  : {args.rebuilt}  ({len(rebuilt)} prototypes)")
    print(f"paired   : {len(pairs)}  ({len(pairs) - len(by_shape)} by code, "
          f"{len(by_shape)} by shape)")
    print(f"changed  : {len(changed)}")
    if only_a:
        print(f"only in original: {', '.join(p for p, _ in only_a)}")
    if only_b:
        print(f"only in rebuilt : {', '.join(p for p, _ in only_b)}")

    shown = 0
    for result in changed:
        if args.max and shown >= args.max:
            print(f"... {len(changed) - shown} more changed prototypes "
                  f"(use --max to raise the limit)")
            break
        shown += 1
        print(f"\n[{result['original']} <-> {result['rebuilt']}] "
              f"matched by {result['matched_by']}")
        for line in result["diffs"]:
            print(f"  {line}")
        if result["diff"]:
            for line in result["diff"]:
                print(f"  {line}")

    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({
                "original": args.original,
                "rebuilt": args.rebuilt,
                "prototypes": {"original": len(orig), "rebuilt": len(rebuilt)},
                "paired": len(pairs),
                "matched_by_code": len(pairs) - len(by_shape),
                "matched_by_shape": len(by_shape),
                "changed": len(changed),
                "only_original": [p for p, _ in only_a],
                "only_rebuilt": [p for p, _ in only_b],
                "prototypes_detail": [{k: r[k] for k in
                                       ("original", "rebuilt", "matched_by", "diffs")}
                                      for r in changed],
            }, f, indent=2)
        print(f"\njson -> {args.json}")

    if args.strict and (changed or only_a or only_b):
        return 1
    if only_a and only_b:
        # unmatched on both sides: the trees do not correspond one-to-one
        return 1
    return 0


def decompile_file(path: str) -> str:
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        "lua51_decomp", os.path.join(_HERE, "lua51_decomp.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    with open(path, "rb") as f:
        return mod.decompile(f.read(), 0, mod.Options())


def cmd_roundtrip(args) -> int:
    luac = luac_path()
    if not luac:
        print("roundtrip error: luac-float not found; run tools/build_luac_float.ps1")
        return 1

    work = args.out or tempfile.mkdtemp(prefix="qdlua-rt-")
    os.makedirs(work, exist_ok=True)
    base = os.path.splitext(os.path.basename(args.chunk))[0]
    src1 = os.path.join(work, base + ".first.lua")
    src2 = os.path.join(work, base + ".second.lua")
    rebuilt = os.path.join(work, base + ".rebuilt.luac")

    text1 = decompile_file(args.chunk)
    with open(src1, "w", encoding="utf-8", newline="\n") as f:
        f.write(text1)

    proc = subprocess.run([luac, "-o", rebuilt, src1],
                          capture_output=True, text=True)
    if proc.returncode != 0:
        print(f"roundtrip error: recompile failed\n{proc.stderr}")
        return 1

    text2 = decompile_file(rebuilt)
    with open(src2, "w", encoding="utf-8", newline="\n") as f:
        f.write(text2)

    diff = list(difflib.unified_diff(text1.splitlines(), text2.splitlines(),
                                     fromfile="first pass", tofile="second pass",
                                     lineterm="", n=args.context))
    print(f"chunk    : {args.chunk}  ({os.path.getsize(args.chunk)} bytes)")
    print(f"rebuilt  : {rebuilt}  ({os.path.getsize(rebuilt)} bytes)")
    print(f"work dir : {work}")
    if diff:
        print(f"round trip differs: {sum(1 for d in diff if d[:1] in '+-' and d[:3] not in ('+++', '---'))} lines")
        for line in diff:
            print(line)
        return 1
    print("round trip clean: decompile -> luac -> decompile is identical")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("verify", help="compare a rebuilt chunk with the shipped one")
    p.add_argument("original")
    p.add_argument("rebuilt")
    p.add_argument("--strict", action="store_true",
                   help="exit 1 when any prototype differs")
    p.add_argument("--max", type=int, default=20,
                   help="max changed prototypes printed (0 = no limit)")
    p.add_argument("--diff", action="store_true", default=True,
                   help="print an instruction diff per changed prototype (default)")
    p.add_argument("--no-diff", dest="diff", action="store_false")
    p.add_argument("--json", default=None, help="write a machine-readable summary")
    p.set_defaults(func=cmd_verify)

    p = sub.add_parser("roundtrip", help="decompile -> luac-float -> decompile")
    p.add_argument("chunk")
    p.add_argument("--out", default=None, help="work directory (default: temp)")
    p.add_argument("--context", type=int, default=3)
    p.set_defaults(func=cmd_roundtrip)

    args = ap.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
