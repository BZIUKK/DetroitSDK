#!/usr/bin/env python3
"""BigFile (QUANTICDREAMTABINDEX) reader — scoped to Lua script extraction.

Read-only. Parses the game's `BigFile_PC.idx` entry table and reads payloads out
of `BigFile_PC.dat` / `BigFile_PC.d01`..`d29` by index, so a resource can be
pulled without scanning the ~60 GB payload.

The index layout is little-used but documented by public prior art
(`Ekey/QD.BIG.Tool`, a C# unpacker): a 20-byte `QUANTICDREAMTABINDEX` magic, a
big-endian header, then a fixed 28-byte entry table. This reader is written from
that documented layout and the on-disk bytes; no third-party code is copied. The
resource-type id -> name map below is the subset this title actually uses and is
credited to that prior art. Filenames are not stored (the index is id-addressed).

Usage:
    py -3 tools/qdlua/bigfile.py info
    py -3 tools/qdlua/bigfile.py types
    py -3 tools/qdlua/bigfile.py list <type>
    py -3 tools/qdlua/bigfile.py extract <type> <fileID> <out>
    py -3 tools/qdlua/bigfile.py scan [--types 0x1d,0x3f] [--max-size BYTES]

`<type>` is a hex id (`0x3f`) or a name (`SCRIPT_COLLECTION`, case-insensitive).
"""
from __future__ import annotations

import argparse
import mmap
import os
import struct

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))

MAGIC = b"QUANTICDREAMTABINDEX"
ENTRY_SIZE = 28
SUBMAGIC = b"ZEP" * 24  # 72 bytes

# Resource-type ids observed in this title's index (subset of the QD.BIG.Tool map).
TYPE_NAMES = {
    0x0003: "GMK",
    0x001D: "DATA_CONTAINER",
    0x002A: "VARIABLE_CONNECTOR",
    0x003F: "SCRIPT_COLLECTION",
    0x0041: "RAW_FILE",
    0x03F8: "LOCALIZATION_CONTAINER",
    0x03FE: "COM_SOUND_BANK",
    0x03FF: "COM_SOUND_EVENT",
    0x0401: "COM_SOUND_RTPC",
    0x0402: "COM_SOUND_SWITCH",
    0x0403: "COM_SOUND_STATE",
    0x0406: "COM_SOUND_AUX_BUS",
    0x0407: "COM_SOUND_EVENT_DRIVEN",
    0x0409: "COM_SOUND_DATA",
    0x07F1: "ANIM_DATA",
    0x0818: "PHYSICS_MATERIAL_CONTAINER",
    0x082E: "DISPLAY_FONT",
    0x0854: "SHADER_COLOR_PER_VERTEX",
    0x0859: "ENGINE_TEXTURE_FILE",
    0x085E: "PHYSICS_MATERIAL",
    0x087C: "LOADING_ZONE_TIMER",
    0x08A4: "ANIM_EVENTS",
    0x08B2: "FINALIZE_DATA",
    0x08B5: "ENGINE_TEXTURE_FILE_RAW",
    0x08B6: "ENGINE_TEXTURE_FILE_RAW_LOD",
    0x0FED: "SCRIPT_TIMER",
    0x0FFB: "FLOW_DIALOG",
    0x1029: "MAGNETIC_PATH",
    0x108A: "GMK_ANIMATION_DATABASE",
    0x1091: "GMK_MOVEMENT_GRAPH",
    0x109E: "CAMERA_SYSTEM_BANK",
    0x10C0: "SEQUENCE",
    0x10ED: "SCRIPT_BANK",
    0x36B0: "NAV_MESH",
    0x36B3: "PT_GRAPH_STRUCTURE",
    0x36BE: "MOTION_GRAPH_EMULATION",
    0x3A98: "MOTION_GRAPH",
    0x4652: "UI_MENU_RESOURCE",
    0x4A38: "GAME_OBJECT_GROUP",
    0x4A39: "GAME_OBJECT_GROUP_COLLECTION",
    0x4E23: "COM_VIDEO_CATALOG",
}

LUA_SIG = b"\x1bLua\x51"  # ESC 'Lua', version byte 0x51 (Lua 5.1)


class Entry:
    __slots__ = ("index", "type_id", "flag", "file_id", "offset", "size", "padded_size", "package_id")

    def __init__(self, index, type_id, flag, file_id, offset, size, padded_size, package_id):
        self.index = index
        self.type_id = type_id
        self.flag = flag
        self.file_id = file_id
        self.offset = offset
        self.size = size
        self.padded_size = padded_size
        self.package_id = package_id

    @property
    def type_name(self) -> str:
        return type_name(self.type_id)

    def __repr__(self) -> str:
        return (f"<Entry #{self.index} {self.type_name}(0x{self.type_id:04X}) "
                f"fileID={self.file_id} pkg={self.package_id} off={self.offset} size={self.size}>")


def type_name(type_id: int) -> str:
    return TYPE_NAMES.get(type_id, f"0x{type_id:04X}")


def resolve_type(value: str) -> int:
    try:
        return int(value, 16) if value.lower().startswith("0x") else int(value)
    except ValueError:
        pass
    up = value.upper()
    for tid, name in TYPE_NAMES.items():
        if name == up:
            return tid
    raise SystemExit(f"unknown resource type: {value!r}")


class BigFile:
    def __init__(self, idx_path: str):
        self.idx_path = os.path.abspath(idx_path)
        self.base = os.path.splitext(self.idx_path)[0]
        with open(self.idx_path, "rb") as f:
            head = f.read(105)
        if head[:20] != MAGIC:
            raise SystemExit(f"not a QUANTICDREAMTABINDEX index: {idx_path}")
        self.version, self.unknown = struct.unpack_from(">ii", head, 20)
        if self.version != 18:
            raise SystemExit(f"unsupported index version {self.version} (expected 18)")
        if head[28:100] != SUBMAGIC:
            raise SystemExit("sub-magic mismatch (unexpected index variant)")
        (self.total_files,) = struct.unpack_from(">i", head, 101)
        self.entries_start = 105
        self._archives: dict[int, mmap.mmap] = {}
        self._load_entries()

    def _load_entries(self):
        expected = self.entries_start + self.total_files * ENTRY_SIZE
        actual = os.path.getsize(self.idx_path)
        if expected != actual:
            raise SystemExit(f"index size mismatch: expected {expected}, got {actual}")
        with open(self.idx_path, "rb") as f:
            f.seek(self.entries_start)
            raw = f.read(self.total_files * ENTRY_SIZE)
        self.entries = []
        for i in range(self.total_files):
            t, flag, fid, off, size, pad, pid = struct.unpack_from(">iiIIiii", raw, i * ENTRY_SIZE)
            self.entries.append(Entry(i, t, flag, fid, off, size, pad, pid))

    def archive_path(self, package_id: int) -> str:
        return f"{self.base}.dat" if package_id == 0 else f"{self.base}.d{package_id:02d}"

    def read(self, entry: Entry, padded: bool = False) -> bytes:
        """Read an entry. By default read exactly `entry.size` bytes; optionally
        include the archive padding (`padded=True`)."""
        n = max(entry.size, entry.padded_size) if padded and entry.padded_size else entry.size
        path = self.archive_path(entry.package_id)
        with open(path, "rb") as f:
            f.seek(entry.offset)
            return f.read(n)

    def open_archive(self, package_id: int) -> mmap.mmap:
        """Return a cached read-only mmap of the archive for `package_id`.

        Streaming paths use this instead of `read()` so multi-GB payloads are
        paged in on demand and never materialised on the heap. The mmap is kept
        open for the lifetime of the reader; call `close_archives()` to release.
        """
        mm = self._archives.get(package_id)
        if mm is None:
            path = self.archive_path(package_id)
            with open(path, "rb") as f:
                mm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
            self._archives[package_id] = mm
        return mm

    def entry_view(self, entry: Entry):
        """Return `(mm, start, size)` to stream `entry`'s stored `size` bytes."""
        return self.open_archive(entry.package_id), entry.offset, entry.size

    def close_archives(self) -> None:
        for mm in self._archives.values():
            mm.close()
        self._archives.clear()

    def find(self, type_id: int | None = None, file_id: int | None = None):
        for e in self.entries:
            if (type_id is None or e.type_id == type_id) and (file_id is None or e.file_id == file_id):
                yield e


def cmd_info(bf: BigFile, _args):
    print(f"index        : {bf.idx_path}")
    print(f"magic        : {MAGIC.decode()}")
    print(f"version      : {bf.version}  (unknown=0x{bf.unknown:08X})")
    print(f"total entries: {bf.total_files}")
    print(f"entry table  : 0x{bf.entries_start:x} .. 0x{bf.entries_start + bf.total_files * ENTRY_SIZE:x}")
    total = sum(max(e.size, e.padded_size) for e in bf.entries)
    print(f"payload span : {total} bytes across BigFile_PC.dat/.d01-.d29")


def cmd_types(bf: BigFile, _args):
    import collections
    counts = collections.Counter(e.type_id for e in bf.entries)
    sizes = collections.Counter()
    for e in bf.entries:
        sizes[e.type_id] += max(e.size, e.padded_size)
    for tid, n in counts.most_common():
        print(f"  0x{tid:04X} {type_name(tid):38s} {n:8d} entries  {sizes[tid]:>15d} bytes")


def cmd_list(bf: BigFile, args):
    tid = resolve_type(args.type)
    shown = 0
    for e in bf.find(type_id=tid):
        print(f"#{e.index:7d} fileID={e.file_id:<8d} pkg={e.package_id:<2d} off={e.offset:<12d} size={e.size}")
        shown += 1
        if args.limit and shown >= args.limit:
            break
    print(f"-- {shown} entries of {type_name(tid)}")


def cmd_extract(bf: BigFile, args):
    tid = resolve_type(args.type)
    matches = list(bf.find(type_id=tid, file_id=args.file_id))
    if not matches:
        raise SystemExit(f"no entry type={type_name(tid)} fileID={args.file_id}")
    data = bf.read(matches[0])
    with open(args.out, "wb") as f:
        f.write(data)
    print(f"wrote {len(data)} bytes -> {args.out}  ({matches[0]})")


def cmd_scan(bf: BigFile, args):
    types = None
    if args.types:
        types = {resolve_type(t) for t in args.types.split(",")}
    needle = LUA_SIG
    hits = 0
    scanned_bytes = 0
    scanned_entries = 0
    for e in bf.entries:
        if types is not None and e.type_id not in types:
            continue
        if args.max_size and e.size > args.max_size:
            continue
        if e.size == 0:
            continue
        try:
            mm, start, size = bf.entry_view(e)
        except OSError:
            continue
        scanned_entries += 1
        scanned_bytes += size
        found = []
        pos = start
        end = start + size
        while True:
            j = mm.find(needle, pos, end)
            if j < 0:
                break
            found.append(j - start)
            pos = j + 1
        if found:
            hits += 1
            print(f"LUA  #{e.index:7d} {e.type_name:32s} fileID={e.file_id:<8d} "
                  f"pkg={e.package_id:<2d} size={e.size:<9d} hits={len(found)} at={[hex(x) for x in found[:6]]}")
    print(f"-- scanned {scanned_entries} entries / {scanned_bytes} bytes; {hits} with Lua signature")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--idx", default=os.path.join(_REPO, "game", "BigFile_PC.idx"),
                    help="path to BigFile_PC.idx (default: game/BigFile_PC.idx)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("info").set_defaults(func=cmd_info)
    sub.add_parser("types").set_defaults(func=cmd_types)

    p = sub.add_parser("list")
    p.add_argument("type")
    p.add_argument("--limit", type=int, default=0)
    p.set_defaults(func=cmd_list)

    p = sub.add_parser("extract")
    p.add_argument("type")
    p.add_argument("file_id", type=int)
    p.add_argument("out")
    p.set_defaults(func=cmd_extract)

    p = sub.add_parser("scan")
    p.add_argument("--types", help="comma-separated type ids/names to restrict to")
    p.add_argument("--max-size", type=int, default=0, help="skip entries larger than this many bytes")
    p.set_defaults(func=cmd_scan)

    args = ap.parse_args(argv)
    bf = BigFile(args.idx)
    try:
        args.func(bf, args)
    finally:
        bf.close_archives()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
