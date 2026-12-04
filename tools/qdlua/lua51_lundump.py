#!/usr/bin/env python3
"""Minimal Lua 5.1 bytecode (lundump) reader.

Parses one compiled Lua 5.1 chunk and reports its prototype tree with string and
number constants. This reveals the API surface a chunk uses (function names,
global keys, error messages) without running it. Clean-room: written from the
public Lua 5.1 undump format.

Exposes a small API for other tools:

    from lua51_lundump import Lundump, Proto
    lu = Lundump(data, offset)
    proto = lu.parse()          # -> Proto (recursive)
    end = lu.r.p                # end offset (byte after the chunk)
    print(render(proto))

Usage:
    py -3 tools/qdlua/lua51_lundump.py <binary> <file_offset_hex>
"""
from __future__ import annotations

import struct
import sys
import os

# Support running from tools/qdlua/ or tools/ — add both to path so sibling
# modules (bigfile, extract_lua, script_api) resolve correctly regardless of CWD.
_HERE = os.path.dirname(os.path.abspath(__file__))
_PARENT = os.path.dirname(_HERE)
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
if _PARENT not in sys.path:
    sys.path.insert(0, _PARENT)

TNIL, TBOOLEAN, TNUMBER, TSTRING = 0, 1, 3, 4


class Reader:
    def __init__(self, data: bytes, pos: int = 0):
        self.d = data
        self.p = pos

    def bytes(self, n: int) -> bytes:
        b = self.d[self.p:self.p + n]
        if len(b) != n:
            raise ValueError("unexpected end of data")
        self.p += n
        return b

    def byte(self) -> int:
        b = self.d[self.p]
        self.p += 1
        return b


class Proto:
    __slots__ = ("source", "linedef", "lastlinedef", "nups", "numparams", "is_vararg",
                 "maxstack", "code", "consts", "protos", "upvalues", "lines", "locvars")

    def __init__(self):
        self.source = None
        self.linedef = 0
        self.lastlinedef = 0
        self.nups = 0
        self.numparams = 0
        self.is_vararg = 0
        self.maxstack = 0
        self.code: list[int] = []
        self.consts: list[tuple[str, object]] = []
        self.protos: list["Proto"] = []
        self.upvalues: list[str | None] = []
        # Debug info (present only when the chunk was compiled with it).
        self.lines: list[int] = []                      # source line per instruction
        self.locvars: list[tuple[str, int, int]] = []   # (name, startpc, endpc)

    def strings(self):
        """Yield every string constant (and the source name) in this subtree."""
        if self.source:
            yield self.source
        for kind, val in self.consts:
            if kind == "str" and val is not None:
                yield val
        for up in self.upvalues:
            if up:
                yield up
        for p in self.protos:
            yield from p.strings()


class Lundump:
    def __init__(self, data: bytes, pos: int):
        self.r = Reader(data, pos)
        sig = self.r.bytes(4)
        if sig != b"\x1bLua":
            raise ValueError(f"bad signature {sig!r}")
        self.version = self.r.byte()
        self.fmt = self.r.byte()
        self.endian = self.r.byte()
        self.size_int = self.r.byte()
        self.size_szt = self.r.byte()
        self.size_ins = self.r.byte()
        self.size_num = self.r.byte()
        self.integral = self.r.byte()
        if self.endian != 1:
            raise ValueError("only little-endian Lua chunks are supported")
        if self.size_int not in (4, 8):
            raise ValueError(f"unsupported lua_Integer size {self.size_int}")
        if self.size_szt not in (4, 8):
            raise ValueError(f"unsupported size_t size {self.size_szt}")
        self.int_fmt = "<i" if self.size_int == 4 else "<q"
        self.size_fmt = "<I" if self.size_szt == 4 else "<Q"
        if self.size_num == 8:
            self.num_fmt = "<i" if self.integral else "<d"
        elif self.size_num == 4:
            self.num_fmt = "<i" if self.integral else "<f"
        else:
            raise ValueError(f"unsupported lua_Number size {self.size_num}")

    def header(self) -> str:
        return (f"version=0x{self.version:02x} format={self.fmt} endian={self.endian} "
                f"int={self.size_int} size_t={self.size_szt} instr={self.size_ins} "
                f"number={self.size_num} integral={self.integral}")

    def read_int(self) -> int:
        v = struct.unpack_from(self.int_fmt, self.r.d, self.r.p)[0]
        self.r.p += self.size_int
        return v

    def read_size(self) -> int:
        v = struct.unpack_from(self.size_fmt, self.r.d, self.r.p)[0]
        self.r.p += self.size_szt
        return v

    def read_number(self) -> float:
        v = struct.unpack_from(self.num_fmt, self.r.d, self.r.p)[0]
        self.r.p += self.size_num
        return v

    def read_string(self) -> str | None:
        n = self.read_size()
        if n == 0:
            return None
        raw = self.r.bytes(n)
        return raw[:-1].decode("latin-1", "replace")  # drop trailing NUL

    def parse(self) -> Proto:
        return self._read_proto()

    def _read_proto(self) -> Proto:
        p = Proto()
        p.source = self.read_string()
        p.linedef = self.read_int()
        p.lastlinedef = self.read_int()
        p.nups = self.r.byte()
        p.numparams = self.r.byte()
        p.is_vararg = self.r.byte()
        p.maxstack = self.r.byte()
        ncode = self.read_int()
        p.code = [self.read_int() for _ in range(ncode)]
        nconst = self.read_int()
        for _ in range(nconst):
            t = self.r.byte()
            if t == TNIL:
                p.consts.append(("nil", None))
            elif t == TBOOLEAN:
                p.consts.append(("bool", self.r.byte()))
            elif t == TNUMBER:
                p.consts.append(("num", self.read_number()))
            elif t == TSTRING:
                p.consts.append(("str", self.read_string()))
            else:
                raise ValueError(f"bad constant type {t}")
        nproto = self.read_int()
        p.protos = [self._read_proto() for _ in range(nproto)]
        nline = self.read_int()
        p.lines = [self.read_int() for _ in range(nline)]
        nloc = self.read_int()
        for _ in range(nloc):
            name = self.read_string()
            p.locvars.append((name, self.read_int(), self.read_int()))
        nup = self.read_int()
        p.upvalues = [self.read_string() for _ in range(nup)]
        return p


def render(proto: Proto, depth: int = 0) -> list[str]:
    out = []
    ind = "  " * depth
    nm = f" @{proto.source}" if proto.source else ""
    out.append(f"{ind}proto line {proto.linedef}-{proto.lastlinedef}  params={proto.numparams} "
               f"vararg={proto.is_vararg} upvals={proto.nups} stack={proto.maxstack} "
               f"code={len(proto.code)}{nm}")
    for kind, val in proto.consts:
        if kind == "str":
            out.append(f"{ind}  str  {val!r}")
        elif kind == "num":
            out.append(f"{ind}  num  {val}")
    for child in proto.protos:
        out.extend(render(child, depth + 1))
    if proto.upvalues:
        out.append(f"{ind}  upvalues: {proto.upvalues}")
    return out


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    path, off = sys.argv[1], int(sys.argv[2], 16)
    data = open(path, "rb").read()
    lu = Lundump(data, off)
    print(f"Lua chunk at file offset 0x{off:x}")
    print(lu.header())
    print("-" * 60)
    proto = lu.parse()
    print("\n".join(render(proto)))
    print("-" * 60)
    print(f"consumed {lu.r.p - off} bytes (end offset 0x{lu.r.p:x})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
