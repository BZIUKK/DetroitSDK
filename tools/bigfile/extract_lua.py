#!/usr/bin/env python3
"""Extract the shipped Luna scripts (compiled Lua 5.1) from BigFile.

Walks the game's index, pulls the script container resources, finds every
embedded Lua 5.1 chunk (`\\x1bLua\\x51`), parses each with `lua51_lundump.py`, and
reports or writes them. Read-only.

    py -3 tools/bigfile/extract_lua.py list  [--type SCRIPT_COLLECTION] [--filter CppCall] [--limit N]
    py -3 tools/bigfile/extract_lua.py dump  --entry N [--chunk K]
    py -3 tools/bigfile/extract_lua.py write --out DIR [--filter S] [--max-entries N]

`list` prints one line per chunk: entry index, file id, source name (the chunk
name, usually `{uuid}Human Name`), and string-constant count. `--filter` keeps
only chunks whose string constants contain the substring (case-sensitive).
"""
from __future__ import annotations

import argparse
import os
import re
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, _HERE)
sys.path.insert(0, os.path.dirname(_HERE))

from bigfile import BigFile, LUA_SIG, resolve_type  # noqa: E402
from lua51_lundump import Lundump  # noqa: E402

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass


def iter_chunks(data: bytes):
    """Yield (offset, end, Proto) for each parseable Lua chunk in `data`."""
    pos = 0
    while True:
        i = data.find(LUA_SIG, pos)
        if i < 0:
            return
        try:
            lu = Lundump(data, i)
            proto = lu.parse()
            end = lu.r.p
        except Exception:
            pos = i + 1
            continue
        yield i, end, proto
        pos = end if end > i else i + 1


def safe_name(source: str | None, entry_index: int, chunk_no: int) -> str:
    if not source:
        return f"entry{entry_index}_chunk{chunk_no}"
    name = re.sub(r"[^A-Za-z0-9._-]+", "_", source).strip("_")
    return name or f"entry{entry_index}_chunk{chunk_no}"


def iter_scripts(bf: BigFile, type_id: int, max_entries: int, chunk_filter: str | None):
    seen = 0
    for e in bf.entries:
        if e.type_id != type_id or max(e.size, e.padded_size) == 0:
            continue
        seen += 1
        if max_entries and seen > max_entries:
            return
        try:
            data = bf.read(e)
        except OSError:
            continue
        for chunk_no, (off, end, proto) in enumerate(iter_chunks(data)):
            if chunk_filter is not None:
                hay = "\n".join(proto.strings())
                if chunk_filter not in hay:
                    continue
            yield e, chunk_no, off, end, proto, data


def cmd_list(bf: BigFile, args):
    type_id = resolve_type(args.type)
    n = 0
    for e, chunk_no, off, end, proto, _data in iter_scripts(bf, type_id, args.max_entries, args.filter):
        n += 1
        strs = sum(1 for _ in proto.strings())
        name = proto.source or "<unnamed>"
        print(f"#{e.index:7d} fileID={e.file_id:<7d} chunk={chunk_no:<3d} off=0x{off:06x} "
              f"size={end - off:<7d} strs={strs:<4d} {name}")
        if args.limit and n >= args.limit:
            break
    print(f"-- {n} chunk(s)")


def cmd_dump(bf: BigFile, args):
    entries = [e for e in bf.entries if e.index == args.entry]
    if not entries:
        raise SystemExit(f"no entry with index {args.entry}")
    data = bf.read(entries[0])
    chunks = list(iter_chunks(data))
    if not chunks:
        raise SystemExit(f"entry {args.entry} holds no parseable Lua chunk")
    if args.chunk >= len(chunks):
        raise SystemExit(f"entry {args.entry} holds {len(chunks)} chunk(s); --chunk {args.chunk} out of range")
    off, end, proto = chunks[args.chunk]
    from lua51_lundump import render
    print(f"entry #{entries[0].index} {entries[0].type_name} fileID={entries[0].file_id} "
          f"chunk {args.chunk}/{len(chunks)} at 0x{off:x} ({end - off} bytes)")
    print("-" * 60)
    print("\n".join(render(proto)))
    print("-" * 60)
    print(f"source: {proto.source!r}")


def cmd_write(bf: BigFile, args):
    type_id = resolve_type(args.type)
    os.makedirs(args.out, exist_ok=True)
    written = 0
    used = {}
    for e, chunk_no, off, end, proto, data in iter_scripts(bf, type_id, args.max_entries, args.filter):
        base = safe_name(proto.source, e.index, chunk_no)
        key = used.get(base, 0)
        used[base] = key + 1
        fn = base if key == 0 else f"{base}__{key}"
        path = os.path.join(args.out, fn + ".luac")
        with open(path, "wb") as f:
            f.write(data[off:end])
        written += 1
        print(f"wrote {end - off:>8d} bytes -> {fn}.luac   ({proto.source!r})")
    print(f"-- wrote {written} chunk(s) to {args.out}")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--idx", default=os.path.join(os.path.dirname(_HERE), "..", "game", "BigFile_PC.idx"))
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("list")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--filter", default=None)
    p.add_argument("--limit", type=int, default=0)
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_list)

    p = sub.add_parser("dump")
    p.add_argument("--entry", type=int, required=True)
    p.add_argument("--chunk", type=int, default=0)
    p.set_defaults(func=cmd_dump)

    p = sub.add_parser("write")
    p.add_argument("--type", default="SCRIPT_COLLECTION")
    p.add_argument("--out", required=True)
    p.add_argument("--filter", default=None)
    p.add_argument("--max-entries", type=int, default=0)
    p.set_defaults(func=cmd_write)

    args = ap.parse_args(argv)
    bf = BigFile(args.idx)
    args.func(bf, args)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
