#!/usr/bin/env python3
"""symbols - the game's own ID -> name bank, for the qdlua toolchain.

The `GAME_OBJECT_GROUP` resources ship every variable, expression, script
context and action name together with a 64-bit id. Scripts and SEQUENCE
entries refer to those ids as 8-byte values or as GUID strings, which is why a
decompiled file is full of `"5585cafa-d839-433c-b476-decbae0b0b6f"` instead of
`bHankHelpedInterrogation`.

This module extracts the bank and exposes it three ways:

* `SymbolTable.name(id_or_guid)` for tools (`sequence.py`, `verify.py`, mods);
* `annotate(source)` which appends `--[[name]]` after every known literal, so
  the decompiler output stays compilable and readable;
* a JSON cache (`out/symbols/symbols.json`) so a one-script decompile does not
  have to rescan 82 MB of symbol banks.

Record layout (observed, validated against `bHankHelpedInterrogation` and
`bConclusion1` pairs):

    <8-byte record id> 83 b5 83 5c 00 <u32 LE text length> <UTF-8 text>

The id is shown in file byte order as 16 lowercase hex digits - the same
orientation the bank uses for the ids stored in SEQUENCE choice records.

A UUID record follows the record that names it (variable name -> variable
GUID), so a GUID is paired with the nearest preceding text record in the same
resource. Numeric records are values, not symbols, and are ignored.

Usage:
    py -3 tools/qdlua/symbols.py build [--idx game/BigFile_PC.idx] [--out ...]
    py -3 tools/qdlua/symbols.py lookup bHankHelpedInterrogation
    py -3 tools/qdlua/symbols.py lookup 5585cafa-d839-433c-b476-decbae0b0b6f
    py -3 tools/qdlua/symbols.py lookup a5b49b6ccb325e4a
    py -3 tools/qdlua/symbols.py stats
"""
from __future__ import annotations

import argparse
import json
import os
import re
import struct
import sys
import time

MARK = b"\x83\xb5\x83\x5c\x00"
GAME_OBJECT_GROUP = 0x4A38

GUID_RE = re.compile(r"^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-"
                     r"[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$")
HEX16_RE = re.compile(r"^[0-9a-fA-F]{16}$")
INT_RE = re.compile(r"^-?[0-9]+$")
FLOAT_RE = re.compile(r"^-?[0-9]+\.[0-9]+(?:[eE][-+]?[0-9]+)?$")

PAIR_WINDOW = 512        # max byte distance between a name record and its GUID
MAX_TEXT = 1024          # longest accepted record text (script contexts are long)
CACHE_VERSION = 2

# Script-context registration records (`QDR["..."].nodes[...].OnInit`) are
# compiler bookkeeping, not symbols; 45k of them only bloat the cache.
CONTEXT_PREFIX = "QDR["
INTERNAL_PREFIX = "internalScriptVariable/"

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
DEFAULT_IDX = os.path.join(_REPO, "game", "BigFile_PC.idx")
DEFAULT_CACHE = os.path.join(_REPO, "out", "symbols", "symbols.json")


# ------------------------------------------------------------------ extraction

def iter_text_records(data, start: int = 0, end: int | None = None):
    """Yield `(offset, record_id_hex, text)` for every text record in `data`.

    `offset` is the position of the 8-byte id (i.e. `marker - 8`), so the
    distance between two records and the record's own address are comparable.
    `start`/`end` bound a memory-mapped bank without copying it.
    """
    if end is None:
        end = len(data)
    i = data.find(MARK, start, end)
    while i != -1:
        if i >= start + 8 and i + 9 <= end:
            rid = data[i - 8:i]
            (n,) = struct.unpack_from("<I", data, i + 5)
            if 0 < n <= MAX_TEXT and i + 9 + n <= end:
                raw = data[i + 9:i + 9 + n]
                try:
                    text = raw.decode("utf-8")
                except UnicodeDecodeError:
                    text = None
                if text and all(c == "\t" or c.isprintable() for c in text):
                    yield i - 8, rid.hex(), text
        i = data.find(MARK, i + 1, end)


def classify(text: str) -> str:
    if GUID_RE.match(text):
        return "guid"
    if INT_RE.match(text) or FLOAT_RE.match(text):
        return "number"
    return "text"


# ------------------------------------------------------------------ table

class SymbolTable:
    """ID / GUID -> name index built from the shipped symbol banks."""

    def __init__(self):
        self.by_id: dict[str, str] = {}      # 16-hex record id -> name
        self.by_guid: dict[str, str] = {}    # GUID string -> name
        self.by_name: dict[str, dict] = {}   # name -> {"id": ..., "guid": ...}
        self.generated = 0.0
        self.entries = 0
        self.records = 0
        self.conflicts = 0
        self._cache_path: str | None = None

    # -- lookups ---------------------------------------------------------
    def name(self, key: str) -> str | None:
        """Name for a GUID string, a 16-hex id, or a known name."""
        if not isinstance(key, str) or not key:
            return None
        low = key.lower()
        if GUID_RE.match(low):
            return self.by_guid.get(low)
        if HEX16_RE.match(low):
            return self.by_id.get(low)
        info = self.by_name.get(key)
        return key if info else None

    def describe(self, key: str) -> dict | None:
        """Full record for a GUID, a 16-hex id or a name (for `lookup`)."""
        if not isinstance(key, str) or not key:
            return None
        low = key.lower()
        if GUID_RE.match(low):
            name = self.by_guid.get(low)
            if name is None:
                return None
            return {"query": key, "kind": "guid", "guid": low, "name": name,
                    "id": (self.by_name.get(name) or {}).get("id")}
        if HEX16_RE.match(low):
            text = self.by_id.get(low)
            if text is None:
                return None
            return {"query": key, "kind": "id", "id": low, "name": text,
                    "guid": (self.by_name.get(text) or {}).get("guid")}
        info = self.by_name.get(key)
        if info is None:
            return None
        return {"query": key, "kind": "name", "name": key,
                "id": info.get("id"), "guid": info.get("guid")}

    # -- mutation (build only) -------------------------------------------
    def add_id(self, rid: str, text: str) -> None:
        prev = self.by_id.get(rid)
        if prev is None:
            self.by_id[rid] = text
        elif prev != text:
            self.conflicts += 1
        info = self.by_name.setdefault(text, {})
        info.setdefault("id", rid)

    def add_pair(self, guid: str, name: str) -> None:
        # `internalScriptVariable/<template-uuid>/OnEvent/sName` is a scoped
        # engine parameter, shared by many scripts; the leaf is the useful bit.
        if name.startswith(INTERNAL_PREFIX):
            name = name.rsplit("/", 1)[-1]
        prev = self.by_guid.get(guid)
        if prev is None:
            self.by_guid[guid] = name
        elif prev != name:
            self.conflicts += 1
        info = self.by_name.setdefault(name, {})
        info.setdefault("guid", guid)

    # -- annotation ------------------------------------------------------
    def annotate(self, source: str, max_name: int = 72) -> str:
        return annotate(source, self, max_name=max_name)

    # -- persistence -----------------------------------------------------
    def save(self, path: str) -> None:
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        payload = {
            "version": CACHE_VERSION,
            "generated": self.generated,
            "entries": self.entries,
            "records": self.records,
            "conflicts": self.conflicts,
            "by_id": self.by_id,
            "by_guid": self.by_guid,
            "by_name": self.by_name,
        }
        with open(path, "w", encoding="utf-8") as f:
            json.dump(payload, f, indent=0, sort_keys=True)
        self._cache_path = os.path.abspath(path)

    @classmethod
    def load(cls, path: str) -> "SymbolTable | None":
        try:
            with open(path, "r", encoding="utf-8") as f:
                payload = json.load(f)
        except (OSError, ValueError):
            return None
        if payload.get("version") != CACHE_VERSION:
            return None
        t = cls()
        t.generated = payload.get("generated", 0.0)
        t.entries = payload.get("entries", 0)
        t.records = payload.get("records", 0)
        t.conflicts = payload.get("conflicts", 0)
        t.by_id = dict(payload.get("by_id") or {})
        t.by_guid = dict(payload.get("by_guid") or {})
        saved_names = payload.get("by_name")
        if saved_names:
            t.by_name = {name: dict(info) for name, info in saved_names.items()}
        else:
            for rid, text in t.by_id.items():
                t.by_name.setdefault(text, {})["id"] = rid
            for guid, name in t.by_guid.items():
                t.by_name.setdefault(name, {})["guid"] = guid
        t._cache_path = os.path.abspath(path)
        return t


# ------------------------------------------------------------------ build

def build(bf, entries: int = 0, progress=None) -> SymbolTable:
    """Scan every GAME_OBJECT_GROUP in `bf` and return the symbol table."""
    table = SymbolTable()
    table.generated = time.time()
    count = 0
    for e in bf.entries:
        if e.type_id != GAME_OBJECT_GROUP:
            continue
        if entries and count >= entries:
            break
        mm, start, size = bf.entry_view(e)
        count += 1
        table.entries += 1
        records = list(iter_text_records(mm, start, start + size))
        table.records += len(records)
        prev_text: tuple[int, str] | None = None
        for off, rid, text in records:
            kind = classify(text)
            if kind == "guid":
                if prev_text is not None and off - prev_text[0] <= PAIR_WINDOW:
                    table.add_pair(text.lower(), prev_text[1])
                continue
            if kind == "number":
                # a value record breaks the name -> GUID adjacency
                prev_text = None
                continue
            if text.startswith(CONTEXT_PREFIX):
                prev_text = None
                continue
            table.add_id(rid, text)
            prev_text = (off, text)
        if progress and (count % 100 == 0):
            progress(count)
    return table


def ensure_cache(idx: str = DEFAULT_IDX, cache: str = DEFAULT_CACHE,
                 quiet: bool = True) -> SymbolTable | None:
    """Load the cache, building it once when missing. None if no game files."""
    table = SymbolTable.load(cache)
    if table is not None:
        return table
    if not os.path.exists(idx):
        return None
    from bigfile import BigFile
    bf = BigFile(idx)
    try:
        if not quiet:
            print(f"symbols: building cache from {idx} ...", file=sys.stderr)
        table = build(bf)
    finally:
        bf.close_archives()
    table.save(cache)
    if not quiet:
        print(f"symbols: {len(table.by_id)} ids, {len(table.by_guid)} GUIDs "
              f"-> {cache}", file=sys.stderr)
    return table


# ------------------------------------------------------------------ annotation

def _long_bracket_end(source: str, i: int) -> int | None:
    """Index just past a long bracket starting at `source[i] == '['`."""
    j = i + 1
    while j < len(source) and source[j] == "=":
        j += 1
    if j >= len(source) or source[j] != "[":
        return None
    level = j - i - 1
    close = "]" + "=" * level + "]"
    k = source.find(close, j + 1)
    return len(source) if k < 0 else k + len(close)


def _short_string_end(source: str, i: int) -> int:
    """Index just past a single- or double-quoted Lua string at `source[i]`."""
    quote = source[i]
    j = i + 1
    while j < len(source):
        if source[j] == "\\":
            j += 2
            continue
        if source[j] == quote:
            return j + 1
        j += 1
    return len(source)


def _annotation(key: str, table, max_name: int) -> str:
    name = table.name(key)
    if not name:
        return ""
    name = " ".join(str(name).split()).replace("]]", "] ]").strip()
    if not name:
        return ""
    if len(name) > max_name:
        name = name[:max_name - 3] + "..."
    return f" --[[{name}]]"


def annotate(source: str, table, max_name: int = 72) -> str:
    """Append `--[[name]]` after every known short-string literal.

    This is a small lexer rather than a regex so it never edits text inside
    comments or long-bracket strings. Long-bracket comments are used so the
    result remains valid Lua even in an argument list or table constructor.
    """
    if table is None:
        return source

    out: list[str] = []
    i = 0
    n = len(source)
    while i < n:
        if source.startswith("--", i):
            if i + 2 < n and source[i + 2] == "[":
                end = _long_bracket_end(source, i + 2)
                if end is not None:
                    out.append(source[i:end])
                    i = end
                    continue
            end = source.find("\n", i)
            end = n if end < 0 else end
            out.append(source[i:end])
            i = end
            continue
        if source[i] == "[":
            end = _long_bracket_end(source, i)
            if end is not None:
                out.append(source[i:end])
                i = end
                continue
        if source[i] in "\"'":
            end = _short_string_end(source, i)
            raw = source[i + 1:end - 1]
            out.append(source[i:end])
            if GUID_RE.match(raw) or HEX16_RE.match(raw):
                out.append(_annotation(raw, table, max_name))
            i = end
            continue
        out.append(source[i])
        i += 1
    return "".join(out)


# ------------------------------------------------------------------ CLI

def cmd_build(args) -> int:
    from bigfile import BigFile
    t0 = time.time()
    bf = BigFile(args.idx)
    try:
        table = build(bf, args.entries)
    finally:
        bf.close_archives()
    table.save(args.out)
    dt = time.time() - t0
    print(f"scanned {table.entries} GAME_OBJECT_GROUP entries, "
          f"{table.records} text records in {dt:.1f}s")
    print(f"  ids    : {len(table.by_id)}")
    print(f"  GUIDs  : {len(table.by_guid)}")
    print(f"  names  : {len(table.by_name)}")
    if table.conflicts:
        print(f"  conflicts (first value kept): {table.conflicts}")
    print(f"wrote {args.out}")
    return 0


def cmd_lookup(args) -> int:
    table = SymbolTable.load(args.cache)
    if table is None:
        print(f"symbols: no cache at {args.cache}; run `symbols build` first",
              file=sys.stderr)
        return 1
    info = table.describe(args.query)
    if info is None:
        print(f"not found: {args.query}")
        return 1
    print(f"name : {info.get('name')}")
    print(f"id   : {info.get('id')}")
    print(f"guid : {info.get('guid')}")
    return 0


def cmd_stats(args) -> int:
    table = SymbolTable.load(args.cache)
    if table is None:
        print(f"symbols: no cache at {args.cache}; run `symbols build` first",
              file=sys.stderr)
        return 1
    print(f"cache    : {args.cache}")
    print(f"entries  : {table.entries}")
    print(f"records  : {table.records}")
    print(f"ids      : {len(table.by_id)}")
    print(f"GUIDs    : {len(table.by_guid)}")
    print(f"names    : {len(table.by_name)}")
    print(f"conflicts: {table.conflicts}")
    if table.generated:
        import datetime
        print(f"built    : {datetime.datetime.fromtimestamp(table.generated)}")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("build", help="scan GAME_OBJECT_GROUP banks into a JSON cache")
    p.add_argument("--idx", default=DEFAULT_IDX)
    p.add_argument("--out", default=DEFAULT_CACHE)
    p.add_argument("--entries", type=int, default=0, help="limit scanned banks (debug)")
    p.set_defaults(func=cmd_build)

    p = sub.add_parser("lookup", help="resolve a GUID, 16-hex id or name")
    p.add_argument("query")
    p.add_argument("--cache", default=DEFAULT_CACHE)
    p.set_defaults(func=cmd_lookup)

    p = sub.add_parser("stats", help="show cache statistics")
    p.add_argument("--cache", default=DEFAULT_CACHE)
    p.set_defaults(func=cmd_stats)

    args = ap.parse_args(argv)
    if _REPO not in sys.path:
        sys.path.insert(0, _REPO)
    if _HERE not in sys.path:
        sys.path.insert(0, _HERE)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
