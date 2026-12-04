#!/usr/bin/env python3
"""Lua 5.1 bytecode disassembler (clean-room, from the public Lua 5.1 opcode layout).

`tools/qdlua/lua51_lundump.py` parses a chunk into a prototype tree with
constants and upvalue names. This module decodes the *instruction stream* so the
body of a function (argument handling, global/table reads, closures) is readable
without running it.

Usage:
    py -3 tools/qdlua/lua51_disasm.py <binary> <file_offset_hex> [--filter SUBSTR] [--depth N]
"""
from __future__ import annotations

import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_PARENT = os.path.dirname(_HERE)
if _HERE not in sys.path: sys.path.insert(0, _HERE)
if _PARENT not in sys.path: sys.path.insert(0, _PARENT)

from lua51_lundump import Lundump, Proto  # noqa: E402

# Lua 5.1 opcodes, lopcodes.h order. Mode: A=ABC, x=ABx, s=AsBx.
OPCODES = [
    ("MOVE", "A"), ("LOADK", "x"), ("LOADBOOL", "ABC"), ("LOADNIL", "ABC"),
    ("GETUPVAL", "ABC"), ("GETGLOBAL", "x"), ("GETTABLE", "ABC"), ("SETGLOBAL", "x"),
    ("SETUPVAL", "ABC"), ("SETTABLE", "ABC"), ("NEWTABLE", "ABC"), ("SELF", "ABC"),
    ("ADD", "ABC"), ("SUB", "ABC"), ("MUL", "ABC"), ("DIV", "ABC"),
    ("MOD", "ABC"), ("POW", "ABC"), ("UNM", "ABC"), ("NOT", "ABC"),
    ("LEN", "ABC"), ("CONCAT", "ABC"), ("JMP", "s"), ("EQ", "ABC"),
    ("LT", "ABC"), ("LE", "ABC"), ("TEST", "ABC"), ("TESTSET", "ABC"),
    ("CALL", "ABC"), ("TAILCALL", "ABC"), ("RETURN", "ABC"), ("FORLOOP", "s"),
    ("FORPREP", "s"), ("TFORLOOP", "ABC"), ("SETLIST", "ABC"), ("CLOSE", "ABC"),
    ("CLOSURE", "x"), ("VARARG", "ABC"),
]


def fields(ins: int):
    op = ins & 0x3F
    a = (ins >> 6) & 0xFF
    c = (ins >> 14) & 0x1FF
    b = (ins >> 23) & 0x1FF
    bx = (b << 9) | c
    return op, a, b, c, bx, bx - 131071


def const_text(proto: Proto, idx: int) -> str:
    if 0 <= idx < len(proto.consts):
        kind, val = proto.consts[idx]
        if kind == "str":
            return f'"{val}"'
        if kind == "num":
            return str(val)
        if kind == "bool":
            return "true" if val else "false"
        return "nil"
    return f"K{idx}?"


def rk(proto: Proto, x: int) -> str:
    if x & 0x100:
        return const_text(proto, x - 0x100)
    return f"R{x}"


def upval_name(proto: Proto, i: int) -> str:
    if 0 <= i < len(proto.upvalues) and proto.upvalues[i]:
        return proto.upvalues[i]
    return f"U{i}"


def disasm(proto: Proto, indent: str = "") -> list[str]:
    out = [f"{indent}; params={proto.numparams} vararg={proto.is_vararg} "
           f"stack={proto.maxstack} instrs={len(proto.code)} upvals={proto.upvalues}"]
    for pc, ins in enumerate(proto.code):
        op, a, b, c, bx, sbx = fields(ins)
        if op >= len(OPCODES):
            out.append(f"{indent}{pc:4d} <bad op {op}>")
            continue
        name, mode = OPCODES[op]
        if mode == "x":
            args = f"{a} {bx}"
        elif mode == "s":
            args = f"{a} {sbx}"
        else:
            args = f"{a} {b} {c}"
        comment = ""
        if name in ("GETGLOBAL", "SETGLOBAL", "LOADK"):
            comment = const_text(proto, bx)
        elif name == "CLOSURE":
            comment = f"proto #{bx}"
        elif name in ("GETUPVAL", "SETUPVAL"):
            comment = upval_name(proto, b)
        elif name in ("GETTABLE", "SETTABLE", "SELF"):
            comment = f"{rk(proto, b)} {rk(proto, c)}"
        tail = f"  ; {comment}" if comment else ""
        out.append(f"{indent}{pc:4d} {name:<11} {args:<10}{tail}")
    return out


def matches(proto: Proto, needle: str) -> bool:
    needle = needle.lower()
    own = [proto.source or ""]
    own += [v for k, v in proto.consts if k == "str" and v]
    own += [u for u in proto.upvalues if u]
    return any(needle in s.lower() for s in own)


def walk(proto: Proto, needle: str | None, depth: int, maxdepth: int,
         path: str, out: list[str]) -> None:
    if depth > maxdepth:
        return
    keep = needle is None or matches(proto, needle)
    if keep:
        out.append(f"# proto {path}  line {proto.linedef}-{proto.lastlinedef}")
        out.extend(disasm(proto, "    "))
        out.append("")
    if depth < maxdepth:
        for i, child in enumerate(proto.protos):
            walk(child, needle, depth + 1, maxdepth, f"{path}.{i}", out)


def find_proto(root: Proto, path: str) -> Proto | None:
    """Resolve a dotted prototype path such as '0.12' or '0.12.3'."""
    node = root
    parts = path.split(".")
    if parts and parts[0] == "0":  # leading 0 denotes the root proto itself
        parts = parts[1:]
    for part in parts:
        if not part.isdigit():
            return None
        idx = int(part)
        if idx >= len(node.protos):
            return None
        node = node.protos[idx]
    return node


def main() -> int:
    args = sys.argv[1:]
    if len(args) < 2:
        print(__doc__)
        return 2
    path, off = args[0], int(args[1], 16)
    needle = None
    maxdepth = 99
    one = None
    i = 2
    while i < len(args):
        if args[i] in ("--filter", "--depth", "--path") and i + 1 >= len(args):
            print(f"{args[i]} needs an argument")
            return 2
        if args[i] == "--filter":
            needle = args[i + 1]
            i += 2
        elif args[i] == "--depth":
            try:
                maxdepth = int(args[i + 1])
            except ValueError:
                print("--depth needs an integer")
                return 2
            i += 2
        elif args[i] == "--path":
            one = args[i + 1]
            i += 2
        else:
            print(f"unknown option {args[i]}")
            return 2
    data = open(path, "rb").read()
    lu = Lundump(data, off)
    print(f"Lua chunk at 0x{off:x}  {lu.header()}")
    proto = lu.parse()
    if one is not None:
        node = find_proto(proto, one)
        if node is None:
            print(f"no proto at path {one}")
            return 1
        print(f"# proto {one}  line {node.linedef}-{node.lastlinedef}  "
              f"upvals={node.upvalues}")
        print("\n".join(disasm(node, "    ")))
        return 0
    out: list[str] = []
    walk(proto, needle, 0, maxdepth, "0", out)
    print("\n".join(out))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
