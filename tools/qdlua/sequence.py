#!/usr/bin/env python3
"""sequence - read the game's `SEQUENCE` resources (formerly out/-only scripts).

A SEQUENCE entry is a `COM_CONT` container holding the streaming scene data:
embedded containers, plain strings, and the **choice table** whose records gate
interactive options. The modding work needed that table (the Police Works
`THANKS` choice), so this module makes it a first-class, inspectable resource
instead of one-off scripts under `out/`.

Choice table layout (validated on `out/police/seq_10168.bin`):

    u32 count
    count x { u32 name_len, name bytes, 64-byte record }

    64-byte record:
        +0   u64 index            (0..count-1)
        +8   u8  flag A           +9   16-byte payload A
        +25  u8  flag B           +26  16-byte payload B
        +42  u8  pad              +43  u8 flag C
        +44  16-byte payload C    +60  4-byte pad

    each payload = two 8-byte ids, shown in file byte order as 16 hex digits
    (the orientation used by the symbol bank, see symbols.py).

Usage:
    py -3 tools/qdlua/sequence.py info    out/police/seq_10168.bin
    py -3 tools/qdlua/sequence.py choices out/police/seq_10168.bin --name THANKS
    py -3 tools/qdlua/sequence.py choices 10168 --json
    py -3 tools/qdlua/sequence.py strings out/police/seq_10168.bin --min 8
    py -3 tools/qdlua/sequence.py find    out/police/seq_10168.bin a5b49b6ccb325e4a
    py -3 tools/qdlua/sequence.py hex     out/police/seq_10168.bin 0x54c5 32

`<source>` is either a path or a numeric BigFile fileID (SEQUENCE type), read
through `BigFile_PC.idx`.
"""
from __future__ import annotations

import argparse
import json
import os
import struct
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
DEFAULT_IDX = os.path.join(_REPO, "game", "BigFile_PC.idx")
SEQUENCE_TYPE = 0x10C0

RECORD_SIZE = 64
PAYLOAD_SLOTS = ((8, 9, "A"), (25, 26, "B"), (43, 44, "C"))


# ------------------------------------------------------------------ loading

def load(source: str, idx: str = DEFAULT_IDX) -> tuple[bytes, str]:
    """Return `(data, label)` for a raw path or a numeric fileID."""
    if source.isdigit():
        from bigfile import BigFile
        bf = BigFile(idx)
        try:
            entry = next(bf.find(type_id=SEQUENCE_TYPE, file_id=int(source)), None)
            if entry is None:
                raise SystemExit(f"no SEQUENCE with fileID {source} in {idx}")
            data = bf.read(entry)
            label = f"SEQUENCE fileID {source} entry #{entry.index} ({len(data)} bytes)"
        finally:
            bf.close_archives()
        return data, label
    with open(source, "rb") as f:
        data = f.read()
    return data, os.path.basename(source)


# ------------------------------------------------------------------ parsing

def u32(data: bytes, off: int) -> int:
    return struct.unpack_from("<I", data, off)[0]


def parse_record(rec: bytes) -> dict:
    if len(rec) < RECORD_SIZE:
        raise ValueError("short choice record")
    out = {
        "index": struct.unpack_from("<Q", rec, 0)[0],
        "slots": [],
    }
    for flag_off, payload_off, label in PAYLOAD_SLOTS:
        payload = rec[payload_off:payload_off + 16]
        out["slots"].append({
            "slot": label,
            "flag": rec[flag_off],
            "payload": payload.hex(),
            "ids": [payload[:8].hex(), payload[8:].hex()],
        })
    return out


def find_choice_tables(data: bytes) -> list[dict]:
    """Scan every 2-byte offset for a valid count + (name, record) chain.

    The count field is 2-byte aligned in the shipped entries (0x538e in
    Police Works), so a 4-byte stride misses real tables.
    """
    tables = []
    n = len(data)
    for off in range(0, n - 4, 2):
        count = u32(data, off)
        if not 1 <= count <= 256:
            continue
        p = off + 4
        records = []
        ok = True
        for i in range(count):
            if p + 4 > n:
                ok = False
                break
            name_len = u32(data, p)
            p += 4
            if not 4 <= name_len <= 512 or p + name_len > n:
                ok = False
                break
            raw = data[p:p + name_len]
            if not all(32 <= c < 127 for c in raw):
                ok = False
                break
            p += name_len
            if p + RECORD_SIZE > n:
                ok = False
                break
            rec = data[p:p + RECORD_SIZE]
            if struct.unpack_from("<Q", rec, 0)[0] != i:
                ok = False
                break
            entry = parse_record(rec)
            entry["name"] = raw.decode("ascii")
            entry["record_offset"] = p
            records.append(entry)
            p += RECORD_SIZE
        if ok:
            tables.append({"offset": off, "count": count, "end": p, "records": records})
    # drop tables that are entirely inside a previously found (outer) table
    kept = []
    for t in tables:
        if any(k["offset"] <= t["offset"] and t["end"] <= k["end"] for k in kept):
            continue
        kept.append(t)
    return kept


def table_prefix(table: dict) -> str:
    names = [r["name"] for r in table["records"]]
    if not names:
        return "?"
    prefix = os.path.commonprefix(names).rstrip("_")
    return prefix or names[0]


def resolve(table, key: str):
    return table.name(key) if table is not None else None


# ------------------------------------------------------------------ commands

def cmd_info(data: bytes, label: str, table, args) -> int:
    print(f"source : {label}")
    print(f"size   : {len(data)} (0x{len(data):x})")
    ok = data[:8] == b"COM_CONT"
    print(f"magic  : {data[:8]!r}{'' if ok else '  (not a COM_CONT container)'}")
    if ok:
        print("words  : " + " ".join(str(u32(data, 8 + 4 * i)) for i in range(5)))
    for marker in (b"COM_CONT", b"LOADCONT", b"SCRIPT  ", b"SEQ_CHK_", b"SCPTCOND",
                   b"MOV_MISC", b"MOVIEABC", b"MOV_ELEM", b"SC_FRM_W"):
        hits = []
        i = data.find(marker)
        while i != -1 and len(hits) < 8:
            hits.append(hex(i))
            i = data.find(marker, i + 1)
        if hits:
            print(f"  {marker.decode('latin-1'):10s} {len(hits)}"
                  f"{'+' if len(hits) == 8 else ''}  {', '.join(hits)}")
    tables = find_choice_tables(data)
    print(f"choice tables: {len(tables)}")
    for t in tables:
        print(f"  @0x{t['offset']:x} count={t['count']} "
              f"[{table_prefix(t)}]  records 0x{t['offset']+4:x}..0x{t['end']:x}")
    return 0


def cmd_choices(data: bytes, label: str, table, args) -> int:
    tables = find_choice_tables(data)
    if args.table is not None:
        if not 0 <= args.table < len(tables):
            raise SystemExit(f"table index {args.table} out of range")
        tables = [tables[args.table]]
    out = []
    for t in tables:
        prefix = table_prefix(t)
        if args.name and args.name.upper() not in " ".join(
                r["name"] for r in t["records"]).upper():
            continue
        if not args.json:
            print(f"@0x{t['offset']:x} count={t['count']} [{prefix}]")
        for r in t["records"]:
            if args.name:
                stripped = r["name"]
                if prefix and stripped.startswith(prefix):
                    stripped = stripped[len(prefix):].lstrip("_")
                if args.name.upper() not in stripped.upper():
                    continue
            if not args.json:
                print(f"  {r['index']:3d} {r['name']}  @0x{r['record_offset']:x}")
            row = {"index": r["index"], "name": r["name"],
                   "record_offset": hex(r["record_offset"]), "slots": []}
            for s in r["slots"]:
                if not s["flag"] and s["payload"] == "00" * 16:
                    continue
                names = [resolve(table, i) for i in s["ids"]]
                if not args.json:
                    pretty = "  ".join(
                        f"{i}" + (f"  <{nm}>" if nm else "")
                        for i, nm in zip(s["ids"], names))
                    print(f"        {s['slot']}: flag={s['flag']}  {pretty}")
                row["slots"].append({**s, "names": names})
            out.append(row)
    if args.json:
        print(json.dumps(out, indent=2))
    return 0


def cmd_strings(data: bytes, label: str, table, args) -> int:
    run = []
    start = 0
    for i, c in enumerate(data):
        if 32 <= c < 127:
            if not run:
                start = i
            run.append(c)
        else:
            if len(run) >= args.min:
                print(f"0x{start:06x}  {bytes(run).decode('ascii')}")
            run = []
    if len(run) >= args.min:
        print(f"0x{start:06x}  {bytes(run).decode('ascii')}")
    return 0


def cmd_find(data: bytes, label: str, table, args) -> int:
    raw = bytes.fromhex(args.hex)
    if len(raw) != 8:
        raise SystemExit("expected an 8-byte id (16 hex digits)")
    needles = (("file order", raw), ("reversed", raw[::-1]))
    found = False
    for name, needle in needles:
        hits = []
        i = data.find(needle)
        while i != -1:
            hits.append(i)
            i = data.find(needle, i + 1)
        if hits:
            found = True
            print(f"{name}: " + ", ".join(hex(h) for h in hits))
    if not found:
        print("not found")
        return 1
    return 0


def cmd_hex(data: bytes, label: str, table, args) -> int:
    off = args.offset
    end = min(len(data), off + args.length)
    while off < end:
        chunk = data[off:min(end, off + 16)]
        hexs = " ".join(f"{c:02x}" for c in chunk)
        text = "".join(chr(c) if 32 <= c < 127 else "." for c in chunk)
        print(f"{off:08x}  {hexs:<47}  {text}")
        off += 16
    return 0


COMMANDS = {
    "info": cmd_info,
    "choices": cmd_choices,
    "strings": cmd_strings,
    "find": cmd_find,
    "hex": cmd_hex,
}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    parsers = {}
    for name, help_text in (
        ("info", "container markers and choice tables"),
        ("choices", "dump choice records (names, payloads, symbol names)"),
        ("strings", "print printable string runs"),
        ("find", "locate an 8-byte id in either byte order"),
        ("hex", "hex dump a byte range"),
    ):
        p = sub.add_parser(name, help=help_text)
        p.add_argument("source", help="path or BigFile SEQUENCE fileID")
        p.add_argument("--idx", default=DEFAULT_IDX)
        p.add_argument("--cache", default=os.path.join(_REPO, "out", "symbols", "symbols.json"))
        p.add_argument("--no-symbols", action="store_true")
        p.set_defaults(func=COMMANDS[name])
        parsers[name] = p

    parsers["choices"].add_argument("--name", default=None, help="filter by choice name")
    parsers["choices"].add_argument("--table", type=int, default=None,
                                    help="table index (default: all)")
    parsers["choices"].add_argument("--json", action="store_true", help="emit JSON only")
    parsers["strings"].add_argument("--min", type=int, default=8, help="minimum run length")
    parsers["find"].add_argument("hex", help="16 hex digits, file byte order")
    parsers["hex"].add_argument("offset", type=lambda s: int(s, 0))
    parsers["hex"].add_argument("length", type=lambda s: int(s, 0))

    args = ap.parse_args(argv)
    data, label = load(args.source, args.idx)
    table = None
    if not args.no_symbols:
        from symbols import SymbolTable
        table = SymbolTable.load(args.cache)
    return args.func(data, label, table, args)


if __name__ == "__main__":
    raise SystemExit(main())
