#!/usr/bin/env python3
"""Merge the Ghidra registrar export into a class -> method table.

`tools/ghidra/ExportMethodTables.java` dumps the raw registration sites from a
Ghidra database. This tool joins them back into the shapes the documentation
uses, so the per-class handler tables stop being hand-built:

  * entries are grouped by class, and a name registered several times with
    different value types collapses into one row with a type list (the typed
    overload sets in docs/com-instance-surface.md);
  * a registration function is attributed to its class from the exact registrar
    address the class initializer received, falling back to the factory that
    references it;
  * the static call census (`script_api.py cicalls`) is joined by method name to
    add the site count and the Lua-visible arity.

Reads, all written by the Ghidra script:

  out/ghidra_entries.tsv     function api name kind handler types aux call_addr
  out/ghidra_functions.tsv   function name descriptors methods properties other
  out/ghidra_callers.tsv     function caller caller_name
  out/ghidra_classes.tsv     factory factory_name class_name class_id init_call
                             registrar

Writes:

  out/registrar_methods.tsv  class_id class_name registrar name kind handler
                             types sites arity

and, with `--doc`, the reference document docs/com-instance-methods.md.

    py -3 tools/ghidra/merge_registrars.py
    py -3 tools/ghidra/merge_registrars.py --ci out/ci_calls.tsv --doc docs/com-instance-methods.md

Read-only apart from the two outputs. Missing input files are reported, not
guessed: if the Ghidra pass has not run, every count is simply absent.
"""

from __future__ import annotations

import argparse
import collections
import csv
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
DEFAULT_DIR = REPO / "out"

# Registration functions whose class is known from a game-control setup function
# rather than a class factory, so the factory join cannot find them.
FRAMEWORK_OVERRIDES = {
    0x14043E440: ("GC_ANIMATION_SYSTEM", None),
    0x1407D0200: ("GC_GUI_2D", None),
    0x1407D2500: ("GC_GUI_3D", None),
    0x1404D24A0: ("GCP_VARIABLE_FLOAT", None),
    0x1404EA7D0: ("GC_VARIABLE_CONTAINER", None),
    0x14050E8E0: ("GS_GLOBAL_VARIABLES", None),
    0x1404D1810: ("GCP_VARIABLE_BOOL", None),
    0x1402F0790: ("", None),
    0x140A640F0: ("", None),
}


def read_tsv(path):
    if not path.exists():
        print(f"-- missing {path.name}; run the Ghidra export first", file=sys.stderr)
        return []
    with path.open(encoding="utf-8", newline="") as handle:
        return list(csv.DictReader(handle, delimiter="\t"))


def as_int(text, default=None):
    text = (text or "").strip()
    if not text:
        return default
    try:
        return int(text, 0)
    except ValueError:
        return default


def load_classes(rows):
    """Two maps: factory address -> class, and registrar entry -> class.

    A class row carries the registrar it hands its initializer, which is an exact
    registrar-to-class link: the initializer's sixth argument is the function that
    registers that class's own methods. The factory address is kept as a fallback
    for rows exported before that column existed.
    """
    by_factory = {}
    by_registrar = {}
    for row in rows:
        name = (row.get("class_name") or "").strip()
        class_id = as_int(row.get("class_id"))
        if not name:
            continue
        key = as_int(row.get("factory"))
        if key is not None:
            by_factory[key] = (name, class_id)
        registrar = as_int(row.get("registrar"))
        if registrar is not None:
            by_registrar[registrar] = (name, class_id)
    return by_factory, by_registrar


def load_callers(rows):
    out = collections.defaultdict(list)
    for row in rows:
        func = as_int(row.get("function"))
        if func is None:
            continue
        out[func].append(as_int(row.get("caller")))
    return out


def load_census(path):
    """method name -> (sites, arity)."""
    sites = collections.Counter()
    arities = collections.defaultdict(collections.Counter)
    if path is None or not path.exists():
        return {}, {}
    with path.open(encoding="utf-8", newline="") as handle:
        for row in csv.DictReader(handle, delimiter="\t"):
            method = row.get("method")
            if not method:
                continue
            sites[method] += 1
            arities[method][row.get("nargs", "")] += 1
    arity = {}
    for method, counts in arities.items():
        arity[method] = counts.most_common(1)[0][0]
    return dict(sites), arity


def attribute(functions, callers, by_factory, by_registrar):
    """registrar -> (class name, class id), exact link first."""
    out = {}
    for func in functions:
        entry = as_int(func.get("function"))
        if entry is None:
            continue
        if entry in FRAMEWORK_OVERRIDES:
            out[entry] = FRAMEWORK_OVERRIDES[entry]
            continue
        if entry in by_registrar:
            out[entry] = by_registrar[entry]
            continue
        candidates = [c for c in callers.get(entry, []) if c in by_factory]
        if candidates:
            # Fall back to the factory join: prefer one that carries a class id.
            candidates.sort(key=lambda c: (by_factory[c][1] is None, c))
            out[entry] = by_factory[candidates[0]]
    return out


def combine_kind(kinds):
    """One name, one class, one row: a handler wins over a plain descriptor."""
    for candidate in ("method", "variable", "property", "descriptor"):
        if candidate in kinds:
            return candidate
    return "unknown"


def build(entries, classes_by_registrar, sites, arity):
    """Group entries into one row per (class, name), merging overload types."""
    grouped = collections.OrderedDict()
    for row in entries:
        entry = as_int(row.get("function"))
        name = (row.get("name") or "").strip()
        if entry is None or not name or name == "?":
            continue
        class_name, class_id = classes_by_registrar.get(entry, ("", None))
        kind = row.get("kind") or ""
        handler = as_int(row.get("handler"))
        types = [t for t in (row.get("types") or "").split(";") if t]

        key = (class_name, name)
        slot = grouped.get(key)
        if slot is None:
            slot = {
                "class_name": class_name,
                "class_id": class_id,
                "registrar": entry,
                "name": name,
                "kinds": [],
                "handlers": [],
                "types": [],
            }
            grouped[key] = slot
        if kind and kind not in slot["kinds"]:
            slot["kinds"].append(kind)
        if handler is not None and handler not in slot["handlers"]:
            slot["handlers"].append(handler)
        for value in types:
            if value not in slot["types"]:
                slot["types"].append(value)

    rows = []
    for slot in grouped.values():
        handlers = slot["handlers"]
        if len(handlers) == 1:
            handler = f"0x{handlers[0]:X}"
        elif handlers:
            handler = ";".join(f"0x{h:X}" for h in handlers)
        else:
            handler = ""
        rows.append(
            {
                "class_name": slot["class_name"],
                "class_id": "" if slot["class_id"] is None else slot["class_id"],
                "registrar": f"0x{slot['registrar']:X}",
                "name": slot["name"],
                "kind": combine_kind(slot["kinds"]),
                "handler": handler,
                "types": ";".join(slot["types"]),
                "sites": sites.get(slot["name"], 0),
                "arity": arity.get(slot["name"], ""),
            }
        )
    rows.sort(
        key=lambda r: (
            r["class_id"] if r["class_id"] != "" else 0x7FFFFFFF,
            r["class_name"],
            r["name"],
        )
    )
    return rows


def write_tsv(path, rows, fields):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as handle:
        writer = csv.DictWriter(handle, fieldnames=fields, delimiter="\t")
        writer.writeheader()
        for row in rows:
            writer.writerow({key: row.get(key, "") for key in fields})
    print(f"wrote {len(rows)} row(s) -> {path}")


def class_tables(rows):
    """Group method and property rows per class, biggest class first."""
    by_class = {}
    for row in rows:
        if row["kind"] not in ("method", "property"):
            continue
        key = (row["class_id"], row["class_name"] or "<unattributed>")
        by_class.setdefault(key, []).append(row)
    ordered = sorted(
        by_class.items(),
        key=lambda item: (-sum(1 for r in item[1] if r["kind"] == "method"),
                          item[0][1]),
    )
    return ordered


def census_table(rows, census=None):
    """One line per CI method name: sites, arity and the classes that answer it.

    The name set comes from the census, not from the merged rows. A name the
    scripts call but no registration function declares still appears, with no
    class and zero handlers; dropping it would make the table claim the census
    is smaller than it is.
    """
    census = census or {}
    by_name = collections.OrderedDict()
    for name, site_count in (census.get("sites") or {}).items():
        by_name[name] = {
            "sites": int(site_count),
            "arity": (census.get("arity") or {}).get(name, ""),
            "classes": [],
            "handlers": 0,
        }
    for row in rows:
        if not row["sites"] and row["name"] not in by_name:
            continue
        slot = by_name.setdefault(
            row["name"], {"sites": 0, "arity": "", "classes": [], "handlers": 0}
        )
        slot["sites"] = max(slot["sites"], int(row["sites"]))
        slot["arity"] = slot["arity"] or row["arity"]
        if row["kind"] == "method":
            label = row["class_name"] or "<unattributed>"
            if label not in slot["classes"]:
                slot["classes"].append(label)
            if row["handler"]:
                slot["handlers"] += 1
    return sorted(by_name.items(), key=lambda item: (-item[1]["sites"], item[0]))


def write_markdown(path, rows, coverage=None, census=None):
    coverage = coverage or {}
    census = census or {}
    lines = [
        "# COM instance method tables",
        "",
        "Every Lua method name a shipped script can call through `CppCall` is",
        "registered natively by one or more classes. This file is the complete",
        "name-to-handler map, generated from a Ghidra database.",
        "",
        "Do not edit by hand. Regenerate with:",
        "",
        "```text",
        "analyzeHeadless <proj> DBH -process DetroitBecomeHuman.exe -noanalysis \\",
        "    -scriptPath tools/ghidra -postScript ExportMethodTables.java out",
        "py -3 tools/qdlua/script_api.py cicalls --out out/ci_calls.tsv",
        "py -3 tools/ghidra/merge_registrars.py --ci out/ci_calls.tsv \\",
        "    --doc docs/com-instance-methods.md",
        "```",
        "",
        "`Arity` is the Lua-visible argument count from the static call census and",
        "is a property of the name, not of the class. `Sites` is how many times a",
        "shipped script calls that name. `Handler` is the native function the name",
        "dispatches to in that class; a name registered by several classes has a",
        "different handler in each, and a name registered several times in one",
        "class with different `Types` is a typed overload set with one handler.",
        "",
        "## Coverage",
        "",
        "| Metric | Value |",
        "|---|---|",
    ]
    for label, value in coverage.get("metrics", []):
        lines.append(f"| {label} | {value} |")
    lines.append("")

    table = census_table(rows, census)
    unresolved = [name for name, slot in table if not slot["classes"]]
    lines.append("## CI method census")
    lines.append("")
    lines.append(
        f"The {len(table)} method names the shipped scripts call on a `GetCI` "
        "result, the classes that register each name, and how many handlers "
        "answer it."
    )
    lines.append("")
    lines.append("| Method | Sites | Arity | Classes | Handlers |")
    lines.append("|---|---:|---:|---|---:|")
    for name, slot in table:
        classes = ", ".join(slot["classes"]) if slot["classes"] else "-"
        lines.append(
            f"| `{name}` | {slot['sites']} | {slot['arity']} | {classes} | "
            f"{slot['handlers']} |"
        )
    lines.append("")
    if unresolved:
        lines.append(
            f"`-` in `Classes` is one of the {len(unresolved)} names that no "
            "scanned registration function declares. They are all "
            "traffic-manager setters whose name strings are absent from the "
            "retail executable, so the scripts either call them on a Lua-side "
            "wrapper or those sites never reach a native method table."
        )
        lines.append("")

    lines.append("## Class tables")
    lines.append("")
    lines.append(
        "Classes ordered by how many methods they register themselves; inherited "
        "methods appear under the class that registers them, so a derived class "
        "lists only its own additions."
    )
    lines.append("")
    tables = class_tables(rows)
    for (class_id, class_name), items in tables:
        label = f"0x{class_id:04X}" if f"{class_id}" != "" else "no class id"
        registrar = items[0]["registrar"]
        lines.append(f"### {class_name} ({label}, registrar `{registrar}`)")
        lines.append("")
        lines.append("| Method | Kind | Arity | Sites | Handler | Types |")
        lines.append("|---|---|---:|---:|---|---|")
        for item in sorted(items, key=lambda r: (r["kind"] != "method", r["name"])):
            lines.append(
                "| `{name}` | {kind} | {arity} | {sites} | {handler} | {types} |".format(
                    name=item["name"],
                    kind=item["kind"],
                    arity=item["arity"] or "",
                    sites=item["sites"] or "",
                    handler=f"`{item['handler']}`" if item["handler"] else "",
                    types=item["types"],
                )
            )
        lines.append("")

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"wrote markdown for {len(tables)} class(es) -> {path}")


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--dir", default=str(DEFAULT_DIR), help="directory with the ghidra_*.tsv exports")
    parser.add_argument("--ci", default=None, help="ci_calls.tsv from script_api.py cicalls")
    parser.add_argument("--out", default=None, help="output TSV path")
    parser.add_argument("--doc", default=None, help="also write markdown class tables here")
    parser.add_argument("--top", type=int, default=15, help="classes to show in the summary")
    args = parser.parse_args(argv)

    root = Path(args.dir)
    entries = read_tsv(root / "ghidra_entries.tsv")
    functions = read_tsv(root / "ghidra_functions.tsv")
    callers = load_callers(read_tsv(root / "ghidra_callers.tsv"))
    by_factory, by_registrar = load_classes(read_tsv(root / "ghidra_classes.tsv"))

    if not entries or not functions:
        print("-- nothing to merge", file=sys.stderr)
        return 1

    census_path = Path(args.ci) if args.ci else root / "ci_calls.tsv"
    sites, arity = load_census(census_path)

    classes_by_registrar = attribute(functions, callers, by_factory, by_registrar)
    rows = build(entries, classes_by_registrar, sites, arity)

    out = Path(args.out) if args.out else root / "registrar_methods.tsv"
    write_tsv(
        out,
        rows,
        ["class_id", "class_name", "registrar", "name", "kind", "handler", "types", "sites", "arity"],
    )

    attributed = sum(1 for f in functions if as_int(f.get("function")) in classes_by_registrar)
    kinds = collections.Counter(row["kind"] for row in rows)
    methods = [row for row in rows if row["kind"] == "method"]
    handled = [row for row in methods if row["handler"]]
    handler_rvas = {h for row in handled for h in row["handler"].split(";") if h}
    with_methods = {row["class_name"] for row in methods if row["class_name"]}
    method_names = {row["name"] for row in methods}
    covered = method_names & set(sites) if sites else set()
    covered_sites = sum(sites[name] for name in covered) if sites else 0

    if args.doc:
        metrics = [
            ("registration functions scanned", f"**{len(functions):,}**"),
            ("class/name rows", f"**{len(rows):,}**"),
            ("method rows", f"**{len(methods):,}**"),
            ("...distinct method names", f"**{len(method_names):,}**"),
            ("...with a native handler", f"**{len(handled):,}**"),
            ("distinct handler addresses", f"**{len(handler_rvas):,}**"),
            ("classes with own methods", f"**{len(with_methods):,}**"),
            ("registration functions with a class", f"**{attributed:,}**"),
        ]
        if sites:
            metrics += [
                ("CI method names called by scripts", f"**{len(sites)}**"),
                ("...resolved to a native handler", f"**{len(covered)}**"),
                (
                    "CI call sites resolved",
                    f"**{covered_sites:,} of {sum(sites.values()):,}** "
                    f"({100.0 * covered_sites / sum(sites.values()):.1f}%)",
                ),
            ]
        write_markdown(
            Path(args.doc),
            rows,
            {"metrics": metrics},
            {"sites": sites, "arity": arity},
        )
    print(f"-- {len(functions)} registration function(s); {attributed} attributed to a class")
    print(f"-- {len(rows)} name row(s): " + ", ".join(f"{k} {v}" for k, v in sorted(kinds.items())))

    per_class = collections.Counter(
        row["class_name"] or "<unattributed>" for row in rows if row["kind"] == "method"
    )
    print(f"-- {len(per_class)} class(es) with own methods; top {args.top}:")
    for name, count in per_class.most_common(args.top):
        print(f"  {count:5d}  {name}")

    if sites:
        print(
            f"-- ci census join: {len(covered)} of {len(sites)} called names resolved, "
            f"{covered_sites:,} of {sum(sites.values()):,} sites "
            f"({100.0 * covered_sites / sum(sites.values()):.1f}%)"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
