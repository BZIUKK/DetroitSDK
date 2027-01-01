#!/usr/bin/env python3
"""exprbank - resolve QDScript expression nodes and variable GUIDs.

Expression records live in two places:

* sequence-local records inside a `SEQUENCE` resource (for example fileID
  11223), embedded just before the sequence's command blocks; and
* global records inside `GAME_OBJECT_GROUP` symbol banks (`BigFile_PC.dat` /
  `.dNN`).

The on-disk record grammar observed in both places is:

    b1 f4 eb 04 00 <8-byte record id> 89 73 41 fd 08 <node body>
    b1 f4 eb 04 00 <8-byte record id> 83 b5 83 5c 00 <u32 LE length> <UTF-8 text>

The five-byte tag `b1 f4 eb 04 00` is an object/record prefix that introduces
every node and text record in these streams (including the first record and
each flat sibling in an expression bank).  A record's body ends where the next
record's prefix begins; the following record's id/prefix must not be attributed
to the previous record as a child reference.  Inside a node body, embedded
text records carry a label (short human name or shorthand expression) and the
full expanded expression text.  A `b1 f4 eb 04 00` reference actually inside a
node body that points at another node record is reported as a child and can be
followed recursively.

Only the record framing, the prefix tag, and the observed markers are treated
as proven.  The label/expression distinction is a convention (first text =
label, last text = full expression); it is reported explicitly as inferred so
consumers can see the raw `texts` list.

Usage:
    py -3 tools/qdlua/qdlua.py expr f317e1d6f8d45d9d
    py -3 tools/qdlua/qdlua.py expr 87af02bc-5bf1-4c61-9786-54d5cf2337c1
    py -3 tools/qdlua/qdlua.py expr 9b02d3a93db84d84 --json
    py -3 tools/qdlua/qdlua.py expr f317e1d6f8d45d9d --sequence 11223
    py -3 tools/qdlua/qdlua.py expr 9b02d3a93db84d84 --global --depth 2
"""
from __future__ import annotations

import argparse
import json
import os
import re
import struct
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from symbols import MARK as TEXT_MARK, GUID_RE, HEX16_RE, SymbolTable  # noqa: E402

DEFAULT_IDX = os.path.join(_REPO, "game", "BigFile_PC.idx")
DEFAULT_CACHE = os.path.join(_REPO, "out", "symbols", "symbols.json")

NODE_MARK = b"\x89\x73\x41\xfd\x08"
REF_MARK = b"\xb1\xf4\xeb\x04\x00"
GAME_OBJECT_GROUP = 0x4A38
SEQUENCE_TYPE = 0x10C0

# Expression texts can be longer than symbol names (symbols.py caps at 1024).
MAX_TEXT = 16384
GUID_IN_TEXT = re.compile(
    r"[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-"
    r"[0-9a-fA-F]{4}-[0-9a-fA-F]{12}")
HEX16_IN_TEXT = re.compile(r"(?<![0-9a-fA-F])[0-9a-fA-F]{16}(?![0-9a-fA-F])")
PRINTABLE_EXTRA = {"\t", "\n", "\r"}


# ------------------------------------------------------------------ basics

def _bounded(data, start, end):
    if end is None:
        end = len(data)
    start = max(0, start)
    end = min(len(data), end)
    return start, end


def normalize_id(value: str) -> str:
    """Return lower-case 16-hex id text, or raise ValueError."""
    if isinstance(value, bytes):
        value = value.hex()
    v = value.strip().lower()
    if v.startswith("0x"):
        v = v[2:]
    if len(v) != 16 or any(c not in "0123456789abcdef" for c in v):
        raise ValueError(f"not a 16-hex record id: {value!r}")
    return v


def _text_ok(text: str) -> bool:
    if not text:
        return False
    for ch in text:
        if ch in PRINTABLE_EXTRA or ch.isprintable():
            continue
        return False
    return True


def parse_text_at(data, marker_pos: int, start: int, end: int, base: int = 0):
    """Parse a text record whose marker starts at `marker_pos`.

    Returns a dict with `id`, `text`, and `offset` (id offset relative to
    `base`), or None when the bytes at that position are not a valid record.
    """
    start, end = _bounded(data, start, end)
    id_pos = marker_pos - 8
    if id_pos < start or marker_pos + 9 > end:
        return None
    (n,) = struct.unpack_from("<I", data, marker_pos + 5)
    if n <= 0 or n > MAX_TEXT or marker_pos + 9 + n > end:
        return None
    raw = data[marker_pos + 9:marker_pos + 9 + n]
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        return None
    if not _text_ok(text):
        return None
    return {
        "id": bytes(data[id_pos:marker_pos]).hex(),
        "text": text,
        "offset": id_pos - base,
        "marker_offset": marker_pos - base,
        "length": n,
    }


def iter_text_records(data, start: int = 0, end: int | None = None,
                      base: int = 0):
    start, end = _bounded(data, start, end)
    p = start
    while True:
        j = data.find(TEXT_MARK, p, end)
        if j < 0:
            break
        rec = parse_text_at(data, j, start, end, base)
        if rec is not None:
            yield rec
        p = j + 1


def iter_node_positions(data, start: int = 0, end: int | None = None):
    """Yield `(id_offset_absolute, id_hex, marker_offset_absolute)`."""
    start, end = _bounded(data, start, end)
    p = start
    while True:
        j = data.find(NODE_MARK, p, end)
        if j < 0:
            break
        if j - 8 >= start:
            yield j - 8, bytes(data[j - 8:j]).hex(), j
        p = j + 1


# ------------------------------------------------------------------ node parsing

def _collect_refs(data, start_abs: int, end_abs: int, base: int,
                  text_ids: set[str], defs, scan_start: int, scan_end: int):
    refs = []
    seen = set()
    p = start_abs
    while True:
        j = data.find(REF_MARK, p, end_abs)
        if j < 0:
            break
        if j + len(REF_MARK) + 8 <= end_abs:
            rid = bytes(data[j + len(REF_MARK):j + len(REF_MARK) + 8]).hex()
            if rid not in seen:
                seen.add(rid)
                if rid in text_ids:
                    kind = "text"
                    defined = True
                elif _node_defined(data, rid, defs, scan_start, scan_end):
                    kind = "node"
                    defined = True
                else:
                    kind = "unknown"
                    defined = False
                refs.append({
                    "id": rid,
                    "kind": kind,
                    "defined_here": defined,
                    "offset": j - base,
                })
        p = j + 1
    return refs


def _node_defined(data, rid: str, defs, start: int, end: int) -> bool:
    if isinstance(defs, set):
        return rid in defs
    raw = bytes.fromhex(rid)
    return data.find(raw + NODE_MARK, start, end) >= 0


def node_info(data, id_value, start: int = 0, end: int | None = None,
              base: int = 0, id_pos: int | None = None, defs=None,
              follow_depth: int = 0, _seen: set | None = None):
    """Decode one expression node definition from `data`.

    `id_pos` may point at an already located id occurrence; otherwise the
    first definition (`id + NODE_MARK`) inside `[start, end)` is used.
    """
    start, end = _bounded(data, start, end)
    rid = normalize_id(id_value)
    raw = bytes.fromhex(rid)
    if id_pos is None:
        id_pos = data.find(raw + NODE_MARK, start, end)
        if id_pos < 0:
            return None
    else:
        if id_pos < start or id_pos + 8 + len(NODE_MARK) > end:
            return None
        if bytes(data[id_pos + 8:id_pos + 8 + len(NODE_MARK)]) != NODE_MARK:
            return None
    marker = id_pos + 8
    body_start = marker + len(NODE_MARK)

    next_marker = data.find(NODE_MARK, body_start, end)
    region_end = end
    if next_marker >= 0:
        cand = next_marker - 8
        # `b1 f4 eb 04 00` prefixes every node/text record.  When it sits just
        # before the next node id it belongs to the next record's header, not
        # to this node's body; excluding it prevents the next sibling from
        # being misreported as a child of this node.
        if (cand - len(REF_MARK) >= body_start
                and bytes(data[cand - len(REF_MARK):cand]) == REF_MARK):
            cand -= len(REF_MARK)
        if cand > body_start:
            region_end = cand

    texts = []
    p = body_start
    while True:
        j = data.find(TEXT_MARK, p, region_end)
        if j < 0:
            break
        if j - 8 >= body_start:
            rec = parse_text_at(data, j, start, end, base)
            if rec is not None and rec["offset"] + base == j - 8:
                texts.append(rec)
        p = j + 1

    text_ids = {t["id"] for t in texts}
    refs = _collect_refs(data, body_start, region_end, base, text_ids, defs,
                         start, end)

    label = None
    expression = None
    if len(texts) == 1:
        expression = texts[0]["text"]
    elif len(texts) >= 2:
        label = texts[0]["text"]
        expression = texts[-1]["text"]

    children = [r["id"] for r in refs if r["kind"] == "node"]

    info = {
        "id": rid,
        "offset": id_pos - base,
        "marker_offset": marker - base,
        "body_end": region_end - base,
        "texts": texts,
        "label": label,
        "expression": expression,
        "references": refs,
        "children": children,
        "semantics": {
            "record_framing": "proven",
            "ref_tag_b1f4eb0400": "proven",
            "label_is_first_text": "inferred" if len(texts) >= 2 else "not_applicable",
            "expression_is_last_text": "inferred" if len(texts) >= 2 else "single_text",
        },
    }

    if follow_depth > 0 and children:
        if _seen is None:
            _seen = {rid}
        resolved_children = []
        for child in children:
            if child in _seen:
                resolved_children.append({"id": child, "cycle": True})
                continue
            child_info = find_node(data, child, start, end, base,
                                   follow_depth=follow_depth - 1,
                                   _seen=_seen | {child})
            if child_info is None:
                resolved_children.append({"id": child, "resolved": False})
            else:
                resolved_children.append(child_info)
        info["children_resolved"] = resolved_children
    return info


def find_node(data, id_value, start: int = 0, end: int | None = None,
              base: int = 0, follow_depth: int = 0, _seen: set | None = None):
    """Locate and decode a node definition anywhere in `data`."""
    start, end = _bounded(data, start, end)
    rid = normalize_id(id_value)
    raw = bytes.fromhex(rid)
    pos = data.find(raw + NODE_MARK, start, end)
    if pos < 0:
        return None
    # Build a quick set of node ids only when checking references; this is
    # bounded by the scanned entry and avoids repeated find() calls.
    return node_info(data, rid, start, end, base, id_pos=pos,
                     follow_depth=follow_depth, _seen=_seen)


# ------------------------------------------------------------------ text lookup

def find_text(data, id_value, start: int = 0, end: int | None = None,
              base: int = 0):
    start, end = _bounded(data, start, end)
    rid = normalize_id(id_value)
    raw = bytes.fromhex(rid)
    pos = data.find(raw + TEXT_MARK, start, end)
    if pos < 0:
        return None
    rec = parse_text_at(data, pos + 8, start, end, base)
    if rec is None:
        return None
    rec["references"] = find_text_ref_nodes(data, raw, start, end, base)
    return rec


def find_text_ref_nodes(data, id_raw: bytes, start: int, end: int,
                        base: int = 0):
    """Find node definitions whose region references the given record id."""
    needle = REF_MARK + id_raw
    nodes = []
    seen = set()
    p = start
    while True:
        j = data.find(needle, p, end)
        if j < 0:
            break
        m = data.rfind(NODE_MARK, start, j)
        if m >= start + 8:
            nid = bytes(data[m - 8:m]).hex()
            if nid not in seen:
                seen.add(nid)
                nodes.append({"id": nid, "marker_offset": m - base})
        p = j + 1
    return nodes


def find_enclosing_text(data, pos: int, start: int, end: int, base: int = 0):
    """Find the text record whose payload contains absolute byte `pos`."""
    j = pos
    while True:
        j = data.rfind(TEXT_MARK, start, j)
        if j < 0:
            return None
        if j - 8 >= start:
            rec = parse_text_at(data, j, start, end, base)
            if rec is not None:
                payload_start = j + 9
                payload_end = payload_start + rec["length"]
                if payload_start <= pos < payload_end:
                    return rec
        if j == 0:
            return None


# ------------------------------------------------------------------ annotation

def annotate_expression(text: str, table):
    """Return `(annotated_text, variables)` for a QDScript expression string."""
    variables = []
    seen = set()

    def repl(match):
        orig = match.group(0)
        low = orig.lower()
        info = {"guid": low, "name": None}
        if table is not None:
            info["name"] = table.name(low)
        if low not in seen:
            seen.add(low)
            variables.append(info)
        if info["name"]:
            safe = " ".join(str(info["name"]).split()).replace("]]", "] ]")
            return f"{orig} --[[{safe}]]"
        return orig

    annotated = GUID_IN_TEXT.sub(repl, text)
    return annotated, variables


def resolve_symbols(text: str, table):
    if table is None:
        return []
    out = []
    seen = set()
    for m in GUID_IN_TEXT.finditer(text):
        low = m.group(0).lower()
        if low in seen:
            continue
        seen.add(low)
        out.append({"guid": low, "name": table.name(low)})
    return out


# ------------------------------------------------------------------ entry sweep

def _entry_meta(entry):
    return {
        "type": entry.type_name,
        "type_id": f"0x{entry.type_id:04X}",
        "package": entry.package_id,
        "file_id": entry.file_id,
        "entry": entry.index,
    }


def _finish_result(info, entry, base):
    res = dict(info)
    res.update(_entry_meta(entry))
    res["entry_offset"] = info.get("offset", 0)
    return res


def scan_entries_for_nodes(bf, ids, types=(GAME_OBJECT_GROUP, SEQUENCE_TYPE),
                           sequence_id=None, depth=0, max_entries=0):
    """Resolve many node ids with one marker sweep per entry.

    Scanning node markers once per entry is much cheaper than one full archive
    walk per id when `explain` resolves a table of conditions.
    """
    pending = {normalize_id(i) for i in ids}
    found = {}
    if not pending:
        return found
    count = 0
    for e in bf.entries:
        if types is not None and e.type_id not in types:
            continue
        if sequence_id is not None and e.type_id == SEQUENCE_TYPE and e.file_id != sequence_id:
            continue
        if max_entries and count >= max_entries:
            break
        try:
            mm, start, size = bf.entry_view(e)
        except OSError:
            continue
        end = start + size
        count += 1
        p = start
        while True:
            j = mm.find(NODE_MARK, p, end)
            if j < 0:
                break
            if j - 8 >= start and j + 8 <= end:
                rid = bytes(mm[j - 8:j]).hex()
                if rid in pending and rid not in found:
                    info = node_info(mm, rid, start, end, base=start,
                                     id_pos=j - 8, follow_depth=depth)
                    if info is not None:
                        found[rid] = _finish_result(info, e, start)
            p = j + 1
    return found


def _needle_scan_pass(bf, use_types, sequence_id, needles, kind, depth,
                      limit, results, seen_keys):
    """One archive pass over the given needles; returns scan stats."""
    scanned_entries = 0
    scanned_bytes = 0
    for e in bf.entries:
        if use_types is not None and e.type_id not in use_types:
            continue
        if sequence_id is not None and e.type_id == SEQUENCE_TYPE and e.file_id != sequence_id:
            continue
        if e.size <= 0:
            continue
        try:
            mm, start, size = bf.entry_view(e)
        except OSError:
            continue
        end = start + size
        scanned_entries += 1
        scanned_bytes += size
        entry_hits = []
        for needle, hkind, _label in needles:
            p = start
            while True:
                j = mm.find(needle, p, end)
                if j < 0:
                    break
                entry_hits.append((j, hkind))
                p = j + 1
                if len(entry_hits) > limit * 4:
                    break
        entry_hits.sort()
        for j, hkind in entry_hits:
            if len(results) >= limit:
                break
            if hkind == "node_def":
                rid = bytes(mm[j:j + 8]).hex()
                info = node_info(mm, rid, start, end, base=start,
                                 id_pos=j, follow_depth=depth)
                if info is None:
                    continue
                info.update(_entry_meta(e))
                info["match"] = hkind
                key = (e.index, info["offset"], rid)
                if key not in seen_keys:
                    seen_keys.add(key)
                    results.append(info)
            elif hkind == "text_def":
                rid = bytes(mm[j:j + 8]).hex()
                rec = parse_text_at(mm, j + 8, start, end, base=start)
                if rec is None:
                    continue
                rec["references"] = find_text_ref_nodes(
                    mm, bytes.fromhex(rid), start, end, start)
                rec.update(_entry_meta(e))
                rec["match"] = hkind
                key = (e.index, rec["offset"], rid)
                if key not in seen_keys:
                    seen_keys.add(key)
                    results.append(rec)
            elif hkind in ("guid_text", "literal"):
                rec = find_enclosing_text(mm, j, start, end, start)
                if rec is None:
                    continue
                key = (e.index, rec["offset"], rec["id"])
                if key in seen_keys:
                    continue
                seen_keys.add(key)
                rec["references"] = find_text_ref_nodes(
                    mm, bytes.fromhex(rec["id"]), start, end, start)
                rec.update(_entry_meta(e))
                rec["match"] = hkind
                results.append(rec)
            elif hkind in ("raw_id", "raw_id_rev"):
                key = (e.index, j - start, hkind)
                if key in seen_keys:
                    continue
                seen_keys.add(key)
                row = {
                    "kind": "raw_id_reversed" if hkind == "raw_id_rev" else "raw_id",
                    "match": hkind,
                    "offset": j - start,
                    "entry_offset": j - start,
                }
                row.update(_entry_meta(e))
                results.append(row)
        if len(results) >= limit:
            break
    return scanned_entries, scanned_bytes


def scan_entries_for_needle(bf, query, types=(GAME_OBJECT_GROUP, SEQUENCE_TYPE),
                            sequence_id=None, global_only=False,
                            depth=1, limit=50, include_sequences=True):
    """Search the symbol banks / sequences for a query.

    `query` is a node id, text record id, GUID string, or a literal string.
    Returns `(results, scan_meta)`.
    """
    low = str(query).strip().lower()

    kind = None
    needles = []       # list of (needle_bytes, hit_kind, needle_label)
    fallback_needles = []
    if GUID_RE.match(low):
        kind = "guid"
        needles.append((low.encode("utf-8"), "guid_text", "guid_text"))
    elif HEX16_RE.match(low):
        kind = "id"
        raw = bytes.fromhex(low)
        needles.append((raw + NODE_MARK, "node_def", "node_def"))
        needles.append((raw + TEXT_MARK, "text_def", "text_def"))
        fallback_needles = [(raw, "raw_id", "raw_id"),
                            (raw[::-1], "raw_id_rev", "raw_id_rev")]
    else:
        kind = "literal"
        needles.append((low.encode("utf-8"), "literal", "literal_utf8"))

    if types is None:
        use_types = None
    else:
        use_types = set(types)
        if not include_sequences:
            use_types.discard(SEQUENCE_TYPE)
        if global_only:
            use_types &= {GAME_OBJECT_GROUP}

    results = []
    seen_keys = set()
    scanned_entries = 0
    scanned_bytes = 0
    used_needles = needles
    if bf is not None:
        scanned_entries, scanned_bytes = _needle_scan_pass(
            bf, use_types, sequence_id, needles, kind, depth, limit,
            results, seen_keys)
        if not results and fallback_needles:
            scanned_entries, scanned_bytes = _needle_scan_pass(
                bf, use_types, sequence_id, fallback_needles, kind, depth,
                limit, results, seen_keys)
            used_needles = fallback_needles
    meta = {
        "kind": kind,
        "scanned_entries": scanned_entries,
        "scanned_bytes": scanned_bytes,
        "needles": [label for _, _, label in used_needles],
        "truncated": len(results) >= limit,
    }
    return results, meta


# ------------------------------------------------------------------ CLI

def _print_record_human(rec, indent="", table=None):
    pad = " " * len(indent)
    if "kind" in rec and "id" not in rec and "text" not in rec:
        print(f"{indent}raw occurrence @0x{rec.get('offset', 0):x} "
              f"{rec.get('type')} fileID={rec.get('file_id')} "
              f"entry #{rec.get('entry')} pkg={rec.get('package')}")
        return
    label = None
    if "label" in rec:
        label = rec.get("label")
        expr = rec.get("expression")
        if label is None and expr is None and rec.get("texts"):
            label = rec["texts"][0].get("text")
    else:
        expr = rec.get("text")
    if rec.get("type"):
        loc = (f"{rec.get('type')} fileID={rec.get('file_id')} "
               f"entry #{rec.get('entry')} pkg={rec.get('package')}")
    else:
        loc = "source"
    print(f"{indent}{loc} @0x{rec.get('offset', 0):x}"
          + (f"  node {rec.get('id')}" if "label" in rec else
             f"  record {rec.get('id')}" if rec.get("id") else ""))
    if label is not None:
        print(f"{indent}  label      : {label}")
    if expr is not None:
        annotated, variables = annotate_expression(expr, table)
        print(f"{indent}  expression : {annotated}")
        if variables:
            for v in variables:
                nm = f" -> {v['name']}" if v.get("name") else " (unresolved)"
                print(f"{indent}    guid {v['guid']}{nm}")
    elif rec.get("text") is not None:
        annotated, variables = annotate_expression(rec["text"], table)
        print(f"{indent}  text       : {annotated}")
        for v in variables:
            nm = f" -> {v['name']}" if v.get("name") else " (unresolved)"
            print(f"{indent}    guid {v['guid']}{nm}")
    if rec.get("references"):
        refs = rec["references"]
        if refs and isinstance(refs[0], dict):
            pretty = ", ".join(f"{r.get('id')}[{r.get('kind')}]" for r in refs)
            print(f"{indent}  references : {pretty}")
    if rec.get("children"):
        print(f"{indent}  children   : {', '.join(rec['children'])}")
    for child in rec.get("children_resolved") or []:
        if child.get("cycle"):
            print(f"{indent}  child {child['id']}: cycle")
        elif not child.get("resolved", True) and child.get("id"):
            print(f"{indent}  child {child['id']}: unresolved")
        elif child.get("id"):
            _print_record_human(child, indent + "    ", table)


def _query_symbol(query, cache):
    table = SymbolTable.load(cache)
    if table is None:
        return None, None
    return table, table.describe(query)


def cmd_expr(args) -> int:
    table = None if args.no_symbols else SymbolTable.load(args.cache)
    if table is None and not args.no_symbols:
        print(f"expr: no symbol cache at {args.cache}; continuing without "
              f"variable names", file=sys.stderr)

    query = args.query.strip()
    low = query.lower()
    symbol_info = table.describe(query) if table is not None else None

    # Resolve a symbol name to its GUID/id representation when possible.
    effective = query
    if symbol_info and not GUID_RE.match(low) and not HEX16_RE.match(low):
        if symbol_info.get("guid"):
            effective = symbol_info["guid"]
            low = effective.lower()
        elif symbol_info.get("id"):
            effective = symbol_info["id"]
            low = effective.lower()

    results = []
    scan_meta = {}
    if args.source:
        import sequence as seqmod
        data, label = seqmod.load(args.source, args.idx)
        if GUID_RE.match(low):
            results = _search_in_data_guid(data, low, table, label)
        elif HEX16_RE.match(low):
            results = _search_in_data_id(data, low, table, label, args.depth)
        else:
            results = _search_in_data_literal(data, low, table, label)
        scan_meta = {"kind": "guid" if GUID_RE.match(low) else
                     "id" if HEX16_RE.match(low) else "literal",
                     "source": label}
    else:
        from bigfile import BigFile
        if not os.path.exists(args.idx):
            print(f"expr: index not found: {args.idx}", file=sys.stderr)
            return 1
        bf = BigFile(args.idx)
        try:
            results, scan_meta = scan_entries_for_needle(
                bf, effective,
                types=None if args.types == "all" else
                [GAME_OBJECT_GROUP, SEQUENCE_TYPE],
                sequence_id=args.sequence,
                global_only=args.global_only,
                depth=args.depth,
                limit=args.limit,
                include_sequences=not args.no_sequences)
        finally:
            bf.close_archives()

    # Annotate result texts with variable names / variables list.
    for rec in results:
        text = rec.get("expression") or rec.get("text")
        if text:
            rec["annotated"], rec["variables"] = annotate_expression(text, table)
        elif rec.get("texts"):
            # label-only / multi-text: annotate last text if present
            for t in rec["texts"]:
                t["annotated"], t["variables"] = annotate_expression(t["text"], table)

    if args.json:
        payload = {
            "query": query,
            "effective_query": effective,
            "symbol": symbol_info,
            "results": results,
            "scan": scan_meta,
        }
        print(json.dumps(payload, indent=2))
        return 0 if results else 1

    print(f"query: {query}")
    if symbol_info:
        print(f"symbol: name={symbol_info.get('name')} "
              f"id={symbol_info.get('id')} guid={symbol_info.get('guid')}")
    if scan_meta:
        if "source" in scan_meta:
            print(f"source: {scan_meta['source']}")
        else:
            print(f"scanned: {scan_meta.get('scanned_entries', 0)} entries / "
                  f"{scan_meta.get('scanned_bytes', 0)} bytes "
                  f"(kind={scan_meta.get('kind')})")
    if not results:
        print("not found: no expression/node/text definition matched.")
        if table is not None and symbol_info is None:
            print("  (no symbol-table record for this query either)")
        print("  hint: use `qdlua refs <query>` to find raw references, or "
              "`--sequence <fileID>` to restrict the scan.")
        return 1
    print(f"matches: {len(results)}"
          + (" (truncated; raise --limit)" if scan_meta.get("truncated") else ""))
    for rec in results:
        # `_print_record_human` already renders `children_resolved`
        # recursively, so do not print them a second time here.
        _print_record_human(rec, "", table)
    return 0


def _search_in_data_id(data: bytes, low: str, table, label: str, depth: int):
    out = []
    raw = bytes.fromhex(low)
    # Check node definition first.
    info = find_node(data, low, follow_depth=depth)
    if info is not None:
        info["source"] = label
        out.append(info)
    # Check text definition as well (a node and its text have distinct ids).
    rec = find_text(data, low)
    if rec is not None:
        rec["source"] = label
        out.append(rec)
    if not out:
        # A queried 16-hex id may be a raw reference only; report occurrences.
        p = 0
        while len(out) < 20:
            j = data.find(raw, p)
            if j < 0:
                break
            out.append({"kind": "raw_id", "offset": j, "source": label,
                        "match": "raw_id"})
            p = j + 1
    return out


def _search_in_data_guid(data: bytes, low: str, table, label: str):
    out = []
    needle = low.encode("utf-8")
    p = 0
    seen = set()
    while len(out) < 50:
        j = data.find(needle, p)
        if j < 0:
            break
        rec = find_enclosing_text(data, j, 0, len(data), 0)
        if rec is not None:
            key = (rec["offset"], rec["id"])
            if key not in seen:
                seen.add(key)
                rec["references"] = find_text_ref_nodes(
                    data, bytes.fromhex(rec["id"]), 0, len(data), 0)
                rec["source"] = label
                out.append(rec)
        p = j + 1
    return out


def _search_in_data_literal(data: bytes, low: str, table, label: str):
    out = []
    needle = low.encode("utf-8")
    for rec in iter_text_records(data):
        if needle in rec["text"].lower().encode("utf-8"):
            rec["references"] = find_text_ref_nodes(
                data, bytes.fromhex(rec["id"]), 0, len(data), 0)
            rec["source"] = label
            out.append(rec)
            if len(out) >= 50:
                break
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("query", help="node id, text-record id, GUID, or symbol name")
    ap.add_argument("--idx", default=DEFAULT_IDX,
                    help="path to BigFile_PC.idx")
    ap.add_argument("--cache", default=DEFAULT_CACHE,
                    help="symbol cache JSON (default out/symbols/symbols.json)")
    ap.add_argument("--no-symbols", action="store_true",
                    help="do not resolve GUIDs/names through the symbol cache")
    ap.add_argument("--sequence", type=int, default=None,
                    help="restrict scanning to this SEQUENCE fileID")
    ap.add_argument("--source", default=None,
                    help="read a raw SEQUENCE file or fileID instead of archives")
    ap.add_argument("--global", dest="global_only", action="store_true",
                    help="scan only GAME_OBJECT_GROUP global expression banks")
    ap.add_argument("--no-sequences", action="store_true",
                    help="skip SEQUENCE resources when scanning archives")
    ap.add_argument("--types", default="expr",
                    help="'expr' (default: GAME_OBJECT_GROUP + SEQUENCE) or 'all'")
    ap.add_argument("--depth", type=int, default=1,
                    help="follow child node ids to this depth (default 1)")
    ap.add_argument("--limit", type=int, default=50,
                    help="maximum matches (default 50; 0 = unlimited)")
    ap.add_argument("--json", action="store_true", help="emit JSON only")
    args = ap.parse_args(argv)
    if args.limit <= 0:
        args.limit = 10 ** 9
    return cmd_expr(args)


if __name__ == "__main__":
    raise SystemExit(main())
