#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Merge component parts from a YAML list into the seed parts library.

  merge_parts.py examples/corvair/factory_parts.yml [--library resources/default-library/library.json]
                 [--history resources/default-library/seed-history.json] [--revision N]

The YAML holds `defaults` (manufacturer, estimate_note) and `parts`, each with partNumber,
description, size [x, y, z] mm, source, mountingNotes and ports (id, name, kind, partNumber,
notes); manufacturer falls back to the default. A size whose source does not cite a document
gets the estimate note appended to its source, so the app shows it as an estimate.

A part already in the library with the same part number is replaced. If it changed, its old
version goes into the seed history under --revision (required then): a user library still
holding that old version gets the new one (libraryStore::withSeedUpdates). Bump kSeedRevision in
src/app/LibraryStore.cpp to that revision so existing libraries pick the change up.

`withdrawn` lists part numbers to take out of the seed. Their last versions go into the history
too, so a user library holding one unchanged drops it; a copy the user edited stays theirs.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[2]
KINDS = {"connector", "vacuum", "service", "other"}


def to_part(entry: dict, defaults: dict) -> dict:
    for key in ("partNumber", "description", "size", "source", "ports"):
        if key not in entry:
            raise SystemExit(f"{entry.get('partNumber', '?')}: missing {key}")
    size = [float(v) for v in entry["size"]]
    if len(size) != 3 or min(size) <= 0:
        raise SystemExit(f"{entry['partNumber']}: size must be three positive numbers (mm)")
    source = " ".join(str(entry["source"]).split())
    note = defaults.get("estimate_note")
    if note and entry.get("sizeFromDocument") is not True and note not in source:
        source = f"{source} {note}"
    part = {
        "partNumber": entry["partNumber"],
        "manufacturer": entry.get("manufacturer", defaults.get("manufacturer", "")),
        "description": " ".join(str(entry["description"]).split()),
        "size": [int(v) if v == int(v) else v for v in size],
        "source": source,
        "ports": [],
    }
    if entry.get("mountingNotes"):
        part["mountingNotes"] = " ".join(str(entry["mountingNotes"]).split())
    ids = set()
    for p in entry["ports"]:
        if not p.get("id") or p["id"] in ids:
            raise SystemExit(f"{entry['partNumber']}: port ids must be present and unique")
        ids.add(p["id"])
        kind = p.get("kind", "connector")
        if kind not in KINDS:
            raise SystemExit(f"{entry['partNumber']}: port {p['id']} kind {kind!r} is not one of {sorted(KINDS)}")
        port = {"id": p["id"], "name": p.get("name", p["id"]), "kind": kind}
        for key in ("partNumber", "notes"):
            if p.get(key):
                port[key] = " ".join(str(p[key]).split())
        part["ports"].append(port)
    return part


def dumps(obj, sort_keys=True) -> str:
    """The library files' own layout: two-space indent, UTF-8; library.json sorts its keys,
    seed-history.json keeps its order."""
    return json.dumps(obj, indent=2, sort_keys=sort_keys, ensure_ascii=False) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("parts", type=Path)
    ap.add_argument("--library", type=Path, default=ROOT / "resources/default-library/library.json")
    ap.add_argument("--history", type=Path, default=ROOT / "resources/default-library/seed-history.json")
    ap.add_argument("--revision", type=int, help="seed revision to file replaced parts under")
    args = ap.parse_args(argv)

    spec = yaml.safe_load(args.parts.read_text())
    defaults = spec.get("defaults", {})
    new = [to_part(e, defaults) for e in spec["parts"]]
    numbers = [p["partNumber"] for p in new]
    if len(numbers) != len(set(numbers)):
        raise SystemExit("duplicate part numbers in " + str(args.parts))
    withdrawn = list(spec.get("withdrawn") or [])
    if set(withdrawn) & set(numbers):
        raise SystemExit("parts both listed and withdrawn: " + ", ".join(sorted(set(withdrawn) & set(numbers))))

    library = json.loads(args.library.read_text())
    retired, added, replaced, removed = [], 0, 0, 0
    kept = []
    for part in library.get("componentParts", []):
        if part["partNumber"] in withdrawn:
            retired.append(part)
            removed += 1
        else:
            kept.append(part)
    if removed:
        library["componentParts"] = kept
    have = {p["partNumber"]: i for i, p in enumerate(library.get("componentParts", []))}
    for part in new:
        i = have.get(part["partNumber"])
        if i is None:
            library.setdefault("componentParts", []).append(part)
            added += 1
        elif library["componentParts"][i] != part:
            retired.append(library["componentParts"][i])
            library["componentParts"][i] = part
            replaced += 1
    if retired:
        if args.revision is None:
            raise SystemExit(f"{len(retired)} parts changed or withdrawn: give --revision to file their old versions")
        history = json.loads(args.history.read_text())
        versions = history.setdefault("versions", [])
        slot = next((v for v in versions if v.get("seedRevision") == args.revision), None)
        if slot is None:
            slot = {"seedRevision": args.revision, "componentParts": []}
            versions.append(slot)
        slot["componentParts"].extend(retired)
        args.history.write_text(dumps(history, sort_keys=False))
    args.library.write_text(dumps(library))
    print(f"{args.library}: {added} added, {replaced} replaced, {removed} withdrawn, "
          f"{len(new) - added - replaced} unchanged")
    if added or replaced or removed:
        print("bump kSeedRevision in src/app/LibraryStore.cpp so existing user libraries get them")


if __name__ == "__main__":
    sys.exit(main())
