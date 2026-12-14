#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""validate_tbh: check a .tbh file against the load rules of Harness Designer.

A Python port of the checks in src/core/io/HarnessJson.cpp (field types, enum values,
required ids) and checkIntegrity() (references, duplicates, cable and layout rules), plus
TbhFile.cpp's manifest checks. Use it where the Qt app cannot be built, e.g. in CI for
generated files. It does not replace opening the file in the app.

    python3 validate_tbh.py harness.tbh [more.tbh ...]
"""
from __future__ import annotations

import json
import sys
import zipfile

SUPPORTED_SCHEMA = 4
ENUMS = {
    "gender": {"none", "male", "female"},
    "gaugeSystem": {"awg", "mm2"},
    "freeEndKind": {"flyingLead", "eyelet", "ringTerminal", "bare", "cut"},
    "symbol": {"none", "ground", "chassisGround", "power"},
    "source": {"built", "bought"},
    "lead": {"auto", "left", "right"},
    "nodeType": {"connector", "branch", "splice", "flyingLead", "eyelet"},
    "coverage": {"full"},
    "componentFace": {"end", "otherEnd", "side", "top", "otherSide", "bottom"},
    "portKind": {"connector", "vacuum", "service", "other"},
    "accessory": {"label", "tie", "mount", "pin"},
    "endType": {"pin", "splice", "flyingLead", "eyelet", "ringTerminal", "bare"},
}


class Invalid(Exception):
    pass


def fail(msg):
    raise Invalid(msg)


class R:
    """Typed field access mirroring ObjectReader."""

    def __init__(self, obj, ctx):
        if not isinstance(obj, dict):
            fail(f"{ctx} must be an object")
        self.o, self.ctx = obj, ctx

    def string(self, key, required=False):
        if key not in self.o:
            if required:
                fail(f'{self.ctx}: missing "{key}"')
            return ""
        v = self.o[key]
        if not isinstance(v, str):
            fail(f'{self.ctx}: field "{key}" must be a string')
        return v

    def id(self, key="id"):
        v = self.string(key, True)
        if not v:
            fail(f'{self.ctx}: "{key}" must not be empty')
        return v

    def number(self, key, default=0.0, required=False):
        if key not in self.o:
            if required:
                fail(f'{self.ctx}: missing "{key}"')
            return default
        v = self.o[key]
        if isinstance(v, bool) or not isinstance(v, (int, float)):
            fail(f'{self.ctx}: field "{key}" must be a number')
        return v

    def optional_number(self, key):
        return self.number(key) if key in self.o else None

    def boolean(self, key, default=False):
        if key not in self.o:
            return default
        if not isinstance(self.o[key], bool):
            fail(f'{self.ctx}: field "{key}" must be a boolean')
        return self.o[key]

    def enum(self, key, kind, default):
        v = self.string(key) if key in self.o else default
        if v not in ENUMS[kind]:
            fail(f'{self.ctx}: unknown {key} "{v}"')
        return v

    def obj(self, key, required=False):
        if key not in self.o:
            if required:
                fail(f'{self.ctx}: missing "{key}"')
            return {}
        if not isinstance(self.o[key], dict):
            fail(f'{self.ctx}: field "{key}" must be an object')
        return self.o[key]

    def array(self, key):
        if key not in self.o:
            return []
        if not isinstance(self.o[key], list):
            fail(f'{self.ctx}: field "{key}" must be an array')
        return self.o[key]


def vec3(v, ctx):
    """A vehicle position: [x, y, z] in millimeters (LayoutNode::vehiclePos and route points)."""
    if not isinstance(v, list) or len(v) != 3 or any(isinstance(x, bool) or not isinstance(x, (int, float)) for x in v):
        fail(f"{ctx} must be [x, y, z] in millimeters")
    return v


def strings(arr, ctx):
    for i, v in enumerate(arr):
        if not isinstance(v, str):
            fail(f"{ctx}[{i}] must be a string")
    return arr


def unique(ids, what):
    seen = set()
    for i in ids:
        if i in seen:
            fail(f'Duplicate {what} id "{i}"')
        seen.add(i)
    return seen


def read_end(o, ctx):
    r = R(o, ctx)
    t = r.string("type", True)
    if t == "pin":
        return ("pin", r.id("connectorId"), r.id("pinId"))
    if t == "splice":
        return ("splice", r.id("spliceId"))
    if t == "free":
        return ("free", r.id("freeEndId"))
    fail(f'{ctx}: unknown wire end type "{t}"')


def validate(path) -> dict:
    with zipfile.ZipFile(path) as z:
        names = set(z.namelist())

        def entry(name, required=False, kind=list):
            if name not in names:
                if required:
                    fail(f'The container is missing "{name}"')
                return kind()
            try:
                doc = json.loads(z.read(name).decode("utf-8"))
            except ValueError as e:
                fail(f'"{name}" is not valid JSON: {e}')
            if not isinstance(doc, kind):
                fail(f'"{name}" must contain a JSON {"array" if kind is list else "object"}')
            return doc

        manifest = entry("manifest.json", True, dict)
        version = manifest.get("schemaVersion")
        if not isinstance(version, int) or isinstance(version, bool) or version < 1:
            fail("manifest.json: schemaVersion missing or below 1")
        if version > SUPPORTED_SCHEMA:
            fail(f"schemaVersion {version} is newer than supported ({SUPPORTED_SCHEMA})")
        harness = R(entry("harness.json", True, dict), "harness")
        for k in ("name", "description", "author", "revision", "partNumber"):
            harness.string(k)
        if harness.string("units") not in ("", "in", "mm", "cm"):
            fail("harness.units must be in, mm or cm")
        settings = R(harness.obj("settings"), "settings")
        for k in ("packingFactor", "serviceLoopPercent", "wasteFactorWirePercent",
                  "wasteFactorSleevingPercent", "lengthRoundingIncrementMm",
                  "sleevingDiameterMarginPercent", "twistTakeUpPercent"):
            settings.number(k)
        limit = settings.o.get("maxUntwistedMm")
        if limit is not None and (isinstance(limit, bool) or not isinstance(limit, (int, float)) or limit <= 0):
            fail("settings.maxUntwistedMm must be greater than 0")
        for k, v in settings.obj("stripAllowanceMm").items():
            if k not in ENUMS["endType"]:
                fail(f'settings.stripAllowanceMm: unknown end type "{k}"')
            if isinstance(v, bool) or not isinstance(v, (int, float)):
                fail(f"settings.stripAllowanceMm.{k} must be a number")

        pins_by_conn = {}
        for i, c in enumerate(entry("connectors.json")):
            r = R(c, f"connectors[{i}]")
            cid = r.id()
            for k in ("label", "partNumber", "manufacturer", "description", "notes",
                      "backshellPartNumber", "strainReliefPartNumber"):
                r.string(k)
            r.enum("gender", "gender", "none")
            r.boolean("factory")
            pins = r.array("pins")
            if not 1 <= len(pins) <= 999:
                fail(f'Connector "{r.string("label")}" has {len(pins)} pins; allowed range is 1-999')
            if cid in pins_by_conn:
                fail(f'Duplicate connector id "{cid}"')
            pin_ids = []
            for j, p in enumerate(pins):
                pr = R(p, f"connectors[{i}].pins[{j}]")
                pin_ids.append(pr.id())
                for k in ("label", "circuitText", "terminalPartNumber", "sealPartNumber",
                          "plugPartNumber", "notes"):
                    pr.string(k)
                pr.boolean("isCavityPlug")
            pins_by_conn[cid] = unique(pin_ids, "pin")

        splices = []
        for i, s in enumerate(entry("splices.json")):
            r = R(s, f"splices[{i}]")
            splices.append(r.id())
            r.string("label"); r.string("partNumber")
            r.enum("symbol", "symbol", "none")
        splices = unique(splices, "splice")

        free = []
        paired = []
        for i, f in enumerate(entry("freeEnds.json")):
            r = R(f, f"freeEnds[{i}]")
            fid = r.id()
            free.append(fid)
            r.enum("kind", "freeEndKind", "flyingLead")
            r.string("label"); r.string("terminalPartNumber")
            r.enum("symbol", "symbol", "none")
            paired.append((fid, r.string("pairedCutId")))
        free = unique(free, "free end")
        for fid, pc in paired:
            if pc and (pc == fid or pc not in free):
                fail(f'Cut end "{fid}" is paired with missing free end "{pc}"')

        layout = entry("layout.json", False, dict)
        lay = R(layout, "layout")
        nodes, node_ids, segs, seg_ids = [], [], [], []
        for i, n in enumerate(lay.array("nodes")):
            r = R(n, f"layout.nodes[{i}]")
            node_ids.append(r.id())
            shared = strings(r.array("sharedRefIds") + r.array("sharedSpliceIds"), f"layout.nodes[{i}].sharedRefIds")
            nodes.append((node_ids[-1], r.enum("type", "nodeType", "branch"), r.string("refId"), shared))
            pos = R(r.obj("position"), f"layout.nodes[{i}].position")
            pos.number("x"); pos.number("y")
            if r.array("vehicle"):
                vec3(r.o["vehicle"], f"layout.nodes[{i}].vehicle")
            r.boolean("autoPlaced"); r.boolean("vehicleEstimated")
        for i, s in enumerate(lay.array("segments")):
            r = R(s, f"layout.segments[{i}]")
            seg_ids.append(r.id())
            segs.append((seg_ids[-1], r.id("nodeA"), r.id("nodeB"), r.number("lengthMm")))
            r.string("label"); r.string("sleevingId")
            r.enum("sleevingCoverage", "coverage", "full")
            r.boolean("addOnSleeving")
            if "bend" in r.o and r.obj("bend"):
                b = R(r.obj("bend"), f"layout.segments[{i}].bend")
                b.number("x", required=True); b.number("y", required=True)
            for k, v in enumerate(r.array("vehiclePath")):
                vec3(v, f"layout.segments[{i}].vehiclePath[{k}]")
            strings(r.array("grommetPanels"), f"layout.segments[{i}].grommetPanels")
            r.boolean("lengthLocked"); r.boolean("routeAuto")
        # Parts being added to the vehicle (the Vehicle tab's components) and their ports.
        component_ids, port_connectors = [], []
        for i, c in enumerate(lay.array("components")):
            r = R(c, f"layout.components[{i}]")
            component_ids.append(r.id())
            for key in ("name", "partNumber", "manufacturer", "sizeSource", "mountingNotes", "notes"):
                r.string(key)
            r.boolean("sizeConfirmed"); r.boolean("vehicleEstimated")
            r.number("turnDeg"); r.optional_number("flangeLengthMm")
            for key in ("size", "vehicle", "up"):
                if r.array(key):
                    vec3(r.o[key], f"layout.components[{i}].{key}")
            port_ids = []
            for k, p in enumerate(r.array("ports")):
                pr = R(p, f"layout.components[{i}].ports[{k}]")
                port_ids.append(pr.id())
                pr.string("name"); pr.string("partNumber"); pr.string("notes")
                if pr.string("connectorId"):
                    port_connectors.append((component_ids[-1], pr.string("connectorId")))
                pr.enum("kind", "portKind", "connector")
                if "face" in pr.o:
                    pr.enum("face", "componentFace", "end")
                pr.optional_number("acrossMm"); pr.optional_number("upMm")
                pr.boolean("positionConfirmed")
            unique(port_ids, f"port of layout.components[{i}]")
            # Files from before ports: connectors listed on one face.
            r.enum("connectorFace", "componentFace", "end")
            strings(r.array("connectorIds"), f"layout.components[{i}].connectorIds")
        unique(component_ids, "component")
        node_set = unique(node_ids, "layout node")
        seg_set = unique(seg_ids, "layout segment")
        note_ids = []
        for i, n in enumerate(lay.array("notes")):
            r = R(n, f"layout.notes[{i}]")
            note_ids.append(r.id()); r.string("text")
        accessories = []
        for i, a in enumerate(lay.array("accessories")):
            r = R(a, f"layout.accessories[{i}]")
            accessories.append((r.id(), r.id("segmentId"), r.number("offsetMm"), r.number("coverLengthMm")))
            r.enum("kind", "accessory", "label")
            if r.array("vehicle"):
                vec3(r.o["vehicle"], f"layout.accessories[{i}].vehicle")
            r.string("panel")

        wires, wire_ids = [], []
        for i, w in enumerate(entry("wires.json")):
            r = R(w, f"wires[{i}]")
            wid = r.id()
            wire_ids.append(wid)
            for k in ("name", "circuitId", "baseColor", "stripeColor", "wireTypeId"):
                r.string(k)
            a = read_end(r.obj("endA", True), f"wires[{i}].endA")
            b = read_end(r.obj("endB", True), f"wires[{i}].endB")
            g = R(r.obj("gauge"), f"wires[{i}].gauge")
            g.number("value"); g.enum("system", "gaugeSystem", "awg")
            r.optional_number("lengthOverrideMm")
            amps = r.optional_number("currentA")
            if amps is not None and amps < 0:
                fail(f'wires[{i}]: "currentA" must not be negative')
            r.string("currentSource")
            r.boolean("factory")
            r.enum("leadA", "lead", "auto"); r.enum("leadB", "lead", "auto")
            route = strings(r.array("routeSegmentIds"), f"wires[{i}].routeSegmentIds")
            wires.append((wid, a, b, route))

        library = R(entry("library.json", False, dict), "library")
        type_ids = []
        for i, t in enumerate(library.array("wireTypes")):
            r = R(t, f"library.wireTypes[{i}]")
            type_ids.append(r.id()); r.string("name"); r.boolean("approximate")
            for j, od in enumerate(r.array("outerDiameters")):
                o = R(od, f"library.wireTypes[{i}].outerDiameters[{j}]")
                g = R(o.obj("gauge", True), o.ctx + ".gauge")
                g.number("value"); g.enum("system", "gaugeSystem", "awg")
                if o.number("odMm", required=True) <= 0:
                    fail(f'{o.ctx}: "odMm" must be positive.')
        unique(type_ids, "wire type")

        cables = []
        for i, c in enumerate(entry("cables.json")):
            r = R(c, f"cables[{i}]")
            cables.append((r.id(), strings(r.array("wireIds"), f"cables[{i}].wireIds"),
                           r.string("shieldWireId"), r.optional_number("layLengthMm"),
                           r.optional_number("jacketOdMm")))
            r.boolean("twisted", True); r.enum("source", "source", "built")
            for k in ("label", "partNumber", "shieldPartNumber", "notes"):
                r.string(k)

        schematic = entry("schematic.json", False, dict)
        sch = R(schematic, "schematic")
        sch.obj("placements")
        for i, n in enumerate(sch.array("notes")):
            r = R(n, f"schematic.notes[{i}]")
            note_ids.append(r.id())
            fr = r.obj("frame")
            if fr:
                f = R(fr, f"schematic.notes[{i}].frame")
                if not (f.number("width", required=True) > 0 and f.number("height", required=True) > 0):
                    fail(f"schematic.notes[{i}].frame: an outline must be wider and taller than zero")
        sheet_ids = [R(s, f"schematic.sheets[{i}]").id() for i, s in enumerate(sch.array("sheets"))]
        unique(sheet_ids, "sheet")
        unique(note_ids, "note")
        unique([a[0] for a in accessories], "layout accessory")

    # ---- integrity (checkIntegrity) -------------------------------------
    def check_end(wid, end):
        if end[0] == "pin":
            if end[1] not in pins_by_conn:
                fail(f'Wire "{wid}" references missing connector "{end[1]}"')
            if end[2] not in pins_by_conn[end[1]]:
                fail(f'Wire "{wid}" references missing pin "{end[2]}"')
        elif end[0] == "splice" and end[1] not in splices:
            fail(f'Wire "{wid}" references missing splice "{end[1]}"')
        elif end[0] == "free" and end[1] not in free:
            fail(f'Wire "{wid}" references missing free end "{end[1]}"')

    for wid, a, b, route in wires:
        check_end(wid, a); check_end(wid, b)
        for s in route:
            if s not in seg_set:
                fail(f'Wire "{wid}" routes through missing segment "{s}"')
    referenced = set()
    for nid, ntype, ref, shared in nodes:
        if shared and (ntype in ("connector", "branch") or not ref):
            fail(f'Layout node "{nid}" shares its point but holds no splice or free end itself')
        for s in shared:
            if s not in splices and s not in free:
                fail(f'Layout node "{nid}" references missing item "{s}"')
            if s in referenced:
                fail(f'More than one layout node references "{s}"')
            referenced.add(s)
        if not ref:
            continue
        ok = {"connector": ref in pins_by_conn, "splice": ref in splices,
              "flyingLead": ref in free, "eyelet": ref in free, "branch": True}[ntype]
        if not ok:
            fail(f'Layout node "{nid}" references missing item "{ref}"')
        if ref in referenced:
            fail(f'More than one layout node references "{ref}"')
        referenced.add(ref)
    for sid_, na, nb, length in segs:
        if na not in node_set or nb not in node_set:
            fail(f'Layout segment "{sid_}" references a missing node')
        if na == nb:
            fail(f'Layout segment "{sid_}" starts and ends at the same node')
        if length < 0:
            fail(f'Layout segment "{sid_}" has a negative length')
    wire_set = unique(wire_ids, "wire")
    unique([c[0] for c in cables], "cable")
    shields, conductors = set(), set()
    for cid, wids, shield, lay_len, jacket in cables:
        if len(wids) < 2:
            fail(f'Cable "{cid}" has fewer than two wires')
        if len(set(wids)) != len(wids):
            fail(f'Cable "{cid}" lists a wire more than once')
        for w in wids:
            if w not in wire_set:
                fail(f'Cable "{cid}" references missing wire "{w}"')
        conductors.update(wids)
        if shield:
            if shield not in wire_set:
                fail(f'Cable "{cid}" references missing shield wire "{shield}"')
            if shield in shields:
                fail(f'Wire "{shield}" is the shield of more than one cable')
            shields.add(shield)
        if (lay_len is not None and lay_len <= 0) or (jacket is not None and jacket <= 0):
            fail(f'Cable "{cid}" has a length or diameter that is not positive')
    both = shields & conductors
    if both:
        fail(f'Wire "{sorted(both)[0]}" is both a shield and a cable conductor')
    plugged = set()
    for cid, conn in port_connectors:
        if conn not in pins_by_conn:
            fail(f'Component "{cid}" has a port plugged into missing connector "{conn}"')
        if conn in plugged:
            fail(f'Connector "{conn}" is plugged into more than one component port')
        plugged.add(conn)
    for aid, seg, off, cover in accessories:
        if seg not in seg_set:
            fail(f'Layout accessory "{aid}" is on a missing segment')
        if off < 0 or cover < 0:
            fail(f'Layout accessory "{aid}" has a negative length')

    # ---- report: things the app accepts but flags ---------------------------------
    routed_items = {ref for _, _, ref, _ in nodes if ref} | {s for *_, sh in nodes for s in sh}
    unrouted = 0
    for wid, a, b, route in wires:
        ends = [a[1], b[1]]
        if not all(e in routed_items for e in ends):
            unrouted += 1
    return {"schema": version, "connectors": len(pins_by_conn), "wires": len(wires),
            "cables": len(cables), "splices": len(splices), "freeEnds": len(free),
            "nodes": len(nodes), "segments": len(segs), "unroutedWires": unrouted}


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    status = 0
    for path in argv[1:]:
        try:
            info = validate(path)
            print(f"OK   {path}: " + ", ".join(f"{k} {v}" for k, v in info.items()))
        except (Invalid, zipfile.BadZipFile) as e:
            print(f"FAIL {path}: {e}")
            status = 1
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv))
