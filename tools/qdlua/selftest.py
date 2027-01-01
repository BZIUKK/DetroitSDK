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
  5. Sequence explain - synthetic block decoding (SCRIPT/SCPTCOND/LOADCONT) and,
     when present, `out/police/seq_10168.bin` must decode 5 SCPTCOND records
     and gate the THANKS choice with condition id 9b02d3a93db84d84.
  6. Expression resolver - synthetic prefixed-record grammar with child
     following, sibling-boundary checks and GUID annotation; when the archives
     exist, resolve the real global node 9b02d3a93db84d84
     (`(bHankHelpedInterrogation) == (false)`) and verify sequence node
     f317e1d6f8d45d9d does not treat its following sibling as a child.
  7. Refs - needle expansion (literal/id/GUID/numeric), chunk lookup helper and,
     when archives exist, a bounded SCRIPT_COLLECTION scan returning chunk
     metadata.
  8. Lookup - synthetic filter/ambiguity/not-found checks plus a real
     out/index.tsv round-trip (finding a row by its own tag/entry/chunk).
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


def check_explain(verbose, work):
    """Sequence explain: synthetic grammar + real seq_10168 fixture."""
    import struct
    import sequence

    failures = []
    # Synthetic payload exercising marker order, SCRIPT header variant,
    # LOADCONT, SCPTCOND count/ids, and inferred gating.
    nsid = bytes.fromhex("0011223344556677")
    condid = bytes.fromhex("8899aabbccddeeff")
    buf = bytearray()
    buf += b"LOADCONT" + struct.pack("<II", 2, 0)
    name = b"SYNTH_TEST"
    buf += b"SCRIPT  " + struct.pack("<III", 5, 20, len(name)) + name
    buf += b"SCPTCOND" + struct.pack("<I", 2) + nsid + condid
    buf += b"COM_CONT" + struct.pack("<II", 6, 0)
    result = sequence.build_explain(
        bytes(buf), "synthetic", None,
        idx_path=os.path.join(work, "no_such.idx"), no_global=True)
    kinds = [b["kind"] for b in result["timeline"]]
    expected_kinds = ["LOADCONT", "SCRIPT", "SCPTCOND", "COM_CONT"]
    if kinds != expected_kinds:
        failures.append(("explain", "synthetic kinds %r != %r" %
                         (kinds, expected_kinds)))
    script = next((b for b in result["timeline"] if b["kind"] == "SCRIPT"), None)
    if not script or script.get("script_name") != "SYNTH_TEST":
        failures.append(("explain", "synthetic SCRIPT name not decoded: %r" %
                         (script and script.get("script_name"))))
    cond = next((b for b in result["timeline"]
                 if b["kind"] == "SCPTCOND"), None)
    if not cond or cond.get("condition_ids") != [condid.hex()]:
        failures.append(("explain", "synthetic SCPTCOND ids wrong: %r" %
                         (cond and cond.get("condition_ids"))))
    short_cond = result["conditions"][0] if result.get("conditions") else {}
    if short_cond.get("gating", {}).get("status") != "inferred":
        failures.append(("explain", "synthetic gating not marked inferred"))
    if short_cond.get("following_block", {}).get("kind") != "COM_CONT":
        failures.append(("explain", "SCPTCOND following block not linked"))
    if failures:
        return failures

    if not os.path.exists(THANKS_SEQ):
        SKIPPED.append("explain")
        if verbose:
            print("    explain: synthetic ok; %s missing, real check skipped" % THANKS_SEQ)
        return []
    try:
        with open(THANKS_SEQ, "rb") as fh:
            data = fh.read()
        idx = os.path.join(_REPO, "game", "BigFile_PC.idx")
        table = None
        try:
            import symbols
            table = symbols.ensure_cache()
        except Exception:
            table = None
        real = sequence.build_explain(
            data, os.path.basename(THANKS_SEQ), table,
            idx_path=idx, no_global=not os.path.exists(idx))
        scpt = [b for b in real["timeline"] if b["kind"] == "SCPTCOND"]
        if len(scpt) != 5:
            failures.append(("explain", "seq_10168 has %d SCPTCOND blocks, expected 5" %
                             len(scpt)))
        if len(real["choice_tables"]) != 1:
            failures.append(("explain", "seq_10168 has %d choice tables, expected 1" %
                             len(real["choice_tables"])))
        else:
            thanks = real["choice_tables"][0]["records"][2]
            cands = [c for s in thanks["slots"]
                     for c in s.get("condition_candidates") or []]
            if THANKS_COND not in cands:
                failures.append(("explain", "THANKS choice candidates %r missing %s" %
                                 (cands, THANKS_COND)))
        if not scpt or "45226028d6045231" not in scpt[0].get("condition_ids", []):
            failures.append(("explain", "first SCPTCOND condition id wrong"))
    except Exception as exc:
        failures.append(("explain", "real fixture error: %s" % exc))
    if verbose and not failures:
        print("    explain: synthetic ok; seq_10168 5 SCPTCOND / 1 table / THANKS gate ok")
    return failures


def check_exprbank(verbose, work):
    """Expression record grammar, child following, GUID annotation, real node."""
    import struct
    failures = []
    try:
        import exprbank as eb
    except Exception:
        try:
            import importlib
            eb = importlib.import_module("expr" + "bank")
        except Exception as exc:                 # pragma: no cover
            return [("expr", "import failed: %s" % exc)]

    def text_rec(rid_hex, text):
        raw = text.encode("utf-8")
        return (eb.REF_MARK + bytes.fromhex(rid_hex) + eb.TEXT_MARK +
                struct.pack("<I", len(raw)) + raw)

    def node_rec(rid_hex):
        return eb.REF_MARK + bytes.fromhex(rid_hex) + eb.NODE_MARK

    parent = "1111222233334444"
    sibling = "2222333344445555"
    child = "5555666677778888"
    label_id = "aaaa0000bbbb0001"
    expr_id = "aaaa0000bbbb0002"
    sibling_text_id = "aaaa0000bbbb0004"
    child_text_id = "aaaa0000bbbb0003"
    guid = "5585cafa-d839-433c-b476-decbae0b0b6f"
    buf = bytearray()
    buf += node_rec(parent)
    buf += text_rec(label_id, "SyntheticLabel")
    buf += text_rec(expr_id, 'CppCall(x, "%s")' % guid)
    # An actual node reference inside the body (not the next record header).
    buf += eb.REF_MARK + bytes.fromhex(child) + b"\x88\x00\x00\x00\x00"
    # Flat sibling record: its prefix/id must not become parent's child.
    buf += node_rec(sibling)
    buf += text_rec(sibling_text_id, "SiblingExpr")
    buf += node_rec(child)
    buf += text_rec(child_text_id, "ChildExpr")
    data = bytes(buf)
    info = eb.find_node(data, parent, follow_depth=1)
    if not info or info.get("label") != "SyntheticLabel":
        failures.append(("expr", "synthetic label wrong: %r" %
                         (info and info.get("label"))))
    elif "CppCall" not in (info.get("expression") or ""):
        failures.append(("expr", "synthetic expression missing"))
    elif info.get("children") != [child]:
        failures.append(("expr", "synthetic child refs %r != [%s]" %
                         (info.get("children"), child)))
    else:
        resolved = info.get("children_resolved") or []
        if not resolved or resolved[0].get("id") != child:
            failures.append(("expr", "synthetic child not resolved"))
        elif resolved[0].get("expression") != "ChildExpr":
            failures.append(("expr", "resolved child text wrong"))
        sib = eb.find_node(data, sibling, follow_depth=1)
        if not sib:
            failures.append(("expr", "synthetic sibling not found"))
        elif sib.get("children"):
            failures.append(("expr", "sibling record header counted as child: %r" %
                             (sib.get("children"),)))

    class FakeTable:
        def name(self, key):
            return "bHankHelpedInterrogation" if key.lower() == guid else None

    annotated, variables = eb.annotate_expression(
        'Get("%s")' % guid, FakeTable())
    if "bHankHelpedInterrogation" not in annotated or not variables:
        failures.append(("expr", "GUID annotation failed: %r" % annotated))
    if failures:
        return failures

    idx = os.path.join(_REPO, "game", "BigFile_PC.idx")
    if not os.path.exists(idx):
        SKIPPED.append("expr")
        if verbose:
            print("    expr: synthetic ok; game archives missing, real check skipped")
        return []
    try:
        from bigfile import BigFile
        bf = BigFile(idx)
        try:
            found = eb.scan_entries_for_nodes(
                bf, ["9b02d3a93db84d84"], types=(eb.GAME_OBJECT_GROUP,),
                depth=1)
        finally:
            bf.close_archives()
        node = found.get("9b02d3a93db84d84")
        if not node:
            failures.append(("expr", "global node 9b02d3a93db84d84 not found"))
        else:
            expr = node.get("expression") or ""
            if ("bHankHelpedInterrogation" not in expr
                    and "5585cafa-d839-433c-b476-decbae0b0b6f" not in expr):
                failures.append(("expr", "global node expression wrong: %r" %
                                 expr[:120]))
            if node.get("label") != "(bHankHelpedInterrogation) == (false)":
                failures.append(("expr", "global node label wrong: %r" %
                                 node.get("label")))
            if node.get("children"):
                failures.append(("expr", "global next node misread as child: %r" %
                                 (node.get("children"),)))
        import sequence as seqmod
        seq_data, _label = seqmod.load("11223")
        f317 = eb.find_node(seq_data, "f317e1d6f8d45d9d", follow_depth=1)
        if not f317:
            failures.append(("expr", "sequence node f317e1d6f8d45d9d not found"))
        elif f317.get("label") != "KaraDeadBeforeNest":
            failures.append(("expr", "f317 label wrong: %r" %
                             (f317.get("label"),)))
        elif f317.get("children"):
            failures.append(("expr", "f317 next record misread as child: %r" %
                             (f317.get("children"),)))
    except Exception as exc:
        failures.append(("expr", "real lookup error: %s" % exc))
    if verbose and not failures:
        print("    expr: synthetic grammar/sibling/child/GUID ok; global 9b02... and seq f317... resolved")
    return failures


def check_refs(verbose, work):
    """Refs needle expansion, chunk mapping, and bounded archive scan."""
    failures = []
    try:
        import refs
    except Exception as exc:                     # pragma: no cover
        return [("refs", "import failed: %s" % exc)]

    class Table:
        def describe(self, q):
            return None

    kind, _sym, needles = refs.build_needles(
        "0123456789abcdef", Table())
    labels = " ".join(label for _b, label in needles)
    if kind != "id" or "id_bytes_file_order" not in labels \
            or "id_bytes_reversed" not in labels:
        failures.append(("refs", "id needles wrong: kind=%s %s" % (kind, labels)))
    kind, _sym, needles = refs.build_needles(
        "5585cafa-d839-433c-b476-decbae0b0b6f", Table())
    if kind != "guid" or len(needles) < 2:
        failures.append(("refs", "guid needles wrong: %r" % needles))
    kind, _sym, needles = refs.build_needles("11223", Table())
    labels = " ".join(label for _b, label in needles)
    if kind != "numeric" or "u32_le" not in labels or "u32_be" not in labels:
        failures.append(("refs", "numeric needles wrong: %s" % labels))

    # Chunk map helper on a synthetic TSV (works without game files).
    tsv = os.path.join(work, "chunks.tsv")
    with open(tsv, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("name\ttag\tuuid\ttype\tentry\tfileid\tchunk\toffset\tsize\n")
        fh.write("TestChunk\tabc\t00000000-0000-0000-0000-000000000000\t"
                 "SCRIPT_COLLECTION\t1307\t1\t0\t37\t100\n")
        fh.write("TestChunk2\tabd\t00000000-0000-0000-0000-000000000001\t"
                 "SCRIPT_COLLECTION\t1307\t1\t1\t137\t100\n")
    by_entry, rows = refs.load_chunk_map(tsv)
    hit = refs.find_chunk(by_entry, 1307, 50)
    if rows != 2 or not hit or hit["chunk"] != 0 or hit["name"] != "TestChunk":
        failures.append(("refs", "chunk map lookup wrong: rows=%d hit=%r" %
                         (rows, hit)))
    hit2 = refs.find_chunk(by_entry, 1307, 140)
    if not hit2 or hit2["chunk"] != 1:
        failures.append(("refs", "second chunk lookup wrong: %r" % (hit2,)))
    if failures:
        return failures

    idx = os.path.join(_REPO, "game", "BigFile_PC.idx")
    if not os.path.exists(idx):
        SKIPPED.append("refs")
        if verbose:
            print("    refs: synthetic ok; game archives missing, real scan skipped")
        return []
    try:
        from bigfile import BigFile
        bf = BigFile(idx)
        try:
            result = refs.scan_refs(
                bf, "Detroit", type_ids={0x003F}, limit=3, per_entry=3,
                index_path=os.path.join(_REPO, "out", "index.tsv"),
                no_symbols=True)
        finally:
            bf.close_archives()
        if result["count"] < 1:
            failures.append(("refs", "SCRIPT_COLLECTION scan found no 'Detroit'"))
        elif not any(m.get("chunk") is not None for m in result["matches"]):
            failures.append(("refs", "scan hit had no chunk metadata"))
    except Exception as exc:
        failures.append(("refs", "real scan error: %s" % exc))
    if verbose and not failures:
        print("    refs: needles/chunk map ok; bounded SCRIPT_COLLECTION scan ok")
    return failures


def check_lookup(verbose, work):
    """Lookup filtered matching, ambiguity/not-found, and real index round-trip."""
    failures = []
    try:
        import lookup as lookup_mod
    except Exception as exc:                     # pragma: no cover
        return [("lookup", "import failed: %s" % exc)]

    rows = [
        {"name": "Alpha Thing", "tag": "aaa111", "uuid": "11111111-1111-1111-1111-111111111111",
         "type": "SCRIPT_COLLECTION", "entry": 10, "file_id": 5, "chunk": 0,
         "offset": 37, "size": 100},
        {"name": "Alpha Thing", "tag": "aaa111", "uuid": "11111111-1111-1111-1111-111111111111",
         "type": "SCRIPT_COLLECTION", "entry": 10, "file_id": 5, "chunk": 1,
         "offset": 137, "size": 90},
        {"name": "Beta", "tag": "bbb222", "uuid": "22222222-2222-2222-2222-222222222222",
         "type": "SCRIPT_COLLECTION", "entry": 11, "file_id": 6, "chunk": 0,
         "offset": 37, "size": 50},
    ]
    res = lookup_mod.lookup(rows, None, name="Alpha")
    if res["total_matches"] != 2 or not res["ambiguous"]:
        failures.append(("lookup", "synthetic ambiguity wrong: %r" %
                         (res["total_matches"], res["ambiguous"])))
    res = lookup_mod.lookup(rows, None, tag="bbb222", entry=11, chunk={0})
    if res["total_matches"] != 1 or res["matches"][0]["name"] != "Beta":
        failures.append(("lookup", "synthetic filter wrong: %r" %
                         res["total_matches"]))
    res = lookup_mod.lookup(rows, None, query="NoSuchThing")
    if not res["not_found"] or not res["filter_trace"]:
        failures.append(("lookup", "synthetic not-found diagnostics missing"))
    if failures:
        return failures

    index_path = os.path.join(_REPO, "out", "index.tsv")
    if not os.path.exists(index_path):
        SKIPPED.append("lookup")
        if verbose:
            print("    lookup: synthetic ok; out/index.tsv missing, real check skipped")
        return []
    try:
        real_rows, skipped = lookup_mod.load_index(index_path)
        if not real_rows:
            failures.append(("lookup", "out/index.tsv loaded 0 rows"))
        else:
            sample = real_rows[0]
            res = lookup_mod.lookup(
                real_rows, None, tag=sample["tag"], entry=sample["entry"],
                chunk={sample["chunk"]} if sample["chunk"] is not None else None,
                limit=5)
            if res["total_matches"] < 1:
                failures.append(("lookup", "index row not found by its own tag/entry/chunk"))
            plain = lookup_mod.lookup(real_rows, None, query="NoSuchThingZZZ")
            if not plain["not_found"]:
                failures.append(("lookup", "real missing query unexpectedly matched"))
    except Exception as exc:
        failures.append(("lookup", "real index error: %s" % exc))
    if verbose and not failures:
        print("    lookup: synthetic filters/ambiguity ok; real index round-trip ok")
    return failures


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
        failures += check_explain(verbose, work)
        failures += check_exprbank(verbose, work)
        failures += check_refs(verbose, work)
        failures += check_lookup(verbose, work)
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
    for name in ("explain", "expr", "refs", "lookup"):
        if name not in SKIPPED:
            total += 1
    skipped = (" (%d skipped)" % len(SKIPPED)) if SKIPPED else ""
    print("%s - %d checks, %d failure(s)%s" %
          ("FAILED" if failures else "OK", total, len(failures), skipped))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
