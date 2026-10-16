#!/usr/bin/env python3
"""Minimal Lua 5.1 bytecode (lundump) reader.

Parses one compiled Lua 5.1 chunk and prints its prototype tree with string and
number constants. This reveals the API surface a chunk uses (function names,
global keys, error messages) without running it. Clean-room: written from the
public Lua 5.1 undump format.

Usage:
    python tools/lua51_lundump.py <binary> <file_offset_hex>
"""
from __future__ import annotations

import struct
import sys

TNIL, TBOOLEAN, TNUMBER, TSTRING = 0, 1, 3, 4


class Reader:
    def __init__(self, data: bytes, pos: int = 0):
        self.d = data
        self.p = pos

    def bytes(self, n: int) -> bytes:
        b = self.d[self.p:self.p + n]
        self.p += n
        return b

    def byte(self) -> int:
        b = self.d[self.p]
        self.p += 1
        return b


class Lundump:
    def __init__(self, data: bytes, pos: int):
        self.r = Reader(data, pos)
        sig = self.r.bytes(4)
        assert sig == b"\x1bLua", f"bad signature {sig!r}"
        self.version = self.r.byte()
        self.fmt = self.r.byte()
        self.endian = self.r.byte()
        self.size_int = self.r.byte()
        self.size_szt = self.r.byte()
        self.size_ins = self.r.byte()
        self.size_num = self.r.byte()
        self.integral = self.r.byte()
        assert self.endian == 1, "only little-endian supported"
        self.int_fmt = "<i" if self.size_int == 4 else "<q"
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
        v = struct.unpack_from(self.int_fmt, self.r.d, self.r.p)[0]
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

    def read_proto(self, depth: int, out: list) -> None:
        src = self.read_string()
        linedef = self.read_int()
        lastlinedef = self.read_int()
        nups = self.r.byte()
        numparams = self.r.byte()
        is_vararg = self.r.byte()
        maxstack = self.r.byte()
        ncode = self.read_int()
        code = [self.read_int() for _ in range(ncode)]
        nconst = self.read_int()
        consts = []
        for _ in range(nconst):
            t = self.r.byte()
            if t == TNIL:
                consts.append(("nil", None))
            elif t == TBOOLEAN:
                consts.append(("bool", self.r.byte()))
            elif t == TNUMBER:
                consts.append(("num", self.read_number()))
            elif t == TSTRING:
                consts.append(("str", self.read_string()))
            else:
                raise ValueError(f"bad constant type {t}")
        ind = "  " * depth
        nm = f" @{src}" if src else ""
        print(f"{ind}proto line {linedef}-{lastlinedef}  params={numparams} "
              f"vararg={is_vararg} upvals={nups} stack={maxstack} "
              f"code={ncode}{nm}")
        for kind, val in consts:
            if kind == "str":
                print(f"{ind}  str  {val!r}")
            elif kind == "num":
                print(f"{ind}  num  {val}")
        nproto = self.read_int()
        for _ in range(nproto):
            self.read_proto(depth + 1, out)
        nline = self.read_int()
        self.r.p += nline * self.size_int
        nloc = self.read_int()
        for _ in range(nloc):
            self.read_string()
            self.read_int()
            self.read_int()
        nup = self.read_int()
        ups = [self.read_string() for _ in range(nup)]
        if ups:
            print(f"{ind}  upvalues: {ups}")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    path, off = sys.argv[1], int(sys.argv[2], 16)
    data = open(path, "rb").read()
    lu = Lundump(data, off)
    print(f"Lua chunk at file offset 0x{off:x} -> VA 0x{0x140000000 + off + 0x1000:x}")
    print(lu.header())
    print("-" * 60)
    lu.read_proto(0, [])
    print("-" * 60)
    print(f"consumed {lu.r.p - off} bytes (end offset 0x{lu.r.p:x})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
