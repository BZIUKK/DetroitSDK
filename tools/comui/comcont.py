#!/usr/bin/env python3
"""comui - read-only parser for Quantic Dream `UI_MENU_RESOURCE` containers.

The PC options panel is `UI_MENU_RESOURCE` fileID 217 (entry #373743). It is NOT a
plain options data table: it is a `COM_CONT` v6 wrapper around a `MENU_RES` v6
descriptor for an embedded **Scaleform GFx movie** (`MENU_OPTIONS_PC.gfx`). The
per-option definitions (`$GUI_MENU_OPTIONS_VIDEO_FPSLIMIT` + `30` + `60` + `iFPS`,
...) are ActionScript string literals *inside that movie*.

This tool maps the container so we can find and (eventually) patch the movie.

    py -3 tools/comui/comcont.py report
    py -3 tools/comui/comcont.py strings --min 4
    py -3 tools/comui/comcont.py hex 0x1a180 160
    py -3 tools/comui/comcont.py extract-gfx out/m3/MENU_OPTIONS_PC.gfx

Read-only: it never writes to the archive. `extract-gfx` writes the carved movie
payload to a path you choose (under out/, which is gitignored).
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "bigfile"))

import bigfile  # noqa: E402  (path injected above)

UI_MENU_RESOURCE = 0x4652
DEFAULT_FILE_ID = 217  # entry #373743
DEFAULT_IDX = REPO / "game" / "BigFile_PC.idx"


def load(file_id: int, idx: Path) -> bytes:
    bf = bigfile.BigFile(str(idx))
    entry = next(bf.find(type_id=UI_MENU_RESOURCE, file_id=file_id))
    return bf.read(entry)


def u32(data: bytes, off: int) -> int:
    return struct.unpack_from("<I", data, off)[0]


def cstr(data: bytes, off: int, n: int) -> str:
    return data[off : off + n].decode("latin-1")


def header(data: bytes) -> dict:
    if data[:8] != b"COM_CONT":
        raise SystemExit("not a COM_CONT resource")
    out = {
        "magic": data[:8].decode(),
        "words": [u32(data, 8 + 4 * i) for i in range(5)],
    }
    # 24 nine-byte records <u8 0x01> <u32 3> <u32 id>
    recs = []
    off = 0x1C
    while off + 9 <= 0x100 and data[off] == 0x01 and u32(data, off + 1) == 3:
        recs.append((data[off + 1], u32(data, off + 5)))
        off += 9
    out["records"] = recs
    out["record_end"] = off
    return out


def find(data: bytes, needle: bytes) -> list[int]:
    hits, i = [], data.find(needle)
    while i != -1:
        hits.append(i)
        i = data.find(needle, i + 1)
    return hits


def lps(data: bytes, off: int) -> tuple[str, int]:
    """Read one 1-byte-length-prefixed string."""
    n = data[off]
    return data[off + 1 : off + 1 + n].decode("latin-1"), off + 1 + n


def menu_res(data: bytes) -> dict | None:
    off = data.find(b"MENU_RES")
    if off < 0:
        return None
    p = off + 8
    ver = u32(data, p)
    p += 4
    size = u32(data, p)
    p += 4
    n = u32(data, p)
    p += 4
    name = cstr(data, p, n)
    p += n
    dn = u32(data, p)
    p += 4
    dep = cstr(data, p, dn)
    p += dn
    floats = struct.unpack_from("<2f", data, p)
    return {"off": off, "version": ver, "size": size, "name": name, "dep": dep, "floats": floats}


def gfx(data: bytes) -> dict | None:
    off = data.find(b"GFX")
    if off < 0:
        return None
    ver = data[off + 3]
    length = u32(data, off + 4)
    return {"off": off, "version": ver, "length": length}


def entropy(b: bytes) -> float:
    if not b:
        return 0.0
    counts = [0] * 256
    for c in b:
        counts[c] += 1
    import math

    n = len(b)
    return -sum((c / n) * math.log2(c / n) for c in counts if c)


def cmd_scan(data: bytes, window: int) -> None:
    print("markers:")
    for m in (b"COM_", b"MENU_RES", b"LOADCONT", b"GFX", b".gfx", b".dds", b"Scaleform",
              b"$GUI_MENU_OPTIONS_", b"DDS ", b"QD_"):
        hits = find(data, m)
        shown = ", ".join(hex(h) for h in hits[:10]) + (" ..." if len(hits) > 10 else "")
        print(f"  {m.decode('latin-1'):20s} {len(hits):5d}  {shown}")

    print(f"entropy per {window}B window (runs of high/low):")
    run = None
    for off in range(0, len(data), window):
        e = entropy(data[off : off + window])
        high = e > 7.0
        if run is None or run[2] != high:
            if run is not None:
                print(f"  0x{run[0]:08x}..0x{run[1]:08x}  {run[1]-run[0]:>9d}  "
                      f"{'high (>7.0)' if run[2] else 'low'}")
            run = [off, off + window, high]
        else:
            run[1] = off + window
    if run is not None:
        print(f"  0x{run[0]:08x}..0x{run[1]:08x}  {run[1]-run[0]:>9d}  "
              f"{'high (>7.0)' if run[2] else 'low'}")


SWF_TAGS = {
    0: "End", 1: "ShowFrame", 2: "DefineShape", 9: "SetBackgroundColor",
    12: "DoAction", 26: "PlaceObject2", 39: "DefineSprite", 43: "FrameLabel",
    59: "DoInitAction", 69: "FileAttributes", 77: "Metadata", 82: "DoABC",
    88: "DefineFontName",
}


def swf_body_start(movie: bytes) -> int:
    """GFx header = 3 sig + 1 ver + u32 len, then RECT (bit-packed) + u16 rate + u16 count."""
    nbits = movie[8] >> 3
    rect_bytes = (5 + 4 * nbits + 7) // 8
    return 8 + rect_bytes + 2 + 2


def cmd_tags(data: bytes) -> None:
    g = gfx(data)
    if not g:
        raise SystemExit("no GFX signature")
    start = g["off"]
    movie = data[start : start + 8 + g["length"]]
    body = swf_body_start(movie)
    print(f"movie @0x{start:x} ver=0x{g['version']:x} len={g['length']} body0=+{body}")
    p = body
    n = 0
    while p + 2 <= len(movie):
        tag_start = p
        code_len = struct.unpack_from("<H", movie, p)[0]
        code = code_len >> 6
        ln = code_len & 0x3F
        p += 2
        if ln == 0x3F:
            ln = struct.unpack_from("<I", movie, p)[0]
            p += 4
        payload = movie[p : p + ln]
        mark = ""
        if b"$GUI_MENU_OPTIONS_VIDEO_FPSLIMIT" in payload:
            mark = "   <<< FPS BINDING"
        elif b"$GUI_MENU_OPTIONS_" in payload:
            mark = "   <<< OPTION STRINGS"
        name = SWF_TAGS.get(code, "")
        if code != 1 or mark:
            print(f"  @0x{start + tag_start:06x} payload=+{p - tag_start} code={code:3d} "
                  f"{name:12s} len={ln}{mark}")
        p += ln
        n += 1
        if code == 0:
            break
    print(f"  {n} tags")


def cmd_report(data: bytes) -> None:
    h = header(data)
    print(f"size            : {len(data)} (0x{len(data):x})")
    print(f"magic           : {h['magic']}")
    print(f"header words    : {h['words']}")
    print(f"records         : {len(h['records'])} (end 0x{h['record_end']:x})")
    print(f"  ids           : " + " ".join(f"0x{i:x}" for _, i in h["records"]))
    for marker in (b"LOADCONT", b"MENU_RES", b"GFX", b"Scaleform", b"fonts/FONT_MASTER_ENG.swf"):
        hits = find(data, marker)
        print(f"{marker.decode('latin-1'):26s}: {[hex(x) for x in hits]}")
    mr = menu_res(data)
    if mr:
        print(f"MENU_RES        : @0x{mr['off']:x} ver={mr['version']} size={mr['size']} "
              f"name={mr['name']!r} dep={mr['dep']!r} floats={mr['floats']}")
    g = gfx(data)
    if g:
        end = g["off"] + 8 + g["length"]
        print(f"GFX movie       : signature @0x{g['off']:x} version=0x{g['version']:x} "
              f"length={g['length']} (0x{g['length']:x}) -> end 0x{end:x}")
        print(f"  unclassified  : 0x{end:x}..0x{len(data):x} "
              f"({len(data) - end} bytes)")
    # video binding cluster
    ns = find(data, b"$GUI_MENU_OPTIONS_VIDEO_FPSLIMIT")
    if ns:
        off = ns[0] - 1  # step back to the 1-byte length prefix
        s0, off = lps(data, off)
        a, off = lps(data, off)
        b, off = lps(data, off)
        k, off = lps(data, off)
        print(f"FPS binding     : @0x{ns[0]:x} {s0!r} choices=[{a!r},{b!r}] key={k!r}")


def cmd_strings(data: bytes, min_len: int) -> None:
    """Best-effort walk of the length-prefixed literal run (desyncs eventually)."""
    off = 0
    while off < len(data):
        n = data[off]
        if 0 < n < 128 and off + 1 + n <= len(data):
            s = data[off + 1 : off + 1 + n]
            if all(0x20 <= c < 0x7F for c in s) and n >= min_len:
                print(f"0x{off:06x}  {n:3d}  {s.decode('latin-1')}")
                off += 1 + n
                continue
        off += 1


def cmd_hex(data: bytes, off: int, length: int) -> None:
    base = 0
    idx = 0
    while idx < length:
        chunk = data[off + idx : off + idx + 16]
        if not chunk:
            break
        hexs = " ".join(f"{c:02x}" for c in chunk)
        text = "".join(chr(c) if 0x20 <= c < 0x7F else "." for c in chunk)
        print(f"{off + idx:08x}  {hexs:<47}  {text}")
        idx += 16


def cmd_extract_gfx(data: bytes, out: Path) -> None:
    g = gfx(data)
    if not g:
        raise SystemExit("no GFX signature found")
    end = g["off"] + 8 + g["length"]
    payload = data[g["off"] : end]
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(payload)
    print(f"wrote {len(payload)} bytes (GFX v0x{g['version']:x}) -> {out}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--file-id", type=int, default=DEFAULT_FILE_ID)
    ap.add_argument("--idx", type=Path, default=DEFAULT_IDX)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("report")
    ss = sub.add_parser("scan")
    ss.add_argument("--window", type=int, default=4096)
    sub.add_parser("tags")
    sp = sub.add_parser("strings")
    sp.add_argument("--min", type=int, default=4)
    sh = sub.add_parser("hex")
    sh.add_argument("offset", type=lambda s: int(s, 0))
    sh.add_argument("length", type=lambda s: int(s, 0))
    se = sub.add_parser("extract-gfx")
    se.add_argument("out", type=Path)
    args = ap.parse_args()

    data = load(args.file_id, args.idx)
    if args.cmd == "report":
        cmd_report(data)
    elif args.cmd == "scan":
        cmd_scan(data, args.window)
    elif args.cmd == "tags":
        cmd_tags(data)
    elif args.cmd == "strings":
        cmd_strings(data, args.min)
    elif args.cmd == "hex":
        cmd_hex(data, args.offset, args.length)
    elif args.cmd == "extract-gfx":
        cmd_extract_gfx(data, args.out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
