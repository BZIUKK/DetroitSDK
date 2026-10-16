#!/usr/bin/env python3
"""Minimal, dependency-free PE report.

Prints sections, data directories, imports, TLS callbacks and the Rich header
for a Windows PE file. Used to complement Ghidra/REA evidence and to build the
Phase 3 version database (by exe SHA-256). Read-only; never executes the target.

Usage:
    python tools/pe_report.py <path-to-pe>
"""
from __future__ import annotations

import hashlib
import struct
import sys
from dataclasses import dataclass

MACHINES = {0x014C: "x86", 0x8664: "x86_64", 0xAA64: "arm64"}
# Index -> (name, directory that holds [VirtualAddress, Size])
DATA_DIR_NAMES = [
    "Export", "Import", "Resource", "Exception", "Security", "BaseReloc",
    "Debug", "Architecture", "GlobalPtr", "TLS", "LoadConfig", "BoundImport",
    "IAT", "DelayImport", "CLR", "Reserved",
]


@dataclass
class Section:
    name: str
    virtual_address: int
    virtual_size: int
    raw_pointer: int
    raw_size: int
    characteristics: int

    @property
    def readable(self) -> bool:
        return bool(self.characteristics & 0x40000000)

    @property
    def writable(self) -> bool:
        return bool(self.characteristics & 0x80000000)

    @property
    def executable(self) -> bool:
        return bool(self.characteristics & 0x20000000)


def rva_to_offset(sections: list[Section], rva: int) -> int | None:
    for s in sections:
        if s.virtual_address <= rva < s.virtual_address + max(s.virtual_size, s.raw_size):
            return s.raw_pointer + (rva - s.virtual_address)
    return None


def read_cstr(data: bytes, off: int, limit: int = 260) -> str:
    end = data.find(b"\x00", off, off + limit)
    if end == -1:
        end = min(off + limit, len(data))
    return data[off:end].decode("latin-1", "replace")


def parse(path: str) -> int:
    data = open(path, "rb").read()
    print(f"file      : {path}")
    print(f"size      : {len(data)} bytes")
    print(f"sha256    : {hashlib.sha256(data).hexdigest()}")

    if data[:2] != b"MZ":
        print("not a PE (no MZ)")
        return 1
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if data[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
        print("not a PE (no PE signature)")
        return 1

    coff = e_lfanew + 4
    machine, n_sections, _ts, _sym, _nsym, opt_size, characteristics = struct.unpack_from(
        "<HHIIIHH", data, coff
    )
    opt = coff + 20
    magic = struct.unpack_from("<H", data, opt)[0]
    is_pe32p = magic == 0x20B
    print(f"machine   : {MACHINES.get(machine, hex(machine))} "
          f"({'PE32+' if is_pe32p else 'PE32'})")
    print(f"sections  : {n_sections}")
    print(f"chars     : 0x{characteristics:04x}"
          f"{' DLL' if characteristics & 0x2000 else ''}")
    # Subsystem lives at 0x44 in both PE32 and PE32+ optional headers.
    subsystem = struct.unpack_from("<H", data, opt + 0x44)[0]
    entry = struct.unpack_from("<I", data, opt + 0x10)[0]
    image_base = struct.unpack_from("<Q" if is_pe32p else "<I", data, opt + 0x18)[0]
    dll_chars = struct.unpack_from("<H", data, opt + 0x46)[0]
    print(f"subsystem : {subsystem}"
          f"{' (GUI)' if subsystem == 2 else ' (CUI)' if subsystem == 3 else ''}")
    print(f"entrypoint: 0x{image_base + entry:x} (image base 0x{image_base:x})")
    print(f"dllchars  : 0x{dll_chars:04x}"
          f"{' CFG' if dll_chars & 0x4000 else ''}"
          f"{' NX' if dll_chars & 0x0100 else ''}"
          f"{' ASLR' if dll_chars & 0x0040 else ''}"
          f"{' HighEntropyVA' if dll_chars & 0x0020 else ''}")

    dd_off = opt + (0x70 if is_pe32p else 0x60)
    n_dd = struct.unpack_from("<I", data, opt + (0x6C if is_pe32p else 0x5C))[0]
    dirs = [struct.unpack_from("<II", data, dd_off + 8 * i) for i in range(min(n_dd, 16))]

    sec_off = opt + opt_size
    sections = []
    for i in range(n_sections):
        base = sec_off + 40 * i
        name = data[base:base + 8].rstrip(b"\x00").decode("latin-1", "replace")
        vsize, va, rsize, rptr = struct.unpack_from("<IIII", data, base + 8)
        chars = struct.unpack_from("<I", data, base + 36)[0]
        sections.append(Section(name, va, vsize, rptr, rsize, chars))

    print("\n-- sections --")
    for s in sections:
        flags = "".join(c for c, ok in
                        (("R", s.readable), ("W", s.writable), ("X", s.executable)) if ok)
        print(f"  {s.name:<8} va=0x{s.virtual_address:08x} vsize=0x{s.virtual_size:08x} "
              f"raw=0x{s.raw_pointer:08x}/{s.raw_size:#x} {flags}")

    print("\n-- data directories --")
    for i, (va, size) in enumerate(dirs):
        if va or size:
            print(f"  {DATA_DIR_NAMES[i]:<14} rva=0x{va:08x} size=0x{size:x}")

    # Imports
    imp_va, _ = dirs[1]
    if imp_va:
        print("\n-- imports --")
        off = rva_to_offset(sections, imp_va)
        while off is not None:
            entry = data[off:off + 20]
            if len(entry) < 20 or entry == b"\x00" * 20:
                break
            oft, _ts, _fc, name_rva, first_thunk = struct.unpack("<IIIII", entry)
            if name_rva:
                n_off = rva_to_offset(sections, name_rva)
                print(f"  {read_cstr(data, n_off) if n_off else '?'}")
            off += 20

    # TLS
    tls_va, tls_size = dirs[9]
    if tls_va and is_pe32p:
        t_off = rva_to_offset(sections, tls_va)
        if t_off is not None:
            start_raw, end_raw, addr_index, addr_callbacks = struct.unpack_from(
                "<QQQQ", data, t_off)
            print("\n-- TLS --")
            print(f"  callback array VA = 0x{addr_callbacks:x}")
            cb_off = rva_to_offset(sections, addr_callbacks - 0x180000000) \
                if addr_callbacks > 0x180000000 else None
            # Image base may differ; try both direct RVA and image-base-relative.
            base = struct.unpack_from("<Q", data, opt + 0x18)[0]
            cb_off = rva_to_offset(sections, addr_callbacks - base) if base else cb_off
            if cb_off is not None:
                k = 0
                while True:
                    cb = struct.unpack_from("<Q", data, cb_off + 8 * k)[0]
                    if cb == 0:
                        break
                    print(f"  callback[{k}] = 0x{cb:x}")
                    k += 1

    # Rich header (present between DOS stub and PE header when built by MSVC).
    pe_off = e_lfanew
    rich = data.find(b"Rich", 0x40, pe_off)
    if rich != -1:
        print("\n-- Rich header --")
        print("  present (MSVC toolchain)")

    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(__doc__)
        raise SystemExit(2)
    raise SystemExit(parse(sys.argv[1]))
