#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""wireviz2tbh: turn WireViz YAML sheets into a Twisted Builds Harness Designer file (.tbh).

WireViz is the connectivity source of truth (connectors, pins, wires, shields). A small
topology file adds what WireViz has no model for: branch points and segments of the loom.
The result is one .tbh (schema 4) with one schematic sheet per WireViz file, cables for
shielded / twisted groups, and a layout ready for measured segment lengths.

    python3 wireviz2tbh.py --prepend common.yml 01.yml 02.yml 03.yml \
        --topology topology.yml --name "My harness" -o harness.tbh

Ids are derived from WireViz designators (uuid5), so re-running on edited YAML keeps the ids
of unchanged items and the extracted JSON diffs cleanly.

Conventions read from the WireViz data:
  * style: simple connectors become splices or free ends, by `type`:
      "Splice ..."         -> splice
      "Ring terminal ..."  -> free end, ringTerminal
      "Eyelet ..."         -> free end, eyelet
      "Bare ..."           -> free end, bare
      anything else        -> free end, flyingLead
    "(ground)", "(chassis)" or "(power)" in the type sets the schematic symbol.
  * A cable that is not `category: bundle` becomes a cable entity when it is shielded or
    its `type` contains "twist". "bought" in the type marks a bought cable.
  * A shield connection ('s') becomes the cable's shield wire; an end left open becomes a
    bare free end placed at the far end of the cable in the layout.
  * Wire names come from `wirelabels`; circuit ids are numbered C001, C002, ... in file order.
"""
from __future__ import annotations

import argparse
import contextlib
import datetime as dt
import io
import json
import sys
import uuid
import zipfile
from pathlib import Path

import yaml

try:
    from wireviz import wireviz
    from wireviz.wv_colors import _color_hex
except ImportError:  # pragma: no cover
    sys.exit("wireviz2tbh needs WireViz (pip install wireviz, or install it from its GitHub source).")

SCHEMA_VERSION = 4
APP_VERSION = "0.1.1"
NAMESPACE = uuid.UUID("6f1c1b8e-0d6a-4c1e-9a43-7a2f3c1e5b10")
IN_TO_MM = 25.4

# WireViz two-letter codes -> Harness Designer standard codes (src/app/ui/WireColors.cpp).
WV_TO_TBH = {
    "BK": "BLK", "BN": "BRN", "RD": "RED", "OG": "ORN", "YE": "YEL", "GN": "GRN",
    "BU": "BLU", "VT": "VIO", "GY": "GRY", "WH": "WHT", "PK": "PNK", "BG": "TAN",
    "LB": "LT BLU", "OL": "DK GRN",
}

DEFAULT_SETTINGS = {
    "lengthRoundingIncrementMm": 1,
    "packingFactor": 0.7,
    "serviceLoopPercent": 0,
    "sleevingDiameterMarginPercent": 10,
    "stripAllowanceMm": {"pin": 6, "ringTerminal": 8.5},
    "twistTakeUpPercent": 5,
    "wasteFactorSleevingPercent": 5,
    "wasteFactorWirePercent": 5,
}


def sid(*parts) -> str:
    """Stable id from a path of names."""
    return str(uuid.uuid5(NAMESPACE, "/".join(str(p) for p in parts)))


def tbh_color(code: str) -> str:
    if not code:
        return ""
    code = code.upper()
    if code in WV_TO_TBH:
        return WV_TO_TBH[code]
    if code in _color_hex:
        return _color_hex[code]
    return code


def split_color(color) -> tuple[str, str]:
    """'WHGN' -> ('WHT', 'GRN'). Only base + first stripe are kept."""
    if not color:
        return "", ""
    color = str(color)
    chunks = [color[i:i + 2] for i in range(0, len(color), 2)]
    base = tbh_color(chunks[0])
    stripe = tbh_color(chunks[1]) if len(chunks) > 1 else ""
    return base, stripe


def symbol_of(type_text: str) -> str | None:
    t = type_text.lower()
    if "(chassis" in t:
        return "chassisGround"
    if "(ground)" in t:
        return "ground"
    if "(power)" in t:
        return "power"
    return None


def classify(connector) -> tuple[str, str | None]:
    """Return (kind, freeEndKind) for a WireViz connector."""
    if getattr(connector, "style", None) != "simple":
        return "connector", None
    t = (connector.type or "").lower()
    if "splice" in t:
        return "splice", None
    if "ring" in t:
        return "free", "ringTerminal"
    if "eyelet" in t:
        return "free", "eyelet"
    if "bare" in t:
        return "free", "bare"
    return "free", "flyingLead"


def gauge_of(cable) -> dict:
    """WireViz keeps the parsed gauge as text ("20"); the .tbh needs a number."""
    unit = (cable.gauge_unit or "").upper()
    if cable.gauge is None:
        return {"system": "awg", "value": 0}
    try:
        value = float(cable.gauge)
    except (TypeError, ValueError):
        raise SystemExit(f"{cable.name}: gauge {cable.gauge!r} is not a number")
    value = int(value) if value.is_integer() else value
    return {"system": "awg" if "AWG" in unit else "mm2", "value": value}


class Bridge:
    def __init__(self, name: str, description: str = "", revision: str = "", part_number: str = ""):
        self.harness = {
            "author": "",
            "description": description,
            "name": name,
            "partNumber": part_number,
            "revision": revision,
            "settings": dict(DEFAULT_SETTINGS),
            "units": "in",
        }
        self.items: dict[str, dict] = {}        # designator -> {kind, id, ...}
        self.connectors: dict[str, dict] = {}
        self.splices: dict[str, dict] = {}
        self.free_ends: dict[str, dict] = {}
        self.wires: dict[tuple, dict] = {}       # (cable, port) -> wire
        self.cables: dict[str, dict] = {}
        self.sheets: list[dict] = []
        self.sheet_members: dict[str, list[str]] = {}   # designator -> sheet ids, home first
        self.cable_meta: dict[str, object] = {}
        self.warnings: list[str] = []
        self._circuit = 0
        self._current_sheet = "sheet1"

    # ---------------------------------------------------------------- reading sheets
    def add_sheet(self, yaml_text: str, sheet_name: str) -> None:
        sheet_id = f"sheet{len(self.sheets) + 1}"
        self._current_sheet = sheet_id
        # Shared definitions make WireViz warn about every part a sheet doesn't use; drop that.
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            h = wireviz.parse(yaml_text, return_types="harness")
        for line in buf.getvalue().splitlines():
            if line.strip() and "not referenced" not in line and not line.isupper() \
                    and not all(part.strip().replace("_", "").replace("-", "").isalnum()
                                for part in line.split(",")):
                print(line)
        title = h.metadata.get("title") if hasattr(h.metadata, "get") else None
        self.sheets.append({"id": sheet_id, "name": str(title or sheet_name)})
        for name, conn in h.connectors.items():
            self._add_item(name, conn)
            self.sheet_members.setdefault(name, [])
            if sheet_id not in self.sheet_members[name]:
                self.sheet_members[name].append(sheet_id)
        for cname, cable in h.cables.items():
            self.cable_meta[cname] = cable
            self._add_cable_wires(cname, cable)

    def _add_item(self, name: str, conn) -> None:
        kind, fe_kind = classify(conn)
        if name in self.items:
            if self.items[name]["kind"] != kind:
                raise SystemExit(f"{name}: defined as {self.items[name]['kind']} and {kind} in different sheets")
            return
        type_text = conn.type or ""
        subtype = conn.subtype or ""
        item = {"kind": kind, "id": sid("item", name), "name": name, "type": type_text, "subtype": subtype}
        self.items[name] = item
        # Splices and free ends show their subtype (what WireViz draws); connectors their designator.
        label = subtype if subtype and kind != "connector" else name
        part_ref = str(conn.pn or "")          # library key for harness_checks.py
        part_number = str(conn.mpn or "")      # manufacturer part number
        if kind == "connector":
            pins = []
            labels = list(conn.pinlabels or [])
            for i, pin in enumerate(conn.pins):
                pins.append({
                    "circuitText": str(labels[i]) if i < len(labels) and labels[i] is not None else "",
                    "id": sid("pin", name, pin),
                    "isCavityPlug": False,
                    "label": str(pin),
                    "notes": "",
                    "plugPartNumber": "",
                    "sealPartNumber": "",
                    "terminalPartNumber": "",
                })
            desc = type_text + (f", {subtype}" if subtype else "")
            self.connectors[name] = {
                "backshellPartNumber": "",
                "description": desc,
                "gender": "female" if "female" in subtype.lower() else "none",
                "id": item["id"],
                "label": name,
                "manufacturer": conn.manufacturer or "",
                "notes": str(conn.notes or ""),
                "partNumber": part_number,
                "pins": pins,
            }
            if part_ref:
                self.connectors[name]["partRef"] = part_ref
        elif kind == "splice":
            s = {"id": item["id"], "label": label, "partNumber": part_number}
            if part_ref:
                s["partRef"] = part_ref
            sym = symbol_of(type_text)
            if sym:
                s["symbol"] = sym
            self.splices[name] = s
        else:
            f = {"id": item["id"], "kind": fe_kind, "label": label, "terminalPartNumber": part_number}
            if part_ref:
                f["partRef"] = part_ref
            sym = symbol_of(type_text)
            if sym:
                f["symbol"] = sym
            self.free_ends[name] = f

    def _end(self, name: str, pin) -> dict:
        item = self.items[name]
        if item["kind"] == "connector":
            return {"type": "pin", "connectorId": item["id"], "pinId": sid("pin", name, pin)}
        if item["kind"] == "splice":
            return {"type": "splice", "spliceId": item["id"]}
        return {"type": "free", "freeEndId": item["id"]}

    def _open_end(self, cname: str, port, side: str) -> dict:
        key = f"{cname}:{port}:{side}"
        if key not in self.free_ends:
            label = f"{cname} shield, cut back" if port == "s" else f"{cname} wire {port}, open end"
            fid = sid("open", cname, port, side)
            self.free_ends[key] = {"id": fid, "kind": "bare", "label": label, "terminalPartNumber": ""}
            self.items[key] = {"kind": "free", "id": fid, "name": key, "type": "Bare", "subtype": "",
                               "openOf": cname}
            self.sheet_members[key] = [self._current_sheet]
        return {"type": "free", "freeEndId": self.free_ends[key]["id"]}

    def _add_cable_wires(self, cname: str, cable) -> None:
        by_port: dict[object, dict] = {}
        for c in cable.connections:
            ends = by_port.setdefault(c.via_port, {"A": None, "B": None})
            for side, nm, pin in (("A", c.from_name, c.from_pin), ("B", c.to_name, c.to_pin)):
                if nm is None:
                    continue
                if ends[side] and ends[side] != (nm, pin):
                    raise SystemExit(f"{cname} wire {c.via_port}: two different {side} ends "
                                     f"({ends[side]} and {(nm, pin)}). Split it into two wires.")
                ends[side] = (nm, pin)
        labels = list(cable.wirelabels or [])
        colors = list(cable.colors or [])
        gauge = gauge_of(cable)
        for port in sorted(by_port, key=lambda p: (p == "s", str(p).zfill(4))):
            key = (cname, port)
            if key in self.wires:
                continue
            ends = by_port[port]
            end_a = self._end(*ends["A"]) if ends["A"] else self._open_end(cname, port, "A")
            end_b = self._end(*ends["B"]) if ends["B"] else self._open_end(cname, port, "B")
            if port == "s":
                name = f"{cname} shield"
                base, stripe = ("GRY", "") if cable.shield is True else split_color(cable.shield)
            else:
                idx = int(port) - 1
                name = labels[idx] if idx < len(labels) and labels[idx] else f"{cname} wire {port}"
                base, stripe = split_color(colors[idx] if idx < len(colors) else "")
            self._circuit += 1
            self.wires[key] = {
                "baseColor": base,
                "circuitId": f"C{self._circuit:03d}",
                "endA": end_a,
                "endB": end_b,
                "gauge": gauge,
                "id": sid("wire", cname, port),
                "name": name,
                "routeSegmentIds": [],
                "stripeColor": stripe,
                "wireTypeId": "",
            }
            self.wires[key]["_ends"] = (ends["A"], ends["B"])
        # cable entity for shielded / twisted, non-bundle cables
        ctype = (cable.type or "").lower()
        if cable.category != "bundle" and (cable.shield or "twist" in ctype):
            conductors = [self.wires[(cname, p)]["id"] for p in sorted(by_port, key=lambda p: str(p).zfill(4))
                          if p != "s" and (cname, p) in self.wires]
            if len(conductors) < 2:
                self.warnings.append(f"{cname}: fewer than two connected conductors, no cable made")
                return
            shield = self.wires.get((cname, "s"))
            self.cables[cname] = {
                "id": sid("cable", cname),
                "label": cname,
                "wireIds": conductors,
                "twisted": "twist" in ctype,
                "shieldWireId": shield["id"] if shield else "",
                "source": "bought" if "bought" in ctype else "built",
                "partNumber": str(cable.mpn or cable.pn or ""),
                "shieldPartNumber": "",
                "notes": str(cable.notes or ""),
            }

    # ---------------------------------------------------------------- layout
    def build_layout(self, topo: dict) -> dict:
        units = topo.get("units", "in")
        scale = IN_TO_MM if units == "in" else 1.0
        nodes, segments, notes = [], [], []
        node_of: dict[str, str] = {}
        pos: dict[str, tuple[float, float]] = {}
        for bname, b in (topo.get("branches") or {}).items():
            nid = sid("node", "branch", bname)
            node_of[bname] = nid
            pos[bname] = (float(b.get("x", 0)), float(b.get("y", 0)))
            nodes.append({"id": nid, "position": {"x": pos[bname][0], "y": pos[bname][1]},
                          "refId": "", "type": "branch"})

        def node_type(item):
            if item["kind"] == "connector":
                return "connector"
            if item["kind"] == "splice":
                return "splice"
            fe = self.free_ends[item["name"]]
            return "eyelet" if fe["kind"] in ("eyelet", "ringTerminal") else "flyingLead"

        zone_of = {bname: (b.get("zone") or "") for bname, b in (topo.get("branches") or {}).items()}

        def add_segment(a, b, length, label="", zone=""):
            seg = {"id": sid("seg", a, b), "label": label, "lengthMm": round(length * scale, 3),
                   "nodeA": node_of[a], "nodeB": node_of[b], "sleevingCoverage": "full", "sleevingId": ""}
            if zone:
                seg["zone"] = zone   # extra key, kept by Harness Designer; read by harness_checks.py
            segments.append(seg)

        for seg in topo.get("segments") or []:
            for end in (seg["a"], seg["b"]):
                if end not in node_of:
                    raise SystemExit(f"topology: segment end {end} is not a branch")
            add_segment(seg["a"], seg["b"], float(seg.get("length", 0)), seg.get("label", ""),
                        seg.get("zone") or zone_of.get(seg["b"], ""))

        lengths = topo.get("itemLengths") or {}
        for bname, members in (topo.get("attach") or {}).items():
            if bname not in node_of:
                raise SystemExit(f"topology: attach target {bname} is not a branch")
            bx, by = pos[bname]
            for k, name in enumerate(members):
                if name not in self.items:
                    self.warnings.append(f"topology: {name} is not used in any sheet; skipped")
                    continue
                item = self.items[name]
                nid = sid("node", name)
                node_of[name] = nid
                dx = 140 + 40 * (k % 3)
                dy = (k - (len(members) - 1) / 2) * 70
                side = (topo.get("side") or {}).get(bname, 1)
                pos[name] = (bx + side * dx, by + dy)
                nodes.append({"id": nid, "position": {"x": pos[name][0], "y": pos[name][1]},
                              "refId": item["id"], "type": node_type(item)})
                add_segment(bname, name, float(lengths.get(name, 0)), zone=zone_of.get(bname, ""))

        # open ends (e.g. a shield cut back at the sensor): place them at the cable's far item
        for key, item in list(self.items.items()):
            if "openOf" not in item or key in node_of:
                continue
            cname = item["openOf"]
            # the far end is the item most of the cable's conductors share, other than the
            # item the open wire itself is connected to
            own = {e[0] for (cn, p), w in self.wires.items() if cn == cname and p == "s"
                   for e in w["_ends"] if e}
            counts: dict[str, int] = {}
            for (cn, port), w in self.wires.items():
                if cn != cname or port == "s":
                    continue
                for e in w["_ends"]:
                    if e and e[0] in node_of and e[0] not in own:
                        counts[e[0]] = counts.get(e[0], 0) + 1
            anchor = max(counts, key=counts.get) if counts else None
            if anchor is None:
                self.warnings.append(f"layout: no place found for {key}")
                continue
            nid = sid("node", key)
            node_of[key] = nid
            ax, ay = pos[anchor]
            nodes.append({"id": nid, "position": {"x": ax + 60, "y": ay + 40},
                          "refId": item["id"], "type": "flyingLead"})
            add_segment(anchor, key, 0, "shield cut-back", zone=next(
                (sg.get("zone", "") for sg in segments if sg["nodeB"] == node_of[anchor]), ""))

        for i, n in enumerate(topo.get("notes") or []):
            notes.append({"id": sid("layoutnote", i), "position": {"x": n.get("x", 0), "y": n.get("y", 0)},
                          "text": n["text"]})
        for name, item in self.items.items():
            if name not in node_of and "openOf" not in item:
                self.warnings.append(f"layout: {name} has no node; its wires stay unrouted")
        return {"nodes": nodes, "segments": segments, "notes": notes}

    # ---------------------------------------------------------------- schematic
    def build_schematic(self) -> dict:
        placements = {}
        cursor: dict[tuple[str, int], float] = {}
        # four columns per sheet: big connectors | splices | free ends | small connectors
        col_x = [-900, -300, 150, 600]

        def col_of(item):
            if item["kind"] == "connector":
                return 0 if len(self.connectors[item["name"]]["pins"]) > 8 else 3
            return 1 if item["kind"] == "splice" else 2

        def height(item):
            if item["kind"] == "connector":
                return 60 + 22 * len(self.connectors[item["name"]]["pins"])
            return 70

        for name, sheets in self.sheet_members.items():
            item = self.items[name]
            col = col_of(item)
            spots = {}
            for sh in sheets:
                y = cursor.get((sh, col), -700.0)
                spots[sh] = (col_x[col], y)
                cursor[(sh, col)] = y + height(item) + 30
            home = sheets[0]
            p = {"collapsed": False, "maxVisibleRows": 0, "x": spots[home][0], "y": spots[home][1]}
            if home != "sheet1":
                p["sheet"] = home
            also = {sh: {"x": spots[sh][0], "y": spots[sh][1]} for sh in sheets[1:]}
            if also:
                p["alsoOn"] = also
            placements[item["id"]] = p
        return {"placements": placements, "sheets": self.sheets, "notes": []}

    # ---------------------------------------------------------------- output
    def entries(self, topo: dict | None) -> dict[str, object]:
        now = dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.000Z")
        wires = []
        for w in self.wires.values():
            w = {k: v for k, v in w.items() if not k.startswith("_")}
            wires.append(w)
        out = {
            "manifest.json": {"appVersion": APP_VERSION, "createdAt": now, "modifiedAt": now,
                              "schemaVersion": SCHEMA_VERSION},
            "harness.json": self.harness,
            "connectors.json": list(self.connectors.values()),
            "wires.json": wires,
            "cables.json": list(self.cables.values()),
            "splices.json": list(self.splices.values()),
            "freeEnds.json": list(self.free_ends.values()),
            "schematic.json": self.build_schematic(),
        }
        if topo:
            out["layout.json"] = self.build_layout(topo)
        return out

    def write(self, path: Path, topo: dict | None) -> dict[str, object]:
        entries = self.entries(topo)
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            for name, doc in entries.items():
                z.writestr(name, json.dumps(doc, indent=4, sort_keys=True, ensure_ascii=False) + "\n")
        return entries


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("sheets", nargs="+", type=Path, help="WireViz YAML files, one schematic sheet each")
    ap.add_argument("-p", "--prepend", action="append", type=Path, default=[],
                    help="YAML prepended to every sheet (shared connectors and cables), like wireviz -p")
    ap.add_argument("-t", "--topology", type=Path, help="loom topology YAML (branches, segments, attach)")
    ap.add_argument("-o", "--output", type=Path, required=True, help="output .tbh file")
    ap.add_argument("--name", default="Harness")
    ap.add_argument("--description", default="")
    ap.add_argument("--revision", default="")
    ap.add_argument("--part-number", default="")
    args = ap.parse_args(argv)

    prefix = "".join(p.read_text() + "\n" for p in args.prepend)
    bridge = Bridge(args.name, args.description, args.revision, args.part_number)
    for sheet in args.sheets:
        bridge.add_sheet(prefix + sheet.read_text(), sheet.stem)
    topo = yaml.safe_load(args.topology.read_text()) if args.topology else None
    entries = bridge.write(args.output, topo)

    print(f"{args.output}: {len(entries['connectors.json'])} connectors, {len(entries['wires.json'])} wires, "
          f"{len(entries['cables.json'])} cables, {len(entries['splices.json'])} splices, "
          f"{len(entries['freeEnds.json'])} free ends, {len(bridge.sheets)} sheets")
    if "layout.json" in entries:
        lay = entries["layout.json"]
        print(f"  layout: {len(lay['nodes'])} nodes, {len(lay['segments'])} segments")
    for w in bridge.warnings:
        print("  warning:", w)
    return 0


if __name__ == "__main__":
    sys.exit(main())
