#!/usr/bin/env python3
"""QDLuaTool CLI — unified entry point for the author-side script toolchain.

Usage:
    python tools/qdlua.py index   [--idx game/BigFile_PC.idx] [--out index.tsv]
    python tools/qdlua.py extract --name "Amanda Garden Gameplay" --out out/
    python tools/qdlua.py extract --all --out out/scripts/
    python tools/qdlua.py build    <file.lua> [--out file.luac]
    python tools/qdlua.py decompile <chunk.luac> [--offset 0x0] [--lines] [--out out.lua]
    python tools/qdlua.py inject   --name <name> --chunk <file>     (planned; needs DBHook runtime)

Consolidates the QDLuaTool plan (`docs/qdlua-tool.md` §7) with the scripts now
co-located under `tools/qdlua/`:
  - lua51_lundump.py  (parser / reader / render)
  - lua51_disasm.py   (instruction decoder / walk / find_proto)
  - lua51_decomp.py   (bytecode -> source)
  - bigfile.py        (QUANTICDREAMTABINDEX reader)
  - extract_lua.py    (read bundle, emit chunks / list / dump / sweep)
  - script_api.py     (name index + static CppCall decode + correlate)

No archive rewrite — script substitution happens at the engine load path
(`DBH_SCRIPT_SUBST`, see docs/qdlua-tool.md S5 / docs/bigfile-scripts.md S8).
"""
from __future__ import annotations

import argparse
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_QDLUA = os.path.join(_HERE, "qdlua")
if _QDLUA not in sys.path:
    sys.path.insert(0, _QDLUA)
_PARENT = os.path.dirname(_HERE)
if _PARENT not in sys.path:
    sys.path.insert(0, _PARENT)


def cmd_index(args) -> int:
    from bigfile import BigFile
    from script_api import cmd_index
    bf = BigFile(args.idx)
    return cmd_index(bf, args)


def cmd_extract(args) -> int:
    from bigfile import BigFile
    from extract_lua import cmd_write
    bf = BigFile(args.idx)

    class ExtractArgs:
        pass
    ea = ExtractArgs()
    ea.type = args.type
    ea.filter = args.name or None
    ea.max_entries = args.max_entries or 0
    ea.out = args.out
    ea.idx = args.idx
    return cmd_write(bf, ea)


def cmd_build(args) -> int:
    import subprocess
    path = args.file
    out = args.out or path.replace(".lua", ".luac") if path.lower().endswith(".lua") else path + ".luac"
    luac_path = os.path.join(_QDLUA, "..", "build", "luac-float", "luac.exe")
    if not os.path.exists(luac_path):
        luac_path = os.path.join(_QDLUA, "..", "build", "luac", "luac")
    if not os.path.exists(luac_path):
        print(f"build error: luac not found at {luac_path}; run tools/build_luac_float.ps1 first")
        return 1
    result = subprocess.run([luac_path, "-o", out, path], capture_output=True, text=True)
    if result.returncode != 0:
        print(f"build error:\n{result.stderr}")
        return 1
    import os as _os
    print(f"built -> {out}  ({_os.path.getsize(out)} bytes)")
    return 0


def cmd_decompile(args) -> int:
    import importlib.util
    decomp_path = os.path.join(_QDLUA, "lua51_decomp.py")
    spec = importlib.util.spec_from_file_location("lua51_decomp", decomp_path)
    mod = importlib.util.module_from_spec(spec)
    sys.path.insert(0, _QDLUA)
    spec.loader.exec_module(mod)
    with open(args.file, "rb") as f:
        data = f.read()
    opts = mod.Options()
    opts.show_lines = args.lines
    source = mod.decompile(data, args.offset, opts)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(source)
        print(f"decompiled -> {args.out}")
    else:
        print(source)
    return 0


def cmd_inject(args) -> int:
    print("inject: requires DBHook runtime (`DBH_SCRIPT_SUBST` hook); not implemented in CLI yet.")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("index", help="name -> chunk location over BigFile")
    p.add_argument("--idx", default=os.path.join(_PARENT, "game", "BigFile_PC.idx"))
    p.add_argument("--out", default=None, help="write TSV (else stdout)")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_index)

    p = sub.add_parser("extract", help="pull .luac chunks from BigFile by name, or all")
    p.add_argument("--name", default=None)
    p.add_argument("--all", action="store_true")
    p.add_argument("--out", required=True, help="output directory")
    p.add_argument("--idx", default=os.path.join(_PARENT, "game", "BigFile_PC.idx"))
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
    p.set_defaults(func=cmd_decompile)

    p = sub.add_parser("inject", help="(planned) runtime substitution via DBH_SCRIPT_SUBST")
    p.add_argument("--name", required=True)
    p.add_argument("--chunk", required=True)
    p.set_defaults(func=cmd_inject)

    args = ap.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
