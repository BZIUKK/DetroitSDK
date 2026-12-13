#!/usr/bin/env python3
"""Script API scanner: name index + static Lua->C++ `CppCall` sites.

Phase 4 closure tooling. `tools/qdlua/extract_lua.py` finds the shipped Lua
chunks; this tool turns them into the two artifacts the plan called for:

  * `index`      - a **name -> (type, entry, chunk, offset)** index, so a script
                   can be pulled by name instead of by offset, and the 16-hex
                   tag / template-uuid join keys are recorded;
  * `cppcalls`   - every static `CppCall(<svc>, "Method", ...)` site decoded from
                   the chunk bytecode (method name, argument count, argument-type
                   signature). This is the script-side statement of the surface
                   the live census in docs/lua-api-surface.md reconstructs.
  * `cicalls`    - every static call on the object `CppCall(..., "GetCI")` returns,
                   in colon form `...#:Method(...)`, dot form `ci.Method(...)` and
                   through a local `local ci = CppCall(...)`. The receiver
                   expression is recorded because the returned COM class, not the
                   call site, decides which native handler runs.
  * `correlate`  - join `cppcalls` (or, with `--ci`, `cicalls`) against a known-method
                   list (the live census, or the documented surface tables) and
                   print what the scripts confirm, what they add, and what the
                   scripts never mention.

Read-only; no asset pipeline. See docs/bigfile-scripts.md.

    py -3 tools/qdlua/script_api.py index     [--type SCRIPT_COLLECTION] [--out index.tsv]
    py -3 tools/qdlua/script_api.py cppcalls  [--type SCRIPT_COLLECTION] [--out calls.tsv] [--top 40]
    py -3 tools/qdlua/script_api.py cicalls   [--type SCRIPT_COLLECTION] [--out ci_calls.tsv] [--top 40]
    py -3 tools/qdlua/script_api.py correlate [--calls calls.tsv] [--ci] [--known docs/lua-api-surface.md]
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
# B and C are 9 bits wide.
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
    c = (ins >> 14) & 0x1FF
    b = (ins >> 23) & 0x1FF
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
        return proto.consts[index][0]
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
    for kind, method, nargs, argsig, _recv in _call_sites(proto):
        if kind == "cppcall":
            yield method, nargs, argsig


def ci_call_sites(proto):
    """Yield (method|None, nargs, argsig, receiver) for CI method calls.

    A CI call is any call on the value `CppCall(..., "GetCI")` returns. Three
    shapes reach it: colon form `CppCall(o,"GetCI"):Method(...)`, the same via a
    local (`local ci = ...; ci:Method(...)`), and dot form `ci.Method(...)`. In
    the colon forms the receiver is Lua's implicit `self`; in dot form it is the
    explicit first argument. `nargs` never counts the receiver, matching the
    colon-form census, and `receiver` is the loose register tag of the expression
    passed to `CppCall` (usually `g:<global>`), so a site can be tied back to the
    object it came from without a second pass.
    """
    for kind, method, nargs, argsig, recv in _call_sites(proto):
        if kind == "cimethod":
            yield method, nargs, argsig, recv


def _call_sites(proto):
    yield from _call_sites_in(proto)
    for child in proto.protos:
        yield from _call_sites(child)


def _rk_str(proto, reg, x):
    """Resolve a Lua 5.1 RK operand to a constant string, if it is one."""
    if x & 0x100:
        return _const_str(proto, x & 0xFF)
    kind = reg.get(x, "")
    if kind.startswith("k:"):
        return kind[2:]
    return None


def _call_sites_in(proto):
    reg: dict[int, str] = {}
    ci_recv: dict[int, str] = {}
    for ins in proto.code:
        op, a, b, c, bx, _sbx = decode(ins)
        if op == OP_GETGLOBAL:
            g = _const_str(proto, bx)
            reg[a] = "CPPCALL" if g == "CppCall" else (f"g:{g}" if g else "g:?")
            ci_recv.pop(a, None)
        elif op == OP_LOADK:
            s = _const_str(proto, bx)
            reg[a] = f"k:{s}" if s is not None else f"k:{_kind_of_const(proto, bx)}"
            ci_recv.pop(a, None)
        elif op == OP_LOADBOOL:
            reg[a] = "bool"
            ci_recv.pop(a, None)
        elif op == OP_LOADNIL:
            for r in range(a, b + 1):
                reg.pop(r, None)
                ci_recv.pop(r, None)
        elif op == OP_MOVE:
            reg[a] = reg.get(b, "?")
            if reg[a] == "CI":
                ci_recv[a] = ci_recv.get(b, "?")
            else:
                ci_recv.pop(a, None)
        elif op == OP_SELF:
            base = reg.get(b, "?")
            method = _rk_str(proto, reg, c)
            if base == "CI" and method:
                reg[a] = f"CIMETHOD:{method}"
                reg[a + 1] = "CI"
                ci_recv[a] = ci_recv.get(b, "?")
                ci_recv[a + 1] = ci_recv.get(b, "?")
            else:
                reg[a] = "obj"
                reg[a + 1] = base
                ci_recv.pop(a, None)
                ci_recv.pop(a + 1, None)
        elif op == OP_GETTABLE:
            base = reg.get(b, "?")
            key = _rk_str(proto, reg, c)
            if base == "CI" and key:
                reg[a] = f"CIFUNC:{key}"
                ci_recv[a] = ci_recv.get(b, "?")
            else:
                reg[a] = "tbl"
                ci_recv.pop(a, None)
        elif op == OP_GETUPVAL or op == OP_NEWTABLE:
            reg[a] = "obj"
            ci_recv.pop(a, None)
        elif op in _BINOP or op in _UNOP or op == OP_CONCAT:
            reg[a] = "expr"
            ci_recv.pop(a, None)
        elif op == OP_CALL:
            callee = reg.get(a, "")
            if callee == "CPPCALL":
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
                    recv = reg.get(a + 1, "?")
                    yield "cppcall", method, nargs, ",".join(argsig), recv
                    # GetCI returns a CI userdata; remember which expression it
                    # came from so the interface call can be attributed.
                    if method == "GetCI":
                        for r in range(a, a + max(c - 1, 1)):
                            reg[r] = "CI"
                            ci_recv[r] = recv
                        continue
            elif callee.startswith("CIMETHOD:"):
                # colon form: the receiver is the implicit self in R(a+1)
                method = callee.split(":", 1)[1] or None
                nargs = b - 2
                if nargs >= 0:
                    argsig = []
                    for k in range(nargs):
                        rk = reg.get(a + 2 + k, "?")
                        argsig.append(_short(rk))
                    yield ("cimethod", method, nargs, ",".join(argsig),
                           ci_recv.get(a + 1, "?"))
            elif callee.startswith("CIFUNC:"):
                # dot form: the receiver is passed explicitly as argument 1
                method = callee.split(":", 1)[1] or None
                nargs = b - 1
                if nargs >= 1:
                    argsig = []
                    for k in range(nargs - 1):
                        rk = reg.get(a + 2 + k, "?")
                        argsig.append(_short(rk))
                    yield ("cimethod", method, nargs - 1, ",".join(argsig),
                           ci_recv.get(a + 1, "?"))
            # CALL replaces R(a)..R(a+C-2) with results.
            results = c - 1
            for r in range(a, a + max(results, 0)):
                reg.pop(r, None)
                ci_recv.pop(r, None)
            reg[a] = "callresult"
            ci_recv.pop(a, None)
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


def cmd_cicalls(bf: BigFile, args):
    type_id = resolve_type(args.type)
    method_counts = collections.Counter()
    method_nargs = collections.defaultdict(collections.Counter)
    receivers = collections.Counter()
    rows = []
    n_sites = 0
    n_dynamic = 0
    for e, chunk_no, off, end, proto, _data in iter_scripts(bf, type_id, args.max_entries, None):
        tag, name = split_source(proto.source)
        for method, nargs, argsig, recv in ci_call_sites(proto):
            n_sites += 1
            if method is None:
                n_dynamic += 1
                method = "<dynamic>"
            method_counts[method] += 1
            method_nargs[method][nargs] += 1
            receivers[recv] += 1
            rows.append((name, tag or "", e.index, chunk_no, method, nargs, argsig,
                         recv))
    if args.out:
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write("script\ttag\tentry\tchunk\tmethod\tnargs\targsig\treceiver\n")
            for r in rows:
                f.write("\t".join(str(x) for x in r) + "\n")
        print(f"wrote {len(rows)} CI method site(s) -> {args.out}")
    print(f"-- {n_sites} static CI method site(s); {n_dynamic} with a non-constant "
          f"method; {len(method_counts)} distinct method names; "
          f"{len(receivers)} distinct receivers")
    print("-- top methods (site count, arg counts):")
    for method, n in method_counts.most_common(args.top):
        counts = ",".join(f"{k}x{v}" for k, v in sorted(method_nargs[method].items()))
        print(f"  {n:6d}  {method:44s} args=[{counts}]")
    print("-- top receivers:")
    for recv, n in receivers.most_common(args.top):
        print(f"  {n:6d}  {recv}")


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


def scan_calls(bf: BigFile, type_id: int, max_entries: int, ci: bool = False):
    per_method = collections.Counter()
    per_shape = collections.defaultdict(collections.Counter)
    for _e, _c, _o, _end, proto, _d in iter_scripts(bf, type_id, max_entries, None):
        sites = ci_call_sites(proto) if ci else cpp_call_sites(proto)
        for site in sites:
            method, nargs, argsig = site[0], site[1], site[2]
            if method:
                per_method[method] += 1
                per_shape[method][f"{nargs}:{argsig}"] += 1
    return per_method, per_shape


def cmd_correlate(bf: BigFile, args):
    if args.calls:
        per_method, per_shape = read_calls(args.calls)
    else:
        per_method, per_shape = scan_calls(bf, resolve_type(args.type),
                                           args.max_entries, ci=args.ci)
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

    p = sub.add_parser("cicalls")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--out", default=None)
    p.add_argument("--top", type=int, default=40)
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_cicalls)

    p = sub.add_parser("correlate")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--calls", default=None, help="reuse a cppcalls TSV instead of rescanning")
    p.add_argument("--known", default=None,
                   help="markdown/word list of known method names (e.g. docs/lua-api-surface.md)")
    p.add_argument("--section", default=None,
                   help="restrict --known to one markdown section, e.g. '## 4.' for the census")
    p.add_argument("--ci", action="store_true",
                   help="scan the GetCI method census instead of direct CppCall sites")
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_correlate)

    args = ap.parse_args(argv)
    bf = BigFile(args.idx) if args.cmd != "correlate" or not args.calls else None
    try:
        args.func(bf, args)
    finally:
        if bf is not None:
            bf.close_archives()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
