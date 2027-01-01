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
    py -3 tools/qdlua/sequence.py explain 11223 --json
    py -3 tools/qdlua/sequence.py explain out/police/seq_10168.bin --limit 40

`<source>` is either a path or a numeric BigFile fileID (SEQUENCE type), read
through `BigFile_PC.idx`.

`explain` decodes the ordered block stream (COM_CONT, LOADCONT, SCRIPT,
SC_FRM_W, SEQ_CHK_, SCPTCOND, MOV_MISC, MOV_ELEM, MOVIEABC, MPST_CHK,
MSA_CHK_), the choice tables, and resolves SCPTCOND / choice condition node
ids against sequence-local expression records first and global
`GAME_OBJECT_GROUP` banks second.  What is *proven* from the bytes (marker
framing, SCPTCOND count + ids, SCRIPT name, COM_CONT record chain) is kept
separate from what is *inferred* (which field is a namespace id, that a block
following a condition is gated by it, that a choice slot payload id is a
condition).  See `tools/qdlua/exprbank.py` for the expression record grammar.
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


# ------------------------------------------------------------------ explain

# Order matters only for scanning; all names are 8 bytes except SCRIPT/SC_FRM_W
# which include trailing spaces in the on-disk marker.
EXPLAIN_MARKERS = (
    "COM_CONT", "LOADCONT", "SCRIPT  ", "SC_FRM_W", "SEQ_CHK_", "SCPTCOND",
    "MOV_MISC", "MOV_ELEM", "MOVIEABC", "MPST_CHK", "MSA_CHK_",
)
EXPLAIN_FLAGS = {
    # property -> value that is proven from format vs inferred convention
    "markers": "proven (exact 8-byte markers found in payload)",
    "scptcond_count_ids": "proven (u32 count at marker+8, then count x 8-byte ids)",
    "scptcond_first_id_namespace": "inferred (first id repeats across records; may be a namespace/type id)",
    "script_name": "proven when printable and length-bounded; header layout variant (2 vs 3 u32) inferred",
    "com_cont_records": "inferred (9-byte {flag,u32 tag,u32 id} chain detected after header; header word count inferred)",
    "com_cont_header_semantics": "unknown/unproven (raw words preserved)",
    "ordering_gates_following_block": "inferred (offset adjacency only; SCPTCOND has no explicit branch target field)",
    "choice_slot_id_is_condition": "inferred (slot payload id resolves to a node / shares id with SCPTCOND)",
    "condition_text_is_expression": "inferred convention (first embedded text = label, last = full expression; raw texts kept)",
}


def _find_explain_markers(data: bytes):
    found = []
    for name in EXPLAIN_MARKERS:
        needle = name.encode("ascii")
        p = 0
        while True:
            j = data.find(needle, p)
            if j < 0:
                break
            found.append((j, name))
            p = j + 1
    found.sort()
    return found


def _parse_script_block(data: bytes, off: int):
    if off + 16 > len(data):
        return None
    version = u32(data, off + 8)
    w2 = u32(data, off + 12)
    w3 = u32(data, off + 16) if off + 20 <= len(data) else None
    # Candidate A: marker + version + extra + name_len + name (seen in 11223)
    # Candidate B: marker + version + name_len + name       (seen in 10168)
    for layout, name_len, name_off in (
            ("3-u32+name", w3, off + 20),
            ("2-u32+name", w2, off + 16)):
        if name_len is None or not 1 <= name_len <= 512:
            continue
        if name_off + name_len > len(data):
            continue
        raw = data[name_off:name_off + name_len]
        if not all(32 <= c < 127 for c in raw):
            continue
        return {
            "script_name": raw.decode("ascii"),
            "name_length": name_len,
            "script_version": version,
            "header_fields": ([w2, w3] if layout.startswith("3") else [w2]),
            "header_layout": layout,
            "header_layout_status": "inferred",
        }
    return None


def _parse_com_cont_block(data: bytes, off: int, limit: int):
    if off + 16 > len(data):
        return None
    # The first u32 after every observed COM_CONT marker is 6; use it as a
    # cheap marker-authenticity filter (semantics of the word itself unknown).
    w0 = u32(data, off + 8)
    if w0 != 6:
        return None
    limit = min(len(data), limit) if limit else len(data)
    best = None
    for hdr_bytes in (8, 12, 16, 20, 24):
        p = off + 8 + hdr_bytes
        recs = []
        q = p
        while q + 9 <= limit:
            flag = data[q]
            tag = u32(data, q + 1)
            rid = u32(data, q + 5)
            if flag in (0, 1) and 0 < tag < 0x10000 and 0 < rid < 0x100000:
                recs.append((q, flag, tag, rid))
                q += 9
            else:
                break
        if len(recs) >= 2 and (best is None or len(recs) > len(best[1])):
            best = (hdr_bytes, recs, p, q)
    if best is not None:
        hdr_bytes, recs, p, end = best
        hdr_words = hdr_bytes // 4
        words = [u32(data, off + 8 + 4 * i) for i in range(hdr_words)]
        entries = [{
            "offset": q,
            "offset_hex": f"0x{q:x}",
            "flag": flag,
            "tag": tag,
            "tag_hex": f"0x{tag:x}",
            "id": rid,
            "id_hex": f"0x{rid:x}",
            "raw": bytes(data[q:q + 9]).hex(),
        } for q, flag, tag, rid in recs]
        return {
            "header_words": hdr_words,
            "header_words_hex": [f"0x{w:x}" for w in words],
            "records_offset": p,
            "records_end": end,
            "entry_count": len(entries),
            "entries": entries,
            "records_status": "inferred (9-byte chain)",
        }
    # Empty / tiny COM_CONT: observed header [6, 0] directly followed by the
    # next block marker.
    w1 = u32(data, off + 12)
    return {
        "header_words": 2,
        "header_words_hex": [f"0x{w0:x}", f"0x{w1:x}"],
        "records_offset": None,
        "records_end": off + 16,
        "entry_count": 0,
        "entries": [],
        "records_status": "none detected",
    }


def _parse_explain_block(data: bytes, off: int, name: str, next_off: int):
    stripped = name.strip()
    block = {"kind": stripped, "marker": name, "offset": off,
             "offset_hex": f"0x{off:x}"}
    if name == "COM_CONT":
        parsed = _parse_com_cont_block(data, off, next_off)
        if parsed is None:
            return None
        block.update(parsed)
        return block
    if name == "SCRIPT  ":
        parsed = _parse_script_block(data, off)
        if parsed is None:
            return None
        block.update(parsed)
        return block
    if name == "SCPTCOND":
        if off + 12 > len(data):
            return None
        count = u32(data, off + 8)
        if not 1 <= count <= 64:
            return None
        end = off + 12 + count * 8
        if end > len(data):
            return None
        ids = [bytes(data[off + 12 + 8 * i:off + 20 + 8 * i]).hex()
               for i in range(count)]
        prev8 = (bytes(data[off - 8:off]).hex() if off >= 8 else None)
        block.update({
            "condition_record_count": count,
            "ids": ids,
            "namespace_id": ids[0] if count > 1 else None,
            "condition_ids": ids[1:] if count > 1 else ids,
            "preceding_8_bytes": prev8,
            "preceding_is_ffffffff00000000": prev8 == "ffffffff00000000",
            "record_end": end,
        })
        return block
    if name == "LOADCONT":
        if off + 12 > len(data):
            return None
        count = u32(data, off + 8)
        if count > 0x10000:
            return None
        # Observed 4-byte (10168) and 8-byte (11223) post-marker headers.
        has_field = next_off >= off + 16 and count <= 0x10000
        field = u32(data, off + 12) if has_field else None
        if field is not None and not 0 <= field <= 0x10000:
            has_field = False
            field = None
        block.update({"load_count": count, "load_field": field,
                      "post_marker_bytes": (8 if has_field else 4),
                      "header_length_status": "inferred from gap to next marker",
                      "load_count_status": "inferred"})
        return block
    if name == "MOV_MISC":
        if off + 24 > len(data):
            return None
        w1 = u32(data, off + 8)
        w2 = u32(data, off + 12)
        if w1 > 0x10000 or w2 > 0x10000:
            return None
        # Observed: w2 is the string length at marker+16 (e.g. 7 for
        # "START_2", 10 for "DEADBEFORE"); fall back to 8 raw bytes when the
        # bytes are not printable.
        text = None
        if 1 <= w2 <= 256 and off + 16 + w2 <= len(data):
            raw = bytes(data[off + 16:off + 16 + w2])
            if all(32 <= c < 127 for c in raw):
                text = raw.decode("ascii")
        if text is None:
            raw = bytes(data[off + 16:off + 24])
            text = "".join(chr(c) if 32 <= c < 127 else "." for c in raw)
        block.update({
            "fields": [w1, w2],
            "name_hint": text,
            "raw_after_fields": bytes(data[off + 16:off + 48]).hex(),
        })
        return block
    if name == "MOV_ELEM":
        if off + 24 > len(data):
            return None
        words = [u32(data, off + 8 + 4 * i) for i in range(4)]
        if any(w > 0x100000 for w in words):
            return None
        block.update({"fields": words,
                      "fields_hex": [f"0x{w:x}" for w in words]})
        return block
    if name == "MOVIEABC":
        if off + 12 > len(data):
            return None
        w1 = u32(data, off + 8)
        if w1 > 0x10000:
            return None
        fields = [u32(data, off + 8 + 4 * i) for i in range(4)
                  if off + 12 + 4 * i <= len(data)]
        block.update({"fields": fields,
                      "fields_hex": [f"0x{w:x}" for w in fields],
                      "raw_after_marker": bytes(data[off + 8:off + 40]).hex()})
        return block
    if name == "MPST_CHK":
        if off + 16 > len(data):
            return None
        w1 = u32(data, off + 8)
        s_len = u32(data, off + 12)
        if w1 > 0x10000 or s_len > 256 or off + 16 + s_len > len(data):
            return None
        raw = bytes(data[off + 16:off + 16 + s_len])
        if not all(32 <= c < 127 for c in raw):
            return None
        block.update({"fields": [w1], "text": raw.decode("ascii"),
                      "text_length": s_len})
        return block
    if name == "MSA_CHK_":
        if off + 12 > len(data):
            return None
        n = u32(data, off + 8)
        if n > 0x10000 or off + 12 + n > len(data):
            return None
        block.update({"byte_length": n,
                      "raw": bytes(data[off + 12:off + 12 + min(n, 64)]).hex()})
        return block
    if name == "SC_FRM_W":
        if off + 20 > len(data):
            return None
        words = [u32(data, off + 8 + 4 * i) for i in range(3)]
        if any(w > 0x100000 for w in words):
            return None
        block.update({"fields": words,
                      "fields_hex": [f"0x{w:x}" for w in words]})
        return block
    if name == "SEQ_CHK_":
        if off + 12 > len(data):
            return None
        n = u32(data, off + 8)
        if n > 0x10000 or off + 12 + n > len(data):
            return None
        words = [u32(data, off + 12 + 4 * i)
                 for i in range(min(4, (n // 4)))]
        block.update({"byte_length": n,
                      "fields": words,
                      "fields_hex": [f"0x{w:x}" for w in words]})
        return block
    return None


def _node_summary(info: dict, table, source: str):
    """Compact, JSON-ready expression node view with GUID annotation."""
    import exprbank as _eb  # lazy: sequence.py works without it for info/hex

    def annotate_text(text):
        annotated, variables = _eb.annotate_expression(text, table)
        return annotated, variables

    out = {
        "resolved": True,
        "source": source,
        "id": info.get("id"),
        "offset": info.get("offset"),
        "offset_hex": f"0x{info.get('offset', 0):x}",
        "label": info.get("label"),
        "expression": info.get("expression"),
        "children": info.get("children") or [],
        "semantics": info.get("semantics"),
    }
    for key in ("type", "file_id", "entry", "package"):
        if key in info:
            out[key] = info[key]
    expr = info.get("expression")
    if expr is not None:
        annotated, variables = annotate_text(expr)
        out["annotated"] = annotated
        out["variables"] = variables
    texts = []
    for t in info.get("texts") or []:
        annotated, variables = annotate_text(t["text"])
        texts.append({
            "id": t["id"], "offset": t["offset"],
            "offset_hex": f"0x{t['offset']:x}",
            "text": t["text"], "annotated": annotated,
            "variables": variables,
        })
    out["texts"] = texts
    children_resolved = []
    for child in info.get("children_resolved") or []:
        if child.get("cycle") or child.get("resolved") is False:
            children_resolved.append(child)
        else:
            children_resolved.append(_node_summary(child, table, "child"))
    if children_resolved:
        out["children_resolved"] = children_resolved
    return out


def _resolve_condition_ids(data, ids, table, depth, idx_path,
                           no_global=False, source_label=None):
    """Resolve node ids: sequence-local records first, global banks second."""
    import exprbank as _eb

    ids = [i for i in ids if i and set(i) != {"0"}]
    unique = []
    seen = set()
    for i in ids:
        if i not in seen:
            seen.add(i)
            unique.append(i)
    local_nodes = {}
    for pos, rid, _marker in _eb.iter_node_positions(data):
        local_nodes.setdefault(rid, pos)
    resolved = {}
    missing = []
    infos = {}
    need_global = []
    for rid in unique:
        if rid in local_nodes:
            info = _eb.node_info(data, rid, id_pos=local_nodes[rid],
                                 follow_depth=depth)
            if info is not None:
                infos[rid] = (info, "sequence-local")
                continue
        need_global.append(rid)
    if need_global and not no_global and os.path.exists(idx_path):
        global_found = _global_node_lookup(idx_path, need_global, depth)
        for rid in need_global:
            if rid in global_found:
                infos[rid] = (global_found[rid], "global GAME_OBJECT_GROUP")
    for rid in unique:
        if rid in infos:
            info, source = infos[rid]
            resolved[rid] = _node_summary(info, table, source)
        else:
            resolved[rid] = {"id": rid, "resolved": False}
            missing.append(rid)
    return resolved, missing


_GLOBAL_CACHE: dict[tuple, dict] = {}


def _global_node_lookup(idx_path: str, ids, depth: int):
    key = (os.path.abspath(idx_path), tuple(sorted(ids)), depth)
    if key in _GLOBAL_CACHE:
        return _GLOBAL_CACHE[key]
    import exprbank as _eb
    from bigfile import BigFile
    found = {}
    try:
        bf = BigFile(idx_path)
    except (OSError, SystemExit):
        return found
    try:
        found = _eb.scan_entries_for_nodes(
            bf, ids, types=(_eb.GAME_OBJECT_GROUP,), depth=depth)
    except OSError:
        found = {}
    finally:
        bf.close_archives()
    if len(_GLOBAL_CACHE) > 128:
        _GLOBAL_CACHE.clear()
    _GLOBAL_CACHE[key] = found
    return found


def build_explain(data: bytes, label: str, table, *, idx_path: str = DEFAULT_IDX,
                  depth: int = 1, no_global: bool = False):
    """Decode a SEQUENCE payload into blocks, conditions, and choice gating."""
    raw_markers = _find_explain_markers(data)
    blocks = []
    for i, (off, name) in enumerate(raw_markers):
        next_off = raw_markers[i + 1][0] if i + 1 < len(raw_markers) else len(data)
        block = _parse_explain_block(data, off, name, next_off)
        if block is not None:
            blocks.append(block)
    blocks.sort(key=lambda b: b["offset"])
    for i, block in enumerate(blocks):
        prev_b = blocks[i - 1] if i > 0 else None
        next_b = blocks[i + 1] if i + 1 < len(blocks) else None
        block["index"] = i
        block["previous_marker"] = (
            {"offset": prev_b["offset"], "offset_hex": f"0x{prev_b['offset']:x}",
             "kind": prev_b["kind"]} if prev_b else None)
        block["next_marker"] = (
            {"offset": next_b["offset"], "offset_hex": f"0x{next_b['offset']:x}",
             "kind": next_b["kind"]} if next_b else None)

    # Choice tables.
    tables = find_choice_tables(data)

    # Condition ids from SCPTCOND records and choice slot payloads.
    scpt_condition_ids = []
    for b in blocks:
        if b["kind"] == "SCPTCOND":
            for cid in b["condition_ids"]:
                if cid not in scpt_condition_ids:
                    scpt_condition_ids.append(cid)
    choice_condition_ids = []
    for t in tables:
        for r in t["records"]:
            for s in r["slots"]:
                if not s["flag"] and s["payload"] == "00" * 16:
                    continue
                cand = [cid for cid in
                        (s["ids"][1:] if len(s["ids"]) > 1 else s["ids"])
                        if set(cid) != {"0"}]
                for cid in cand:
                    if cid not in choice_condition_ids:
                        choice_condition_ids.append(cid)
    all_ids = []
    for cid in scpt_condition_ids + choice_condition_ids:
        if cid not in all_ids:
            all_ids.append(cid)
    resolutions, missing = _resolve_condition_ids(
        data, all_ids, table, depth, idx_path, no_global)

    # Link each id back to SCPTCOND offsets and choice gating records.
    scpt_offsets_by_id: dict[str, list] = {}
    for b in blocks:
        if b["kind"] != "SCPTCOND":
            continue
        for cid in b["condition_ids"]:
            scpt_offsets_by_id.setdefault(cid, []).append(b["offset"])
    choice_gates_by_id: dict[str, list] = {}
    for t in tables:
        for r in t["records"]:
            for s in r["slots"]:
                if not s["flag"] and s["payload"] == "00" * 16:
                    continue
                cand = [cid for cid in
                        (s["ids"][1:] if len(s["ids"]) > 1 else s["ids"])
                        if set(cid) != {"0"}]
                for cid in cand:
                    choice_gates_by_id.setdefault(cid, []).append({
                        "table_offset": t["offset"],
                        "table_offset_hex": f"0x{t['offset']:x}",
                        "table_prefix": table_prefix(t),
                        "choice_index": r["index"],
                        "choice_name": r["name"],
                        "slot": s["slot"],
                    })

    # Build condition records (SCPTCOND blocks enriched with resolution).
    conditions = []
    for b in blocks:
        if b["kind"] != "SCPTCOND":
            continue
        next_b = blocks[b["index"] + 1] if b["index"] + 1 < len(blocks) else None
        prev_b = blocks[b["index"] - 1] if b["index"] > 0 else None
        cond = dict(b)
        cond["resolved"] = {
            cid: resolutions.get(cid, {"id": cid, "resolved": False})
            for cid in b["condition_ids"]
        }
        cond["following_block"] = (
            {"offset": next_b["offset"], "offset_hex": f"0x{next_b['offset']:x}",
             "kind": next_b["kind"]} if next_b else None)
        cond["preceding_block"] = (
            {"offset": prev_b["offset"], "offset_hex": f"0x{prev_b['offset']:x}",
             "kind": prev_b["kind"]} if prev_b else None)
        cond["gating"] = {
            "status": "inferred",
            "relation": "adjacent_after_condition",
            "following_block": cond["following_block"],
            "note": "SCPTCOND has no explicit branch-target field; the following "
                    "block is reported as gated only by offset adjacency.",
        }
        conditions.append(cond)

    # Enrich choice tables with slot condition resolution.
    enriched_tables = []
    for t in tables:
        et = {"offset": t["offset"], "offset_hex": f"0x{t['offset']:x}",
              "count": t["count"], "end": t["end"],
              "end_hex": f"0x{t['end']:x}", "prefix": table_prefix(t),
              "records": []}
        for r in t["records"]:
            er = {"index": r["index"], "name": r["name"],
                  "record_offset": r["record_offset"],
                  "record_offset_hex": f"0x{r['record_offset']:x}",
                  "slots": []}
            for s in r["slots"]:
                es = {"slot": s["slot"], "flag": s["flag"],
                      "payload": s["payload"], "ids": s["ids"]}
                if not s["flag"] and s["payload"] == "00" * 16:
                    es["empty"] = True
                    er["slots"].append(es)
                    continue
                cand = [cid for cid in
                        (s["ids"][1:] if len(s["ids"]) > 1 else s["ids"])
                        if set(cid) != {"0"}]
                es["condition_candidates"] = cand
                es["condition_resolution"] = {
                    cid: resolutions.get(cid, {"id": cid, "resolved": False})
                    for cid in cand
                }
                es["matches_scptcond"] = any(cid in scpt_offsets_by_id
                                             for cid in cand)
                es["gating"] = {
                    "status": "inferred",
                    "note": "choice slot payload id treated as condition when "
                            "it resolves to a node or appears in SCPTCOND",
                }
                er["slots"].append(es)
            et["records"].append(er)
        enriched_tables.append(et)

    # Attach cross-links to condition resolutions.
    for cid, res in resolutions.items():
        if not res.get("resolved"):
            continue
        res["scptcond_offsets"] = scpt_offsets_by_id.get(cid, [])
        res["scptcond_offsets_hex"] = [f"0x{o:x}"
                                       for o in res["scptcond_offsets"]]
        res["gates_choices"] = choice_gates_by_id.get(cid, [])

    # Summary.
    marker_counts = {}
    for b in blocks:
        marker_counts[b["kind"]] = marker_counts.get(b["kind"], 0) + 1
    resolved_count = sum(1 for cid in all_ids
                         if resolutions.get(cid, {}).get("resolved"))
    gated_choice_records = 0
    for t in enriched_tables:
        for r in t["records"]:
            if any(s.get("condition_candidates") for s in r["slots"]):
                gated_choice_records += 1

    return {
        "source": label,
        "size": len(data),
        "size_hex": f"0x{len(data):x}",
        "summary": {
            "blocks": len(blocks),
            "marker_counts": marker_counts,
            "scptcond_records": len(conditions),
            "unique_condition_ids": len(all_ids),
            "resolved_condition_ids": resolved_count,
            "missing_condition_ids": len(missing),
            "choice_tables": len(enriched_tables),
            "choice_records": sum(t["count"] for t in enriched_tables),
            "gated_choice_records": gated_choice_records,
        },
        "conditions": conditions,
        "missing_ids": missing,
        "choice_tables": enriched_tables,
        "timeline": blocks,
        "provenance": EXPLAIN_FLAGS,
    }


def _short_block_human(b: dict) -> str:
    kind = b["kind"]
    extra = ""
    if kind == "COM_CONT":
        extra = (f" header={b.get('header_words')} words="
                 f"{','.join(b.get('header_words_hex') or [])} "
                 f"entries={b.get('entry_count')}")
    elif kind == "SCRIPT":
        extra = (f" name={b.get('script_name')!r} "
                 f"len={b.get('name_length')} layout={b.get('header_layout')}")
    elif kind == "LOADCONT":
        extra = f" count={b.get('load_count')} field={b.get('load_field')}"
    elif kind == "SCPTCOND":
        extra = (f" count={b.get('condition_record_count')} "
                 f"ids={','.join(b.get('ids') or [])}")
    elif kind == "MOVIEABC":
        extra = f" fields={','.join(b.get('fields_hex') or [])}"
    elif kind == "MOV_ELEM":
        extra = f" fields={','.join(b.get('fields_hex') or [])}"
    elif kind == "MOV_MISC":
        extra = f" fields={b.get('fields')} name={b.get('name_hint')!r}"
    elif kind == "MPST_CHK":
        extra = f" fields={b.get('fields')} text={b.get('text')!r}"
    elif kind in ("MSA_CHK_", "SEQ_CHK_"):
        extra = f" bytes={b.get('byte_length')}"
    elif kind == "SC_FRM_W":
        extra = f" fields={','.join(b.get('fields_hex') or [])}"
    return f"@0x{b['offset']:06x} {kind:9s}{extra}"


def cmd_explain(data: bytes, label: str, table, args) -> int:
    result = build_explain(
        data, label, table, idx_path=args.idx, depth=args.depth,
        no_global=args.no_global)
    if args.json:
        print(json.dumps(result, indent=2))
        return 0

    s = result["summary"]
    print(f"source : {label}")
    print(f"size   : {result['size']} ({result['size_hex']})")
    print(f"blocks : {s['blocks']}  " + "  ".join(
        f"{k}={v}" for k, v in sorted(s["marker_counts"].items())))
    print(f"conds  : {s['scptcond_records']} SCPTCOND record(s), "
          f"{s['unique_condition_ids']} unique id(s), "
          f"{s['resolved_condition_ids']} resolved, "
          f"{s['missing_condition_ids']} missing")
    print(f"choices: {s['choice_tables']} table(s), {s['choice_records']} record(s), "
          f"{s['gated_choice_records']} with non-empty slot gating")

    print("\nconditions (SCPTCOND, ordered):")
    if not result["conditions"]:
        print("  (none)")
    cond_limit = args.conditions_limit
    for b in result["conditions"][:cond_limit if cond_limit > 0 else None]:
        print(f"  @0x{b['offset']:x} count={b['condition_record_count']} "
              f"ns={b['namespace_id']} cond={', '.join(b['condition_ids'])}")
        nxt = b.get("following_block")
        if nxt:
            print(f"    next block : @0x{nxt['offset']:x} {nxt['kind']} "
                  f"[gated relation = inferred from ordering]")
        else:
            print("    next block : (end of payload)")
        for cid in b["condition_ids"]:
            res = b["resolved"].get(cid) or {"resolved": False, "id": cid}
            if not res.get("resolved"):
                print(f"    {cid}: UNRESOLVED (not in sequence-local or "
                      f"global GAME_OBJECT_GROUP records)")
                continue
            print(f"    {cid}: [{res.get('source')}] "
                  f"@0x{res.get('offset', 0):x}"
                  + (f" fileID={res.get('file_id')}" if res.get("file_id") is not None else ""))
            if res.get("label"):
                print(f"      label : {res['label']}")
            if res.get("expression"):
                print(f"      expr  : {res.get('annotated') or res['expression']}")
            if res.get("variables"):
                for v in res["variables"]:
                    nm = f" -> {v['name']}" if v.get("name") else " (unresolved guid)"
                    print(f"        guid {v['guid']}{nm}")
            if res.get("children"):
                print(f"      child ids : {', '.join(res['children'])}")
            if res.get("scptcond_offsets_hex"):
                print(f"      also at SCPTCOND : {', '.join(res['scptcond_offsets_hex'])}")
            for ch in res.get("children_resolved") or []:
                if ch.get("cycle"):
                    print(f"      child {ch['id']}: cycle")
                elif ch.get("resolved") is False:
                    print(f"      child {ch['id']}: unresolved")
                else:
                    print(f"      child {ch['id']}: {ch.get('label') or ''}")
                    if ch.get("expression"):
                        print(f"        expr : {ch.get('annotated') or ch['expression']}")
    if cond_limit > 0 and len(result["conditions"]) > cond_limit:
        print(f"  ... {len(result['conditions']) - cond_limit} more "
              f"(use --conditions-limit 0 or --json)")
    if result["missing_ids"]:
        print("missing condition ids: " + ", ".join(result["missing_ids"]))

    print("\nchoice tables:")
    if not result["choice_tables"]:
        print("  (none)")
    for t in result["choice_tables"]:
        print(f"  @0x{t['offset']:x} count={t['count']} [{t['prefix']}] "
              f"end=0x{t['end']:x}")
        for r in t["records"]:
            gates = []
            for slot in r["slots"]:
                if slot.get("empty"):
                    continue
                for cid in slot.get("condition_candidates") or []:
                    gates.append(f"{slot['slot']}:{cid}"
                                 + ("(scptcond)" if slot.get("matches_scptcond") else ""))
            suffix = ("  gated[" + ", ".join(gates) + "]" if gates else "")
            print(f"    {r['index']:3d} {r['name']} @0x{r['record_offset']:x}{suffix}")
            for cid in [c for s in r["slots"]
                        for c in (s.get("condition_candidates") or [])]:
                res = None
                for s in r["slots"]:
                    if cid in (s.get("condition_candidates") or []):
                        res = (s.get("condition_resolution") or {}).get(cid)
                        break
                if not res:
                    continue
                if res.get("resolved"):
                    lbl = f" label={res.get('label')!r}" if res.get("label") else ""
                    print(f"        {cid} -> {res.get('source')}{lbl}")
                    if res.get("expression"):
                        print(f"          expr: {res.get('annotated') or res['expression']}")
                else:
                    print(f"        {cid} -> UNRESOLVED")
    print("  (choice slot id as condition = inferred; see provenance)")

    print("\ntimeline:")
    timeline = result["timeline"]
    limit = args.limit
    show = timeline[:limit] if limit > 0 else timeline
    for b in show:
        line = _short_block_human(b)
        if b["kind"] == "SCRIPT":
            pass
        print("  " + line)
    if limit > 0 and len(timeline) > limit:
        print(f"  ... {len(timeline) - limit} more block(s) "
              f"(use --limit 0 or --json for all)")

    print("\nprovenance (proven vs inferred):")
    for k, v in result["provenance"].items():
        print(f"  {k}: {v}")
    return 0


COMMANDS = {
    "info": cmd_info,
    "choices": cmd_choices,
    "strings": cmd_strings,
    "find": cmd_find,
    "hex": cmd_hex,
    "explain": cmd_explain,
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
        ("explain", "decode ordered blocks, conditions, and choice gating (proven vs inferred)"),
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
    parsers["explain"].add_argument("--json", action="store_true", help="emit JSON only")
    parsers["explain"].add_argument("--depth", type=int, default=1,
                                    help="follow child node ids to this depth (default 1)")
    parsers["explain"].add_argument("--no-global", action="store_true",
                                    help="do not scan GAME_OBJECT_GROUP global banks")
    parsers["explain"].add_argument("--limit", type=int, default=80,
                                    help="timeline lines in human output (0 = all; default 80)")
    parsers["explain"].add_argument("--conditions-limit", type=int, default=100,
                                    help="condition blocks in human output (0 = all; default 100)")

    args = ap.parse_args(argv)
    data, label = load(args.source, args.idx)
    table = None
    if not args.no_symbols:
        from symbols import SymbolTable
        table = SymbolTable.load(args.cache)
    return args.func(data, label, table, args)


if __name__ == "__main__":
    raise SystemExit(main())
