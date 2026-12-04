#!/usr/bin/env python3
"""Extract the shipped Luna scripts (compiled Lua 5.1) from BigFile.

Walks the game's index, pulls the script container resources, finds every
embedded Lua 5.1 chunk (`\\x1bLua\\x51`), parses each with `lua51_lundump.py`, and
reports or writes them. Read-only.

    py -3 tools/qdlua/extract_lua.py list  [--type SCRIPT_COLLECTION] [--filter CppCall] [--limit N]
    py -3 tools/qdlua/extract_lua.py dump  --entry N [--chunk K]
    py -3 tools/qdlua/extract_lua.py write --out DIR [--filter S] [--max-entries N]
    py -3 tools/qdlua/extract_lua.py sweep [--types SEQUENCE,DATA_CONTAINER] [--out sweep.tsv]
                                              [--stage sig|parse] [--max-size N]

`list` prints one line per chunk: entry index, file id, source name (the chunk
name, usually `{uuid}Human Name`), and string-constant count. `--filter` keeps
only chunks whose string constants contain the substring (case-sensitive).

`sweep` streams every selected entry's stored bytes straight out of a read-only
mmap (nothing is materialised on the heap) and reports per-type totals plus a
false-positive rate; `--stage parse` (default) emits one TSV row per chunk,
`--stage sig` only counts the signatures found. It scans exactly `entry.size`
bytes, so multi-GB `DATA_CONTAINER` payloads are swept without loading into RAM.
"""
from __future__ import annotations

import argparse
import collections
import os
import re
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_PARENT = os.path.dirname(_HERE)
_REPO = os.path.dirname(_PARENT)
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
if _PARENT not in sys.path:
    sys.path.insert(0, _PARENT)

from bigfile import BigFile, LUA_SIG, resolve_type, type_name  # noqa: E402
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


def iter_chunks_view(mm, start: int, end: int, stats: dict | None = None):
    """Stream `(offset, end, Proto)` for each parseable Lua chunk in `mm[start:end]`.

    Unlike `iter_chunks`, this never copies the container into a `bytes` object:
    it searches the read-only mmap directly and parses straight out of it, so a
    multi-GB entry is paged in on demand and the heap only ever holds one parsed
    prototype. Offsets are absolute archive offsets. A signature hit that fails
    to parse (or that would run past `end`) is treated as a false positive and
    the scan resumes one byte later. If `stats` is given it accumulates
    `hits`, `parsed` and `fail` counts for the attempted hits.
    """
    pos = start
    while True:
        i = mm.find(LUA_SIG, pos, end)
        if i < 0:
            return
        if stats is not None:
            stats["hits"] = stats.get("hits", 0) + 1
        try:
            lu = Lundump(mm, i)
            proto = lu.parse()
            chunk_end = lu.r.p
        except Exception:
            if stats is not None:
                stats["fail"] = stats.get("fail", 0) + 1
            pos = i + 1
            continue
        if chunk_end > end or chunk_end <= i:
            if stats is not None:
                stats["fail"] = stats.get("fail", 0) + 1
            pos = i + 1
            continue
        if stats is not None:
            stats["parsed"] = stats.get("parsed", 0) + 1
        yield i, chunk_end, proto
        pos = chunk_end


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


def _string_const_count(proto) -> int:
    n = sum(1 for kind, _val in proto.consts if kind == "str")
    for child in proto.protos:
        n += _string_const_count(child)
    return n


def cmd_list(bf: BigFile, args):
    type_id = resolve_type(args.type)
    n = 0
    for e, chunk_no, off, end, proto, _data in iter_scripts(bf, type_id, args.max_entries, args.filter):
        n += 1
        strs = _string_const_count(proto)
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


def _pkg_dist(counter) -> str:
    return " ".join(f"pkg{k}={v}" for k, v in sorted(counter.items())) if counter else "-"


def cmd_sweep(bf: BigFile, args):
    """Exhaustively stream every selected entry's stored bytes for Lua 5.1 chunks.

    Unlike `list`/`write`, this never reads a container into memory: it mmaps the
    archive and searches/parses in place, so the 26 GB `DATA_CONTAINER` set is
    I/O-bound rather than RAM-bound. Scans exactly `entry.size` bytes (not
    `padded_size` — the two differ on large containers).
    """
    type_ids = list(dict.fromkeys(resolve_type(t) for t in args.types.split(",")))
    type_set = set(type_ids)
    parse = args.stage == "parse"
    if parse:
        # Lazy import: script_api imports this module, so a top-level import would cycle.
        from script_api import split_source, first_uuid

    stats = {}
    for tid in type_ids:
        stats[tid] = {
            "entries": 0, "bytes": 0, "with_hits": 0, "hits": 0,
            "parsed": 0, "fail": 0, "chunks": 0,
            "pkg_entries": collections.Counter(), "pkg_bytes": collections.Counter(),
            "names": collections.Counter(),
        }

    out = None
    if args.out:
        parent = os.path.dirname(os.path.abspath(args.out))
        os.makedirs(parent, exist_ok=True)
        out = open(args.out, "w", encoding="utf-8", newline="\n")
    try:
        if out:
            if parse:
                out.write("type\tentry\tfileid\tpkg\tentry_size\tchunk\trel_offset\t"
                          "size\tsource\ttag\tname\tuuid\n")
            else:
                out.write("type\tentry\tfileid\tpkg\tentry_size\thits\toffsets\n")

        for e in bf.entries:
            if e.type_id not in type_set or e.size == 0:
                continue
            if args.max_size and e.size > args.max_size:
                continue
            s = stats[e.type_id]
            s["entries"] += 1
            s["bytes"] += e.size
            s["pkg_entries"][e.package_id] += 1
            s["pkg_bytes"][e.package_id] += e.size

            mm, start, size = bf.entry_view(e)
            end = start + size
            entry_hits = 0
            if parse:
                view_stats: dict = {}
                for chunk_no, (off, cend, proto) in enumerate(iter_chunks_view(mm, start, end, view_stats)):
                    entry_hits += 1
                    tag, name = split_source(proto.source)
                    uuid = first_uuid(proto)
                    s["names"][name] += 1
                    if out:
                        out.write("\t".join(str(x) for x in (
                            e.type_name, e.index, e.file_id, e.package_id, size,
                            chunk_no, off - start, cend - off, proto.source or "",
                            tag or "", name, uuid)) + "\n")
                s["hits"] += view_stats.get("hits", 0)
                s["parsed"] += view_stats.get("parsed", 0)
                s["fail"] += view_stats.get("fail", 0)
                s["chunks"] += entry_hits
            else:
                offsets = []
                pos = start
                while True:
                    i = mm.find(LUA_SIG, pos, end)
                    if i < 0:
                        break
                    offsets.append(i)
                    pos = i + 1
                entry_hits = len(offsets)
                s["hits"] += entry_hits
                if out and entry_hits:
                    out.write("\t".join(str(x) for x in (
                        e.type_name, e.index, e.file_id, e.package_id, size,
                        entry_hits, ",".join(hex(o) for o in offsets))) + "\n")
            if entry_hits:
                s["with_hits"] += 1
    finally:
        if out:
            out.close()

    for tid in type_ids:
        s = stats[tid]
        print(f"== {type_name(tid)} (0x{tid:04X}) ==")
        print(f"  entries scanned : {s['entries']}")
        print(f"  bytes scanned   : {s['bytes']}")
        print(f"  entries w/ hits : {s['with_hits']}")
        print(f"  signature hits  : {s['hits']}")
        if parse:
            rate = (s["fail"] / s["hits"] * 100) if s["hits"] else 0.0
            print(f"  chunks parsed   : {s['chunks']}")
            print(f"  parse failures  : {s['fail']}  (false-positive rate {rate:.4f}%)")
            print(f"  distinct names  : {len(s['names'])}")
        print(f"  entries by pkg  : {_pkg_dist(s['pkg_entries'])}")
        print(f"  bytes by pkg    : {_pkg_dist(s['pkg_bytes'])}")
    tot_entries = sum(stats[t]["entries"] for t in type_ids)
    tot_bytes = sum(stats[t]["bytes"] for t in type_ids)
    tot_chunks = sum(stats[t]["chunks"] for t in type_ids)
    tot_fail = sum(stats[t]["fail"] for t in type_ids)
    print(f"-- swept {tot_entries} entries / {tot_bytes} bytes; {tot_chunks} chunk(s) parsed; "
          f"{tot_fail} parse failure(s)")


def cmd_write(bf: BigFile, args):
    type_id = resolve_type(args.type)
    os.makedirs(args.out, exist_ok=True)
    # script_api imports this module, so import its parsers lazily.
    from script_api import split_source, first_uuid
    written = 0
    used = {}
    manifest_path = os.path.join(args.out, "manifest.tsv")
    with open(manifest_path, "w", encoding="utf-8", newline="\n") as manifest:
        manifest.write("file\tentry\tfileid\tchunk\toffset\tsize\tsource\ttag\tname\tuuid\n")
        for e, chunk_no, off, end, proto, data in iter_scripts(bf, type_id, args.max_entries, args.filter):
            base = safe_name(proto.source, e.index, chunk_no)
            key = used.get(base, 0)
            used[base] = key + 1
            fn = base if key == 0 else f"{base}__{key}"
            path = os.path.join(args.out, fn + ".luac")
            with open(path, "wb") as f:
                f.write(data[off:end])
            tag, name = split_source(proto.source or "")
            uuid = first_uuid(proto)
            manifest.write("\t".join(str(x) for x in (
                fn + ".luac", e.index, e.file_id, chunk_no, off, end - off,
                proto.source or "", tag or "", name, uuid)) + "\n")
            written += 1
            print(f"wrote {end - off:>8d} bytes -> {fn}.luac   ({proto.source!r})")
    print(f"-- wrote {written} chunk(s) to {args.out}  (manifest: {manifest_path})")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--idx", default=os.path.join(_REPO, "game", "BigFile_PC.idx"))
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

    p = sub.add_parser("sweep")
    p.add_argument("--types", default="SEQUENCE,DATA_CONTAINER",
                   help="comma-separated type ids/names to sweep (default: %(default)s)")
    p.add_argument("--out", default=None,
                   help="write a TSV (one row per chunk in parse mode, per hit entry in sig mode)")
    p.add_argument("--stage", choices=("sig", "parse"), default="parse",
                   help="sig = signature offsets/hit counts only; parse = full parse")
    p.add_argument("--max-size", type=int, default=0,
                   help="skip entries larger than this many bytes")
    p.set_defaults(func=cmd_sweep)

    args = ap.parse_args(argv)
    bf = BigFile(args.idx)
    try:
        args.func(bf, args)
    finally:
        bf.close_archives()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
