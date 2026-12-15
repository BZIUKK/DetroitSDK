#!/usr/bin/env python3
"""comui.abc - ActionScript 3 (ABC) reader/writer for DBH's UI mods.

The PC options panel is `UI_MENU_RESOURCE` fileID 217 (entry #373743): a
`COM_CONT` v6 wrapper around a Scaleform GFx movie (`MENU_OPTIONS_PC.gfx`) whose
single `DoABC` tag (tag code 82, 303,517 bytes at file offset 0x8dbd) holds the
whole options UI as AS3 bytecode. The FPS choice list (`30`,`60`), the `iFPS`
key, the audio cluster and the dev `90/144/Unlimited` text are all string
literals in *that* ABC's constant pool.

To add an "OFF" frame-rate choice or extra volume rows we must edit that ABC
**losslessly**. So this module parses the ABC into an object graph and can
re-serialise it byte-for-byte; `roundtrip` proves the writer is faithful BEFORE
any edit is attempted (see UI-resource tooling in docs/status.md).

    py -3 tools/comui/as3abc.py info
    py -3 tools/comui/as3abc.py strings --grep FPSLIMIT
    py -3 tools/comui/as3abc.py refs --string $GUI_MENU_OPTIONS_VIDEO_FPSLIMIT
    py -3 tools/comui/as3abc.py roundtrip
    py -3 tools/comui/as3abc.py dump-abc out/comui/MENU_OPTIONS_PC.abc

Read-only: it never writes to the archive. `dump-abc` writes to a path you
choose (keep it under out/, which is gitignored).
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "comui"))

import comcont  # noqa: E402  (path injected above)


# --------------------------------------------------------------------------- #
# cursor
# --------------------------------------------------------------------------- #
class Reader:
    __slots__ = ("d", "p")

    def __init__(self, data: bytes, off: int = 0):
        self.d = data
        self.p = off

    def u8(self) -> int:
        v = self.d[self.p]
        self.p += 1
        return v

    def u16(self) -> int:
        v = struct.unpack_from("<H", self.d, self.p)[0]
        self.p += 2
        return v

    def u30(self) -> int:
        d, p = self.d, self.p
        v = d[p]
        if v < 0x80:
            self.p = p + 1
            return v
        result = v & 0x7F
        shift = 7
        p += 1
        while True:
            v = d[p]
            p += 1
            result |= (v & 0x7F) << shift
            if not (v & 0x80):
                break
            shift += 7
        self.p = p
        return result

    def s32(self) -> int:
        v = struct.unpack_from("<i", self.d, self.p)[0]
        self.p += 4
        return v

    def u32(self) -> int:
        v = struct.unpack_from("<I", self.d, self.p)[0]
        self.p += 4
        return v

    def f64(self) -> float:
        v = struct.unpack_from("<d", self.d, self.p)[0]
        self.p += 8
        return v

    def i32u30(self) -> int:
        """AVM2 int-pool entry: a u30 varint reinterpreted as a signed i32."""
        v = self.u30()
        return v - 0x100000000 if v >= 0x80000000 else v

    def take(self, n: int) -> bytes:
        v = self.d[self.p : self.p + n]
        self.p += n
        return v


class Writer:
    __slots__ = ("b",)

    def __init__(self):
        self.b = bytearray()

    def u8(self, v: int) -> None:
        self.b.append(v & 0xFF)

    def u16(self, v: int) -> None:
        self.b += struct.pack("<H", v)

    def u30(self, v: int) -> None:
        while v >= 0x80:
            self.b.append((v & 0x7F) | 0x80)
            v >>= 7
        self.b.append(v)

    def s32(self, v: int) -> None:
        self.b += struct.pack("<i", v)

    def u32(self, v: int) -> None:
        self.b += struct.pack("<I", v)

    def f64(self, v: float) -> None:
        self.b += struct.pack("<d", v)

    def i32u30(self, v: int) -> None:
        self.u30(v & 0xFFFFFFFF)

    def raw(self, bs: bytes) -> None:
        self.b += bs

    def bytes(self) -> bytes:
        return bytes(self.b)


# --------------------------------------------------------------------------- #
# constant-pool structures
# --------------------------------------------------------------------------- #
class Namespace:
    __slots__ = ("kind", "name")

    def __init__(self, kind: int, name: int):
        self.kind = kind
        self.name = name

    @staticmethod
    def read(r: Reader) -> "Namespace":
        return Namespace(r.u8(), r.u30())

    def write(self, w: Writer) -> None:
        w.u8(self.kind)
        w.u30(self.name)


class NsSet:
    __slots__ = ("namespaces",)

    def __init__(self, namespaces):
        self.namespaces = namespaces

    @staticmethod
    def read(r: Reader) -> "NsSet":
        return NsSet([r.u30() for _ in range(r.u30())])

    def write(self, w: Writer) -> None:
        w.u30(len(self.namespaces))
        for ns in self.namespaces:
            w.u30(ns)


MULTINAME_QNAME = {0x07, 0x0D}      # QName, QNameA
MULTINAME_RTQNAME = {0x0F, 0x10}    # RTQName, RTQNameA
MULTINAME_RTQNAME_L = {0x11, 0x12}  # RTQNameL, RTQNameLA
MULTINAME_SET = {0x09, 0x0E}        # Multiname, MultinameA
MULTINAME_SET_L = {0x1B, 0x1C}      # MultinameL, MultinameLA
MULTINAME_TYPENAME = {0x1D}         # TypeName


class Multiname:
    __slots__ = ("kind", "ns", "name", "nsset", "types")

    def __init__(self, kind, ns=0, name=0, nsset=0, types=None):
        self.kind = kind
        self.ns = ns
        self.name = name
        self.nsset = nsset
        self.types = types or []

    @staticmethod
    def read(r: Reader) -> "Multiname":
        k = r.u8()
        if k in MULTINAME_QNAME:
            return Multiname(k, ns=r.u30(), name=r.u30())
        if k in MULTINAME_RTQNAME:
            return Multiname(k, name=r.u30())
        if k in MULTINAME_RTQNAME_L:
            return Multiname(k)
        if k in MULTINAME_SET:
            return Multiname(k, name=r.u30(), nsset=r.u30())
        if k in MULTINAME_SET_L:
            return Multiname(k, nsset=r.u30())
        if k in MULTINAME_TYPENAME:
            name = r.u30()
            return Multiname(k, name=name, types=[r.u30() for _ in range(r.u30())])
        raise ValueError(f"unknown multiname kind 0x{k:02x} @0x{r.p - 1:x}")

    def write(self, w: Writer) -> None:
        k = self.kind
        w.u8(k)
        if k in MULTINAME_QNAME:
            w.u30(self.ns)
            w.u30(self.name)
        elif k in MULTINAME_RTQNAME:
            w.u30(self.name)
        elif k in MULTINAME_RTQNAME_L:
            pass
        elif k in MULTINAME_SET:
            w.u30(self.name)
            w.u30(self.nsset)
        elif k in MULTINAME_SET_L:
            w.u30(self.nsset)
        elif k in MULTINAME_TYPENAME:
            w.u30(self.name)
            w.u30(len(self.types))
            for t in self.types:
                w.u30(t)
        else:
            raise ValueError(f"unknown multiname kind 0x{k:02x}")


class Method:
    __slots__ = ("param_count", "return_type", "param_types", "name", "flags",
                 "options", "param_names")

    def __init__(self):
        self.param_count = 0
        self.return_type = 0
        self.param_types = []
        self.name = 0
        self.flags = 0
        self.options = []       # list[(kind, value)]
        self.param_names = []

    @staticmethod
    def read(r: Reader) -> "Method":
        m = Method()
        m.param_count = r.u30()
        m.return_type = r.u30()
        m.param_types = [r.u30() for _ in range(m.param_count)]
        m.name = r.u30()
        m.flags = r.u8()
        if m.flags & 0x08:                       # HAS_OPTIONAL
            for _ in range(r.u30()):
                index = r.u30()                  # constant-pool index FIRST
                m.options.append((index, r.u8()))  # then the kind byte
        if m.flags & 0x80:                       # HAS_PARAM_NAMES
            m.param_names = [r.u30() for _ in range(m.param_count)]
        return m

    def write(self, w: Writer) -> None:
        w.u30(self.param_count)
        w.u30(self.return_type)
        for t in self.param_types:
            w.u30(t)
        w.u30(self.name)
        w.u8(self.flags)
        if self.flags & 0x08:
            w.u30(len(self.options))
            for index, kind in self.options:
                w.u30(index)
                w.u8(kind)
        if self.flags & 0x80:
            for n in self.param_names:
                w.u30(n)


class Metadata:
    __slots__ = ("name", "items")

    def __init__(self, name=0, items=None):
        self.name = name
        self.items = items or []       # list[(key_idx, value_idx)]

    @staticmethod
    def read(r: Reader) -> "Metadata":
        name = r.u30()
        return Metadata(name, [(r.u30(), r.u30()) for _ in range(r.u30())])

    def write(self, w: Writer) -> None:
        w.u30(self.name)
        w.u30(len(self.items))
        for k, v in self.items:
            w.u30(k)
            w.u30(v)


TRAIT_SLOT = 0
TRAIT_METHOD = 1
TRAIT_GETTER = 2
TRAIT_SETTER = 3
TRAIT_CLASS = 4
TRAIT_FUNCTION = 5
ATTR_METADATA = 0x40


class Trait:
    __slots__ = ("name", "kind", "attrs", "slot_id", "type_name", "vindex",
                 "vkind", "disp_id", "method", "classi", "function", "metadata")

    def __init__(self):
        self.name = 0
        self.kind = 0
        self.attrs = 0
        self.slot_id = 0
        self.type_name = 0
        self.vindex = 0
        self.vkind = None
        self.disp_id = 0
        self.method = None
        self.classi = None
        self.function = None
        self.metadata = []

    @staticmethod
    def read(r: Reader) -> "Trait":
        t = Trait()
        t.name = r.u30()
        k = r.u8()
        t.kind = k & 0x0F
        t.attrs = k & 0xF0
        if t.kind in (TRAIT_SLOT, 6):            # slot / const
            t.slot_id = r.u30()
            t.type_name = r.u30()
            t.vindex = r.u30()
            if t.vindex:
                t.vkind = r.u8()                 # index into a pool; no inline bytes
        elif t.kind in (TRAIT_METHOD, TRAIT_GETTER, TRAIT_SETTER):
            t.disp_id = r.u30()
            t.method = r.u30()
        elif t.kind == TRAIT_CLASS:
            t.slot_id = r.u30()
            t.classi = r.u30()
        elif t.kind == TRAIT_FUNCTION:
            t.slot_id = r.u30()
            t.function = r.u30()
        else:
            raise ValueError(f"unknown trait kind {t.kind} @0x{r.p - 1:x}")
        if t.attrs & ATTR_METADATA:
            t.metadata = [r.u30() for _ in range(r.u30())]
        return t

    def write(self, w: Writer) -> None:
        w.u30(self.name)
        w.u8(self.kind | self.attrs)
        if self.kind in (TRAIT_SLOT, 6):
            w.u30(self.slot_id)
            w.u30(self.type_name)
            w.u30(self.vindex)
            if self.vindex:
                w.u8(self.vkind)
        elif self.kind in (TRAIT_METHOD, TRAIT_GETTER, TRAIT_SETTER):
            w.u30(self.disp_id)
            w.u30(self.method)
        elif self.kind == TRAIT_CLASS:
            w.u30(self.slot_id)
            w.u30(self.classi)
        elif self.kind == TRAIT_FUNCTION:
            w.u30(self.slot_id)
            w.u30(self.function)
        if self.attrs & ATTR_METADATA:
            w.u30(len(self.metadata))
            for m in self.metadata:
                w.u30(m)


class Instance:
    __slots__ = ("name", "super_name", "flags", "protected_ns", "interfaces",
                 "iinit", "traits")

    def __init__(self):
        self.name = 0
        self.super_name = 0
        self.flags = 0
        self.protected_ns = 0
        self.interfaces = []
        self.iinit = 0
        self.traits = []

    @staticmethod
    def read(r: Reader) -> "Instance":
        i = Instance()
        i.name = r.u30()
        i.super_name = r.u30()
        i.flags = r.u8()
        if i.flags & 0x08:                       # protected namespace present
            i.protected_ns = r.u30()
        i.interfaces = [r.u30() for _ in range(r.u30())]
        i.iinit = r.u30()
        i.traits = [Trait.read(r) for _ in range(r.u30())]
        return i

    def write(self, w: Writer) -> None:
        w.u30(self.name)
        w.u30(self.super_name)
        w.u8(self.flags)
        if self.flags & 0x08:
            w.u30(self.protected_ns)
        w.u30(len(self.interfaces))
        for x in self.interfaces:
            w.u30(x)
        w.u30(self.iinit)
        w.u30(len(self.traits))
        for t in self.traits:
            t.write(w)


class ClassInfo:
    __slots__ = ("cinit", "traits")

    def __init__(self):
        self.cinit = 0
        self.traits = []

    @staticmethod
    def read(r: Reader) -> "ClassInfo":
        c = ClassInfo()
        c.cinit = r.u30()
        c.traits = [Trait.read(r) for _ in range(r.u30())]
        return c

    def write(self, w: Writer) -> None:
        w.u30(self.cinit)
        w.u30(len(self.traits))
        for t in self.traits:
            t.write(w)


class Script:
    __slots__ = ("init", "traits")

    def __init__(self):
        self.init = 0
        self.traits = []

    @staticmethod
    def read(r: Reader) -> "Script":
        s = Script()
        s.init = r.u30()
        s.traits = [Trait.read(r) for _ in range(r.u30())]
        return s

    def write(self, w: Writer) -> None:
        w.u30(self.init)
        w.u30(len(self.traits))
        for t in self.traits:
            t.write(w)


class Exception:
    __slots__ = ("from_", "to", "target", "exc_type", "var_name")

    def __init__(self, from_=0, to=0, target=0, exc_type=0, var_name=0):
        self.from_ = from_
        self.to = to
        self.target = target
        self.exc_type = exc_type
        self.var_name = var_name

    @staticmethod
    def read(r: Reader) -> "Exception":
        return Exception(r.u30(), r.u30(), r.u30(), r.u30(), r.u30())

    def write(self, w: Writer) -> None:
        w.u30(self.from_)
        w.u30(self.to)
        w.u30(self.target)
        w.u30(self.exc_type)
        w.u30(self.var_name)


class MethodBody:
    __slots__ = ("method", "max_stack", "local_count", "init_scope_depth",
                 "max_scope_depth", "code", "exceptions", "traits")

    def __init__(self):
        self.method = 0
        self.max_stack = 0
        self.local_count = 0
        self.init_scope_depth = 0
        self.max_scope_depth = 0
        self.code = b""
        self.exceptions = []
        self.traits = []

    @staticmethod
    def read(r: Reader) -> "MethodBody":
        b = MethodBody()
        b.method = r.u30()
        b.max_stack = r.u30()
        b.local_count = r.u30()
        b.init_scope_depth = r.u30()
        b.max_scope_depth = r.u30()
        b.code = r.take(r.u30())
        b.exceptions = [Exception.read(r) for _ in range(r.u30())]
        b.traits = [Trait.read(r) for _ in range(r.u30())]
        return b

    def write(self, w: Writer) -> None:
        w.u30(self.method)
        w.u30(self.max_stack)
        w.u30(self.local_count)
        w.u30(self.init_scope_depth)
        w.u30(self.max_scope_depth)
        w.u30(len(self.code))
        w.raw(self.code)
        w.u30(len(self.exceptions))
        for e in self.exceptions:
            e.write(w)
        w.u30(len(self.traits))
        for t in self.traits:
            t.write(w)


# --------------------------------------------------------------------------- #
# the ABC container
# --------------------------------------------------------------------------- #
class ABC:
    def __init__(self):
        self.minor = 0
        self.major = 0
        self.ints = []
        self.uints = []
        self.doubles = []
        self.strings = []       # list[bytes]
        self.namespaces = []
        self.ns_sets = []
        self.multinames = []
        self.methods = []
        self.metadata = []
        self.instances = []
        self.classes = []
        self.scripts = []
        self.method_bodies = []

    # -- read ------------------------------------------------------------- #
    @staticmethod
    def read(data: bytes) -> "ABC":
        r = Reader(data)
        a = ABC()
        a.minor = r.u16()
        a.major = r.u16()

        def pool(one):
            n = r.u30()
            return [one() for _ in range(n - 1)] if n > 0 else []

        a.ints = pool(r.i32u30)
        a.uints = pool(r.u30)
        a.doubles = pool(r.f64)
        a.strings = pool(lambda: r.take(r.u30()))
        a.namespaces = pool(lambda: Namespace.read(r))
        a.ns_sets = pool(lambda: NsSet.read(r))
        a.multinames = pool(lambda: Multiname.read(r))

        # NB: only the seven constant-pool tables subtract one (index 0 is the
        # null entry); every later table uses its full declared count.
        a.methods = [Method.read(r) for _ in range(r.u30())]
        a.metadata = [Metadata.read(r) for _ in range(r.u30())]

        n = r.u30()
        a.instances = [Instance.read(r) for _ in range(n)]
        a.classes = [ClassInfo.read(r) for _ in range(n)]
        a.scripts = [Script.read(r) for _ in range(r.u30())]
        a.method_bodies = [MethodBody.read(r) for _ in range(r.u30())]

        if r.p != len(data):
            raise ValueError(f"ABC parse ended at 0x{r.p:x}, expected 0x{len(data):x}")
        return a

    # -- write ------------------------------------------------------------ #
    def write(self) -> bytes:
        w = Writer()
        w.u16(self.minor)
        w.u16(self.major)

        def pool(items, one):
            # A pool's count is entries+1, but an EMPTY pool is written as 0
            # (the reader uses saturating_sub(1), so 0 and 1 both mean "none").
            w.u30(len(items) + 1 if items else 0)
            for it in items:
                one(it)

        pool(self.ints, w.i32u30)
        pool(self.uints, w.u30)
        pool(self.doubles, w.f64)
        pool(self.strings, lambda s: (w.u30(len(s)), w.raw(s)))
        pool(self.namespaces, lambda x: x.write(w))
        pool(self.ns_sets, lambda x: x.write(w))
        pool(self.multinames, lambda x: x.write(w))

        w.u30(len(self.methods))
        for m in self.methods:
            m.write(w)
        w.u30(len(self.metadata))
        for m in self.metadata:
            m.write(w)
        w.u30(len(self.instances))
        for i in self.instances:
            i.write(w)
        for c in self.classes:
            c.write(w)
        w.u30(len(self.scripts))
        for s in self.scripts:
            s.write(w)
        w.u30(len(self.method_bodies))
        for b in self.method_bodies:
            b.write(w)
        return w.bytes()

    # -- helpers ---------------------------------------------------------- #
    def string(self, idx: int) -> str:
        if idx <= 0 or idx > len(self.strings):
            return ""
        return self.strings[idx - 1].decode("utf-8", "replace")

    def find_strings(self, needle: str) -> list[int]:
        hits = []
        for i, s in enumerate(self.strings):
            if needle in s.decode("utf-8", "replace"):
                hits.append(i + 1)      # 1-based constant-pool index
        return hits

    def multinames_named(self, name_idx: int) -> list[int]:
        return [i + 1 for i, m in enumerate(self.multinames) if m.name == name_idx]


# --------------------------------------------------------------------------- #
# extracting the ABC from the UI_MENU_RESOURCE
# --------------------------------------------------------------------------- #
def extract_abc(data: bytes) -> bytes:
    """Find the single DoABC tag inside the embedded GFx movie and return its ABC body."""
    g = comcont.gfx(data)
    if not g:
        raise SystemExit("no GFX signature in resource")
    movie = data[g["off"] : g["off"] + 8 + g["length"]]
    body = comcont.swf_body_start(movie)
    p = body
    while p + 2 <= len(movie):
        code_len = struct.unpack_from("<H", movie, p)[0]
        code = code_len >> 6
        ln = code_len & 0x3F
        p += 2
        if ln == 0x3F:
            ln = struct.unpack_from("<I", movie, p)[0]
            p += 4
        if code == 82:                                    # DoABC
            payload = movie[p : p + ln]
            r = Reader(payload)
            flags = r.u32()
            name = r.take(r.u30())
            return payload[r.p :]
        if code == 0:
            break
        p += ln
    raise SystemExit("no DoABC tag found")


# --------------------------------------------------------------------------- #
# CLI
# --------------------------------------------------------------------------- #
def cmd_info(abc: ABC, size: int) -> None:
    print(f"ABC minor={abc.minor} major={abc.major}")
    print(f"  ints        {len(abc.ints)}")
    print(f"  uints       {len(abc.uints)}")
    print(f"  doubles     {len(abc.doubles)}")
    print(f"  strings     {len(abc.strings)}")
    print(f"  namespaces  {len(abc.namespaces)}")
    print(f"  ns_sets     {len(abc.ns_sets)}")
    print(f"  multinames  {len(abc.multinames)}")
    print(f"  methods     {len(abc.methods)}")
    print(f"  metadata    {len(abc.metadata)}")
    print(f"  instances   {len(abc.instances)}")
    print(f"  classes     {len(abc.classes)}")
    print(f"  scripts     {len(abc.scripts)}")
    print(f"  bodies      {len(abc.method_bodies)}")
    print(f"  abc bytes   {size}")


def cmd_strings(abc: ABC, needle: str | None, limit: int) -> None:
    shown = 0
    for i, s in enumerate(abc.strings):
        text = s.decode("utf-8", "replace")
        if needle and needle.lower() not in text.lower():
            continue
        print(f"  #{i + 1:6d}  {len(s):4d}  {text}")
        shown += 1
        if limit and shown >= limit:
            print(f"  ... (stopped at {limit})")
            break
    print(f"{shown} string(s)")


def cmd_refs(abc: ABC, needle: str) -> None:
    idxs = abc.find_strings(needle)
    if not idxs:
        print(f"no string literal contains {needle!r}")
        return
    for si in idxs:
        print(f"string #{si}: {abc.string(si)!r}")
        mns = abc.multinames_named(si)
        print(f"  multinames: {['#' + str(m) for m in mns][:20]}")
        if not mns:
            continue
        want = set(mns)
        for label, holder in (("instance", abc.instances), ("class", abc.classes),
                              ("script", abc.scripts), ("body", abc.method_bodies)):
            for n, obj in enumerate(holder):
                for t in obj.traits:
                    if t.name in want:
                        print(f"  {label}[{n}] trait name=#{t.name} kind={t.kind} "
                              f"type=#{t.type_name} slot={t.slot_id}")


def cmd_roundtrip(abc: ABC, original: bytes) -> int:
    out = abc.write()
    if out == original:
        print(f"OK: round-trip byte-identical ({len(out)} bytes)")
        return 0
    print(f"MISMATCH: parsed {len(original)} -> wrote {len(out)} bytes")
    n = min(len(out), len(original))
    for i in range(n):
        if out[i] != original[i]:
            print(f"  first diff @0x{i:x}: orig={original[i]:02x} new={out[i]:02x}")
            print(f"    orig: {original[max(0, i - 8):i + 8].hex(' ')}")
            print(f"    new : {out[max(0, i - 8):i + 8].hex(' ')}")
            return 1
    print(f"  common prefix identical; length differs ({len(original)} vs {len(out)})")
    return 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--file-id", type=int, default=comcont.DEFAULT_FILE_ID)
    ap.add_argument("--idx", type=Path, default=comcont.DEFAULT_IDX)
    ap.add_argument("--abc-file", type=Path, default=None,
                    help="read a raw .abc instead of extracting it from the resource")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("info")
    ss = sub.add_parser("strings")
    ss.add_argument("--grep", default=None)
    ss.add_argument("--limit", type=int, default=0)
    sr = sub.add_parser("refs")
    sr.add_argument("--string", required=True)
    sub.add_parser("roundtrip")
    sd = sub.add_parser("dump-abc")
    sd.add_argument("out", type=Path)
    args = ap.parse_args()

    if args.abc_file:
        raw = args.abc_file.read_bytes()
    else:
        raw = extract_abc(comcont.load(args.file_id, args.idx))

    abc = ABC.read(raw)
    if args.cmd == "info":
        cmd_info(abc, len(raw))
    elif args.cmd == "strings":
        cmd_strings(abc, args.grep, args.limit)
    elif args.cmd == "refs":
        cmd_refs(abc, args.string)
    elif args.cmd == "roundtrip":
        return cmd_roundtrip(abc, raw)
    elif args.cmd == "dump-abc":
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(raw)
        print(f"wrote {len(raw)} bytes -> {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
