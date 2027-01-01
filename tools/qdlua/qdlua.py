#!/usr/bin/env python3
"""QDLuaTool CLI — unified entry point for the author-side script toolchain.

Usage:
    python tools/qdlua/qdlua.py index   [--idx game/BigFile_PC.idx] [--out index.tsv]
    python tools/qdlua/qdlua.py extract --name "Amanda Garden Gameplay" --out out/
    python tools/qdlua/qdlua.py extract --all --out out/scripts/
    python tools/qdlua/qdlua.py build    <file.lua> [--out file.luac]
    python tools/qdlua/qdlua.py decompile <chunk.luac> [--offset 0x0] [--lines] [--out out.lua]
                             [--symbols PATH | --no-symbols]
    python tools/qdlua/qdlua.py verify   orig.luac rebuilt.luac [--strict] [--json out.json]
    python tools/qdlua/qdlua.py roundtrip chunk.luac
    python tools/qdlua/qdlua.py symbols  build|lookup|stats ...
    python tools/qdlua/qdlua.py sequence info|choices|strings|find|hex|explain <source> ...
    python tools/qdlua/qdlua.py expr     <node-id|text-id|GUID|null> [--json]
    python tools/qdlua/qdlua.py refs     <literal|GUID|flag|number> [--type ...] [--json]
    python tools/qdlua/qdlua.py lookup   [filters] [--json]
    python tools/qdlua/qdlua.py selftest [--verbose]
    python tools/qdlua/qdlua.py inject   --name <name> --chunk <file>     (planned; needs DBHook runtime)

Consolidates the QDLuaTool plan (`docs/qdlua-tool.md` S7) with the scripts now
co-located under `tools/qdlua/`:
  - lua51_lundump.py  (parser / reader / render)
  - lua51_disasm.py   (instruction decoder / walk / find_proto)
  - lua51_decomp.py   (bytecode -> source)
  - bigfile.py        (QUANTICDREAMTABINDEX reader)
  - extract_lua.py    (read bundle, emit chunks / list / dump / sweep)
  - script_api.py     (name index + static CppCall decode + correlate)
  - symbols.py        (game ID/GUID -> variable-name bank, decompiler notes)
  - sequence.py       (SEQUENCE reader: choice tables, conditions, explain, hex)
  - exprbank.py       (expression node/GUID resolver: expr)
  - refs.py           (broad BigFile reference scanner: refs)
  - lookup.py         (index.tsv + symbols filtered lookup)
  - verify.py         (bytecode comparison of original vs rebuilt chunk)
  - selftest.py       (regression checks for the whole toolchain)

No archive rewrite — script substitution happens at the engine load path
(`DBH_SCRIPT_SUBST`, see docs/qdlua-tool.md S5 / docs/bigfile-scripts.md S8).
"""
from __future__ import annotations

import argparse
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
if _REPO not in sys.path:
    sys.path.insert(0, _REPO)


def cmd_index(args) -> int:
    from bigfile import BigFile
    from script_api import cmd_index
    bf = BigFile(args.idx)
    try:
        return cmd_index(bf, args)
    finally:
        bf.close_archives()


def cmd_extract(args) -> int:
    from bigfile import BigFile
    from extract_lua import cmd_write
    bf = BigFile(args.idx)

    class ExtractArgs:
        pass
    if args.all and args.name:
        print("extract error: use either --name or --all, not both")
        return 2
    if not args.all and not args.name:
        print("extract error: specify --name or --all")
        return 2
    ea = ExtractArgs()
    ea.type = args.type
    ea.filter = None if args.all else args.name
    ea.max_entries = args.max_entries or 0
    ea.out = args.out
    ea.idx = args.idx
    try:
        return cmd_write(bf, ea)
    finally:
        bf.close_archives()


def cmd_build(args) -> int:
    import subprocess
    path = args.file
    if args.out:
        out = args.out
    elif path.lower().endswith(".lua"):
        out = path[:-4] + ".luac"
    else:
        out = path + ".luac"
    # One search order for the whole toolchain: `verify` owns it so the CLI and
    # the self-test cannot disagree about which compiler is in use.
    from verify import luac_path
    luac = luac_path()
    if not luac:
        print("build error: no luac found; run tools/build_luac_float.ps1 first")
        return 1
    result = subprocess.run([luac, "-o", out, path], capture_output=True, text=True)
    if result.returncode != 0:
        print(f"build error:\n{result.stderr}")
        return 1
    print(f"built -> {out}  ({os.path.getsize(out)} bytes)")
    return 0


def cmd_decompile(args) -> int:
    import lua51_decomp as mod
    with open(args.file, "rb") as f:
        data = f.read()
    opts = mod.Options()
    opts.show_lines = args.lines
    if not args.no_symbols:
        try:
            import symbols as syms
            idx = os.path.join(_REPO, "game", "BigFile_PC.idx")
            table = syms.ensure_cache(idx, args.symbols or syms.DEFAULT_CACHE)
            if table is not None:
                opts.symbols = table
            else:
                print("symbols: unavailable (no game/BigFile_PC.idx); decompiling without names")
        except Exception as exc:            # symbols are decoration, never fatal
            print(f"symbols: unavailable ({exc}); decompiling without names")
    source = mod.decompile(data, args.offset, opts)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(source)
        print(f"decompiled -> {args.out}")
    else:
        print(source)
    return 0


def cmd_verify(args) -> int:
    from verify import cmd_verify
    return cmd_verify(args)


def cmd_roundtrip(args) -> int:
    from verify import cmd_roundtrip
    return cmd_roundtrip(args)


def cmd_symbols(args) -> int:
    import symbols
    return symbols.main(args.rest)


def cmd_sequence(args) -> int:
    import sequence
    return sequence.main(args.rest)


def cmd_expr(args) -> int:
    import exprbank as exprbank_mod
    return exprbank_mod.main(args.rest)


def cmd_refs(args) -> int:
    import refs
    return refs.main(args.rest)


def cmd_lookup(args) -> int:
    import lookup
    return lookup.main(args.rest)


def cmd_selftest(args) -> int:
    import selftest
    return selftest.main(args.rest)


def cmd_inject(args) -> int:
    print("inject: requires DBHook runtime (`DBH_SCRIPT_SUBST` hook); not implemented in CLI yet.", file=sys.stderr)
    return 2


def main(argv=None) -> int:
    # Passthrough commands take arbitrary options.  Dispatch them directly so
    # option-first forms such as `qdlua lookup --name Amanda` are not mangled
    # by argparse's REMAINDER handling.
    if argv is None:
        argv = sys.argv[1:]
    passthrough = {
        "symbols": "symbols",
        "sequence": "sequence",
        "selftest": "selftest",
        "expr": "exprbank",
        "refs": "refs",
        "lookup": "lookup",
    }
    if argv and argv[0] in passthrough:
        import importlib
        return importlib.import_module(passthrough[argv[0]]).main(list(argv[1:]))

    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("index", help="name -> chunk location over BigFile")
    p.add_argument("--idx", default=os.path.join(_REPO, "game", "BigFile_PC.idx"))
    p.add_argument("--out", default=None, help="write TSV (else stdout)")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_index)

    p = sub.add_parser("extract", help="pull .luac chunks from BigFile by name, or all")
    p.add_argument("--name", default=None)
    p.add_argument("--all", action="store_true")
    p.add_argument("--out", required=True, help="output directory")
    p.add_argument("--idx", default=os.path.join(_REPO, "game", "BigFile_PC.idx"))
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_extract)

    p = sub.add_parser("build", help="compile a .lua source into a .luac chunk (needs luac float ABI)")
    p.add_argument("file")
    p.add_argument("--out", default=None)
    p.set_defaults(func=cmd_build)

    p = sub.add_parser("decompile", help="bytecode -> readable Lua source")
    p.add_argument("file")
    p.add_argument("--offset", type=lambda x: int(x, 16) if x.lower().startswith("0x") else int(x, 0), default=0)
    p.add_argument("--lines", action="store_true")
    p.add_argument("--out", default=None)
    p.add_argument("--symbols", default=None,
                   help="symbol cache (default out/symbols/symbols.json; built on demand)")
    p.add_argument("--no-symbols", action="store_true",
                   help="do not append --[[name]] annotations")
    p.set_defaults(func=cmd_decompile)

    p = sub.add_parser("verify", help="compare a rebuilt chunk with the shipped one")
    p.add_argument("original")
    p.add_argument("rebuilt")
    p.add_argument("--strict", action="store_true", help="exit 1 when any prototype differs")
    p.add_argument("--max", type=int, default=20)
    p.add_argument("--no-diff", dest="diff", action="store_false")
    p.add_argument("--json", default=None)
    p.set_defaults(func=cmd_verify, diff=True)

    p = sub.add_parser("roundtrip", help="decompile -> luac-float -> decompile")
    p.add_argument("chunk")
    p.add_argument("--out", default=None)
    p.add_argument("--context", type=int, default=3)
    p.set_defaults(func=cmd_roundtrip)

    p = sub.add_parser("symbols", help="game ID -> name bank (see tools/qdlua/symbols.py)")
    p.add_argument("rest", nargs=argparse.REMAINDER)
    p.set_defaults(func=cmd_symbols)

    p = sub.add_parser("sequence", help="SEQUENCE / choice-table parser (see tools/qdlua/sequence.py)")
    p.add_argument("rest", nargs=argparse.REMAINDER)
    p.set_defaults(func=cmd_sequence)

    p = sub.add_parser("expr", help="resolve expression node/GUID ids (see tools/qdlua/exprbank.py)")
    p.add_argument("rest", nargs=argparse.REMAINDER)
    p.set_defaults(func=cmd_expr)

    p = sub.add_parser("refs", help="scan BigFile resources for references (see tools/qdlua/refs.py)")
    p.add_argument("rest", nargs=argparse.REMAINDER)
    p.set_defaults(func=cmd_refs)

    p = sub.add_parser("lookup", help="filtered index.tsv + symbols lookup (see tools/qdlua/lookup.py)")
    p.add_argument("rest", nargs=argparse.REMAINDER)
    p.set_defaults(func=cmd_lookup)

    p = sub.add_parser("selftest", help="regression checks for the toolchain (see tools/qdlua/selftest.py)")
    p.add_argument("rest", nargs=argparse.REMAINDER)
    p.set_defaults(func=cmd_selftest)

    p = sub.add_parser("inject", help="(planned) runtime substitution via DBH_SCRIPT_SUBST")
    p.add_argument("--name", required=True)
    p.add_argument("--chunk", required=True)
    p.set_defaults(func=cmd_inject)

    # argparse's REMAINDER refuses a passthrough that starts with an option
    # (`selftest --verbose`, `sequence choices --json ...` are both valid), so
    # collect what it rejected and append it to the subcommand's rest list.
    args, extra = ap.parse_known_args(argv)
    if extra:
        rest = getattr(args, "rest", None)
        if rest is None:
            ap.error("unrecognized arguments: %s" % " ".join(extra))
        args.rest = list(rest) + extra
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
