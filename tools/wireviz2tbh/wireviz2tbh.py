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
  * Wire type: a wire type named in the cable's `type` (any name or generic name a wire family in
    tables.yml lists, e.g. "TXL", "M22759/16", "Tefzel"), else --wire-type. Each wire type used is
    written to the file's library (library.json) and the wires point to it by wireTypeId.
"""
from __future__ import annotations

import argparse
import contextlib
import datetime as dt
import io
import json
import math
import re
from collections import defaultdict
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
HERE = Path(__file__).resolve().parent
# The app's parts library: the topology's vehicle block makes components from its componentParts.
COMPONENT_LIBRARY = HERE.parent.parent / "resources" / "default-library" / "library.json"


# ---------------------------------------------------------------- vehicle geometry
# As src/core/calc/VehicleFit.cpp (componentAxes, componentCenterOn, faceAxes,
# componentPortPoints), so seeded port points land where the app puts them.
def _v(a, b, k=1.0):
    return tuple(x + k * y for x, y in zip(a, b))


def _dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _unit(a):
    n = math.sqrt(_dot(a, a))
    return tuple(x / n for x in a) if n > 0 else (0.0, 0.0, 1.0)


def _tidy(a):
    return [round(x, 1) + 0.0 for x in a]   # + 0.0: no "-0.0" in the file


def component_axes(up, turn_deg):
    z = _unit(up)
    ref = (1.0, 0.0, 0.0)
    for cand in ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)):
        if abs(_dot(cand, z)) < 0.7:
            ref = cand
            break
    x = _unit(_v(ref, z, -_dot(ref, z)))
    y = _cross(z, x)
    a = math.radians(turn_deg)
    tx = _v(tuple(c * math.cos(a) for c in x), y, math.sin(a))
    return [tx, _cross(z, tx), z]


# face -> (outward axis, sign, across axis, up axis)
FACE_AXES = {"end": (0, 1, 1, 2), "otherEnd": (0, -1, 1, 2), "side": (1, 1, 0, 2),
             "otherSide": (1, -1, 0, 2), "top": (2, 1, 0, 1), "bottom": (2, -1, 0, 1)}


def component_port_points(center, axes, size, ports):
    half = [v / 2 for v in size]
    spread: dict[str, list[int]] = defaultdict(list)
    for i, p in enumerate(ports):
        if p.get("acrossMm") is None:
            spread[p.get("face", "end")].append(i)
    out = []
    for i, p in enumerate(ports):
        face = p.get("face", "end")
        o, sign, ac, up = FACE_AXES[face]
        at = _v(center, axes[o], sign * half[o])
        if p.get("acrossMm") is not None:
            across = float(p["acrossMm"])
        else:
            group = spread[face]
            across = ((group.index(i) + 0.5) / len(group) - 0.5) * 2 * half[ac]
        at = _v(at, axes[ac], across)
        out.append(_v(at, axes[up], float(p.get("upMm") or 0)))
    return out


def wire_type_names(tables_path: Path = HERE / "tables.yml") -> list[str]:
    """Wire type names the checks can rate (tables.yml wire_families), longest first."""
    fams = (yaml.safe_load(tables_path.read_text()) or {}).get("wire_families", {})
    names = {n for f in fams.values() for n in [*f.get("names", []), *f.get("generic_names", [])]}
    return sorted(names, key=lambda n: (-len(n), n))


def wire_type_in(text: str, names: list[str]) -> str:
    """The first known wire type name in a cable's type text, as tables.yml writes it, or ""."""
    for n in names:
        if re.search(rf"(?<![A-Za-z0-9]){re.escape(n)}(?![A-Za-z0-9])", text or "", re.IGNORECASE):
            return n
    return ""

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
        self.wire_types: dict[str, dict] = {}   # wire type name -> library entry
        self.default_wire_type = ""
        self.known_wire_types = wire_type_names()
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
        wtype = wire_type_in(cable.type or "", self.known_wire_types) or self.default_wire_type
        wtype_id = ""
        if wtype:
            wtype_id = self.wire_types.setdefault(wtype, {
                "approximate": False, "id": sid("wiretype", wtype), "name": wtype, "outerDiameters": []})["id"]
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
                "wireTypeId": wtype_id,
            }
            self.wires[key]["_ends"] = (ends["A"], ends["B"])
            self.wires[key]["_sheet"] = self._current_sheet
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
        # The vehicle package the harness is for (resources/vehicles/<id>.json): the Vehicle view
        # opens on that body with the file.
        if topo.get("vehicle_package"):
            self.harness["vehiclePackage"] = str(topo["vehicle_package"])
        # Longest run between supports in the vehicle (harness setting), in the topology's units.
        if topo.get("max_support_spacing") is not None:
            spacing = float(topo["max_support_spacing"]) * scale
            if spacing <= 0:
                raise SystemExit("topology: max_support_spacing must be greater than 0")
            self.harness["settings"]["maxSupportSpacingMm"] = round(spacing, 1)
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
        layout = {"nodes": nodes, "segments": segments, "notes": notes}
        if topo.get("vehicle"):
            layout.update(self.seed_vehicle(topo["vehicle"], nodes, segments, node_of))
        return layout

    def seed_vehicle(self, veh: dict, nodes: list, segments: list, node_of: dict) -> dict:
        """First-estimate places in the vehicle (topology `vehicle:` block, package millimeters):
        components from the parts library with harness connectors in their ports, layout points,
        and route pins with a path through them. Everything placed is flagged vehicleEstimated
        until it is placed by hand or confirmed in the app."""
        node_by_id = {n["id"]: n for n in nodes}
        seg_by_id = {s["id"]: s for s in segments}
        placed: dict[str, list[float]] = {}   # node id -> position

        def place(name, at, flag=True):
            if name not in node_of:
                self.warnings.append(f"topology vehicle: {name} is not in the layout; not placed")
                return
            nid = node_of[name]
            node_by_id[nid]["vehicle"] = _tidy(at)
            if flag:
                node_by_id[nid]["vehicleEstimated"] = True
            placed[nid] = node_by_id[nid]["vehicle"]

        def vec(value, what):
            if not (isinstance(value, list) and len(value) == 3 and all(isinstance(v, (int, float)) for v in value)):
                raise SystemExit(f"topology vehicle: {what} must be [x, y, z] in millimeters")
            return tuple(float(v) for v in value)

        components = []
        library = None
        for key, c in (veh.get("components") or {}).items():
            if library is None:
                library = {p["partNumber"]: p for p in json.loads(COMPONENT_LIBRARY.read_text())["componentParts"]}
            part = library.get(c.get("part"))
            if part is None:
                raise SystemExit(f"topology vehicle: component {key}: no library part {c.get('part')!r}")
            normal = _unit(vec(c.get("normal", [0, 0, 1]), f"component {key} normal"))
            turn = float(c.get("turn", 0))
            size = [float(v) for v in part["size"]]
            center = _v(vec(c["at"], f"component {key} at"), normal, size[2] / 2)
            ports = [dict(p) for p in part.get("ports", [])]
            plugs = c.get("ports") or {}
            port_ids = {p["id"] for p in ports}
            for pid, conn in plugs.items():
                if pid not in port_ids:
                    raise SystemExit(f"topology vehicle: component {key}: part {part['partNumber']} has no port {pid}")
                item = self.items.get(conn)
                if item and item["kind"] != "connector":
                    raise SystemExit(f"topology vehicle: component {key}: {conn} is not a connector")
                if not item:
                    self.warnings.append(f"topology vehicle: component {key}: {conn} is not used in any "
                                         "sheet; its port is left empty")
            for p, at in zip(ports, component_port_points(center, component_axes(normal, turn), size, ports)):
                if p["id"] in plugs and plugs[p["id"]] in self.items:
                    p["connectorId"] = self.items[plugs[p["id"]]]["id"]
                    place(plugs[p["id"]], at, flag=False)   # follows the component, which is flagged
            comp = {"id": sid("component", key), "name": str(c.get("name") or part["partNumber"]),
                    "partNumber": part["partNumber"], "manufacturer": part.get("manufacturer", ""),
                    "size": size, "sizeSource": part.get("source", ""),
                    "ports": ports, "mountingNotes": part.get("mountingNotes", ""),
                    "vehicle": _tidy(center), "up": _tidy(normal), "turnDeg": turn,
                    "notes": str(c.get("notes") or "").strip(), "vehicleEstimated": True}
            if part.get("flangeLengthMm") is not None:
                comp["flangeLengthMm"] = part["flangeLengthMm"]
            if part.get("sizeConfirmed"):
                comp["sizeConfirmed"] = True
            components.append(comp)

        for name, at in (veh.get("points") or {}).items():
            place(name, vec(at, f"point {name}"))

        # An item given no place goes where the point it hangs off is: items at their branch,
        # shield cut-backs at their item. Branches are only placed by hand.
        changed = True
        while changed:
            changed = False
            for s in segments:
                for a, b in ((s["nodeA"], s["nodeB"]), (s["nodeB"], s["nodeA"])):
                    if b in placed or a not in placed or node_by_id[b]["type"] == "branch":
                        continue
                    node_by_id[b]["vehicle"] = list(placed[a])
                    node_by_id[b]["vehicleEstimated"] = True
                    placed[b] = node_by_id[b]["vehicle"]
                    changed = True

        accessories = []
        for r in veh.get("routes") or []:
            a, b = r.get("a"), r.get("b")
            if a not in node_of or b not in node_of:
                raise SystemExit(f"topology vehicle: route {a}-{b}: both ends must be branches or items")
            seg = seg_by_id.get(sid("seg", a, b)) or seg_by_id.get(sid("seg", b, a))
            if seg is None:
                raise SystemExit(f"topology vehicle: route {a}-{b}: no such segment")
            if r.get("grommets"):
                seg["grommetPanels"] = [str(g) for g in r["grommets"]]
            pins = r.get("pins") or []
            if not pins:
                continue
            if seg["nodeA"] not in placed or seg["nodeB"] not in placed:
                raise SystemExit(f"topology vehicle: route {a}-{b}: place both ends to pin it")
            stops = [vec(p["at"], f"route {a}-{b} pin") for p in pins]
            if seg["nodeA"] != node_of[a]:   # listed from the segment's B end
                stops.reverse()
                pins = list(reversed(pins))
            seg["vehiclePath"] = [_tidy(p) for p in stops]
            run = [tuple(placed[seg["nodeA"]])] + stops
            along = 0.0
            for k, p in enumerate(pins):
                along += math.dist(run[k], run[k + 1])
                accessories.append({"id": sid("pin", a, b, k), "kind": "pin", "segmentId": seg["id"],
                                    "offsetMm": round(along, 1), "text": "", "partNumber": "",
                                    "coverSleevingId": "", "coverLengthMm": 0,
                                    "notes": str(p.get("note") or "").strip(),
                                    "vehicle": _tidy(stops[k]), "panel": str(p.get("panel") or "")})
        out = {}
        if components:
            out["components"] = components
        if accessories:
            out["accessories"] = accessories
        return out

    # ---------------------------------------------------------------- schematic
    def build_schematic(self) -> dict:
        if getattr(self, "quick_schematic", False):
            # Items placed, each wire on its own sheet, run positions left to the app: for
            # checks and tests that do not look at the drawing.
            placements = self._place_items({})
            for w in self.wires.values():
                placements[w["id"] + "#sheet"] = {"collapsed": False, "maxVisibleRows": 0,
                                                  "sheet": w["_sheet"], "x": 0.0, "y": 0.0}
            return {"placements": placements, "sheets": self.sheets, "notes": []}
        # Place, route the wire runs, then push down any splice or free end that a wire still
        # crosses (and the items below it in its column), and repeat while that helps.
        gaps: dict[tuple[str, str], float] = defaultdict(float)
        best = None
        for _ in range(40):
            placements = self._place_items(gaps)
            self._route_wires(placements)
            stats = self.route_stats
            bad = stats["crossings"] + stats["conflicts"]
            if best is None or bad < best[1]["crossings"] + best[1]["conflicts"]:
                best = (placements, stats)
            if not bad:
                break
            for sheet, iid in self._items_to_push(stats):
                gaps[(sheet, iid)] += 40
        placements, self.route_stats = best
        return {"placements": placements, "sheets": self.sheets, "notes": []}

    # A splice or free end with two or more wires on one side gives each its own entry, 20 apart
    # (SpliceItem::kEntryPitch, SchematicScene::entryOrder): the dot becomes a bar, an eyelet
    # gets a bar across its lead's tip. Wires go on the side facing their other end, top to
    # bottom by where that end is (pin row, or item), then by "wire id/A|B".
    ENTRY_PITCH = 20

    @staticmethod
    def _item_of(end):
        return end.get("connectorId") or end.get("spliceId") or end.get("freeEndId")

    def _bar_half(self, item, col_x, col_of) -> float:
        """Half the bar of a splice or free end, from the columns its wires' other ends are in
        (sides only: rows are not known yet). Splice: the longer side; free end: likewise."""
        if item["kind"] == "connector":
            return 0.0
        x = col_x[col_of(item)]
        by_name = {it["id"]: it for it in self.items.values()}
        sides = {False: 0, True: 0}
        for w in self.wires.values():
            for end, other in ((w["endA"], w["endB"]), (w["endB"], w["endA"])):
                if self._item_of(end) != item["id"]:
                    continue
                o = by_name[self._item_of(other)]
                ox = col_x[col_of(o)] + (150 if o["kind"] == "connector" else 0)
                sides[ox >= x] += 1
        most = max(sides.values())
        return (most - 1) * self.ENTRY_PITCH / 2 if most >= 2 else 0.0

    def _items_to_push(self, stats) -> set:
        """Items to move down: those a wire still crosses, and the movable end of a wire that
        still touches another's line. Where two items each sit across a wire of the other's,
        pushing both keeps them tangled, so only the lower one moves."""
        push = set(stats["hit_items"])
        crossers = defaultdict(set)                # (sheet, crossed item) -> items at the crossing wires' ends
        for sheet, crossed, ends in stats["hits"]:
            crossers[(sheet, crossed)].update(ends)
        for (sheet, a), ends in crossers.items():
            for b in ends:
                if a in crossers.get((sheet, b), ()) and (sheet, a) in push and (sheet, b) in push:
                    upper = min((a, b), key=lambda i: (self._pos[(i, sheet)][1], i))
                    push.discard((sheet, upper))
        return push

    def _place_items(self, gaps) -> dict:
        placements = {}
        self._pos: dict[tuple[str, str], tuple[float, float]] = {}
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
            return 70 + 2 * self._bar_half(item, col_x, col_of)

        for name, sheets in self.sheet_members.items():
            item = self.items[name]
            col = col_of(item)
            spots = {}
            for sh in sheets:
                y = cursor.get((sh, col), -700.0) + gaps.get((sh, item["id"]), 0.0)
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
            for sh, xy in spots.items():
                self._pos[(item["id"], sh)] = xy
        return placements

    # Harness Designer draws a schematic wire out of each end, along one vertical run, and back;
    # the run sits halfway between the ends unless the file gives its x (placement keyed by the
    # wire id). Halfway lands on whatever column is in between, so pick each run's x here: no
    # crossing of other items where possible, apart from other runs, close to halfway. Geometry
    # mirrors src/app/schematic/SchematicItems (connector 300 wide, 46 header, 20 per row, 14
    # lead; free end lead 12 + 14; 16 straight out of each anchor).
    def _route_wires(self, placements: dict) -> None:
        pin_row = {}
        for c in self.connectors.values():
            for i, pin in enumerate(c["pins"]):
                pin_row[pin["id"]] = (c["id"], i, len(c["pins"]))
        kind_of = {it["id"]: it["kind"] for it in self.items.values()}
        rows_of = {c["id"]: len(c["pins"]) for c in self.connectors.values()}
        symbol_of = {x["id"]: x.get("symbol") for x in list(self.splices.values()) + list(self.free_ends.values())}

        # Entries on splices and free ends, per sheet: (item, sheet) -> {"wire/A": (right, index, count)}
        entries: dict[tuple[str, str], dict[str, tuple[bool, int, int]]] = {}
        bar: dict[tuple[str, str], tuple[int, int]] = {}

        def pin_y(end, sheet):
            iid = end["connectorId"]
            _, row, _ = pin_row[end["pinId"]]
            return self._pos[(iid, sheet)][1] + 46 + 20 * row + 10

        def far_point(end, sheet):
            iid = self._item_of(end)
            x, y = self._pos[(iid, sheet)]
            return (x + 150, pin_y(end, sheet)) if end["type"] == "pin" else (x, y)

        for sheet in {w["_sheet"] for w in self.wires.values()}:
            ends_at = defaultdict(list)
            for w in self.wires.values():
                if w["_sheet"] != sheet:
                    continue
                for tag, end, other in (("A", w["endA"], w["endB"]), ("B", w["endB"], w["endA"])):
                    iid = self._item_of(end)
                    if kind_of[iid] == "connector" or (iid, sheet) not in self._pos:
                        continue
                    if (self._item_of(other), sheet) not in self._pos:
                        continue
                    hx = self._pos[(iid, sheet)][0]
                    fx, fy = far_point(other, sheet)
                    ends_at[iid].append((fy, f'{w["id"]}/{tag}', fx >= hx))
            for iid, ends in ends_at.items():
                ends.sort(key=lambda e: (e[0], e[1]))
                left = [e[1] for e in ends if not e[2]]
                right = [e[1] for e in ends if e[2]]
                bar[(iid, sheet)] = (len(left), len(right))
                entries[(iid, sheet)] = {k: (side, i, len(lst)) for side, lst in ((False, left), (True, right))
                                         for i, k in enumerate(lst)}

        def bar_half(item_id, sheet, side=None):
            n_left, n_right = bar.get((item_id, sheet), (0, 0))
            most = max(n_left, n_right) if side is None else (n_right if side else n_left)
            return (most - 1) * self.ENTRY_PITCH / 2 if most >= 2 else 0.0

        def box(item_id, sheet):
            x, y = self._pos[(item_id, sheet)]
            k = kind_of[item_id]
            # SchematicItems bounding rects (label above, symbol below) plus 8 px clearance
            if k == "connector":
                return (x - 22, y - 8, x + 322, y + 54 + 20 * max(rows_of.get(item_id, 1), 1))
            sym = symbol_of.get(item_id) not in (None, "", "none")
            h = bar_half(item_id, sheet)
            if k == "splice":
                return (x - 68, y - 38 - h, x + 68, y + h + (39 if sym else 18))
            return (x - 68, y - 38 - h, x + 68, y + max(44 if sym else 24, h + 12))

        def ref(end, sheet):
            iid = end.get("connectorId") or end.get("spliceId") or end.get("freeEndId")
            x0, y0, x1, y1 = box(iid, sheet)
            if end["type"] == "pin":
                return iid, ((x0 + x1) / 2, (y0 + y1) / 2)
            return iid, self._pos[(iid, sheet)]

        def stub_end(end, sheet, towards, key=""):
            """(x, y) where the route leaves this end: past the lead and the 16 px straight run.
            `key` ("wire id/A") finds the end's own entry on a splice or free end bar."""
            iid, _ = ref(end, sheet)
            x, y = self._pos[(iid, sheet)]
            if end["type"] == "pin":
                _, row, _ = pin_row[end["pinId"]]
                right = towards[0] > x + 150
                return iid, ((x + 300 + 14 + 16) if right else (x - 14 - 16), y + 46 + 20 * row + 10)
            side, index, count = entries.get((iid, sheet), {}).get(key, (towards[0] >= x, 0, 1))
            if count >= 2:
                dy = (index - (count - 1) / 2) * self.ENTRY_PITCH
                tip = (6 + 1 + 14) if end["type"] == "splice" else (12 + 14)
                return iid, ((x + tip + 16) if side else (x - tip - 16), y + dy)
            if end["type"] == "splice":
                return iid, (x, y)                      # lead "Auto": from the dot, no straight run
            return iid, ((x + 26 + 16) if side else (x - 26 - 16), y)

        def crossings(legs, boxes, hit=None):
            n = 0
            for iid, (x0, y0, x1, y1) in boxes:
                for (ax, ay, bx, by) in legs:
                    lo_x, hi_x, lo_y, hi_y = min(ax, bx), max(ax, bx), min(ay, by), max(ay, by)
                    if lo_x < x1 and hi_x > x0 and lo_y < y1 and hi_y > y0:
                        n += 1
                        if hit is not None:
                            hit.append(iid)
                        break
            return n

        # No two wires' lines may touch or run on top of each other, whatever their circuits: a
        # +12 V run drawn through a ground eyelet reads as a short, and three wires on one line
        # read as one wire with false splices. Only legs leaving the same turn point (two wires
        # on one pin) may share a line, and legs leaving one item on opposite sides may meet
        # across it. Same rule as calc::untangleRuns in the app.

        self.route_stats = {"wires": 0, "default_crossings": 0, "crossings": 0, "conflicts": 0,
                            "left": [], "hit_items": set(), "hits": []}
        label_of = {it["id"]: it["name"] for it in self.items.values()}
        movable = lambda iid: kind_of[iid] != "connector"
        by_sheet = defaultdict(list)
        for w in self.wires.values():
            by_sheet[w["_sheet"]].append(w)
        for sheet, wires in by_sheet.items():
            items_here = [iid for (iid, sh) in self._pos if sh == sheet]
            boxes = {iid: box(iid, sheet) for iid in items_here}
            runs = []                                   # (x, y_lo, y_hi) vertical runs placed
            hlegs = []                                  # (y, x_lo, x_hi, turn point, item) horizontal legs placed
            jobs = []
            for w in wires:
                ia, ra = ref(w["endA"], sheet)
                ib, rb = ref(w["endB"], sheet)
                if (ia, sheet) not in self._pos or (ib, sheet) not in self._pos:
                    continue
                _, pa = stub_end(w["endA"], sheet, rb, f'{w["id"]}/A')
                _, pb = stub_end(w["endB"], sheet, ra, f'{w["id"]}/B')
                others = [(iid, b) for iid, b in boxes.items() if iid not in (ia, ib)]
                jobs.append((abs(pa[1] - pb[1]), w, pa, pb, others, (ia, ib)))
            for _, w, pa, pb, others, ends in sorted(jobs, key=lambda j: -j[0]):
                starts = ((pa, ends[0]), (pb, ends[1]))
                legs = lambda x: [(pa[0], pa[1], x, pa[1]), (x, pa[1], x, pb[1]), (x, pb[1], pb[0], pb[1])]
                ylo, yhi = sorted((pa[1], pb[1]))

                def conflicts(x):
                    """Places where this wire would touch or overlie another wire's line."""
                    bad = 0
                    for (rx, a, b) in runs:
                        if abs(rx - x) < 10 and a < yhi + 10 and b > ylo - 10:
                            bad += 1
                    for start, item in starts:
                        xlo, xhi = sorted((start[0], x))
                        for (y2, a, b, frm, other_item) in hlegs:
                            same_point = abs(frm[0] - start[0]) < 0.5 and abs(frm[1] - start[1]) < 0.5
                            across = other_item == item and (b <= xlo or a >= xhi)   # in and out of one item
                            if not same_point and not across and abs(y2 - start[1]) < 8 \
                                    and a < xhi + 80 and b > xlo - 80:
                                bad += 1
                    return bad

                mid = (pa[0] + pb[0]) / 2
                lo, hi = sorted((pa[0], pb[0]))
                best = None
                for x in range(int(lo // 10 * 10) - 200, int(hi // 10 * 10) + 210, 10):
                    cross, bad = crossings(legs(x), others), conflicts(x)
                    detour = max(0, lo - x, x - hi)
                    score = ((cross + bad) * 1000 + detour * 2 + abs(x - mid) * 0.01, x)
                    if best is None or score < best[0]:
                        best = (score, x, cross, bad)
                _, x, cross, bad = best
                if cross:
                    hit = []
                    crossings(legs(x), others, hit)
                    self.route_stats["left"].append(f'{w["name"]} ({sheet}) crosses {", ".join(label_of[i] for i in hit)}')
                    self.route_stats["hit_items"].update((sheet, i) for i in hit if movable(i))
                    self.route_stats["hits"] += [(sheet, i, ends) for i in hit]
                if bad:
                    self.route_stats["left"].append(f'{w["name"]} ({sheet}) touches another wire\'s line')
                    # move a splice or free end at either end; with connectors at both, the smaller
                    push = [i for i in ends if movable(i)] or [min(ends, key=lambda i: rows_of.get(i, 0))]
                    self.route_stats["hit_items"].update((sheet, i) for i in push)
                self.route_stats["wires"] += 1
                self.route_stats["crossings"] += cross
                self.route_stats["conflicts"] += bad
                self.route_stats["default_crossings"] += crossings(legs(mid), others)
                runs.append((x, ylo, yhi))
                for start, item in starts:
                    hlegs.append((start[1], *sorted((start[0], x)), start, item))
                placements[w["id"]] = {"collapsed": False, "maxVisibleRows": 0, "sheet": sheet,
                                       "x": float(x), "y": 0.0}
                # the sheet the wire is drawn on: where its connection set is
                placements[w["id"] + "#sheet"] = {"collapsed": False, "maxVisibleRows": 0, "sheet": sheet,
                                                  "x": 0.0, "y": 0.0}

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
        if self.wire_types:
            out["library.json"] = {"connectorParts": [], "pinParts": [], "sleevings": [],
                                   "wireTypes": sorted(self.wire_types.values(), key=lambda t: t["name"])}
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
    ap.add_argument("--quick-schematic", action="store_true",
                    help="skip choosing wire run positions (faster; the drawing may overlap)")
    ap.add_argument("--wire-type", default="",
                    help="wire type for cables whose WireViz type names none, e.g. TXL or M22759/16")
    args = ap.parse_args(argv)

    prefix = "".join(p.read_text() + "\n" for p in args.prepend)
    bridge = Bridge(args.name, args.description, args.revision, args.part_number)
    bridge.quick_schematic = args.quick_schematic
    bridge.default_wire_type = args.wire_type.strip()
    for sheet in args.sheets:
        bridge.add_sheet(prefix + sheet.read_text(), sheet.stem)
    topo = yaml.safe_load(args.topology.read_text()) if args.topology else None
    entries = bridge.write(args.output, topo)

    print(f"{args.output}: {len(entries['connectors.json'])} connectors, {len(entries['wires.json'])} wires, "
          f"{len(entries['cables.json'])} cables, {len(entries['splices.json'])} splices, "
          f"{len(entries['freeEnds.json'])} free ends, {len(bridge.sheets)} sheets")
    if bridge.wire_types:
        counts = defaultdict(int)
        for w in entries["wires.json"]:
            counts[w["wireTypeId"]] += 1
        print("  wire types: " + ", ".join(f"{t['name']} ({counts[t['id']]})"
                                           for t in sorted(bridge.wire_types.values(), key=lambda t: t["name"])))
    untyped = sum(1 for w in entries["wires.json"] if not w["wireTypeId"])
    if untyped:
        print(f"  {untyped} wires have no wire type (name one in the cable type or pass --wire-type)")
    if "layout.json" in entries:
        lay = entries["layout.json"]
        print(f"  layout: {len(lay['nodes'])} nodes, {len(lay['segments'])} segments")
    rs = getattr(bridge, "route_stats", None)
    if rs:
        print(f"  schematic: {rs['wires']} wire runs placed; wire legs crossing other items: "
              f"{rs['crossings']} (halfway default: {rs['default_crossings']}); lines touching another "
              f"wire: {rs['conflicts']}")
        for line in rs["left"]:
            print("    still crossing:", line)
    for w in bridge.warnings:
        print("  warning:", w)
    return 0


if __name__ == "__main__":
    sys.exit(main())
