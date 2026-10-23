#!/usr/bin/env python3
"""Script API scanner: name index + static Lua->C++ `CppCall` sites.

Phase 4 closure tooling. `tools/bigfile/extract_lua.py` finds the shipped Lua
chunks; this tool turns them into the two artifacts the plan called for:

  * `index`      - a **name -> (type, entry, chunk, offset)** index, so a script
                   can be pulled by name instead of by offset, and the 16-hex
                   tag / template-uuid join keys are recorded;
  * `cppcalls`   - every static `CppCall(<svc>, "Method", ...)` site decoded from
                   the chunk bytecode (method name, argument count, argument-type
                   signature). This is the script-side statement of the surface
                   the live census in docs/lua-api-surface.md reconstructs.
  * `correlate`  - join `cppcalls` against a known-method list (the live census,
                   or the documented surface tables) and print what the scripts
                   confirm, what they add, and what the scripts never mention.

Read-only; no asset pipeline. See docs/bigfile-scripts.md.

    py -3 tools/bigfile/script_api.py index     [--type SCRIPT_COLLECTION] [--out index.tsv]
    py -3 tools/bigfile/script_api.py cppcalls  [--type SCRIPT_COLLECTION] [--out calls.tsv] [--top 40]
    py -3 tools/bigfile/script_api.py correlate [--calls calls.tsv] [--known docs/lua-api-surface.md]
"""
from __future__ import annotations

import argparse
import collections
import os
import re
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_PARENT = os.path.dirname(_HERE)
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
if _PARENT not in sys.path:
    sys.path.insert(0, _PARENT)

from bigfile import BigFile, resolve_type  # noqa: E402
from extract_lua import iter_scripts  # noqa: E402

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

# --- Lua 5.1 instruction decode ---------------------------------------------
# Standard 32-bit layout: op[0:6] A[6:14] C[14:23] B[23:32]; Bx[14:32].
OPNAMES = (
    "MOVE", "LOADK", "LOADBOOL", "LOADNIL", "GETUPVAL", "GETGLOBAL", "GETTABLE",
    "SETGLOBAL", "SETUPVAL", "SETTABLE", "NEWTABLE", "SELF", "ADD", "SUB", "MUL",
    "DIV", "MOD", "POW", "UNM", "NOT", "LEN", "CONCAT", "JMP", "EQ", "LT", "LE",
    "TEST", "TESTSET", "CALL", "TAILCALL", "RETURN", "FORLOOP", "FORPREP",
    "TFORLOOP", "SETLIST", "CLOSE", "CLOSURE", "VARARG",
)
(OP_MOVE, OP_LOADK, OP_LOADBOOL, OP_LOADNIL, OP_GETUPVAL, OP_GETGLOBAL,
 OP_GETTABLE, OP_SETGLOBAL, OP_SETUPVAL, OP_SETTABLE, OP_NEWTABLE, OP_SELF,
 OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_POW, OP_UNM, OP_NOT, OP_LEN,
 OP_CONCAT, OP_JMP, OP_EQ, OP_LT, OP_LE, OP_TEST, OP_TESTSET, OP_CALL,
 OP_TAILCALL) = range(30)

_BINOP = {OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_POW}
_UNOP = {OP_UNM, OP_NOT, OP_LEN}


def decode(ins: int):
    """Return (op, a, b, c, bx, sbx) for one Lua 5.1 instruction word."""
    op = ins & 0x3F
    a = (ins >> 6) & 0xFF
    c = (ins >> 14) & 0xFF
    b = (ins >> 23) & 0xFF
    bx = (ins >> 14) & 0x3FFFF
    sbx = bx - 131071
    return op, a, b, c, bx, sbx


def _const_str(proto, index):
    if 0 <= index < len(proto.consts):
        kind, val = proto.consts[index]
        if kind == "str":
            return val
    return None


def _kind_of_const(proto, index):
    if 0 <= index < len(proto.consts):
        kind, _ = proto.consts[index]
        return {"num": "num", "str": "str", "bool": "bool", "nil": "nil"}.get(kind, kind)
    return "?"


def cpp_call_sites(proto):
    """Yield (method|None, nargs, argsig) for each static `CppCall` site.

    Recurses into nested function prototypes: a shipped chunk's top-level proto
    is a thin loader (`code=3`, no constants) and the real bodies are children.
    Within one function a single linear pass tracks what each register loosely
    holds, so `GETGLOBAL R(k), "CppCall"` marks R(k), and every later
    `CALL R(k), B, C` is a site with `nargs = B - 1`; the method is the string in
    R(k+2) and the argument-type signature is R(k+1)..R(k+nargs). This is a
    heuristic (register contents across jumps/loops are not modelled) but it is
    exact for the straight-line `CppCall(...)` idiom the scripts actually use.
    """
    yield from _cpp_call_sites_in(proto)
    for child in proto.protos:
        yield from cpp_call_sites(child)


def _cpp_call_sites_in(proto):
    reg: dict[int, str] = {}
    for ins in proto.code:
        op, a, b, c, bx, sbx = decode(ins)
        if op == OP_GETGLOBAL:
            g = _const_str(proto, bx)
            reg[a] = "CPPCALL" if g == "CppCall" else (f"g:{g}" if g else "g:?")
        elif op == OP_LOADK:
            s = _const_str(proto, bx)
            reg[a] = f"k:{s}" if s is not None else f"k:{_kind_of_const(proto, bx)}"
        elif op == OP_LOADBOOL:
            reg[a] = "bool"
        elif op == OP_LOADNIL:
            for r in range(a, b + 1):
                reg.pop(r, None)
        elif op in (OP_GETUPVAL, OP_GETTABLE, OP_SELF, OP_NEWTABLE):
            reg[a] = "tbl" if op == OP_GETTABLE else "obj"
        elif op in _BINOP or op in _UNOP or op == OP_CONCAT:
            reg[a] = "expr"
        elif op == OP_CALL:
            if reg.get(a) == "CPPCALL":
                nargs = b - 1
                if nargs >= 0:
                    method = None
                    mk = reg.get(a + 2, "")
                    if mk.startswith("k:"):
                        method = mk[2:]
                    argsig = []
                    for k in range(nargs):
                        rk = reg.get(a + 1 + k, "?")
                        argsig.append(_short(rk))
                    yield method, nargs, ",".join(argsig)
            # CALL replaces R(a)..R(a+C-2) with results.
            results = c - 1
            for r in range(a, a + max(results, 0)):
                reg.pop(r, None)
            reg[a] = "callresult"
        elif op == OP_SETGLOBAL:
            pass
    return


def _short(kind: str) -> str:
    if kind.startswith("k:"):
        return "str"
    if kind.startswith("g:"):
        return "global"
    return kind or "?"


# --- name index --------------------------------------------------------------

_TAG_RE = re.compile(r"^\{([0-9a-fA-F]{16})\}(.*)$")
_UUID_RE = re.compile(r"^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-"
                      r"[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$")


def split_source(source: str):
    """Return (tag|None, human_name) for a `{tag}Human Name` chunk source."""
    if not source:
        return None, ""
    m = _TAG_RE.match(source)
    if m:
        return m.group(1), m.group(2)
    return None, source


def first_uuid(proto) -> str:
    for s in proto.strings():
        if _UUID_RE.match(s):
            return s
    return ""


def cmd_index(bf: BigFile, args):
    type_id = resolve_type(args.type)
    rows = []
    seen_names = collections.Counter()
    for e, chunk_no, off, end, proto, _data in iter_scripts(bf, type_id, args.max_entries, None):
        tag, name = split_source(proto.source)
        uuid = first_uuid(proto)
        rows.append((name, tag or "", uuid, e.type_name, e.index, e.file_id,
                     chunk_no, off, end - off))
        seen_names[name] += 1
    lines = ["name\ttag\tuuid\ttype\tentry\tfileid\tchunk\toffset\tsize"]
    for r in rows:
        lines.append("\t".join(str(x) for x in r))
    text = "\n".join(lines) + "\n"
    if args.out:
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        print(f"wrote {len(rows)} chunk row(s) -> {args.out}")
    else:
        sys.stdout.write(text)
    print(f"-- {len(rows)} chunks, {len(seen_names)} distinct names "
          f"({sum(1 for n, c in seen_names.items() if c > 1)} appear more than once)")


def cmd_cppcalls(bf: BigFile, args):
    type_id = resolve_type(args.type)
    method_counts = collections.Counter()
    method_nargs = collections.defaultdict(collections.Counter)
    rows = []
    n_sites = 0
    n_dynamic = 0
    for e, chunk_no, off, end, proto, _data in iter_scripts(bf, type_id, args.max_entries, None):
        tag, name = split_source(proto.source)
        for method, nargs, argsig in cpp_call_sites(proto):
            n_sites += 1
            if method is None:
                n_dynamic += 1
                method = "<dynamic>"
            method_counts[method] += 1
            method_nargs[method][nargs] += 1
            rows.append((name, tag or "", e.index, chunk_no, method, nargs, argsig))
    if args.out:
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write("script\ttag\tentry\tchunk\tmethod\tnargs\targsig\n")
            for r in rows:
                f.write("\t".join(str(x) for x in r) + "\n")
        print(f"wrote {len(rows)} CppCall site(s) -> {args.out}")
    print(f"-- {n_sites} static CppCall site(s); {n_dynamic} with a non-constant "
          f"method; {len(method_counts)} distinct method names")
    print("-- top methods (site count, arg counts):")
    for method, n in method_counts.most_common(args.top):
        counts = ",".join(f"{k}x{v}" for k, v in sorted(method_nargs[method].items()))
        print(f"  {n:6d}  {method:44s} args=[{counts}]")


def load_known(path: str, section: str | None = None):
    """Extract method names from a markdown inventory or a plain word list.

    Markdown (`.md`): a name is a leading identifier on a bullet line, which is
    exactly how docs/lua-api-surface.md lists the `_G` functions, the
    `QDR.GameManager` methods and the census methods. `section` restricts the
    scan to one `## ...` section (e.g. `"## 4."` for the census tables). Plain
    files: one identifier per line.
    """
    md = path.lower().endswith(".md")
    text = open(path, "r", encoding="utf-8", errors="replace").read()
    if section:
        i = text.find(section)
        if i >= 0:
            text = text[i + len(section):]
            j = text.find("\n## ", 0)
            if j >= 0:
                text = text[:j]
    words = set()
    for line in text.splitlines():
        s = line.strip()
        m = re.match(r"[*\-]\s+`?([A-Za-z_][A-Za-z0-9_]*)`?", s)
        if md:
            if m:
                words.add(m.group(1))
            continue
        if m:
            words.add(m.group(1))
        elif "`" not in s and "\t" not in s:
            for w in s.split():
                if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", w):
                    words.add(w)
    return words


def read_calls(path: str):
    per_method = collections.Counter()
    per_shape = collections.defaultdict(collections.Counter)
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        f.readline()
        for line in f:
            parts = line.rstrip("\n").split("\t")
            if len(parts) >= 7 and parts[4] and parts[4] != "<dynamic>":
                per_method[parts[4]] += 1
                per_shape[parts[4]][f"{parts[5]}:{parts[6]}"] += 1
    return per_method, per_shape


def scan_calls(bf: BigFile, type_id: int, max_entries: int):
    per_method = collections.Counter()
    per_shape = collections.defaultdict(collections.Counter)
    for _e, _c, _o, _end, proto, _d in iter_scripts(bf, type_id, max_entries, None):
        for method, nargs, argsig in cpp_call_sites(proto):
            if method:
                per_method[method] += 1
                per_shape[method][f"{nargs}:{argsig}"] += 1
    return per_method, per_shape


def cmd_correlate(bf: BigFile, args):
    if args.calls:
        per_method, per_shape = read_calls(args.calls)
    else:
        per_method, per_shape = scan_calls(bf, resolve_type(args.type), args.max_entries)
    known = load_known(args.known, args.section) if args.known else set()
    known = {k for k in known if not k.startswith("<")}

    confirmed = sorted(m for m in per_method if m in known)
    script_only = sorted(m for m in per_method if m not in known)
    known_only = sorted(k for k in known if k not in per_method)

    def shape(m):
        return ",".join(f"{s}x{n}" for s, n in per_shape[m].most_common(3))

    print(f"correlate: {len(per_method)} script method(s) vs {len(known)} known name(s)")
    print(f"\n== confirmed by scripts ({len(confirmed)}): present in both ==")
    for m in confirmed:
        print(f"  {per_method[m]:6d}x  {m:44s} shape=[{shape(m)}]")
    print(f"\n== script-only ({len(script_only)}): seen in scripts, not in the known list ==")
    for m in script_only:
        print(f"  {per_method[m]:6d}x  {m:44s} shape=[{shape(m)}]")
    print(f"\n== known-only ({len(known_only)}): in the known list, never named statically ==")
    for m in known_only:
        print(f"         {m}")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--idx", default=os.path.join(os.path.dirname(_HERE), "..", "game", "BigFile_PC.idx"))
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("index")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--out", default=None)
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_index)

    p = sub.add_parser("cppcalls")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--out", default=None)
    p.add_argument("--top", type=int, default=40)
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_cppcalls)

    p = sub.add_parser("correlate")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--calls", default=None, help="reuse a cppcalls TSV instead of rescanning")
    p.add_argument("--known", default=None,
                   help="markdown/word list of known method names (e.g. docs/lua-api-surface.md)")
    p.add_argument("--section", default=None,
                   help="restrict --known to one markdown section, e.g. '## 4.' for the census")
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_correlate)

    args = ap.parse_args(argv)
    bf = BigFile(args.idx) if args.cmd != "correlate" or not args.calls else None
    args.func(bf, args)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
