#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Scenario tests for harness_checks.py: each test breaks the Corvair example on purpose and
asserts the rule that should catch it fires. Run from anywhere:

    python3 tools/wireviz2tbh/test_checks.py

These double as the reference cases for porting the rules into Harness Designer.
"""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
import tempfile
import uuid
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
EXAMPLE = HERE.parent.parent / "examples" / "corvair"
SHEETS = ["01_ecu_sensors.yml", "02_injectors_coils.yml", "03_power_grounds.yml"]


def build(edit=None, tbh_edit=None) -> dict:
    """Copy the example, apply edit(dir), build the .tbh, apply tbh_edit(entries) to its JSON
    entries (a dict of name -> parsed JSON, edited in place), and run the checks.
    Returns checks.json."""
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        for f in ["common.yml", "topology.yml", "design.yml", *SHEETS]:
            shutil.copy(EXAMPLE / f, d / f)
        if edit:
            edit(d)
        tbh, out = d / "h.tbh", d / "checks.json"
        subprocess.run([sys.executable, HERE / "wireviz2tbh.py", "-p", d / "common.yml",
                        *[d / s for s in SHEETS], "-t", d / "topology.yml", "-o", tbh,
                        "--quick-schematic"],      # checks do not read the drawing; see the last test
                       check=True, capture_output=True)
        if tbh_edit:
            edit_tbh(tbh, tbh_edit)
        subprocess.run([sys.executable, HERE / "validate_tbh.py", tbh], check=True, capture_output=True)
        subprocess.run([sys.executable, HERE / "harness_checks.py", tbh, "--design", d / "design.yml",
                        "-o", out], check=True, capture_output=True)
        return json.loads(out.read_text())


def edit_tbh(tbh: Path, fn):
    with zipfile.ZipFile(tbh) as z:
        entries = {n: json.loads(z.read(n)) for n in z.namelist()}
    fn(entries)
    with zipfile.ZipFile(tbh, "w", zipfile.ZIP_DEFLATED) as z:
        for n, v in entries.items():
            z.writestr(n, json.dumps(v, indent=1))


def replace(path: Path, old: str, new: str):
    s = path.read_text()
    assert old in s, f"{path.name}: {old!r} not found"
    path.write_text(s.replace(old, new))


def hits(result, rule, severity):
    return [f for f in result["findings"] if f["rule"] == rule and f["severity"] == severity]


def test_baseline():
    r = build()
    assert not [f for f in r["findings"] if f["severity"] == "error"], "baseline should have no errors"
    assert len(hits(r, "CABLE-ROUTE", "ok")) == 2
    assert hits(r, "SENSOR-RETURN", "ok")
    assert hits(r, "SHORT", "ok") and hits(r, "WIRE-COLOR", "ok")
    pump = next(w for w in r["wires"] if w["name"] == "Fuel pump +12")
    assert pump["current_a"] == 9.28, pump          # TI data, 60 psi row (next at/above 58), max column


def test_split_cable_caught():
    # the original layout: crank sensor +V from the EFI splice out at the engine hub
    def edit(d):
        replace(d / "01_ecu_sensors.yml", "  - - SP_ECU12\n    - W_CKP: [2]", "  - - SP_EFI12\n    - W_CKP: [2]")
        replace(d / "topology.yml", "  B_PASSTHRU:  [PDM, SP_EFI12, FP_LEAD]", "  B_PASSTHRU:  [PDM, FP_LEAD]")
        replace(d / "topology.yml", "  B_ENGINE:    [SP_COIL12,", "  B_ENGINE:    [SP_EFI12, SP_COIL12,")
    r = build(edit)
    errs = hits(r, "CABLE-ROUTE", "error")
    assert errs and "W_CKP" in errs[0]["title"], errs


def test_sensor_return_to_power_ground_caught():
    def edit(d):
        replace(d / "01_ecu_sensors.yml", "  - - SP_SGND\n    - W_IAT: [2]", "  - - G_ENG\n    - W_IAT: [2]")
    r = build(edit)
    errs = hits(r, "SENSOR-RETURN", "error")
    assert errs and any("IAT" in i for i in errs[0]["items"]), errs


def test_turbo_pressure_blows_pump_fuse():
    def edit(d):
        replace(d / "design.yml", "fuel_pressure_psi: 58", "fuel_pressure_psi: 73")
    r = build(edit)
    errs = [f for f in hits(r, "FUSE", "error") if "R3-OUT" in f["title"]]
    assert errs and "11.2" in errs[0]["title"], errs    # TI data 80 psi row, 12 V column 11.23 A


def test_shield_both_ends_caught():
    def edit(d):
        replace(d / "01_ecu_sensors.yml", "  - - ECU-MAIN: [1]\n    - W_CKP: [s]",
                "  - - ECU-MAIN: [1]\n    - W_CKP: [s]\n    - CKP: [3]")
    r = build(edit)
    assert hits(r, "SHIELD-DRAIN", "error"), r["findings"]


def _route(entries, wire_label_end):
    """Route (list of segment ids, endA -> endB) of the wire whose circuit id is given, from a
    plain breadth-first search over the layout, matching harness_checks for a tree layout."""
    lay = entries["layout.json"]
    wire = next(w for w in entries["wires.json"] if w["circuitId"] == wire_label_end)
    item = lambda e: e.get("pinId") and next(c["id"] for c in entries["connectors.json"]
                                             if any(p["id"] == e["pinId"] for p in c["pins"])) \
        or e.get("spliceId") or e.get("freeEndId")
    node_of = {}
    for n in lay["nodes"]:
        for ref in [n.get("refId")] + list(n.get("sharedRefIds", [])):
            if ref:
                node_of[ref] = n["id"]
    a, b = node_of[item(wire["endA"])], node_of[item(wire["endB"])]
    adj = {}
    for sg in lay["segments"]:
        adj.setdefault(sg["nodeA"], []).append((sg["id"], sg["nodeB"]))
        adj.setdefault(sg["nodeB"], []).append((sg["id"], sg["nodeA"]))
    prev, todo = {a: None}, [a]
    while todo:
        n = todo.pop(0)
        for sid, m in adj.get(n, []):
            if m not in prev:
                prev[m] = (n, sid)
                todo.append(m)
    path, cur = [], b
    while prev[cur]:
        cur, sid = prev[cur]
        path.append(sid)
    return wire, path[::-1]


def test_mid_run_split_caught():
    # A manual route sends one conductor of W_CKP around a detour beside the hub segment and
    # back: it leaves the cable and rejoins it. Only that conductor should be named.
    def tbh_edit(entries):
        lay = entries["layout.json"]
        wire, route = _route(entries, "C017")
        hub = next(sg for sg in lay["segments"] if sg.get("label") == "Pass-through to engine hub")
        i = route.index(hub["id"])
        prev_nodes = {lay_seg["nodeA"] for lay_seg in lay["segments"] if lay_seg["id"] == route[i - 1]} | \
                     {lay_seg["nodeB"] for lay_seg in lay["segments"] if lay_seg["id"] == route[i - 1]}
        start = hub["nodeA"] if hub["nodeA"] in prev_nodes else hub["nodeB"]
        other = hub["nodeB"] if start == hub["nodeA"] else hub["nodeA"]
        mid = {"id": str(uuid.uuid4()), "type": "branch", "refId": "", "position": {"x": 0.0, "y": 0.0}}
        s1 = {**hub, "id": str(uuid.uuid4()), "label": "detour 1", "nodeA": start, "nodeB": mid["id"]}
        s2 = {**hub, "id": str(uuid.uuid4()), "label": "detour 2", "nodeA": mid["id"], "nodeB": other}
        lay["nodes"].append(mid)
        lay["segments"] += [s1, s2]
        wire["routeSegmentIds"] = route[:i] + [s1["id"], s2["id"]] + route[i + 1:]
    r = build(tbh_edit=tbh_edit)
    errs = hits(r, "CABLE-ROUTE", "error")
    assert errs and "W_CKP splits mid-run" in errs[0]["title"], errs
    assert errs[0]["items"] == ["Crank +V"], errs[0]["items"]      # only the detoured conductor


def _all_lengths(mm):
    def tbh_edit(entries):
        for sg in entries["layout.json"]["segments"]:
            sg["lengthMm"] = mm
    return tbh_edit


def test_fan_out_over_limit_caught():
    def edit(d):
        replace(d / "design.yml", "allow_calculated: false", "allow_calculated: false\nmax_untwisted_mm: 50")
    r = build(edit, _all_lengths(100))
    errs = [f for f in hits(r, "CABLE-ROUTE", "error") if "over the 50 mm limit" in f["title"]]
    assert len(errs) == 2, hits(r, "CABLE-ROUTE", "error")     # W_CKP and W_CMP, ECU end


def test_fan_out_within_limit_passes():
    def edit(d):
        replace(d / "design.yml", "allow_calculated: false", "allow_calculated: false\nmax_untwisted_mm: 150")
    r = build(edit, _all_lengths(100))
    assert not [f for f in r["findings"] if f["rule"] == "CABLE-ROUTE" and f["severity"] != "ok"], \
        [f["title"] for f in r["findings"] if f["rule"] == "CABLE-ROUTE"]
    assert len(hits(r, "CABLE-ROUTE", "ok")) == 2


def test_dead_short_caught():
    # The ECU power grounds landed on the EFI +12 splice instead of the engine ground eyelet.
    def edit(d):
        replace(d / "03_power_grounds.yml", "    - W_ECUGND: [1, 2, 3, 4, 5]\n    - G_ENG",
                "    - W_ECUGND: [1, 2, 3, 4, 5]\n    - SP_EFI12")
    r = build(edit)
    errs = hits(r, "SHORT", "error")
    assert errs and errs[0]["title"] == "Dead short: PDM:R1-OUT is wired to ECU-MAIN:15", errs
    assert "PDM:R1-OUT -> EFI main +12 -> EFI +12 -> ECU power ground -> ECU-MAIN:15" in errs[0]["detail"], \
        errs[0]["detail"]


def test_feed_wired_to_ground_caught():
    # The fuel pump feed from relay 3 landed on the engine ground eyelet: +12 V straight to
    # ground with no load between.
    def edit(d):
        replace(d / "03_power_grounds.yml", "    - W_FP: [1]\n    - FP_LEAD", "    - W_FP: [1]\n    - G_ENG")
    r = build(edit)
    errs = hits(r, "SHORT", "error")
    assert errs and errs[0]["title"] == "Dead short: PDM:R3-OUT is wired to Engine ground", errs
    assert "PDM:R3-OUT -> Fuel pump +12 -> Engine ground" in errs[0]["detail"], errs[0]["detail"]


def test_wire_colour_alone_is_not_a_failure():
    # A red wire on a correct ground connection is a documentation slip, not a short: it is
    # advice, and the harness has no errors.
    def edit(d):
        replace(d / "common.yml", "    colors: [BK, BK, BK, BK, BK]\n    wirelabels: [ECU power ground",
                "    colors: [RD, BK, BK, BK, BK]\n    wirelabels: [ECU power ground")
    r = build(edit)
    assert not [f for f in r["findings"] if f["severity"] == "error"], hits(r, "SHORT", "error")
    assert hits(r, "SHORT", "ok") and len(hits(r, "WIRE-COLOR", "advice")) == 1, r["findings"]


def test_schematic_lines_clear():
    # No wire drawn through another item, and no line touching or overlying a line of a
    # different net: a +12 V run drawn through a ground eyelet reads as a dead short.
    out = subprocess.run([sys.executable, HERE / "wireviz2tbh.py", "-p", EXAMPLE / "common.yml",
                          *[EXAMPLE / s for s in SHEETS], "-t", EXAMPLE / "topology.yml",
                          "-o", Path(tempfile.mkdtemp()) / "h.tbh"],
                         check=True, capture_output=True, text=True).stdout
    line = next(l for l in out.splitlines() if "wire runs placed" in l)
    assert "crossing other items: 0 " in line and line.endswith("touching another net: 0"), line


def main():
    tests = [v for k, v in globals().items() if k.startswith("test_")]
    failed = 0
    for t in tests:
        try:
            t()
            print(f"PASS {t.__name__}")
        except AssertionError as e:
            failed += 1
            print(f"FAIL {t.__name__}: {e}")
    print(f"{len(tests) - failed}/{len(tests)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
