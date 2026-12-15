#!/usr/bin/env python3
"""comui.modui - UI-resource patcher for the PC options movie (UI_MENU_RESOURCE 217).

Applies the "New Options" edits to the embedded `MENU_OPTIONS_PC.gfx` ABC and
re-wraps the result into a standalone resource blob that DBHook's UI file
substitution hook (`DBH_CAP_UI_FILES`, kill switch `DBH_UI_SUBST`) can hand to
the game in place of the archived copy (the BigFile itself cannot be rewritten:
`padded_size == 0`, there is no writer).

Edit 1 (this file): VIDEO -> FPS LIMIT gains an "Unlimited" choice (value 4).
  * abc.method_bodies[1904].code[218]  `24 02` -> `24 03`   (choice count 2 -> 3)
  * 16 bytes inserted at code offset 254, in exactly the shape of the existing
    '30' / '60' choices:
        dup; pushbyte 2; findpropstrict MenuChoiceData; pushstring "Unlimited";
        pushbyte 4; constructprop MenuChoiceData 2; setproperty <choices 3180>
    ("Unlimited" is already string-pool index 3890; the game's FPS enum is
     0=30, 1=60, 2=90, 3=144, 4=Unlimited.)

The method is straight-line (verified with tools/comui/avm2dis.py), so the
insertion cannot break a branch target.

Usage:
    py -3 tools/comui/modui.py patch-fps --out out/comui/UI_MENU_RESOURCE_217.bin
    py -3 tools/comui/modui.py inspect out/comui/UI_MENU_RESOURCE_217.bin
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "comui"))

import as3abc  # noqa: E402
import avm2dis  # noqa: E402
import comcont  # noqa: E402

FPS_BODY = 1904                 # abc.method_bodies[1904] = method 1912
FPS_CODE_LEN = 423
FPS_COUNT_AT = 218              # PushByte <array length>
FPS_INSERT_AT = 254             # just after the '60' choice's setproperty
UNLIMITED_STRING = 3890         # '$GUI_MENU_OPTIONS_...' pool entry "Unlimited"
UNLIMITED_VALUE = 4             # FPS enum: 0=30 1=60 2=90 3=144 4=Unlimited
MENU_CHOICE_DATA = 71           # multiname index
CHOICES_SETTER = 0xEC           # low byte of multiname 3180
CHOICES_SETTER_HI = 0x18

# dup; pushbyte 2; findpropstrict 71; pushstring 3890; pushbyte 4;
# constructprop 71 2; setproperty 3180
FPS_NEW_CHOICE = bytes.fromhex("2a 24 02 5d 47 2c b2 1e 24 04 4a 47 02 61 ec 18")


# --------------------------------------------------------------------------- #
# container geometry
# --------------------------------------------------------------------------- #
def locate(data: bytes) -> dict:
    """Locate the GFx movie, its DoABC tag and the ABC body inside the resource."""
    g = comcont.gfx(data)
    if not g:
        raise SystemExit("no GFX signature in resource")
    movie_off = g["off"]
    movie = data[movie_off : movie_off + 8 + g["length"]]
    p = comcont.swf_body_start(movie)
    while p + 2 <= len(movie):
        code_len = struct.unpack_from("<H", movie, p)[0]
        code = code_len >> 6
        ln = code_len & 0x3F
        header = p
        p += 2
        len_field = None
        if ln == 0x3F:
            len_field = p
            ln = struct.unpack_from("<I", movie, p)[0]
            p += 4
        if code == 82:                                   # DoABC
            r = as3abc.Reader(movie, p)
            r.u32()                                      # flags
            r.take(r.u30())                              # tag name
            return {
                "movie_off": movie_off,
                "movie_len": g["length"],
                "tag_header": movie_off + header,
                "tag_len_field": None if len_field is None else movie_off + len_field,
                "tag_len": ln,
                "payload_off": movie_off + p,
                "abc_off": movie_off + r.p,
            }
        if code == 0:
            break
        p += ln
    raise SystemExit("no DoABC tag found")


def menu_res_size_field(data: bytes) -> int:
    off = data.find(b"MENU_RES")
    if off < 0:
        raise SystemExit("no MENU_RES descriptor")
    return off + 8 + 4


# --------------------------------------------------------------------------- #
# the edit
# --------------------------------------------------------------------------- #
def patch_fps(abc: as3abc.ABC) -> bytes:
    """Apply the FPS 'Unlimited' edit in place; returns the new method code."""
    body = abc.method_bodies[FPS_BODY]
    code = bytearray(body.code)
    if len(code) != FPS_CODE_LEN:
        raise SystemExit(f"body {FPS_BODY}: expected {FPS_CODE_LEN} bytes, got {len(code)}")
    if bytes(code[205:208]) != b"\x2c\x95\x1e":          # pushstring FPSLIMIT (3861)
        raise SystemExit("body %d: FPSLIMIT pushstring not at code offset 205" % FPS_BODY)
    if bytes(code[FPS_COUNT_AT : FPS_COUNT_AT + 2]) != b"\x24\x02":
        raise SystemExit("body %d: expected PushByte 2 at code offset %d" % (FPS_BODY, FPS_COUNT_AT))
    if bytes(code[FPS_INSERT_AT - 3 : FPS_INSERT_AT]) != b"\x61\xec\x18":
        raise SystemExit("body %d: expected the '60' setproperty ending at %d" % (FPS_BODY, FPS_INSERT_AT))
    if bytes(code[FPS_INSERT_AT - 16 : FPS_INSERT_AT]) == FPS_NEW_CHOICE:
        raise SystemExit("body %d: the 'Unlimited' choice is already present" % FPS_BODY)

    code[FPS_COUNT_AT + 1] = 3                                       # count 2 -> 3
    code[FPS_INSERT_AT:FPS_INSERT_AT] = FPS_NEW_CHOICE               # +16 bytes
    return bytes(code)


# --------------------------------------------------------------------------- #
# re-wrap
# --------------------------------------------------------------------------- #
def rewrap(data: bytes, new_abc: bytes) -> tuple[bytes, dict]:
    geo = locate(data)
    old_abc = as3abc.extract_abc(data)
    if len(data) < geo["abc_off"] + len(old_abc):
        raise SystemExit("ABC runs past the end of the resource")
    delta = len(new_abc) - len(old_abc)

    out = bytearray()
    out += data[: geo["abc_off"]]
    out += new_abc
    out += data[geo["abc_off"] + len(old_abc) :]

    # DoABC tag length (only if it used the long form)
    if geo["tag_len_field"] is not None:
        struct.pack_into("<I", out, geo["tag_len_field"], geo["tag_len"] + delta)

    # GFx movie fileLength
    struct.pack_into("<I", out, geo["movie_off"] + 4, geo["movie_len"] + delta)

    # MENU_RES descriptor size = bytes from just after the field to EOF
    mr = menu_res_size_field(data)
    struct.pack_into("<I", out, mr, struct.unpack_from("<I", data, mr)[0] + delta)

    info = {"delta": delta, "abc_off": geo["abc_off"], "mr_size_field": mr}
    return bytes(out), info


# --------------------------------------------------------------------------- #
# verification
# --------------------------------------------------------------------------- #
def verify(blob: bytes, expect_patched: bool) -> None:
    abc = as3abc.extract_abc(blob)
    parsed = as3abc.ABC.read(abc)
    if parsed.write() != abc:
        raise SystemExit("VERIFY FAILED: ABC does not round-trip")
    bad = 0
    for b in parsed.method_bodies:
        if sum(i.size for i in avm2dis.disasm(b.code)) != len(b.code):
            bad += 1
    if bad:
        raise SystemExit(f"VERIFY FAILED: {bad} method bodies do not decode cleanly")
    code = parsed.method_bodies[FPS_BODY].code
    has_choice = FPS_NEW_CHOICE in code
    print(f"  abc bytes        {len(abc)}")
    print(f"  bodies decoded   {len(parsed.method_bodies)} (all clean)")
    print(f"  fps code len     {len(code)}")
    print(f"  fps choice count {code[FPS_COUNT_AT + 1]}")
    print(f"  'Unlimited'      {'present' if has_choice else 'absent'}")
    if expect_patched and not has_choice:
        raise SystemExit("VERIFY FAILED: expected the 'Unlimited' choice")
    if not expect_patched and has_choice:
        raise SystemExit("VERIFY FAILED: unpatched input already has the choice")
    if len(blob) != len(blob):
        raise SystemExit("unreachable")
    print(f"  resource bytes   {len(blob)}")


def cmd_patch_fps(args) -> int:
    data = comcont.load(args.file_id, args.idx)
    print(f"loaded UI_MENU_RESOURCE fileID {args.file_id}: {len(data)} bytes")
    abc_bytes = as3abc.extract_abc(data)
    abc = as3abc.ABC.read(abc_bytes)
    print(f"abc: {len(abc_bytes)} bytes, round-trip {'ok' if abc.write() == abc_bytes else 'FAILED'}")

    new_code = patch_fps(abc)
    abc.method_bodies[FPS_BODY].code = new_code
    new_abc = abc.write()
    print(f"patched abc: {len(new_abc)} bytes (+{len(new_abc) - len(abc_bytes)})")

    blob, info = rewrap(data, new_abc)
    print(f"rewrapped resource: {len(blob)} bytes (delta {info['delta']:+d})")
    verify(blob, expect_patched=True)

    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(blob)
        print(f"wrote {args.out}")
    return 0


def cmd_inspect(args) -> int:
    blob = args.path.read_bytes()
    print(f"inspecting {args.path}: {len(blob)} bytes")
    verify(blob, expect_patched=False)
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--file-id", type=int, default=comcont.DEFAULT_FILE_ID)
    ap.add_argument("--idx", type=Path, default=comcont.DEFAULT_IDX)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("patch-fps")
    p.add_argument("--out", type=Path, default=None)
    p.set_defaults(func=cmd_patch_fps)
    i = sub.add_parser("inspect")
    i.add_argument("path", type=Path)
    i.set_defaults(func=cmd_inspect)
    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
