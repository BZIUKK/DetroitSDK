#!/usr/bin/env python3
"""lookup - search `out/index.tsv` chunks plus the symbol cache.

The existing `symbols lookup` command answers "what is this game ID / GUID /
name?" from `out/symbols/symbols.json`; `index` writes the script-chunk TSV
from the archives.  This command joins both with the BigFile entry table so
one query can filter by package, fileID, chunk ordinal, name/substring, UUID,
tag, or entry ordinal and show every field needed to extract a chunk:

    package, fileID, chunk, name, UUID, tag, entry ordinal, offset, size, type

When the index has no matching row, the symbol cache is still searched (and
vice versa): exact symbol matches and up to 20 substring matches are reported,
followed by filter-drop counts and close-name suggestions.  Multiple matches
are reported as ambiguous with narrowing hints.

Usage:
    py -3 tools/qdlua/qdlua.py lookup --name Amanda --package 15
    py -3 tools/qdlua/qdlua.py lookup --fileid 11223
    py -3 tools/qdlua/qdlua.py lookup --uuid 0f20ebf7-1be2-4aaa-bbd4-375e91806955
    py -3 tools/qdlua/qdlua.py lookup --tag b31ecf7d661f93b0 --json
    py -3 tools/qdlua/qdlua.py lookup --entry 1307 --chunk 0
    py -3 tools/qdlua/qdlua.py lookup bHankHelpedInterrogation
"""
from __future__ import annotations

import argparse
import csv
import difflib
import json
import os
import re
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from symbols import GUID_RE, HEX16_RE, SymbolTable  # noqa: E402

DEFAULT_INDEX = os.path.join(_REPO, "out", "index.tsv")
DEFAULT_CACHE = os.path.join(_REPO, "out", "symbols", "symbols.json")
DEFAULT_IDX = os.path.join(_REPO, "game", "BigFile_PC.idx")


# ------------------------------------------------------------------ loading

def load_index(path: str):
    """Load index.tsv rows (read-only). Returns `(rows, skipped)`."""
    rows = []
    skipped = 0
    if not path or not os.path.exists(path):
        return rows, skipped
    with open(path, "r", encoding="utf-8", newline="") as f:
        reader = csv.DictReader(f, delimiter="\t")
        for row in reader:
            if not row or not (row.get("name") or "").strip() and not row.get("entry"):
                continue
            try:
                rows.append({
                    "name": row.get("name") or "",
                    "tag": row.get("tag") or "",
                    "uuid": (row.get("uuid") or "").lower(),
                    "type": row.get("type") or "",
                    "entry": int(row["entry"]),
                    "file_id": int(row["fileid"]) if row.get("fileid") not in (None, "") else None,
                    "chunk": int(row["chunk"]) if row.get("chunk") not in (None, "") else None,
                    "offset": int(row["offset"]) if row.get("offset") not in (None, "") else 0,
                    "size": int(row["size"]) if row.get("size") not in (None, "") else 0,
                })
            except (TypeError, ValueError, KeyError):
                skipped += 1
    return rows, skipped


def load_entry_map(idx_path: str):
    """Return (by_index, error) from the BigFile index; optional metadata."""
    if not idx_path or not os.path.exists(idx_path):
        return None, f"index archive not found: {idx_path}"
    try:
        from bigfile import BigFile
        bf = BigFile(idx_path)
    except (OSError, SystemExit) as exc:
        return None, str(exc)
    entries = {e.index: e for e in bf.entries}
    bf.close_archives()
    return entries, None


# ------------------------------------------------------------------ matching

def _parse_int(value):
    try:
        return int(value, 0)
    except (TypeError, ValueError):
        return None


def _parse_int_set(value):
    if value is None:
        return None
    out = set()
    for part in str(value).split(","):
        part = part.strip()
        if not part:
            continue
        n = _parse_int(part)
        if n is None:
            raise SystemExit(f"lookup: expected integer, got {part!r}")
        out.add(n)
    return out or None


def _norm_uuid(value: str) -> str:
    v = (value or "").strip().lower()
    if v.startswith("{") and v.endswith("}"):
        v = v[1:-1]
    return v


def search_symbols(table, query: str | None, limit: int = 20):
    """Exact + substring symbol search. Returns `(matches, exact)`."""
    if table is None or not query:
        return [], None
    q = query.strip()
    exact = table.describe(q)
    matches = []
    seen = set()
    if exact is not None:
        rec = {
            "match": "exact",
            "name": exact.get("name"),
            "id": exact.get("id"),
            "guid": exact.get("guid"),
            "kind": exact.get("kind"),
        }
        matches.append(rec)
        for key in (rec.get("name"), rec.get("guid"), rec.get("id")):
            if key:
                seen.add(str(key).lower())
    ql = q.lower()
    if len(ql) >= 2:
        for name, rec in table.by_name.items():
            if ql in name.lower() and name.lower() not in seen:
                seen.add(name.lower())
                matches.append({"match": "name_substring", "name": name,
                                "id": rec.get("id"), "guid": rec.get("guid")})
                if len(matches) >= limit:
                    break
        if len(matches) < limit:
            for guid, name in table.by_guid.items():
                if ql in guid.lower() and guid.lower() not in seen:
                    seen.add(guid.lower())
                    matches.append({"match": "guid_substring", "name": name,
                                    "guid": guid})
                    if len(matches) >= limit:
                        break
        if len(matches) < limit:
            for rid, name in table.by_id.items():
                if ql in rid.lower() and rid.lower() not in seen:
                    seen.add(rid.lower())
                    matches.append({"match": "id_substring", "name": name,
                                    "id": rid})
                    if len(matches) >= limit:
                        break
    return matches, exact


def _query_matches(row, q_low: str):
    if q_low.isdigit():
        n = int(q_low)
        if row["file_id"] == n or row["entry"] == n or row["chunk"] == n:
            return True
    if q_low in row["name"].lower():
        return True
    if row["tag"] and q_low in row["tag"].lower():
        return True
    if row["uuid"] and q_low in row["uuid"]:
        return True
    return False


def lookup(rows, entries, *, query=None, package=None, file_id=None, chunk=None,
           name=None, uuid=None, tag=None, entry=None, rtype=None, limit=50,
           symbols=None, symbol_limit=20):
    """Filter index rows and collect diagnostics. Returns JSON-ready dict."""
    filters = {
        "query": query,
        "package": package,
        "file_id": file_id,
        "chunk": chunk,
        "name": name,
        "uuid": uuid,
        "tag": tag,
        "entry": entry,
        "type": rtype,
        "limit": limit,
    }
    trace = [{"step": "index rows", "remaining": len(rows)}]
    current = list(rows)

    def apply(desc, predicate):
        nonlocal current
        current = [r for r in current if predicate(r)]
        trace.append({"step": desc, "remaining": len(current)})

    if query:
        ql = query.strip().lower()
        apply(f"query={query!r}", lambda r: _query_matches(r, ql))
    if package is not None:
        if entries is None:
            raise SystemExit("lookup: --package requires the BigFile index "
                             "(--idx game/BigFile_PC.idx) to map entries to packages")
        apply(f"package={sorted(package)}",
              lambda r: r["entry"] in entries
              and entries[r["entry"]].package_id in package)
    if file_id is not None:
        apply(f"fileID={file_id}", lambda r: r["file_id"] == file_id)
    if chunk is not None:
        apply(f"chunk={sorted(chunk)}", lambda r: r["chunk"] in chunk)
    if entry is not None:
        apply(f"entry=#{entry}", lambda r: r["entry"] == entry)
    if name:
        nl = name.lower()
        apply(f"name~{name!r}", lambda r: nl in r["name"].lower())
    if uuid:
        ul = _norm_uuid(uuid)
        apply(f"uuid={uuid!r}", lambda r: r["uuid"] == ul or ul in r["uuid"])
    if tag:
        tl = tag.lower()
        apply(f"tag~{tag!r}", lambda r: tl in r["tag"].lower())
    if rtype:
        rl = rtype.lower()
        apply(f"type={rtype!r}", lambda r: rl in r["type"].lower())

    total = len(current)
    limited = current[:limit] if limit and limit > 0 else current
    matches = []
    for r in limited:
        row = dict(r)
        if entries is not None and r["entry"] in entries:
            e = entries[r["entry"]]
            row["package"] = e.package_id
            row["package_known"] = True
            row["archive_type"] = e.type_name
        else:
            row["package"] = None
            row["package_known"] = False
        matches.append(row)

    symbol_matches, exact_symbol = search_symbols(symbols, query, symbol_limit)
    suggestions = []
    if not current:
        candidates = []
        if query:
            candidates += [r["name"] for r in rows if r["name"]]
            candidates += [r["tag"] for r in rows if r["tag"]]
            candidates += [r["uuid"] for r in rows if r["uuid"]]
        if name:
            candidates += [r["name"] for r in rows if r["name"]]
        if tag:
            candidates += [r["tag"] for r in rows if r["tag"]]
        if uuid:
            candidates += [r["uuid"] for r in rows if r["uuid"]]
        if suggestions is not None and candidates:
            needle = (query or name or tag or uuid or "").strip().lower()
            pool = list(dict.fromkeys(c for c in candidates if c))
            suggestions = difflib.get_close_matches(needle, pool, n=5, cutoff=0.4)
            if not suggestions and needle:
                # Fall back to prefix/substring suggestions.
                suggestions = [c for c in pool if needle[:3] in c.lower()][:5]

    # Fallback for resources not represented in out/index.tsv (for example a
    # SEQUENCE fileID or a GAME_OBJECT_GROUP entry): look in the BigFile entry
    # table itself and report package/type/entry/offset/size.
    archive_total = 0
    archive_matches = []
    if not current and entries is not None and any(
            v is not None for v in (query, package, file_id, entry, rtype)):
        found = []
        for e in entries.values():
            if package is not None and e.package_id not in package:
                continue
            if file_id is not None and e.file_id != file_id:
                continue
            if entry is not None and e.index != entry:
                continue
            if query:
                ql = query.strip().lower()
                if ql.isdigit():
                    n = int(ql)
                    if e.file_id != n and e.index != n and e.package_id != n:
                        continue
                elif ql not in e.type_name.lower():
                    continue
            if rtype and rtype.lower() not in e.type_name.lower():
                continue
            found.append(e)
        archive_total = len(found)
        for e in found[:limit] if limit and limit > 0 else found:
            archive_matches.append({
                "package": e.package_id,
                "file_id": e.file_id,
                "entry": e.index,
                "type": e.type_name,
                "type_id": f"0x{e.type_id:04X}",
                "offset": e.offset,
                "offset_hex": f"0x{e.offset:x}",
                "size": e.size,
                "chunk": None,
                "name": "",
                "uuid": "",
                "tag": "",
                "archive_only": True,
            })

    ambiguous = total > 1
    not_found = total == 0 and archive_total == 0
    return {
        "query": query,
        "filters": filters,
        "matches": matches,
        "total_matches": total,
        "returned": len(matches),
        "truncated": total > len(matches),
        "archive_matches": archive_matches,
        "archive_total_matches": archive_total,
        "archive_truncated": archive_total > len(archive_matches),
        "not_found": not_found,
        "ambiguous": ambiguous,
        "ambiguity_note": (
            f"{total} rows match; narrow with --package/--fileid/--chunk/"
            f"--entry or use --json" if ambiguous else None),
        "filter_trace": trace,
        "suggestions": suggestions,
        "symbol_matches": symbol_matches,
        "symbol_exact": exact_symbol,
        "index_row_count": len(rows),
    }


# ------------------------------------------------------------------ CLI

def _print_symbol_matches(matches, exact):
    if not matches:
        return
    print("symbol matches:")
    for m in matches:
        nm = m.get("name")
        bits = [f"match={m.get('match')}"]
        if m.get("id"):
            bits.append(f"id={m['id']}")
        if m.get("guid"):
            bits.append(f"guid={m['guid']}")
        if m.get("kind"):
            bits.append(f"kind={m['kind']}")
        print(f"  {nm}  ({'  '.join(bits)})")


def print_human(result):
    filters = result["filters"]
    active = []
    for k, v in filters.items():
        if k == "limit":
            continue
        if v is not None:
            active.append(f"{k}={v!r}")
    if active:
        print("filters: " + "  ".join(active))
    print(f"index rows: {result['index_row_count']}"
          f"  matches: {result['total_matches']}"
          + (f" (showing {result['returned']})" if result["truncated"] else ""))

    if result["matches"]:
        for m in result["matches"]:
            pkg = m.get("package")
            pkg_txt = str(pkg) if pkg is not None else "?"
            chunk = m.get("chunk")
            chunk_txt = str(chunk) if chunk is not None else "-"
            print(f"pkg={pkg_txt}  fileID={m.get('file_id')}  chunk={chunk_txt}  "
                  f"entry=#{m['entry']}  offset=0x{m.get('offset', 0):x} "
                  f"({m.get('offset', 0)})  size={m.get('size')}  type={m.get('type')}")
            print(f"    name: {m['name']}")
            print(f"    uuid: {m.get('uuid') or '-'}")
            print(f"    tag : {m.get('tag') or '-'}")
        if result["truncated"]:
            print(f"... {result['total_matches'] - result['returned']} more "
                  f"match(es); raise --limit or use --json")
    else:
        print("not found: no index.tsv chunk row matches these filters.")
        if result["filter_trace"]:
            print("filter trace:")
            for step in result["filter_trace"]:
                print(f"  {step['step']:30s} -> {step['remaining']}")
        if result["suggestions"]:
            print("close names/tags/uuids:")
            for s in result["suggestions"]:
                print(f"  {s}")
        print("hints: omit --package/--chunk to widen; check `out/index.tsv` was "
              "generated for this game version; `lookup <name>` also searches "
              "the symbol cache.")
    if result.get("archive_matches"):
        print("archive entry matches (not in out/index.tsv; chunk metadata "
              "unavailable):")
        for m in result["archive_matches"]:
            print(f"pkg={m['package']}  fileID={m['file_id']}  entry=#{m['entry']}  "
                  f"offset=0x{m['offset']:x} ({m['offset']})  size={m['size']}  "
                  f"type={m['type']}")
        if result.get("archive_truncated"):
            print(f"... {result['archive_total_matches'] - len(result['archive_matches'])} "
                  f"more archive entry match(es)")

    _print_symbol_matches(result["symbol_matches"], result["symbol_exact"])
    if result["symbol_exact"] and not result["matches"]:
        s = result["symbol_exact"]
        print("  (symbol exists but no script-chunk row matched; try "
              f"`refs {s.get('name') or s.get('guid') or s.get('id')}`)")

    if result["ambiguous"] and result["matches"]:
        print("ambiguous: " + result["ambiguity_note"])


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("query", nargs="?", default=None,
                    help="free-form term: name/tag/uuid substring or numeric fileID/entry/chunk")
    ap.add_argument("--package", default=None,
                    help="package id or comma-separated package ids (needs --idx)")
    ap.add_argument("--fileid", "--file-id", dest="fileid", type=int, default=None,
                    help="BigFile fileID")
    ap.add_argument("--chunk", default=None,
                    help="chunk ordinal or comma-separated ordinals")
    ap.add_argument("--name", default=None, help="name substring (case-insensitive)")
    ap.add_argument("--uuid", default=None, help="UUID text (exact or substring)")
    ap.add_argument("--tag", default=None, help="tag substring (case-insensitive)")
    ap.add_argument("--entry", type=int, default=None, help="BigFile entry ordinal")
    ap.add_argument("--type", default=None, help="resource type substring (e.g. SCRIPT_COLLECTION)")
    ap.add_argument("--limit", type=int, default=50,
                    help="maximum rows to emit (default 50; 0 = unlimited)")
    ap.add_argument("--index", default=DEFAULT_INDEX,
                    help="chunk index TSV (default out/index.tsv)")
    ap.add_argument("--cache", default=DEFAULT_CACHE,
                    help="symbol cache JSON (default out/symbols/symbols.json)")
    ap.add_argument("--idx", default=DEFAULT_IDX,
                    help="BigFile index for package/type metadata")
    ap.add_argument("--no-symbols", action="store_true",
                    help="skip the symbol cache search")
    ap.add_argument("--symbol-limit", type=int, default=20,
                    help="maximum substring symbol matches (default 20)")
    ap.add_argument("--json", action="store_true", help="emit JSON only")
    args = ap.parse_args(argv)

    rows, skipped = load_index(args.index)
    if not rows and not os.path.exists(args.index):
        print(f"lookup: index TSV not found: {args.index}", file=sys.stderr)
        if not args.json:
            # Still allow symbol-only lookups.
            pass
    entries, entry_err = load_entry_map(args.idx)
    table = None
    if not args.no_symbols:
        table = SymbolTable.load(args.cache)

    package = _parse_int_set(args.package)
    chunk = _parse_int_set(args.chunk)
    try:
        result = lookup(
            rows, entries, query=args.query, package=package,
            file_id=args.fileid, chunk=chunk, name=args.name, uuid=args.uuid,
            tag=args.tag, entry=args.entry, rtype=args.type, limit=args.limit,
            symbols=table, symbol_limit=args.symbol_limit)
    except SystemExit as exc:
        print(str(exc), file=sys.stderr)
        return 2
    result["index"] = {"path": args.index, "rows": len(rows),
                       "skipped_rows": skipped,
                       "available": os.path.exists(args.index)}
    result["entry_map"] = {"path": args.idx, "available": entries is not None,
                           "error": entry_err}
    result["symbols_loaded"] = table is not None

    if args.json:
        print(json.dumps(result, indent=2))
    else:
        print_human(result)
    if result["matches"] or result.get("archive_matches"):
        return 0
    return 0 if result["symbol_exact"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
