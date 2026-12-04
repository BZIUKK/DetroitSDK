#!/usr/bin/env python3
"""Lua 5.1 bytecode -> Lua source (clean-room, MIT).

Built on `tools/qdlua/lua51_lundump.py` (parser, knows the engine's 4-byte
`lua_Number`) and the public Lua 5.1 opcode layout. No third-party decompiler
code is used.

What it does:

- recovers statements, expressions, calls, table constructors, closures
- recovers `if`/`elseif`/`else`, `while`, `repeat`, numeric `for`,
  generic `for`, and `break` from the jump structure
- uses the chunk's **debug info** when present: local variable names from the
  `locvars` table and source lines from the line table (the shipped `BigFile`
  scripts carry both)
- falls back to `tN` temporaries when a chunk has no debug info

This is the "thin" decompiler of `docs/qdlua-tool.md` S3: it is meant to make a
shipped script readable and editable, not to be a provably exact decompiler.
Constructs it cannot structure are left as a comment rather than silently
dropped.

Usage:
    py -3 tools/qdlua/lua51_decomp.py <file.luac> [--offset 0x0] [--lines]
    py -3 tools/qdlua/lua51_decomp.py --scan <binary> <file_offset_hex> [--lines]
"""
from __future__ import annotations

import os
import re
import struct
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_PARENT = os.path.dirname(_HERE)
if _HERE not in sys.path: sys.path.insert(0, _HERE)
if _PARENT not in sys.path: sys.path.insert(0, _PARENT)

from lua51_disasm import OPCODES, fields  # noqa: E402
from lua51_lundump import Lundump, Proto  # noqa: E402

OPS = {name: i for i, (name, _mode) in enumerate(OPCODES)}

P_OR, P_AND, P_CMP, P_CONCAT = 1, 2, 3, 4
P_ADD, P_MUL, P_UNARY, P_POW = 5, 6, 7, 8
P_ATOM = 90

KEYWORDS = set("""and break do else elseif end false for function if in local nil
not or repeat return then true until while""".split())


# ---------------------------------------------------------------- primitives

class E:
    """An expression: rendered text + the precedence needed to re-parenthesise."""

    __slots__ = ("s", "p", "neg")

    def __init__(self, s: str, p: int = P_ATOM, neg: "E | None" = None):
        self.s = s
        self.p = p
        self.neg = neg

    def __repr__(self) -> str:  # pragma: no cover - debugging aid
        return f"E({self.s!r})"


class Table:
    __slots__ = ("items", "fields")

    def __init__(self):
        self.items: list[E] = []
        self.fields: list[tuple[str, E]] = []

    def src(self) -> str:
        """Relative-indented source: fields at +1 level, closing brace at 0."""
        parts = [v.s for v in self.items] + [f"{k} = {v.s}" for k, v in self.fields]
        if not parts:
            return "{}"
        one = "{ " + ", ".join(parts) + " }"
        if len(one) <= 100 and "\n" not in one:
            return one
        pad = "  "
        body = "".join(pad + p.replace("\n", "\n" + pad) + ",\n" for p in parts)
        return "{\n" + body + "}"


def _bare_return(line: str) -> bool:
    t = line.strip()
    if "  -- L" in t:
        t = t.split("  -- L")[0].rstrip()
    return t == "return"


class Multi:
    """A call/vararg that produced a variable number of results."""

    __slots__ = ("src",)

    def __init__(self, src: str):
        self.src = src


class Method:
    __slots__ = ("obj", "name")

    def __init__(self, obj: E, name: str):
        self.obj = obj
        self.name = name


def paren(e: E, need: int) -> str:
    return f"({e.s})" if e.p < need else e.s


def binop(op: str, left: E, right: E, prec: int, right_assoc: bool = False) -> E:
    if right_assoc:
        ls = paren(left, prec + 1)
        rs = paren(right, prec)
    else:
        ls = paren(left, prec)
        rs = paren(right, prec + 1)
    return E(f"{ls} {op} {rs}", prec)


CMP_NEG = {"==": "~=", "~=": "==", "<": ">=", ">=": "<", "<=": ">", ">": "<="}


def cmpop(op: str, left: E, right: E) -> E:
    txt = f"{paren(left, P_CMP)} {op} {paren(right, P_CMP + 1)}"
    pos = E(txt, P_CMP)
    if op in CMP_NEG:
        ntxt = f"{paren(left, P_CMP)} {CMP_NEG[op]} {paren(right, P_CMP + 1)}"
        neg = E(ntxt, P_CMP, pos)
        pos.neg = neg
    return pos


def negate(e: E) -> E:
    if e.neg is not None:
        return e.neg
    return E(f"not {paren(e, P_UNARY)}", P_UNARY, e)


def num_text(v: float) -> str:
    if v != v:
        return "(0/0)"
    if v == float("inf"):
        return "(1/0)"
    if v == float("-inf"):
        return "(-1/0)"
    if float(v).is_integer() and abs(v) < 1e15:
        return str(int(v))
    for digits in range(1, 10):
        s = f"{v:.{digits}g}"
        try:
            if struct.unpack("<f", struct.pack("<f", float(s)))[0] == v:
                return s
        except (ValueError, OverflowError):
            pass
    return repr(v)


def quote(s: str) -> str:
    out = ['"']
    for ch in s:
        o = ord(ch)
        if ch == '"':
            out.append('\\"')
        elif ch == "\\":
            out.append("\\\\")
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif 32 <= o < 127:
            out.append(ch)
        else:
            out.append("\\%03d" % (o & 0xFF))
    out.append('"')
    return "".join(out)


_IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*\Z")


def ident_ok(name: str) -> bool:
    return bool(_IDENT_RE.match(name)) and name not in KEYWORDS


def global_text(name: str) -> str:
    return name if ident_ok(name) else f"_G[{quote(name)}]"


def field_text(obj: E, key: E) -> str:
    """obj.key when the key is a plain string, else obj[key]."""
    if key.p >= P_ATOM and key.s.startswith('"'):
        try:
            raw = key.s[1:-1]
        except IndexError:
            raw = ""
        if ident_ok(raw) and "\\" not in raw:
            return E(f"{paren(obj, P_ATOM)}.{raw}", P_ATOM)
    return E(f"{paren(obj, P_ATOM)}[{key.s}]", P_ATOM)


# ---------------------------------------------------------------- options

class Options:
    show_lines = False
    symbols = None       # SymbolTable (tools/qdlua/symbols.py) for inline `--[[name]]`
    symbol_names = True  # set False to keep the output literal-only


# ---------------------------------------------------------------- per function

class Fn:
    def __init__(self, opts: Options, proto: Proto):
        self.o = opts
        self.p = proto
        self.regs: dict[int, E | Table | Multi] = {}
        self.last_write: dict[int, int] = {}
        self.out: list[str] = []
        self.temps: set[int] = set()
        self.suppress: set[tuple[int, int]] = set()
        self.loops = self._find_loops()
        self._loc_cache: dict[int, dict[int, str]] = {}
        self.pending: dict[int, list[tuple[int, str, E]]] = {}
        # End (break target) of each active loop, innermost last.
        self.loop_stack: list[int] = []

    # -- helpers ----------------------------------------------------------

    def f(self, pc: int):
        return fields(self.p.code[pc])

    def ins_name(self, pc: int) -> str:
        op = self.p.code[pc] & 0x3F
        return OPCODES[op][0] if op < len(OPCODES) else "?"

    def locals_at(self, pc: int) -> dict[int, str]:
        if pc in self._loc_cache:
            return self._loc_cache[pc]
        names: dict[int, str] = {}
        i = 0
        for name, start, end in self.p.locvars:
            if start <= pc < end:
                names[i] = name if name and ident_ok(name) else f"l{i}"
                i += 1
        self._loc_cache[pc] = names
        return names

    def as_e(self, v) -> E:
        if v is None:
            return E("nil")
        if isinstance(v, E):
            return v
        if isinstance(v, Table):
            return E(v.src())
        if isinstance(v, Multi):
            return E(v.src)
        if isinstance(v, Method):
            return E(f"{paren(v.obj, P_ATOM)}:{v.name}")
        return E(str(v))

    def reg(self, r: int, pc: int) -> E:
        loc = self.locals_at(pc)
        if r in loc:
            return E(loc[r])
        v = self.regs.get(r)
        if v is None:
            self.temps.add(r)
            return E(f"t{r}")
        return self.as_e(v)

    def test_operand(self, r: int, pc: int) -> E:
        """Operand of a TEST/TESTSET at `pc`.

        When a local's scope starts exactly at this instruction, the register
        is holding the initializer expression and the name is not assigned
        yet, so the value must be used instead of the local name. The compiler
        emits that shape for `local x = a or b` (TESTSET) and for `or` into a
        register that already holds the first operand (TEST), which is how the
        game's `switch` construct builds `local case = t[k] or t.Default`.
        """
        cur = self.locals_at(pc)
        prev = self.locals_at(pc - 1) if pc > 0 else {}
        if r in cur and r not in prev:
            v = self.regs.get(r)
            if v is not None:
                return self.as_e(v)
        return self.reg(r, pc)

    def ktext(self, k: int) -> E:
        if not (0 <= k < len(self.p.consts)):
            return E(f"K{k}")
        kind, val = self.p.consts[k]
        if kind == "str":
            return E(quote(val))
        if kind == "num":
            return E(num_text(val))
        if kind == "bool":
            return E("true" if val else "false")
        return E("nil")

    def rk_e(self, x: int, pc: int) -> E:
        if x & 0x100:
            return self.ktext(x - 0x100)
        return self.reg(x, pc)

    def top(self) -> int:
        regs = [r for r, v in self.regs.items() if v is not None]
        return max(regs) if regs else 0

    def _find_loops(self) -> dict[int, int]:
        loops: dict[int, int] = {}
        code = self.p.code
        for pc, ins in enumerate(code):
            op, _a, _b, _c, _bx, sbx = fields(ins)
            if op == OPS["JMP"] and sbx < 0:
                target = pc + 1 + sbx
                if target >= 0:
                    loops[target] = pc + 1
            elif op == OPS["FORLOOP"]:
                target = pc + 1 + sbx
                if target >= 1:
                    loops[target - 1] = pc + 1
        return loops

    def is_cond(self, pc: int) -> bool:
        if pc >= len(self.p.code):
            return False
        nm = self.ins_name(pc)
        if nm in ("EQ", "LT", "LE"):
            return True
        if nm in ("TEST", "TESTSET"):
            return pc + 1 < len(self.p.code) and self.ins_name(pc + 1) in ("JMP", "TEST", "TESTSET")
        return False

    def jump_target(self, pc: int) -> int:
        return pc + 1 + self.f(pc)[5]

    # -- emission ---------------------------------------------------------

    def emit(self, depth: int, text: str, pc: int | None = None) -> None:
        if self.o.show_lines and pc is not None and pc < len(self.p.lines):
            text = f"{text}  -- L{self.p.lines[pc]}"
        if "\n" in text:
            text = text.replace("\n", "\n" + "  " * depth)
        self.out.append("  " * depth + text)

    # -- declarations -----------------------------------------------------

    def declare(self, pc: int, depth: int) -> None:
        if pc == 0:
            return
        prev = self.locals_at(pc - 1)
        cur = self.locals_at(pc)
        new = [(r, n) for r, n in sorted(cur.items())
               if r not in prev and (pc, r) not in self.suppress]
        if not new:
            return
        inits = []
        for r, name in new:
            v = self.regs.get(r)
            fresh = self.last_write.get(r, -1) < pc
            if v is not None and fresh:
                e = E(v.src) if isinstance(v, Multi) else self.as_e(v)
                inits.append((r, name, e))
            else:
                inits.append((r, name, None))
        # A call that yields a variable number of results (`CALL` with C==0)
        # owns the locals that follow it: `local a, b = f()` stores Multi in
        # R[a] and leaves R[b] empty. Emitting `local a, b` plus `a = f()`
        # would silently drop b's value, so fold the whole run into one
        # declaration. Lua assigns f's extra results to the remaining names.
        multi = None
        for i, (r, _n, _e) in enumerate(inits):
            if isinstance(self.regs.get(r), Multi):
                multi = i
                break
        if multi is not None and all(e is None for _r, _n, e in inits[multi + 1:]):
            names = ", ".join(n for _r, n, _e in inits)
            vals = ", ".join(self.as_e(self.regs.get(r)).s
                             for r, _n, _e in inits[:multi + 1])
            self.emit(depth, f"local {names} = {vals}", pc)
        elif all(e is not None for _r, _n, e in inits):
            names = ", ".join(n for _r, n, _e in inits)
            vals = ", ".join(e.s for _r, _n, e in inits)
            self.emit(depth, f"local {names} = {vals}", pc)
        else:
            names = ", ".join(n for _r, n, _e in inits)
            self.emit(depth, f"local {names}", pc)
            for _r, name, e in inits:
                if e is not None:
                    self.emit(depth, f"{name} = {e.s}", pc)
        for r, name in new:
            self.regs[r] = E(name)
            self.last_write[r] = pc

    def flush(self, pc: int, regs_written, depth: int) -> None:
        loc = self.locals_at(pc)
        for r in regs_written:
            if r not in loc:
                continue
            name = loc[r]
            v = self.regs.get(r)
            if v is None:
                continue
            e = self.as_e(v)
            if e.s == name:
                continue
            self.emit(depth, f"{name} = {e.s}", pc)
            self.regs[r] = E(name)

    # -- values -----------------------------------------------------------

    def values(self, a: int, b: int, pc: int) -> list[E]:
        if b > 0:
            out: list[E] = []
            for r in range(a, a + b - 1):
                v = self.regs.get(r)
                if isinstance(v, Multi):
                    # a call/vararg expands here and owns every later slot
                    out.append(E(v.src))
                    break
                out.append(self.reg(r, pc))
            return out
        out: list[E] = []
        v = self.regs.get(a)
        if isinstance(v, Multi):
            return [E(v.src)]
        out.append(self.reg(a, pc))
        for r in range(a + 1, self.top() + 1):
            vv = self.regs.get(r)
            if vv is None:
                continue
            if isinstance(vv, Multi):
                # the call expands into this and every later argument slot
                out.append(E(vv.src))
                break
            out.append(self.as_e(vv))
        return out

    def call_text(self, fnval, args: list[E]) -> str:
        if isinstance(fnval, Method):
            # R(A+1) holds the receiver; `obj:name(...)` supplies it implicitly.
            if fnval.name.startswith("[") and fnval.name.endswith("]"):
                argt = ", ".join([paren(fnval.obj, P_ATOM)] + [x.s for x in args[1:]])
                return f"{paren(fnval.obj, P_ATOM)}{fnval.name}({argt})"
            argt = ", ".join(x.s for x in args[1:])
            return f"{paren(fnval.obj, P_ATOM)}:{fnval.name}({argt})"
        argt = ", ".join(x.s for x in args)
        f = self.as_e(fnval)
        if f.p < P_ATOM:
            f = E(f"({f.s})")
        return f"{f.s}({argt})"

    def table(self, r: int) -> Table:
        v = self.regs.get(r)
        if isinstance(v, Table):
            return v
        t = Table()
        self.regs[r] = t
        return t

    # -- use analysis -----------------------------------------------------

    def reads_reg(self, pc: int, r: int) -> bool:
        op, a, b, c, _bx, _sbx = self.f(pc)
        nm = OPCODES[op][0]

        def rk(x: int) -> bool:
            return not (x & 0x100) and x == r

        if nm in ("MOVE", "UNM", "NOT", "LEN"):
            return b == r
        if nm == "GETTABLE":
            return rk(b) or rk(c)
        if nm == "SETTABLE":
            return rk(b) or rk(c)
        if nm == "SELF":
            return rk(b)
        if nm in ("ADD", "SUB", "MUL", "DIV", "MOD", "POW", "EQ", "LT", "LE"):
            return rk(b) or rk(c)
        if nm == "CONCAT":
            return b <= r <= c
        if nm in ("CALL", "TAILCALL"):
            return (b == 0 and r >= a + 1) or (b > 0 and (a + 1) <= r < (a + b))
        if nm == "RETURN":
            return (b == 0 and r >= a) or (b > 1 and a <= r < a + b - 1)
        if nm == "SETLIST":
            return (b == 0 and r >= a + 1) or (b > 0 and (a + 1) <= r < (a + b))
        if nm in ("SETGLOBAL", "SETUPVAL"):
            return a == r
        if nm == "TEST":
            return a == r
        if nm == "TESTSET":
            return b == r
        return False

    def writes_reg(self, pc: int, r: int) -> bool:
        """Does the instruction at pc overwrite register r?"""
        op, a, b, c, _bx, _sbx = self.f(pc)
        nm = OPCODES[op][0]
        if nm in ("MOVE", "LOADK", "LOADBOOL", "GETUPVAL", "GETGLOBAL",
                  "GETTABLE", "NEWTABLE", "ADD", "SUB", "MUL", "DIV", "MOD",
                  "POW", "UNM", "NOT", "LEN", "CONCAT", "CLOSURE", "TESTSET"):
            return a == r
        if nm == "LOADNIL":
            return a <= r <= b
        if nm == "SELF":
            return a <= r <= a + 1
        if nm in ("CALL", "VARARG"):
            if c == 0:
                return a <= r
            return a <= r <= a + c - 2
        if nm == "FORPREP":
            return a <= r <= a + 3
        if nm == "FORLOOP":
            return r in (a, a + 3)
        return False

    def consumed(self, pc: int, r: int) -> bool:
        """Is the value written to register r at pc read before it dies?

        Only looking at the next instruction (the old behaviour) missed the
        common shape `f(...)` used as an argument after some LOADKs, so the
        call was emitted both as a statement and inline - duplicating side
        effects. Walk forward until the register is overwritten or the block
        ends instead.
        """
        nxt = pc + 1
        if nxt >= len(self.p.code):
            return False
        if r not in self.locals_at(pc) and r in self.locals_at(nxt):
            return True
        end = min(len(self.p.code), pc + 64)
        for p in range(nxt, end):
            if self.reads_reg(p, r):
                return True
            if self.writes_reg(p, r):
                return False
            nm = self.ins_name(p)
            if nm in ("RETURN", "TAILCALL"):
                return False
            if nm == "JMP":
                tgt = self.jump_target(p)
                if 0 <= tgt < len(self.p.code) and self.reads_reg(tgt, r):
                    return True
                return False
            if nm in ("TEST", "TESTSET", "FORLOOP", "FORPREP"):
                return False
        return False

    # -- condition recovery ----------------------------------------------

    def cond_branch(self, pc: int):
        """Return (condition-to-jump, jump-target, fallthrough-pc)."""
        op, a, b, c, _bx, sbx = self.f(pc)
        nm = OPCODES[op][0]
        if nm in ("TEST", "TESTSET"):
            e = self.test_operand(b if nm == "TESTSET" else a, pc)
            if nm == "TESTSET":
                self.regs[a] = e
                self.last_write[a] = pc
            # lvm.c: jump when (is_false != C); C=0 -> on false, C=1 -> on true.
            jc = e if c == 1 else negate(e)
            return jc, self.jump_target(pc + 1), pc + 2
        if nm in ("EQ", "LT", "LE"):
            sym = {"EQ": "==", "LT": "<", "LE": "<="}[nm]
            cmp = cmpop(sym, self.rk_e(b, pc), self.rk_e(c, pc))
            # lvm.c: jump when (cmp == A); A=1 -> on true, A=0 -> on false.
            jc = cmp if a == 1 else negate(cmp)
            return jc, self.jump_target(pc + 1), pc + 2
        return E("true"), pc + 1, pc + 2

    def read_cond(self, pc: int, stop: int):
        """Walk value instructions up to the conditional at/after pc."""
        test_pc = pc
        while test_pc < stop and not self.is_cond(test_pc):
            self.exec_silent(test_pc)
            test_pc += 1
        if test_pc >= stop:
            return E("true"), stop, stop
        jump_if, tgt, _nxt = self.cond_branch(test_pc)
        return jump_if, tgt, test_pc

    def cond_target(self, pc: int):
        op, _a, _b, _c, _bx, _sbx = self.f(pc)
        nm = OPCODES[op][0]
        if nm in ("TEST", "TESTSET"):
            # TEST/TESTSET have no jump offset of their own: they skip the
            # following JMP when the test is true.
            if pc + 1 < len(self.p.code) and self.ins_name(pc + 1) == "JMP":
                return self.jump_target(pc + 1)
            return pc + 1
        if nm in ("EQ", "LT", "LE") and pc + 1 < len(self.p.code):
            return self.jump_target(pc + 1)
        return None

    def exec_silent(self, pc: int) -> None:
        old = self.out
        self.out = []
        try:
            self.step(pc, 0)
        finally:
            self.out = old

    # -- main loop --------------------------------------------------------

    def run(self, start: int, end: int, depth: int, skip_declare: bool = False) -> None:
        pc = start
        guard = 0
        while pc < end:
            guard += 1
            if guard > 200000:
                self.emit(depth, "-- decompiler guard: giving up here")
                return
            if pc in self.pending:
                for (reg, op, old) in self.pending.pop(pc):
                    cur = self.regs.get(reg)
                    right = self.as_e(cur) if cur is not None else E("nil")
                    prec = P_OR if op == "or" else P_AND
                    self.regs[reg] = binop(op, old, right, prec)
            # `return f(x)` compiles to TAILCALL followed by a RETURN, and every
            # function ends with RETURN 0 1. Those trailing RETURNs are
            # unreachable, and Lua 5.1 requires `return` to be the last
            # statement of its block, so emitting them yields invalid source
            # (`return ...  return ...`). Drop a RETURN that directly follows
            # a terminator.
            if self.ins_name(pc) == "RETURN" and pc > 0 and \
                    self.ins_name(pc - 1) in ("TAILCALL", "RETURN"):
                pc += 1
                continue
            nm = self.ins_name(pc)
            # Generic-for iterator setup lives in the registers immediately
            # before this JMP. Handle it before `declare` so the compiler's
            # synthetic iterator slots are not materialised as locals.
            if nm == "JMP" and self._is_generic_for(pc):
                pc = self.emit_generic_for(pc, depth)
                continue
            if not (skip_declare and pc == start):
                self.declare(pc, depth)

            if nm == "FORPREP":
                pc = self.emit_numeric_for(pc, end, depth)
                continue
            if pc in self.loops and self.loops[pc] <= end:
                pc = self.emit_loop(pc, self.loops[pc], depth)
                continue
            if self.is_cond(pc):
                op2, _a2, _b2, _c2, _bx2, _sbx2 = self.f(pc)
                # TESTSET copies the tested register only when it produces a
                # value (`local x = a or b`); sBx is meaningless for TEST and
                # TESTSET, so the old `sbx2 == 0` test never held and emit_if
                # stole the value sequence. Let step()'s pending merge handle it.
                value_test = (OPCODES[op2][0] == "TESTSET")
                if not value_test:
                    nxt = self.emit_if(pc, end, depth)
                    if nxt is not None:
                        pc = nxt
                        continue
            pc = self.step(pc, depth)

    def step(self, pc: int, depth: int) -> int:
        op, a, b, c, bx, sbx = self.f(pc)
        nm = OPCODES[op][0]
        written: list[int] = []

        def put(r: int, v) -> None:
            self.regs[r] = v
            self.last_write[r] = pc
            written.append(r)

        if nm == "MOVE":
            put(a, self.reg(b, pc))
        elif nm == "LOADK":
            put(a, self.ktext(bx))
        elif nm == "LOADBOOL":
            put(a, E("true" if b else "false"))
            if c:
                return pc + 2
        elif nm == "LOADNIL":
            for r in range(a, b + 1):
                put(r, E("nil"))
        elif nm == "GETUPVAL":
            put(a, E(self.upval_name(b)))
        elif nm == "GETGLOBAL":
            put(a, E(global_text(self.const_str(bx))))
        elif nm == "GETTABLE":
            put(a, field_text(self.rk_e(b, pc), self.rk_e(c, pc)))
        elif nm == "SETGLOBAL":
            self.emit(depth, f"{global_text(self.const_str(bx))} = {self.as_e(self.regs.get(a)).s}", pc)
        elif nm == "SETUPVAL":
            self.emit(depth, f"{self.upval_name(b)} = {self.as_e(self.regs.get(a)).s}", pc)
        elif nm == "SETTABLE":
            key = self.rk_e(b, pc)
            val = self.rk_e(c, pc)
            raw = self.regs.get(a)
            if isinstance(raw, Table):
                raw.fields.append((self.field_label(key), val))
            else:
                target = field_text(self.reg(a, pc), key)
                self.emit(depth, f"{target.s} = {val.s}", pc)
        elif nm == "SELF":
            obj = self.rk_e(b, pc)
            put(a + 1, obj)
            put(a, Method(obj, self.field_label(self.rk_e(c, pc))))
        elif nm in ("ADD", "SUB", "MUL", "DIV", "MOD", "POW"):
            sym = {"ADD": "+", "SUB": "-", "MUL": "*", "DIV": "/", "MOD": "%", "POW": "^"}[nm]
            prec = P_POW if nm == "POW" else (P_MUL if nm in ("MUL", "DIV", "MOD") else P_ADD)
            put(a, binop(sym, self.rk_e(b, pc), self.rk_e(c, pc), prec, right_assoc=(nm == "POW")))
        elif nm == "UNM":
            put(a, E(f"-{paren(self.reg(b, pc), P_UNARY)}", P_UNARY))
        elif nm == "NOT":
            put(a, negate(self.reg(b, pc)))
        elif nm == "LEN":
            put(a, E(f"#{paren(self.reg(b, pc), P_UNARY)}", P_UNARY))
        elif nm == "CONCAT":
            parts = [self.reg(r, pc) for r in range(b, c + 1)]
            expr = parts[0]
            for nxt in parts[1:]:
                expr = binop("..", expr, nxt, P_CONCAT, right_assoc=True)
            put(a, expr)
        elif nm == "NEWTABLE":
            put(a, Table())
        elif nm == "SETLIST":
            tbl = self.table(a)
            # SETLIST's B is the number of values, unlike CALL/RETURN where B
            # counts the function plus arguments. Passing B to values() (which
            # drops its last slot) used to lose the final array element.
            vals = self.values(a + 1, b + 1, pc) if b > 0 else self.values(a + 1, 0, pc)
            tbl.items.extend(vals)
            if c == 0:
                # next word is the raw block index
                return pc + 2
        elif nm == "CALL":
            args = self.values(a + 1, b, pc)
            fnval = self.regs.get(a)
            text = self.call_text(fnval if fnval is not None else E(f"t{a}"), args)
            if c == 1 or not self.consumed(pc, a):
                # expression-statement: Lua still materialises one result in A
                self.emit(depth, text, pc)
                self.regs[a] = E(text)
                self.last_write[a] = pc
            elif c == 2:
                put(a, E(text))
            else:
                put(a, Multi(text))
        elif nm == "TAILCALL":
            args = self.values(a + 1, b, pc)
            fnval = self.regs.get(a)
            self.emit(depth, "return " + self.call_text(fnval if fnval is not None else E(f"t{a}"), args), pc)
        elif nm == "RETURN":
            vals = self.values(a, b, pc)
            if not vals or (len(vals) == 1 and vals[0].s == "nil"):
                self.emit(depth, "return", pc)
            else:
                self.emit(depth, "return " + ", ".join(v.s for v in vals), pc)
        elif nm == "VARARG":
            if b == 0:
                put(a, Multi("..."))
            elif b == 1:
                pass
            elif b == 2:
                # B-1 == 1: a single result.
                put(a, E("..."))
            else:
                # B-1 > 1: the vararg fills A..A+B-2. A Multi makes declare()
                # fold the whole run into `local a, b, ... = ...`; a single E()
                # would leave every register after A nil.
                put(a, Multi("..."))
        elif nm == "CLOSURE":
            child = self.p.protos[bx]
            put(a, self.closure(child, depth))
            # upvalue binding pseudo-instructions follow
            upc = len(child.upvalues)
            for k in range(upc):
                pc2 = pc + 1 + k
                if pc2 < len(self.p.code):
                    o2, _a2, b2, _c2, _bx2, _sbx2 = self.f(pc2)
                    if OPCODES[o2][0] == "MOVE":
                        self.regs[b2] = self.reg(b2, pc2)
            return pc + 1 + upc
        elif nm == "CLOSE":
            pass
        elif nm == "JMP":
            tgt = pc + 1 + sbx
            if self.loop_stack and tgt >= self.loop_stack[-1] and tgt > pc:
                self.emit(depth, "break", pc)
            elif tgt < pc:
                pass
            else:
                return tgt
        elif nm == "TESTSET":
            if pc + 1 < len(self.p.code) and self.ins_name(pc + 1) == "JMP":
                old = self.reg(b, pc)
                put(a, old)
                target = self.jump_target(pc + 1)
                self.pending.setdefault(target, []).append(
                    (a, "or" if c == 1 else "and", old))
                return pc + 2
            self.cond_branch(pc)
            return pc + 2
        elif nm == "TEST":
            self.cond_branch(pc)
            return pc + 2
        elif nm in ("EQ", "LT", "LE"):
            return pc + 2
        else:
            self.emit(depth, f"-- unhandled {nm} {a} {b} {c}", pc)

        self.flush(pc, written, depth)
        return pc + 1

    # -- naming -----------------------------------------------------------

    def const_str(self, k: int) -> str:
        if 0 <= k < len(self.p.consts):
            kind, val = self.p.consts[k]
            if kind == "str":
                return val
        return f"K{k}"

    def upval_name(self, i: int) -> str:
        if 0 <= i < len(self.p.upvalues) and self.p.upvalues[i]:
            return self.p.upvalues[i]
        return f"U{i}"

    def field_label(self, key: E) -> str:
        if key.s.startswith('"') and key.s.endswith('"') and len(key.s) >= 2:
            raw = key.s[1:-1]
            if ident_ok(raw):
                return raw
        return f"[{key.s}]"

    def closure(self, child: Proto, depth: int = 0) -> E:
        """Relative-indented closure: body at +1 level, `end` at 0."""
        sub = Fn(self.o, child)
        sig = self.signature(child)
        sub.run(0, len(child.code), 0)
        lines = list(sub.out)
        while lines and (not lines[-1].strip() or _bare_return(lines[-1])):
            lines.pop()
        body = "\n".join("  " + ln for ln in lines) if lines else ""
        text = f"function({sig})"
        if body:
            text += "\n" + body + "\nend"
        else:
            text += " end"
        return E(text)

    def signature(self, proto: Proto) -> str:
        loc = {}
        i = 0
        for name, start, _end in proto.locvars:
            if start == 0:
                loc[i] = name if name and ident_ok(name) else f"l{i}"
                i += 1
        params = [loc.get(k, f"l{k}") for k in range(proto.numparams)]
        if proto.is_vararg:
            params.append("...")
        return ", ".join(params)

    # -- constructs -------------------------------------------------------

    def emit_numeric_for(self, pc: int, end: int, depth: int) -> int:
        _op, a, _b, _c, _bx, sbx = self.f(pc)
        forloop = pc + 1 + sbx
        init = self.reg(a, pc)
        limit = self.reg(a + 1, pc)
        step = self.reg(a + 2, pc)
        var_reg = a + 3
        name = self.locals_at(pc + 1).get(var_reg)
        if not name:
            self.temps.add(var_reg)
            name = f"t{var_reg}"
        head = f"for {name} = {init.s}, {limit.s}"
        if not (step.s == "1"):
            head += f", {step.s}"
        self.emit(depth, head + " do", pc)
        self.suppress.add((pc + 1, var_reg))
        self.regs[var_reg] = E(name)
        self.loop_stack.append(forloop + 1)
        try:
            self.run(pc + 1, forloop, depth + 1)
        finally:
            self.loop_stack.pop()
        self.emit(depth, "end")
        return forloop + 1

    def _is_generic_for(self, pc: int) -> bool:
        tgt = self.jump_target(pc)
        return 0 <= tgt < len(self.p.code) and self.ins_name(tgt) == "TFORLOOP" and tgt > pc

    def emit_generic_for(self, pc: int, depth: int) -> int:
        tfor = self.jump_target(pc)
        _op, a, _b, c, _bx, _sbx = self.f(tfor)
        first = self.regs.get(a)
        if isinstance(first, Multi):
            # `for k,v in pairs(t) do` compiles the call as one Multi that
            # supplies iterator/state/control. Reusing the three register
            # values would re-evaluate the call and truncate it to one result.
            exprs = [E(first.src)]
        else:
            exprs = [self.reg(a + k, pc) for k in range(3)]
            if exprs[1].s == "nil":
                exprs = exprs[:1]
            elif exprs[2].s == "nil":
                exprs = exprs[:2]
        names = []
        for k in range(c):
            r = a + 3 + k
            nm = self.locals_at(pc + 1).get(r) or f"t{r}"
            self.suppress.add((pc + 1, r))
            self.regs[r] = E(nm)
            names.append(nm)
        self.emit(depth, f"for {', '.join(names)} in {', '.join(e.s for e in exprs)} do", pc)
        self.loop_stack.append(tfor + 2)
        try:
            self.run(pc + 1, tfor, depth + 1)
        finally:
            self.loop_stack.pop()
        self.emit(depth, "end")
        return tfor + 2

    def emit_loop(self, pc: int, end_pc: int, depth: int) -> int:
        last = end_pc - 1
        back = last >= pc and self.ins_name(last) == "JMP" and self.jump_target(last) == pc
        # `repeat ... until c` is the only loop whose condition sits directly
        # before the back edge. The conditional jump targets the loop start
        # (continue when c is false), not end_pc.
        is_repeat = back and last - 1 >= pc and self.is_cond(last - 1)
        if is_repeat:
            cond_pc = last - 1
            self.out.append("  " * depth + "repeat")
            self.loop_stack.append(end_pc)
            try:
                # Run the body and any condition setup up to the conditional.
                # The old same-line heuristic could walk back into the body
                # (especially for one-line repeats) and drop it.
                self.run(pc, cond_pc, depth + 1, skip_declare=True)
                jump_if, _tgt, _nxt = self.cond_branch(cond_pc)
                self.emit(depth, f"until {negate(jump_if).s}")
            finally:
                self.loop_stack.pop()
            return end_pc
        cond, tgt, test_pc = self.read_cond(pc, end_pc)
        if tgt == end_pc and test_pc < end_pc:
            self.out.append("  " * depth + f"while {negate(cond).s} do")
            self.loop_stack.append(end_pc)
            try:
                self.run(test_pc + 2, last, depth + 1)
            finally:
                self.loop_stack.pop()
            self.emit(depth, "end")
            return end_pc
        if back:
            # `while true do ... end`: the back edge is unconditional. Any
            # guarded break in the body is handled by emit_if using the loop
            # stack.
            self.out.append("  " * depth + "while true do")
            self.loop_stack.append(end_pc)
            try:
                self.run(pc, last, depth + 1, skip_declare=True)
            finally:
                self.loop_stack.pop()
            self.emit(depth, "end")
            return end_pc
        self.emit(depth, "-- unrecognised loop", pc)
        saved = self.loops.pop(pc, None)
        try:
            self.run(pc, end_pc, depth + 1)
        finally:
            if saved is not None:
                self.loops[pc] = saved
        return end_pc

    def emit_if(self, pc: int, end: int, depth: int):
        # Inside a loop, `if c then break end` has two shapes: the condition
        # jumps over a JMP to the loop end (normal case), or it jumps back to
        # the loop start while the fallthrough JMP exits (guard at the bottom).
        # In both cases `negate(condition)` is the break condition.
        if self.loop_stack and pc + 2 < end and self.ins_name(pc + 2) == "JMP":
            loop_end = self.loop_stack[-1]
            body_tgt = self.jump_target(pc + 1)
            break_tgt = self.jump_target(pc + 2)
            if break_tgt >= loop_end:
                cond = self.cond_branch(pc)[0]
                self.emit(depth, f"if {negate(cond).s} then break end", pc)
                return loop_end if body_tgt <= pc else body_tgt
        # Collect a run of comparisons. Every comparison but the last jumps to
        # the same target B (the body); the last one jumps past it. That is the
        # `if a or b or ... then` shape. Loads between comparisons are silent.
        pairs: list[tuple[E, int, int]] = []
        operands: list = []           # value tested by each TEST/TESTSET pair
        test_c: list = []             # its C bit (1 = jump when true)
        p = pc
        while p < end:
            nm = self.ins_name(p)
            if nm in ("EQ", "LT", "LE", "TEST", "TESTSET") and p + 1 < end \
                    and self.ins_name(p + 1) == "JMP":
                tgt = self.jump_target(p + 1)
                pairs.append((self.cond_branch(p)[0], p, tgt))
                if nm in ("TEST", "TESTSET"):
                    _op, a2, b2, c2, _bx2, _sbx2 = self.f(p)
                    operands.append(self.test_operand(
                        b2 if nm == "TESTSET" else a2, p))
                    test_c.append(c2)
                else:
                    operands.append(None)
                    test_c.append(None)
                p += 2
                if len(pairs) > 1 and tgt != pairs[0][2]:
                    break
            elif nm in ("GETUPVAL", "GETGLOBAL", "GETTABLE", "MOVE", "LOADK",
                        "LOADBOOL", "LOADNIL", "NEWTABLE"):
                self.exec_silent(p)
                p += 1
            else:
                break
        if not pairs:
            return None
        body, first_pc = pairs[0][2], pairs[0][1]
        if body > end or body < first_pc + 2:
            return None
        if body == first_pc + 2:
            # `TEST; JMP +0` - a condition with an empty body. Emitting nothing
            # would lose the evaluation; the shipped scripts do contain
            # `if GetVariableInt(...) == 11 then end` guards.
            if len(pairs) == 1:
                self.emit(depth, f"if {negate(pairs[0][0]).s} then end", pc)
                return body
            return None

        if len(pairs) == 1:
            cond = negate(pairs[0][0])
            if body - 1 >= pc + 2 and self.ins_name(body - 1) == "JMP" \
                    and self.jump_target(body - 1) > body:
                else_end = self.jump_target(body - 1)
                self.emit(depth, f"if {cond.s} then", pc)
                mark = len(self.out)
                self.run(pc + 2, body - 1, depth + 1)
                then_empty = len(self.out) == mark
                self.emit(depth, "else")
                else_mark = len(self.out)
                self.run(body, else_end, depth + 1)
                self.emit(depth, "end")
                if then_empty and len(self.out) == else_mark + 1:
                    # Both branches are empty (`if cond then else end`). Keep
                    # the evaluation but collapse the layout, so it matches the
                    # one-line form emit_if produces for `TEST; JMP +0`.
                    del self.out[mark - 1:]
                    self.emit(depth, f"if {cond.s} then end", pc)
                return else_end
            self.emit(depth, f"if {cond.s} then", pc)
            mark = len(self.out)
            self.run(pc + 2, body, depth + 1)
            if len(self.out) == mark:
                # Body produced no statements. Do not drop the condition: it may
                # call a function or read engine state, and the shipped script
                # evaluated it (`if GetVariableInt(...) == 11 then end` guards
                # appear in real scripts). Keep it as an empty one-line if.
                self.out[-1] = "  " * depth + f"if {cond.s} then end"
                return body
            self.emit(depth, "end")
            return body

        last_jc, last_pc, last_tgt = pairs[-1]

        # A short-circuit chain can initialise a local instead of forming a
        # condition: `local case = t[k] or t.Default` (the game's switch
        # idiom). The merge pc is where `declare` would have emitted that
        # local, but emit_if consumes it, so rebuild the value here from the
        # operands the chain tested and then test the local itself.
        init = None
        if self.ins_name(last_pc) in ("TEST", "TESTSET") \
                and all(e is not None for e in operands):
            reg = self.f(last_pc)[1]
            prev = self.locals_at(last_pc - 1) if last_pc > 0 else {}
            cur = self.locals_at(last_pc)
            if reg in cur and reg not in prev:
                v = self.regs.get(reg)
                already = v is not None and self.as_e(v).s == cur[reg]
                if not already:
                    init = (reg, cur[reg])
        if init is not None:
            reg, name = init
            op = "or" if test_c[0] == 1 else "and"
            prec = P_OR if op == "or" else P_AND
            value = operands[0]
            for e in operands[1:]:
                value = binop(op, value, e, prec)
            self.emit(depth, f"local {name} = {value.s}", pc)
            self.regs[reg] = E(name)
            self.last_write[reg] = last_pc
            self.emit(depth, f"if {name} then", pc)
            self.run(last_pc + 2, last_tgt, depth + 1)
            self.emit(depth, "end")
            return last_tgt

        parts = [q[0] for q in pairs[:-1]] + [negate(last_jc)]
        cond = parts[0]
        for q in parts[1:]:
            cond = binop("or", cond, q, P_OR)
        self.emit(depth, f"if {cond.s} then", pc)
        self.run(last_pc + 2, last_tgt, depth + 1)
        self.emit(depth, "end")
        return last_tgt

    # -- output -----------------------------------------------------------

    def text(self) -> str:
        if not self.temps:
            return "\n".join(self.out)
        names = ", ".join(f"t{r}" for r in sorted(self.temps))
        return f"local {names}\n" + "\n".join(self.out)


def unwrap_root(root: Proto) -> Proto:
    """Return the main body of a wrapped chunk, or `root` when it is real code.

    The shipped chunk wrapper is exactly `CLOSURE 0 0; CALL 0 1 1; RETURN`.
    Require the no-argument/no-result CALL and the trailing RETURN(s), so a
    real `local f = function() end f()` is not mistaken for the wrapper (its
    call is preceded by a MOVE and is not the second instruction).
    """
    code = root.code
    if not root.protos or len(code) not in (3, 4):
        return root
    op0, a0, _b0, _c0, bx0, _sbx0 = fields(code[0])
    op1, a1, b1, c1, _bx1, _sbx1 = fields(code[1])
    if (op0 != OPS["CLOSURE"] or a0 != 0 or bx0 != 0
            or op1 != OPS["CALL"] or a1 != 0 or b1 != 1 or c1 != 1):
        return root
    if any((ins & 0x3F) != OPS["RETURN"] for ins in code[2:]):
        return root
    return root.protos[0]


def decompile(data: bytes, offset: int = 0, opts: Options | None = None) -> str:
    opts = opts or Options()
    lu = Lundump(data, offset)
    root = unwrap_root(lu.parse())
    fn = Fn(opts, root)
    fn.run(0, len(root.code), 0)
    text = fn.text()
    # the implicit `return` of a chunk body carries no meaning for a reader
    lines = text.split("\n")
    while lines and (not lines[-1].strip() or _bare_return(lines[-1])):
        lines.pop()
    text = "\n".join(lines)
    syms = getattr(opts, "symbols", None)
    if syms is not None and getattr(opts, "symbol_names", True):
        # Comments only - the output still compiles to the same bytecode.
        text = syms.annotate(text)
    return text


def main() -> int:
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    opts = Options()
    if "--lines" in args:
        opts.show_lines = True
        args.remove("--lines")
    if args and args[0] == "--scan":
        path, off = args[1], int(args[2], 16)
        data = open(path, "rb").read()
        print(decompile(data, off, opts))
        return 0
    path = args[0]
    offset = 0
    if "--offset" in args:
        offset = int(args[args.index("--offset") + 1], 16)
    with open(path, "rb") as fh:
        data = fh.read()
    print(decompile(data, offset, opts))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
