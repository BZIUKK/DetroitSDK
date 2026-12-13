#!/usr/bin/env python3
"""Self-test for the qdlua toolchain: decompiler, verifier, symbols, SEQUENCE.

Every check is a regression guard for a bug that was actually observed in the
shipped chunks, so the value of this file is that a future change to the
decompiler cannot silently reintroduce one of them.

    py -3 tools/qdlua/selftest.py [--verbose]

Checks:
  1. Decompiler fixtures - each Lua source is compiled with the vendored
     float-ABI luac, decompiled, and the recovered source must contain the
     construct the emitter used to lose. The recovered source must also be
     accepted by `luac -p`.
  2. Symbols - known id/GUID pairs from the Police Works and interrogation
     banks must resolve.
  3. SEQUENCE - if `out/police/seq_10168.bin` is present, the choice table must
     be found at 0x538e with 4 records and the THANKS condition at 0x54c5.
  4. Script API - `script_api.py` must see every static `CppCall` site and every
     call on a `GetCI` result in colon, local and dot form, with the receiver
     expression and the Lua-visible arity.
"""
from __future__ import annotations

import collections
import os
import sys
import tempfile
import subprocess

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from verify import luac_path, load as load_chunk, flatten, pair_prototypes, compare  # noqa: E402
from lua51_decomp import decompile, Options       # noqa: E402

# name -> (source, [substrings that must appear], [substrings that must not])
FIXTURES = {
    "switch-init": (
        "local t = { a = f, Default = g }\n"
        "local k = h()\n"
        "local c = t[k] or t.Default\n"
        "if c then c(1) end\n",
        ["or t.Default", "if c then"],
        ["_switch_case_"],
    ),
    "or-init": (
        "local a, b = p(), q()\n"
        "local x = a or b\n"
        "if x then r() end\n",
        ["local x = a or b"],
        [],
    ),
    "and-init": (
        "local a, b = p(), q()\n"
        "local x = a and b\n"
        "if x then r() end\n",
        ["local x = a and b"],
        [],
    ),
    "empty-if": (
        "local function f(a) if a then end end\n"
        "local function g(a) if a then else end end\n",
        ["if a then end"],
        [],
    ),
    "empty-if-call": (
        "local function g() return 1 end\n"
        "local function f() if g() then end end\n"
        "f()\n",
        ["if g() then end", "f()"],
        [],
    ),
    "table-ctor": (
        'local t = { "a", "b", "c" }\n'
        "local u = { 1, 2 }\n"
        "return t, u\n",
        ['"c"', "2"],
        [],
    ),
    "nested-call": (
        "local function g() return 1 end\n"
        "local function f(a) return a end\n"
        "f(g())\n",
        ["f(g())"],
        [],
    ),
    "multi-return": (
        "local a, b = f()\n"
        "return a, b\n",
        ["local a, b = f()"],
        [],
    ),
    "vararg-multi": (
        "local function f(...)\n"
        "  local a, b = ...\n"
        "  return a, b\n"
        "end\n"
        "return f\n",
        ["local a, b = ..."],
        ["local a, b\n"],
    ),
    "vararg-three": (
        "local function f(...)\n"
        "  local a, b, c = ...\n"
        "  return a, b, c\n"
        "end\n"
        "return f\n",
        ["local a, b, c = ..."],
        ["local a, b, c\n"],
    ),
    "vararg-one": (
        "local function f(...)\n"
        "  local a = ...\n"
        "  return a\n"
        "end\n"
        "return f\n",
        ["local a = ..."],
        [],
    ),
    "repeat": (
        "local i = 0\n"
        "repeat i = i + 1 until i >= 10\n"
        "return i\n",
        ["repeat", "until 10 <= i"],
        ["-- unrecognised loop"],
    ),
    "while-true-break": (
        "local i = 0\n"
        "while true do\n"
        "  i = i + 1\n"
        "  if i > 3 then break end\n"
        "end\n"
        "return i\n",
        ["while true do", "if 3 < i then break end"],
        ["-- unrecognised loop"],
    ),
    "while-conditional-break": (
        "local i = 0\n"
        "while i < 10 do\n"
        "  i = i + 1\n"
        "  if i == 3 then break end\n"
        "end\n"
        "return i\n",
        ["while i < 10 do", "if i == 3 then break end"],
        ["-- unrecognised loop"],
    ),
    "numeric-for-break": (
        "local s = 0\n"
        "for i = 1, 10 do\n"
        "  if i == 3 then break end\n"
        "  s = s + i\n"
        "end\n"
        "return s\n",
        ["for i =", "if i == 3 then break end"],
        ["-- unhandled FORLOOP"],
    ),
    "generic-for-call": (
        "local getTable = function() return {} end\n"
        "local s = 0\n"
        "for k, v in pairs(getTable()) do s = s + 1 end\n"
        "return s\n",
        ["for k, v in pairs(getTable()) do"],
        ["local l1,l2,l3"],
    ),
    "depth-after-if": (
        "local a = 1\n"
        "if a then a = 2 end\n"
        "a = 3\n"
        "return a\n",
        ["a = 3"],
        ["end\n  a = 3"],
    ),
    "wrapper-false-positive": (
        "local f = function() return 1 end\n"
        "f()\n",
        ["local f = function()", "f()"],
        [],
    ),
}

# Fixtures whose recovered source must recompile to the same bytecode. Only
# constructs the emitter reproduces exactly belong here; the rest are checked
# for shape and validity.
ROUNDTRIP = {"vararg-multi", "vararg-three", "vararg-one", "multi-return",
             "table-ctor", "nested-call"}

# rule: a call that is used inline must be emitted once
COUNT_ONCE = {"nested-call": "g()", "generic-for-call": "getTable()"}

SYMBOL_CASES = [
    ("5585cafa-d839-433c-b476-decbae0b0b6f", "bHankHelpedInterrogation"),
    ("0f624035-37aa-4a2d-bf1c-5f922d82caa4", "bConclusion1"),
    ("a5b49b6ccb325e4a", "bHankHelpedInterrogation) == (true"),
]

THANKS_SEQ = os.path.join(_REPO, "out", "police", "seq_10168.bin")
THANKS_COND = "9b02d3a93db84d84"
THANKS_COND_OFFSET = 0x54C5

# One chunk exercising every CppCall shape the decoder claims to see: the direct
# census, the colon form, the local-variable form, and the dot form (where the
# receiver is an explicit argument, not Lua's implicit self).
SCRIPT_API_SOURCE = (
    "local function f()\n"
    '  CppCall(SL_Target, "GetCI"):Show()\n'
    '  local ci = CppCall(SL_Target, "GetCI")\n'
    "  ci:SetActive(true)\n"
    "  ci.Hide(ci)\n"
    '  CppCall(SL_Target, "ActivateObject", "guid")\n'
    "end\n"
    "return f\n"
)


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def check_roundtrip(name, original, rebuilt_src, work, luac):
    """Recompile the recovered source and compare the bytecode trees.

    Substring checks prove a construct was emitted; this proves the emitted
    program still computes the same thing. Only `code`/`consts` differences
    count: decompiled sources routinely change locvar ranges and statement
    order without changing behaviour.
    """
    rebuilt = os.path.join(work, name + ".rebuilt.luac")
    built = run([luac, "-o", rebuilt, rebuilt_src])
    if built.returncode != 0:
        return "recompile failed: " + built.stderr.strip()
    pairs, only_a, only_b = pair_prototypes(flatten(load_chunk(original)),
                                            flatten(load_chunk(rebuilt)))
    if only_a or only_b:
        return "prototype tree changed"
    for result in (compare(p, False) for p in pairs):
        hard = [d for d in result["diffs"]
                if d.startswith("code:") or d.startswith("consts:")]
        if hard:
            return "; ".join(hard)
    return None


def check_decompiler(luac, work, verbose):
    failures = []
    for name, (source, must, must_not) in FIXTURES.items():
        lua = os.path.join(work, name + ".lua")
        chunk = os.path.join(work, name + ".luac")
        with open(lua, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(source)
        built = run([luac, "-o", chunk, lua])
        if built.returncode != 0:
            failures.append((name, "luac failed: " + built.stderr.strip()))
            continue
        with open(chunk, "rb") as fh:
            data = fh.read()
        text = decompile(data, 0, Options())

        bad = [s for s in must if s not in text]
        if bad:
            failures.append((name, "missing " + ", ".join(repr(s) for s in bad)))
            continue
        leaked = [s for s in must_not if s in text]
        if leaked:
            failures.append((name, "still emits " + ", ".join(repr(s) for s in leaked)))
            continue
        needle = COUNT_ONCE.get(name)
        if needle and text.count(needle) != 1:
            failures.append(
                (name, "%r appears %d times" % (needle, text.count(needle))))
            continue

        # the recovered source must be valid Lua
        rebuilt_src = os.path.join(work, name + ".rebuilt.lua")
        with open(rebuilt_src, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
        parsed = run([luac, "-p", rebuilt_src])
        if parsed.returncode != 0:
            failures.append((name, "recovered source does not compile: " +
                             parsed.stderr.strip()))
            continue
        if name in ROUNDTRIP:
            why = check_roundtrip(name, chunk, rebuilt_src, work, luac)
            if why:
                failures.append((name, "roundtrip: " + why))
                continue
        if verbose:
            print("    %-16s %d bytes -> %d chars" % (name, len(data), len(text)))
    return failures


# Groups that could not run because the game files are absent (a CI checkout
# has no game/ or out/). They are skipped rather than failed; the summary
# reports how many did not run.
SKIPPED = []


def check_annotations(luac, work, verbose):
    """Symbol comments must be emitted and must never break compilation.

    The game's own literals are GUIDs; the decompiler appends `--[[name]]` after
    them. That only works if the comment sits where Lua allows a comment (after
    an expression, before the comma) - a misplaced one turns the source into a
    syntax error, so this compiles the annotated output with the real luac.
    """
    source = ('local f = QDScript and QDScript.GO_b7ae6ac98f1eac10\n'
              'local function g()\n'
              '  return CppCall(QDScript.GC_VARIABLE_CONTAINER[""],'
              ' "GetVariableBool",'
              ' "5585cafa-d839-433c-b476-decbae0b0b6f",'
              ' QDScript.GO_b7ae6ac98f1eac10[""])\n'
              'end\n'
              'return g\n')
    lua = os.path.join(work, "annot.lua")
    chunk = os.path.join(work, "annot.luac")
    with open(lua, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(source)
    built = run([luac, "-o", chunk, lua])
    if built.returncode != 0:
        return [("annot", "luac failed: " + built.stderr.strip())]
    try:
        import symbols
        table = symbols.ensure_cache()
    except Exception as exc:                     # pragma: no cover
        return [("annot", "symbols unavailable: %s" % exc)]
    if table is None:
        SKIPPED.append("annot")
        print("    annot: skipped (no game files)")
        return []
    opts = Options()
    opts.symbols = table
    with open(chunk, "rb") as fh:
        text = decompile(fh.read(), 0, opts)
    if "bHankHelpedInterrogation" not in text:
        return [("annot", "GUID not annotated")]
    if "--[[None]]" in text:
        return [("annot", "annotation leaked a Python None")]
    sample = ('local long = [["5585cafa-d839-433c-b476-decbae0b0b6f"]]\n'
              '-- "5585cafa-d839-433c-b476-decbae0b0b6f"\n'
              'local short = "5585cafa-d839-433c-b476-decbae0b0b6f"\n')
    annotated = symbols.annotate(sample, table)
    if annotated.count("--[[bHankHelpedInterrogation]]") != 1:
        return [("annot", "lexer annotated a comment or long string")]
    out = os.path.join(work, "annot.rebuilt.lua")
    with open(out, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)
    parsed = run([luac, "-p", out])
    if parsed.returncode != 0:
        return [("annot", "annotated source does not compile: " +
                 parsed.stderr.strip())]
    if verbose:
        print("    %-16s annotation kept, source compiles" % "annot")
    return []


def check_symbols(verbose):
    try:
        import symbols
    except Exception as exc:                     # pragma: no cover
        return [("symbols", "import failed: %s" % exc)]
    try:
        table = symbols.ensure_cache()
    except Exception as exc:
        return [("symbols", "cache build failed: %s" % exc)]
    if table is None:
        SKIPPED.append("symbols")
        print("    symbols: skipped (no game files)")
        return []
    failures = []
    for key, expected in SYMBOL_CASES:
        got = table.name(key)
        if not got or expected.lower() not in got.lower():
            failures.append(("symbols", "%s -> %r, expected %r" % (key, got, expected)))
        elif verbose:
            print("    %-40s -> %s" % (key, got))
    return failures


def check_sequence(verbose):
    if not os.path.exists(THANKS_SEQ):
        SKIPPED.append("sequence")
        if verbose:
            print("    %s missing; skipped" % THANKS_SEQ)
        return []
    try:
        import sequence
    except Exception as exc:                     # pragma: no cover
        return [("sequence", "import failed: %s" % exc)]
    with open(THANKS_SEQ, "rb") as fh:
        data = fh.read()
    tables = sequence.find_choice_tables(data)
    if len(tables) != 1:
        return [("sequence", "expected 1 choice table, found %d" % len(tables))]
    table = tables[0]
    failures = []
    if table["offset"] != 0x538E or table["count"] != 4:
        failures.append(("sequence", "table at 0x%x count=%d, expected 0x538e/4" %
                         (table["offset"], table["count"])))
    thanks = table["records"][2]
    if "THANKS" not in thanks["name"]:
        failures.append(("sequence", "record 2 is %r, expected THANKS" % thanks["name"]))
    used = [s for s in thanks["slots"] if s["ids"] and s["ids"] != ["0" * 16] * 2]
    if not used or THANKS_COND not in used[0]["ids"]:
        failures.append(("sequence", "THANKS slot does not hold %s" % THANKS_COND))
    off = data.find(bytes.fromhex(THANKS_COND))
    if off != THANKS_COND_OFFSET:
        failures.append(("sequence", "condition at 0x%x, expected 0x54c5" % off))
    if verbose and not failures:
        print("    seq_10168: table @0x%x count=%d, THANKS cond @0x%x" %
              (table["offset"], table["count"], off))
    return failures


def check_script_api(luac, work, verbose):
    """`script_api.py` must decode every CppCall/GetCI form, not just one.

    The decoder is a register-tracking heuristic, so the failure mode is
    silence: a form it does not model simply produces no rows and the census
    still prints a confident zero. This compiles one chunk with all three CI
    shapes and asserts the exact method/arity/receiver set.
    """
    lua = os.path.join(work, "script_api.lua")
    chunk = os.path.join(work, "script_api.luac")
    with open(lua, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(SCRIPT_API_SOURCE)
    built = run([luac, "-o", chunk, lua])
    if built.returncode != 0:
        return [("script_api", "luac failed: " + built.stderr.strip())]
    import script_api

    proto = load_chunk(chunk)
    direct = collections.Counter(m for m, _n, _s in script_api.cpp_call_sites(proto))
    if direct["GetCI"] != 2 or direct["ActivateObject"] != 1:
        return [("script_api", "CppCall sites: %r" % dict(direct))]

    ci = {}
    receivers = set()
    for method, nargs, _sig, recv in script_api.ci_call_sites(proto):
        ci[method] = nargs
        receivers.add(recv)
    expected = {"Show": 0, "SetActive": 1, "Hide": 0}
    if ci != expected:
        return [("script_api", "CI sites: %r, expected %r" % (ci, expected))]
    if receivers != {"g:SL_Target"}:
        return [("script_api", "receivers: %r, expected {'g:SL_Target'}" % (receivers,))]
    if verbose:
        print("    %-16s %d CppCall, %d CI site(s), 1 receiver" %
              ("script_api", sum(direct.values()), len(ci)))
    return []


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    verbose = "--verbose" in argv or "-v" in argv
    del SKIPPED[:]
    luac = luac_path()
    if not luac:
        print("selftest: no float-ABI luac found; run "
              "tools/build_luac_float.ps1 or set DBH_LUAC")
        return 1
    print("selftest: luac = %s" % luac)
    work = tempfile.mkdtemp(prefix="qdlua_selftest_")
    failures = []
    try:
        failures += check_decompiler(luac, work, verbose)
        failures += check_annotations(luac, work, verbose)
        failures += check_script_api(luac, work, verbose)
        failures += check_symbols(verbose)
        failures += check_sequence(verbose)
    finally:
        import shutil
        shutil.rmtree(work, ignore_errors=True)

    for group, why in failures:
        print("FAIL %-12s %s" % (group, why))
    total = len(FIXTURES)
    total += 1                                   # script_api
    if "symbols" not in SKIPPED:
        total += len(SYMBOL_CASES)
    if "annot" not in SKIPPED:
        total += 1
    if "sequence" not in SKIPPED:
        total += 1
    skipped = (" (%d skipped)" % len(SKIPPED)) if SKIPPED else ""
    print("%s - %d checks, %d failure(s)%s" %
          ("FAILED" if failures else "OK", total, len(failures), skipped))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
