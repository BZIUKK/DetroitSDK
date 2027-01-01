#!/usr/bin/env python3
"""refs - broad, fast reference scanner over BigFile resources.

Given a literal ASCII string, a GUID (text and/or raw 16-byte UUID), a
16-hex record/flag id, a symbol/flag name, or a numeric resource id, this
command iterates the BigFile entry table and uses memory-mapped archive
views (`mmap.find`) to locate references without reading the ~60 GB payload
into memory.

Default scope is the text/resource-bearing types where references actually
live (scripts, sequences, flow dialogs, game-object groups, localization,
plus small metadata banks).  Use `--type all` to scan every indexed entry,
or a comma-separated list of type names / hex ids.

Every hit records resource type, package, fileID, entry ordinal, entry-relative
byte offset, archive offset, and - for SCRIPT_COLLECTION - the chunk ordinal
and script name from `out/index.tsv` when available.  Results are deduplicated
by (entry, offset), capped per entry and globally (`--limit 0` disables the
global cap), and accompanied by scan statistics.

Usage:
    py -3 tools/qdlua/qdlua.py refs bHankHelpedInterrogation
    py -3 tools/qdlua/qdlua.py refs 5585cafa-d839-433c-b476-decbae0b0b6f
    py -3 tools/qdlua/qdlua.py refs a5b49b6ccb325e4a --type SCRIPT_COLLECTION
    py -3 tools/qdlua/qdlua.py refs 11223 --package 15 --json
    py -3 tools/qdlua/qdlua.py refs "GetVariableBool" --type all --limit 50
"""
from __future__ import annotations

import argparse
import csv
import json
import os
import re
import sys
import time
import uuid as uuidlib

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from bigfile import BigFile, TYPE_NAMES, type_name, resolve_type  # noqa: E402
from symbols import GUID_RE, HEX16_RE, SymbolTable  # noqa: E402

DEFAULT_IDX = os.path.join(_REPO, "game", "BigFile_PC.idx")
DEFAULT_INDEX = os.path.join(_REPO, "out", "index.tsv")
DEFAULT_CACHE = os.path.join(_REPO, "out", "symbols", "symbols.json")

# Types with resource/script/text payloads.  Other indexed types remain
# reachable through --type.
DEFAULT_REF_TYPES = {
    0x003F,  # SCRIPT_COLLECTION
    0x10C0,  # SEQUENCE
    0x0FFB,  # FLOW_DIALOG
    0x4A38,  # GAME_OBJECT_GROUP
    0x03F8,  # LOCALIZATION_CONTAINER
    0x002A,  # VARIABLE_CONNECTOR
    0x10ED,  # SCRIPT_BANK
    0x0003,  # GMK
    0x4A39,  # GAME_OBJECT_GROUP_COLLECTION
    0x0041,  # RAW_FILE
}

ASCII_RE = re.compile(r"^[\x20-\x7e]+$")
NUMERIC_RE = re.compile(r"^(?:0[xX][0-9a-fA-F]+|[0-9]+)$")


# ------------------------------------------------------------------ query needles

def parse_type_list(value: str | None):
    """Return a set of type ids, or None for all types."""
    if not value or value.strip().lower() in ("default", "core"):
        return set(DEFAULT_REF_TYPES)
    low = value.strip().lower()
    if low == "all":
        return None
    ids = set()
    for part in value.split(","):
        part = part.strip()
        if part:
            ids.add(resolve_type(part))
    return ids


def parse_package_list(value: str | None):
    if not value:
        return None
    out = set()
    for part in str(value).split(","):
        part = part.strip()
        if not part:
            continue
        try:
            out.add(int(part, 0))
        except ValueError:
            raise SystemExit(f"bad --package value: {part!r}")
    return out or None


def build_needles(query: str, table=None):
    """Expand a query into deduplicated byte needles and metadata.

    Returns `(kind, symbol_info, needles)` where needles is a list of
    `(bytes, label)`.
    """
    q = query.strip()
    low = q.lower()
    symbol_info = table.describe(q) if table is not None else None
    raw_needles: list[tuple[bytes, str]] = []

    if GUID_RE.match(low):
        kind = "guid"
        raw_needles.append((low.encode("utf-8"), "guid_text"))
        try:
            u = uuidlib.UUID(low)
            raw_needles.append((u.bytes, "guid_bytes_be"))
            raw_needles.append((u.bytes_le, "guid_bytes_le"))
        except ValueError:
            pass
    elif HEX16_RE.match(low):
        kind = "id"
        raw = bytes.fromhex(low)
        raw_needles.append((raw, "id_bytes_file_order"))
        raw_needles.append((raw[::-1], "id_bytes_reversed"))
        raw_needles.append((low.encode("ascii"), "id_ascii"))
    elif NUMERIC_RE.match(q):
        kind = "numeric"
        n = int(q, 0)
        raw_needles.append((q.encode("ascii"), "numeric_ascii"))
        try:
            if n <= 0xFFFFFFFF:
                raw_needles.append((n.to_bytes(4, "little"), "u32_le"))
                raw_needles.append((n.to_bytes(4, "big"), "u32_be"))
            if n <= 0xFFFFFFFFFFFFFFFF:
                raw_needles.append((n.to_bytes(8, "little"), "u64_le"))
        except OverflowError:
            pass
    else:
        kind = "literal"
        raw_needles.append((q.encode("utf-8"), "literal_utf8"))
        if symbol_info is not None:
            # A symbol/flag name expands to the name plus the numeric id and
            # GUID the symbol bank associates with it.
            if symbol_info.get("id"):
                raw = bytes.fromhex(symbol_info["id"])
                raw_needles.append((raw, "symbol_id_file_order"))
                raw_needles.append((raw[::-1], "symbol_id_reversed"))
            if symbol_info.get("guid"):
                g = symbol_info["guid"].lower()
                raw_needles.append((g.encode("utf-8"), "symbol_guid_text"))
                try:
                    u = uuidlib.UUID(g)
                    raw_needles.append((u.bytes, "symbol_guid_bytes_be"))
                except ValueError:
                    pass

    # Deduplicate identical byte sequences, combining labels.
    merged: dict[bytes, list[str]] = {}
    order = []
    for data, label in raw_needles:
        if not data:
            continue
        if data not in merged:
            merged[data] = []
            order.append(data)
        if label not in merged[data]:
            merged[data].append(label)
    needles = []
    for data in order:
        labels = merged[data]
        needles.append((data, "+".join(labels)))
    return kind, symbol_info, needles


# ------------------------------------------------------------------ chunk map

def load_chunk_map(index_path: str):
    """Load out/index.tsv (read-only) into entry -> sorted chunk intervals."""
    if not index_path or not os.path.exists(index_path):
        return {}, 0
    by_entry: dict[int, list[dict]] = {}
    rows = 0
    try:
        with open(index_path, "r", encoding="utf-8", newline="") as f:
            reader = csv.DictReader(f, delimiter="\t")
            for row in reader:
                if not row or not row.get("entry"):
                    continue
                try:
                    entry = int(row["entry"])
                    off = int(row["offset"])
                    size = int(row["size"])
                    chunk = int(row["chunk"]) if row.get("chunk", "") != "" else -1
                except (TypeError, ValueError):
                    continue
                rec = {
                    "entry": entry,
                    "file_id": int(row["fileid"]) if row.get("fileid") else None,
                    "chunk": chunk,
                    "offset": off,
                    "size": size,
                    "end": off + size,
                    "name": row.get("name") or "",
                    "tag": row.get("tag") or "",
                    "uuid": row.get("uuid") or "",
                    "type": row.get("type") or "",
                }
                by_entry.setdefault(entry, []).append(rec)
                rows += 1
    except OSError:
        return {}, 0
    for recs in by_entry.values():
        recs.sort(key=lambda r: r["offset"])
    return by_entry, rows


def find_chunk(by_entry, entry_index: int, rel_offset: int):
    recs = by_entry.get(entry_index)
    if not recs:
        return None
    # Chunks are ordered and non-overlapping in the shipped index; a small
    # linear scan near the hit is enough (most entries have few chunks).
    for rec in recs:
        if rec["offset"] <= rel_offset < rec["end"]:
            return rec
        if rec["offset"] > rel_offset:
            break
    return None


# ------------------------------------------------------------------ scanning

def _snippet(data, start: int, end: int, pos: int, context: int) -> str:
    if context <= 0:
        return ""
    a = max(start, pos - context)
    b = min(end, pos + context)
    chunk = bytes(data[a:b])
    return "".join(chr(c) if 32 <= c < 127 else "." for c in chunk)


def scan_refs(bf: BigFile, query: str, *, type_ids=None, packages=None,
              file_id=None, limit: int = 200, per_entry: int = 20,
              max_size: int = 0, context: int = 24,
              index_path: str = DEFAULT_INDEX, cache: str = DEFAULT_CACHE,
              no_symbols: bool = False):
    """Scan `bf` for references to `query`; returns a JSON-ready result dict."""
    t0 = time.time()
    table = None if no_symbols else SymbolTable.load(cache)
    symbols_loaded = table is not None
    kind, symbol_info, needles = build_needles(query, table)
    by_entry, index_rows = load_chunk_map(index_path)

    unlimited = limit <= 0
    max_results = 10 ** 9 if unlimited else limit
    per_entry = per_entry if per_entry > 0 else max_results
    matches = []
    entries_scanned = 0
    bytes_scanned = 0
    entries_with_hits = 0
    stopped_early = False
    per_entry_truncated_entries = 0

    for e in bf.entries:
        if type_ids is not None and e.type_id not in type_ids:
            continue
        if packages is not None and e.package_id not in packages:
            continue
        if file_id is not None and e.file_id != file_id:
            continue
        if max_size and e.size > max_size:
            continue
        if e.size <= 0:
            continue
        try:
            mm, start, size = bf.entry_view(e)
        except OSError:
            continue
        end = start + size
        entries_scanned += 1
        bytes_scanned += size

        # Gather unique offsets in this entry, merging labels from all
        # representations of the query.
        hits: dict[int, set] = {}
        for needle, label in needles:
            p = start
            while True:
                j = mm.find(needle, p, end)
                if j < 0:
                    break
                rel = j - start
                hits.setdefault(rel, set()).add(label)
                p = j + 1
                if len(hits) > per_entry * 4 and per_entry > 0:
                    break
            if len(hits) > per_entry * 4 and per_entry > 0:
                break
        if not hits:
            continue
        entries_with_hits += 1
        ordered = sorted(hits)
        if len(ordered) > per_entry:
            per_entry_truncated_entries += 1
            ordered = ordered[:per_entry]
        for rel in ordered:
            if len(matches) >= max_results:
                stopped_early = True
                break
            labels = sorted(hits[rel])
            pos_abs = start + rel
            rec = {
                "resource_type": e.type_name,
                "type_id": f"0x{e.type_id:04X}",
                "package": e.package_id,
                "file_id": e.file_id,
                "entry": e.index,
                "offset": rel,
                "offset_hex": f"0x{rel:x}",
                "archive_offset": e.offset + rel,
                "needle": labels,
                "snippet": _snippet(mm, start, end, pos_abs, context),
            }
            chunk = find_chunk(by_entry, e.index, rel)
            if chunk is not None:
                rec["chunk"] = chunk["chunk"]
                rec["chunk_name"] = chunk["name"]
                rec["chunk_tag"] = chunk["tag"]
                rec["chunk_uuid"] = chunk["uuid"]
                rec["chunk_offset"] = chunk["offset"]
                rec["chunk_size"] = chunk["size"]
            else:
                rec["chunk"] = None
            matches.append(rec)
        if stopped_early:
            break

    elapsed = time.time() - t0
    return {
        "query": query,
        "kind": kind,
        "symbol": symbol_info,
        "needles": [label for _, label in needles],
        "scope": {
            "types": ("all" if type_ids is None else
                      sorted(type_name(t) for t in type_ids)),
            "packages": sorted(packages) if packages is not None else None,
            "file_id": file_id,
            "max_size": max_size,
        },
        "matches": matches,
        "count": len(matches),
        "entries_scanned": entries_scanned,
        "bytes_scanned": bytes_scanned,
        "entries_with_hits": entries_with_hits,
        "elapsed_seconds": round(elapsed, 3),
        "truncated": stopped_early,
        "per_entry_truncated_entries": per_entry_truncated_entries,
        "limit": limit,
        "per_entry_limit": per_entry,
        "symbols_loaded": symbols_loaded,
        "chunk_index": {
            "path": index_path,
            "rows": index_rows,
            "available": index_rows > 0,
        },
    }


# ------------------------------------------------------------------ CLI

def print_human(result):
    print(f"query : {result['query']}  ({result['kind']})")
    if result.get("symbol"):
        s = result["symbol"]
        print(f"symbol: name={s.get('name')} id={s.get('id')} guid={s.get('guid')}")
    print(f"needles: {', '.join(result['needles'])}")
    scope = result["scope"]
    print(f"scope : types={scope['types'] if len(scope['types']) < 8 else str(len(scope['types'])) + ' types'}"
          + (f" packages={scope['packages']}" if scope["packages"] else ""))
    matches = result["matches"]
    if not matches:
        print("no references found.")
    for m in matches:
        chunk = ""
        if m.get("chunk") is not None:
            chunk = f" chunk={m['chunk']} {m.get('chunk_name') or ''}".rstrip()
        print(f"  {m['resource_type']:24s} pkg={m['package']:<2d} "
              f"fileID={m['file_id']:<8d} entry=#{m['entry']:<7d} "
              f"off=0x{m['offset']:<8x} archive=0x{m['archive_offset']:<10x}"
              f"{chunk}")
        if m.get("snippet"):
            print(f"      [{m['snippet']}]  need={','.join(m['needle'])}")
    print(f"-- scanned {result['entries_scanned']} entries / "
          f"{result['bytes_scanned']} bytes "
          f"({result['bytes_scanned'] / 1e6:.1f} MB) in "
          f"{result['elapsed_seconds']:.2f}s; {result['count']} hit(s)"
          + (" [truncated at --limit]" if result.get("truncated") else "")
          + (f" [{result['per_entry_truncated_entries']} entries had more than "
             f"{result['per_entry_limit']} hits]" if result.get("per_entry_truncated_entries") else ""))
    if not result["chunk_index"]["available"]:
        print("note: out/index.tsv unavailable; chunk name mapping omitted")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("query", help="ASCII literal, GUID, 16-hex id, symbol/flag name, or number")
    ap.add_argument("--idx", default=DEFAULT_IDX, help="path to BigFile_PC.idx")
    ap.add_argument("--index", default=DEFAULT_INDEX,
                    help="chunk index TSV for SCRIPT_COLLECTION names (default out/index.tsv)")
    ap.add_argument("--cache", default=DEFAULT_CACHE,
                    help="symbol cache JSON (default out/symbols/symbols.json)")
    ap.add_argument("--no-symbols", action="store_true",
                    help="do not resolve symbol names / cache")
    ap.add_argument("--type", default="default",
                    help="'default', 'all', or comma-separated type names/hex ids")
    ap.add_argument("--package", default=None,
                    help="package id(s), comma-separated")
    ap.add_argument("--file-id", type=int, default=None,
                    help="restrict to one BigFile fileID")
    ap.add_argument("--limit", type=int, default=200,
                    help="global hit cap (default 200; 0 = unlimited)")
    ap.add_argument("--per-entry", type=int, default=20,
                    help="hit cap per entry (default 20; 0 = use global cap)")
    ap.add_argument("--max-size", type=int, default=0,
                    help="skip entries larger than this many bytes")
    ap.add_argument("--context", type=int, default=24,
                    help="printable context characters around each hit (default 24)")
    ap.add_argument("--json", action="store_true", help="emit JSON only")
    args = ap.parse_args(argv)

    if not os.path.exists(args.idx):
        print(f"refs: index not found: {args.idx}", file=sys.stderr)
        return 1
    type_ids = parse_type_list(args.type)
    packages = parse_package_list(args.package)
    bf = BigFile(args.idx)
    try:
        result = scan_refs(
            bf, args.query, type_ids=type_ids, packages=packages,
            file_id=args.file_id, limit=args.limit, per_entry=args.per_entry,
            max_size=args.max_size, context=args.context,
            index_path=args.index, cache=args.cache,
            no_symbols=args.no_symbols)
    finally:
        bf.close_archives()

    if args.json:
        print(json.dumps(result, indent=2))
    else:
        print_human(result)
    return 0 if result["count"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
