#!/usr/bin/env python3
"""Read the native script-method tables straight from the game executable.

`tools/ghidra/ExportMethodTables.java` builds the method map from an analysed
Ghidra database of the retail build. This tool decodes the same registration
calls from the executable itself, so it needs no Ghidra, takes seconds, and
works on every build listed in `BUILDS`:

    class method      LEA RCX,[name] / CALL descriptor
                      ... LEA R9,[handler] / CALL class_register
    inlined method    LEA RCX,[name] / CALL descriptor
                      ... record on the stack: descriptor +0x00, handler +0x10
    framework method  LEA RDX,[name] ... LEA R9,[handler]
                      / CALL framework_register
    class             LEA reg,[registrar] ... MOV or LEA R8D,class_id
                      / LEA RDX,[name] / CALL initializer

The class of a registrar comes only from that initializer call. A registrar
whose address no initializer receives (the game-control framework ones) keeps an
empty class instead of a guess. Only methods with a handler are written;
properties, variables and value types are the Ghidra export's job. Descriptors
for which no handler was found are listed on the console, never guessed.

    py -3 tools/scan_method_tables.py <DetroitBecomeHuman.exe>
    py -3 tools/scan_method_tables.py <exe> --check docs/com-instance-methods.md
    py -3 tools/scan_method_tables.py <exe> --find GetDistance
    py -3 tools/scan_method_tables.py --selftest

Writes out/method_tables_<build>.tsv. `--check` compares the result with the
generated reference document: class by class on names, and on the addresses too
when the executable is the build the document describes.

Read-only, standard library only.
"""

from __future__ import annotations

import argparse
import bisect
import collections
import csv
import hashlib
import re
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
IMAGE_BASE = 0x140000000

# Function RVAs, keyed by the SHA-256 the version database uses. The retail
# values are the constants of ExportMethodTables.java, except the first
# class_register address: that near-twin of the main one serves 39 sites (KERNEL,
# MATH, LOCALIZATION_CONTAINER and others), was found on the demo, and is the
# demo address minus the 0x100 by which the functions around it moved.
BUILDS = {
    "ecf52321921387e683904e089082d76b973326fc093af14e524056715519c1cf": {
        "label": "retail",
        "descriptor": 0x565F50,
        "class_register": (0x558290, 0x558350),
        "framework_register": 0x59E0D0,
        "initializers": (0x588FB0, 0x557E60, 0x588E20),
    },
    "99383373fea7b8086375bc100e212dc66296fe2a6402125f4cebde2af7198fcf": {
        "label": "demo",
        "descriptor": 0x566050,
        "class_register": (0x558390, 0x558450),
        "framework_register": 0x59E1D0,
        "initializers": (0x5890B0, 0x557F60, 0x588F20),
    },
}
DOC_BUILD = "retail"  # the build docs/com-instance-methods.md describes

# Bytes searched on either side of a registrar reference for its initializer call.
INIT_BEFORE, INIT_AFTER = 0x60, 0x100

# Near calls, the LEAs that carry a name or handler, and the JMP of a tail call.
CALL_OR_LEA = re.compile(rb"[\xe8\xe9]|\x48\x8d\x0d|\x48\x8d\x15|\x4c\x8d\x0d")
LEA_ANY = re.compile(rb"[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]")
# MOV R8D,imm32, or LEA R8D,[R9+imm] where R9D has just been cleared.
CLASS_ID = re.compile(rb"\x41\xb8(.{4})|\x45\x8d\x81(.{4})|\x45\x8d\x41(.)", re.S)
# The class name in RDX: LEA RDX,[name]; MOV RDX,[pointer to name]; or LEA of
# RBX, RSI or RDI directly followed by MOV RDX from that register.
CLASS_NAME = re.compile(
    rb"\x48\x8d\x15|\x48\x8b\x15|\x48\x8d(?:\x1d(?=.{4}\x48\x8b\xd3)"
    rb"|\x35(?=.{4}\x48\x8b\xd6)|\x3d(?=.{4}\x48\x8b\xd7))", re.S)
NAME = re.compile(rb"[A-Za-z_][A-Za-z0-9_]*")

# MOV [base+disp8 or disp32],reg64, the way a register record is filled in.
STORE = re.compile(rb"[\x48\x49\x4c\x4d]\x89(?=[\x40-\xbf])")
# Bytes after a descriptor call searched for an inlined register record.
INLINE_WINDOW = 0x200

Method = collections.namedtuple("Method", "registrar name handler")


class Image:
    """The few parts of a PE64 file this needs, addressed by RVA."""

    def __init__(self, data):
        self.data = data
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        count = struct.unpack_from("<H", data, pe + 6)[0]
        table = pe + 24 + struct.unpack_from("<H", data, pe + 20)[0]
        self.sections = {}
        for i in range(count):
            at = table + 40 * i
            _, va, size, raw = struct.unpack_from("<IIII", data, at + 8)
            self.sections[data[at : at + 8].rstrip(b"\0").decode("ascii")] = (va, size, raw)
        self.text_rva, size, raw = self.sections[".text"]
        self.code = data[raw : raw + size]
        _, size, raw = self.sections[".pdata"]
        starts = {struct.unpack_from("<I", data, raw + i)[0] for i in range(0, size - 11, 12)}
        self.functions = sorted(starts - {0})

    def offset(self, rva):
        for va, size, raw in self.sections.values():
            if va <= rva < va + size:
                return raw + rva - va
        return None

    def name(self, rva):
        at = self.offset(rva) if rva is not None else None
        if at is None:
            return None
        text = self.data[at : self.data.find(b"\0", at, at + 96)]
        return text.decode("ascii") if NAME.fullmatch(text) else None

    def pointer(self, rva):
        at = self.offset(rva)
        return struct.unpack_from("<Q", self.data, at)[0] - IMAGE_BASE if at is not None else None

    def starts_code(self, rva):
        """True for an address in .text that follows padding or another function's end."""
        at = rva - self.text_rva
        return 0 < at < len(self.code) and rva % 16 == 0 and self.code[at - 1] in b"\xcc\xc3\x90"

    def function_of(self, rva):
        at = bisect.bisect_right(self.functions, rva) - 1
        return self.functions[at] if at >= 0 else None

    def target(self, at, opcode_length):
        """RVA a rip-relative operand or a near call at code offset `at` refers to."""
        end = at + opcode_length + 4
        if end > len(self.code):
            return None
        return self.text_rva + end + struct.unpack_from("<i", self.code, at + opcode_length)[0]


def inlined_handler(image, start, end):
    """Handler of a method whose register call the compiler inlined, or None.

    The inlined body fills a record in the stack frame and appends it to the
    class's method list: descriptor at +0x00, context at +0x08, handler at
    +0x10. The handler comes from a LEA just before, or from a register loaded
    once for a run of methods.
    """
    stores = {}
    for match in STORE.finditer(image.code, start, end):
        rex, _, modrm = image.code[match.start() : match.start() + 3]
        at = match.start() + 3 + (modrm & 7 == 4)  # skip the SIB byte of an RSP base
        fmt = "<b" if modrm < 0x80 else "<i"
        slot = struct.unpack_from(fmt, image.code, at)[0]
        base = (rex & 1) << 3 | modrm & 7
        stores.setdefault((base, slot), ((rex & 4) << 1 | modrm >> 3 & 7, match.start()))
    for (base, slot), (register, at) in sorted(stores.items(), key=lambda item: item[1][1]):
        if (base, slot - 16) not in stores:
            continue
        first = image.function_of(image.text_rva + at) - image.text_rva
        lea = bytes((0x4C if register & 8 else 0x48, 0x8D, 0x05 | (register & 7) << 3))
        loaded = image.code.rfind(lea, first, at)
        if loaded >= 0 and image.starts_code(target := image.target(loaded, 3)):
            return target
    return None


def scan_methods(image, build):
    """The methods, and the descriptors (RVA, name) no handler was found for."""
    methods, unread = set(), []
    rcx = rdx = r9 = name = None
    waiting = None  # offset of the descriptor call no register call has used yet

    def finish(end):
        if waiting is None or name is None:
            return
        handler = inlined_handler(image, waiting, min(end, waiting + INLINE_WINDOW))
        if handler is None:
            unread.append((image.text_rva + waiting, name))
        else:
            registrar = image.function_of(image.text_rva + waiting)
            methods.add(Method(registrar, name, handler))

    for match in CALL_OR_LEA.finditer(image.code):
        op = match.group()
        target = image.target(match.start(), len(op))
        if target is None:
            continue
        if op == b"\x48\x8d\x0d":
            rcx = target
        elif op == b"\x48\x8d\x15":
            rdx = target
        elif op == b"\x4c\x8d\x0d":
            r9 = target
        elif target == build["descriptor"]:
            finish(match.start())
            name, r9, waiting = image.name(rcx), None, match.start()
        elif target in build["class_register"] or target == build["framework_register"]:
            label = name if target in build["class_register"] else image.name(rdx)
            if label and r9 is not None:
                registrar = image.function_of(image.text_rva + match.start())
                methods.add(Method(registrar, label, r9))
            elif label:
                unread.append((image.text_rva + match.start(), label))
            r9 = None
            if target in build["class_register"]:
                name = waiting = None
    finish(len(image.code))
    return sorted(methods), unread


def scan_classes(image, build, registrars):
    """registrar -> (class name, class id), from the class initializer calls."""
    classes = {}
    for match in LEA_ANY.finditer(image.code):
        registrar = image.target(match.start(), 3)
        if registrar not in registrars:
            continue
        start = max(0, match.start() - INIT_BEFORE)
        window = image.code[match.end() + 4 : match.end() + INIT_AFTER]
        for call in re.finditer(rb"[\xe8\xe9]", window):
            at = match.end() + 4 + call.start()
            if image.target(at, 1) in build["initializers"]:
                break
        else:
            continue
        before = image.code[start:at]
        names = list(CLASS_NAME.finditer(before))
        ids = list(CLASS_ID.finditer(before))
        if not names or not ids:
            continue
        rva = image.target(start + names[-1].start(), 3)
        if names[-1].group()[1] == 0x8B:
            rva = image.pointer(rva)
        name = image.name(rva)
        class_id = int.from_bytes(ids[-1].group(1) or ids[-1].group(2) or ids[-1].group(3), "little")
        if name and class_id <= 0xFFFF:
            classes.setdefault(registrar, (name, class_id))
    return classes


def read_document(path):
    """class -> {method name: handler RVAs} from the generated reference."""
    text = path.read_text(encoding="utf-8")
    tables = {}
    for section in re.split(r"\n(?=### )", text[text.index("## Class tables") :]):
        head = re.match(r"### (\S+) \(", section)
        if not head or head.group(1) == "<unattributed>":
            continue
        rows = {}
        for name, handlers in re.findall(
            r"^\| `(\w+)` \| method \|[^|]*\|[^|]*\| `([^`]+)`", section, re.M
        ):
            rows[name] = {int(h, 16) - IMAGE_BASE for h in handlers.split(";")}
        if rows:
            tables[head.group(1)] = rows
    return tables


def check(methods, classes, document, same_build):
    mine = collections.defaultdict(lambda: collections.defaultdict(set))
    for row in methods:
        if row.registrar in classes:
            mine[classes[row.registrar][0]][row.name].add(row.handler)
    shared = sorted(set(mine) & set(document))
    differing = [c for c in shared if set(mine[c]) != set(document[c])]
    print(f"-- check: {len(shared)} classes in both, {len(shared) - len(differing)} with the same "
          f"method names; only in the executable: {len(set(mine) - set(document))}, "
          f"only in the document: {len(set(document) - set(mine))}")
    for label, names in (("executable", set(mine) - set(document)),
                         ("document", set(document) - set(mine))):
        if names:
            print(f"   only in the {label}: {', '.join(sorted(names))}")
    for name in differing:
        extra = sorted(set(mine[name]) - set(document[name]))
        missing = sorted(set(document[name]) - set(mine[name]))
        print(f"   {name}: extra {extra or '-'}, missing {missing or '-'}")
    if not same_build:
        print(f"-- addresses not compared: the document describes the {DOC_BUILD} build")
        return True
    wrong = [f"{c}.{n}" for c in shared for n in mine[c]
             if n in document[c] and mine[c][n] != document[c][n]]
    print(f"-- addresses: {len(wrong)} method(s) differ {wrong[:10] if wrong else ''}")
    return not wrong


def selftest():
    """Decode a hand-assembled image. A decoder that finds nothing must fail here."""
    build = {"descriptor": 0x1800, "class_register": (0x1810, 0x1818), "framework_register": 0x1820,
             "initializers": (0x1830,)}
    code = bytearray(b"\xcc" * 0x1000)
    data = bytearray(0x200)
    strings = {"GetThing": 0x00, "THING": 0x10, "DoOther": 0x20, "POINTED": 0x30, "VIA_RSI": 0x40}
    for text, at in strings.items():
        data[at : at + len(text)] = text.encode("ascii")
    struct.pack_into("<Q", data, 0x80, IMAGE_BASE + 0x2000 + strings["POINTED"])

    def emit(at, *steps):
        for op, target in steps:
            code[at : at + len(op)] = op
            at += len(op)
            if target is not None:
                struct.pack_into("<i", code, at, target - (0x1000 + at + 4))
                at += 4

    lea_rax, lea_rcx, lea_rdx, lea_r9 = b"\x48\x8d\x05", b"\x48\x8d\x0d", b"\x48\x8d\x15", b"\x4c\x8d\x0d"
    mov_rdx, call, jump, mov_r8d = b"\x48\x8b\x15", b"\xe8", b"\xe9", b"\x41\xb8"
    text = lambda name: 0x2000 + strings[name]
    # 0x1100: a class registrar with one method, and one descriptor with no handler
    # (the R9 load before it belongs to something else).
    emit(0x100, (lea_rcx, text("GetThing")), (call, 0x1800), (lea_r9, 0x1700), (call, 0x1810),
         (lea_r9, 0x1740), (lea_rcx, text("DoOther")), (call, 0x1800), (call, 0x1810))
    # 0x1200: a framework registrar, whose class is not known. The last method of
    # a function is registered by a tail call.
    emit(0x200, (lea_rdx, text("DoOther")), (lea_r9, 0x1710), (call, 0x1820),
         (lea_r9, 0x1780), (lea_rdx, text("GetThing")), (jump, 0x1820))
    # 0x1300: a second class registrar, named through a pointer.
    emit(0x300, (lea_rcx, text("DoOther")), (call, 0x1800), (lea_r9, 0x1720), (call, 0x1818))
    # 0x1380: a third, whose name reaches RDX through RSI.
    emit(0x380, (lea_rcx, text("GetThing")), (call, 0x1800), (lea_r9, 0x1730), (call, 0x1810))
    # 0x1900: inlined registrations. One loads its handler through RAX and is
    # followed by a callback in R9 that is not its own; one takes it from R12,
    # loaded before; the last leaves the handler slot empty.
    rbx_20, rax_30 = b"\x48\x89\x5c\x24\x20", b"\x48\x89\x44\x24\x30"
    rbx_e0, r12_f0, rax_28 = b"\x48\x89\x5d\xe0", b"\x4c\x89\x65\xf0", b"\x48\x89\x44\x24\x28"
    emit(0x900, (b"\x4c\x8d\x25", 0x1760),
         (lea_rcx, text("GetThing")), (call, 0x1800), (lea_rax, 0x1750), (rbx_20, None), (rax_30, None),
         (lea_r9, 0x1770), (call, 0x1840),
         (lea_rcx, text("DoOther")), (call, 0x1800), (rbx_e0, None), (r12_f0, None),
         (lea_rcx, text("THING")), (call, 0x1800), (lea_rax, 0x1750), (rbx_20, None), (rax_28, None))
    # 0x1400, 0x1500 and 0x1600: the class factories.
    emit(0x400, (lea_rax, 0x1100), (mov_r8d + struct.pack("<I", 0x1078), None),
         (lea_rdx, text("THING")), (call, 0x1830))
    emit(0x500, (lea_rax, 0x1300), (b"\x45\x8d\x41\x2a", None),
         (mov_rdx, 0x2080), (call, 0x1830))
    emit(0x600, (lea_rax, 0x1380), (mov_r8d + struct.pack("<I", 0x0FDA), None),
         (b"\x48\x8d\x35", text("VIA_RSI")), (b"\x48\x8b\xd6", None), (jump, 0x1830))

    pdata = b"".join(struct.pack("<III", a, a + 0x100, 0) for a in (0x1100, 0x1200, 0x1300, 0x1380, 0x1400, 0x1500,
                                                               0x1600, 0x1900))
    parts = [(b".text", 0x1000, bytes(code)), (b".rdata", 0x2000, bytes(data)), (b".pdata", 0x3000, pdata)]
    header = bytearray(0x400)
    struct.pack_into("<I", header, 0x3C, 0x40)
    struct.pack_into("<H", header, 0x46, len(parts))
    blob = b""
    for i, (label, va, body) in enumerate(parts):
        at = 0x58 + 40 * i
        header[at : at + len(label)] = label
        struct.pack_into("<IIII", header, at + 8, len(body), va, len(body), 0x400 + len(blob))
        blob += body
    image = Image(bytes(header) + blob)

    methods, unread = scan_methods(image, build)
    classes = scan_classes(image, build, {m.registrar for m in methods})
    wanted_methods = [(0x1100, "GetThing", 0x1700), (0x1200, "DoOther", 0x1710), (0x1200, "GetThing", 0x1780),
                      (0x1300, "DoOther", 0x1720), (0x1380, "GetThing", 0x1730),
                      (0x1900, "DoOther", 0x1760), (0x1900, "GetThing", 0x1750)]
    wanted_classes = {0x1100: ("THING", 0x1078), 0x1300: ("POINTED", 0x002A),
                      0x1380: ("VIA_RSI", 0x0FDA)}
    failures = 0
    for label, got, wanted in (("methods", [tuple(m) for m in methods], wanted_methods),
                               ("descriptors without a handler", [n for _, n in unread], ["DoOther", "THING"]),
                               ("classes", classes, wanted_classes)):
        if got != wanted:
            failures += 1
            print(f"FAIL {label}: got {got}, wanted {wanted}")
    print(f"{'FAILED' if failures else 'OK'} - 3 checks, {failures} failure(s)")
    return 1 if failures else 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("exe", nargs="?", type=Path, help="DetroitBecomeHuman.exe")
    parser.add_argument("--out", type=Path, default=None, help="output TSV path")
    parser.add_argument("--check", type=Path, default=None, metavar="DOC",
                        help="compare with the generated com-instance-methods.md")
    parser.add_argument("--find", default=None, help="print the methods whose name contains this")
    parser.add_argument("--selftest", action="store_true", help="run the built-in fixture")
    args = parser.parse_args(argv)
    if args.selftest:
        return selftest()
    if args.exe is None:
        parser.error("the executable is required")

    data = args.exe.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    build = BUILDS.get(digest)
    if build is None:
        print(f"unknown build: sha256={digest}; add its addresses to BUILDS", file=sys.stderr)
        return 1

    image = Image(data)
    methods, unread = scan_methods(image, build)
    registrars = {m.registrar for m in methods}
    classes = scan_classes(image, build, registrars)
    if not methods or not classes:
        print("nothing decoded: the addresses in BUILDS do not fit this build", file=sys.stderr)
        return 1

    out = args.out or REPO / "out" / f"method_tables_{build['label']}.tsv"
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open("w", encoding="utf-8", newline="\n") as handle:
        writer = csv.writer(handle, delimiter="\t", lineterminator="\n")
        writer.writerow(["class_id", "class_name", "registrar", "name", "handler"])
        for row in methods:
            name, class_id = classes.get(row.registrar, ("", None))
            writer.writerow(["" if class_id is None else f"0x{class_id:04X}", name,
                             f"0x{row.registrar + IMAGE_BASE:X}", row.name,
                             f"0x{row.handler + IMAGE_BASE:X}"])

    print(f"-- {build['label']} build: {len(methods)} methods, "
          f"{len({m.name for m in methods})} distinct names, {len(registrars)} registrars, "
          f"{len(classes)} with a class")
    if unread:
        print(f"   {len(unread)} descriptor(s) without a readable handler: "
              + ", ".join(f"{name} (0x{rva + IMAGE_BASE:X})" for rva, name in unread))
    print(f"wrote {len(methods)} row(s) -> {out}")
    if args.find:
        for row in methods:
            if args.find.lower() in row.name.lower():
                owner = classes.get(row.registrar, ("<unattributed>", None))[0]
                print(f"  {owner}.{row.name} 0x{row.handler + IMAGE_BASE:X}")
    if args.check and not check(methods, classes, read_document(args.check),
                                build["label"] == DOC_BUILD):
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
