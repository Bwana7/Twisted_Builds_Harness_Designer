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
    # The one open error: R1's 10 A fuse feeds 20 AWG TXL, and FAA AC 43.13-1B Table 11-4 gives
    # 5 A as the largest fuse for 20 AWG. (Before 20 AWG had a table this was a "can't check" warning.)
    errors = [f for f in r["findings"] if f["severity"] == "error"]
    assert [f["title"] for f in errors] == ["PDM:R1-OUT: 10 A fuse is too big for some wires"], errors
    assert all("20 AWG TXL): largest fuse 5 A" in i for i in errors[0]["items"]), errors[0]["items"]
    ecu = next(w for w in r["wires"] if w["name"] == "ECU +12 in")
    assert (ecu["wire_type"], ecu["allowed_a"]) == ("TXL", 8.4), ecu   # 14 A free air x 0.6, 4-6 wires
    assert ecu["rating_sources"] == ["FREEAIR-MC", "FREEAIR-RI"], ecu
    assert len(hits(r, "CABLE-ROUTE", "ok")) == 2
    assert hits(r, "SENSOR-RETURN", "ok")
    assert hits(r, "SHORT", "ok") and hits(r, "WIRE-COLOR", "ok")
    pump = next(w for w in r["wires"] if w["name"] == "Fuel pump +12")
    assert pump["current_a"] == 9.28, pump          # TI data, 60 psi row (next at/above 58), max column


def test_split_cable_caught():
    # the original layout: crank sensor +V from the EFI splice out at the engine hub
    def edit(d):
        replace(d / "01_ecu_sensors.yml", "  - - SP_ECU12\n    - W_CKP: [2]", "  - - SP_EFI12\n    - W_CKP: [2]")
        replace(d / "topology.yml", "PDM, SP_EFI12, CB_IGN", "PDM, CB_IGN")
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
    # Turbo-phase pressure on a 10 A pump fuse (the 31S default; the RTMR proposal is 15 A).
    def edit(d):
        replace(d / "design.yml", "fuel_pressure_psi: 58", "fuel_pressure_psi: 73")
        replace(d / "design.yml", "RTMR:PUMP-OUT: 15", "RTMR:PUMP-OUT: 10")
    r = build(edit)
    errs = [f for f in hits(r, "FUSE", "error") if "PUMP-OUT" in f["title"]]
    assert errs and "11.2" in errs[0]["title"], errs    # TI data 80 psi row, 12 V column 11.23 A


def test_shield_both_ends_caught():
    def edit(d):
        replace(d / "01_ecu_sensors.yml", "  - - ECU-MAIN: [1]\n    - W_CKP: [s]",
                "  - - ECU-MAIN: [1]\n    - W_CKP: [s]\n    - CKP: [B]")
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
    # The fuel pump feed from the RTMR pump relay landed on the engine ground eyelet: +12 V
    # straight to ground with no load between.
    def edit(d):
        replace(d / "03_power_grounds.yml", "    - W_FP: [1]\n    - FP_LEAD", "    - W_FP: [1]\n    - G_ENG")
    r = build(edit)
    errs = hits(r, "SHORT", "error")
    assert errs and errs[0]["title"] == "Dead short: RTMR:PUMP-OUT is wired to Engine ground", errs
    assert "RTMR:PUMP-OUT -> Fuel pump +12 -> Engine ground" in errs[0]["detail"], errs[0]["detail"]


def test_wire_colour_alone_is_not_a_failure():
    # A red wire on a correct ground connection is a documentation slip, not a short: it is
    # advice, and the harness has no errors.
    def edit(d):
        replace(d / "common.yml", "    colors: [BK, BK, BK, BK, BK]\n    wirelabels: [ECU power ground",
                "    colors: [RD, BK, BK, BK, BK]\n    wirelabels: [ECU power ground")
    r = build(edit)
    assert not hits(r, "SHORT", "error") and not hits(r, "WIRE-COLOR", "error"), hits(r, "SHORT", "error")
    assert hits(r, "SHORT", "ok") and len(hits(r, "WIRE-COLOR", "advice")) == 1, r["findings"]


def test_wire_family_tables():
    # Spot values straight from the cited tables, through the same code the checks use.
    sys.path.insert(0, str(HERE))
    import yaml
    from harness_checks import WireRater
    tables = yaml.safe_load((HERE / "tables.yml").read_text())
    r = WireRater(tables, {}, {})
    txl, tef = "SAE-J1128", "AS22759-TIN-150"
    assert r.ratings(txl)[22][:2] == (11.0, "cfr") and r.ratings(txl)[20][:2] == (14.0, "cfr")
    assert r.ratings(txl)[18][:2] == (25.0, "cfr") and r.ratings(txl)[-3][0] == 475.0   # Table 5, 125 C
    assert r.ratings(tef)[22][:2] == (5.0, "none") and r.ratings(tef)[20][0] == 7.0      # Table 11-10, 150 C
    assert r.ratings(tef)[-3][0] == 310.0 and 3 not in r.ratings(tef)                  # no odd sizes
    assert r.fuse_limit(txl, 18)[0] == 37.5 and r.fuse_limit(txl, 20)[0] == 5.0        # 150% of 25 A; 11-4
    assert r.fuse_limit(tef, 2)[0] == 100.0 and r.fuse_limit(tef, 1) is None          # 1 AWG unresolved
    assert r.factor(txl, "cfr", True, 8, True) == 0.89 * 0.5 and r.factor(tef, "none", True, 40, True) == 1.0
    assert abs(r.ohm_per_kft(tef, 22) - 16.20 * 309.5 / 254.5) < 1e-9 and r.ohm_per_kft(txl, 20) == 13.638
    for name, fam in [("TXL", txl), ("GXL 18", txl), ("M22759/16-20-9", tef), ("m22759/34", tef)]:
        assert WireRater(tables, {"t": name}, {}).family({"wireTypeId": "t"})[::2] == (fam, False), name
    assert WireRater(tables, {}, {"default_wire_type": "Tefzel"}).family({"wireTypeId": ""})[::2] == (tef, True)
    assert WireRater(tables, {"t": "PVC hookup"}, {}).family({"wireTypeId": "t"})[0] is None


def test_tefzel_cable_rated_from_faa_table():
    # A cable typed M22759/16 in WireViz gets that wire type in the file and FAA ratings, no derating.
    def edit(d):
        replace(d / "common.yml", "  W_ECU28:\n    category: bundle\n",
                "  W_ECU28:\n    category: bundle\n    type: M22759/16\n")
    r = build(edit)
    ecu = next(w for w in r["wires"] if w["name"] == "ECU +12 in")
    assert (ecu["wire_type"], ecu["family"], ecu["allowed_a"], ecu["factor"]) == \
        ("M22759/16", "AS22759-TIN-150", 7.0, 1.0), ecu
    assert any("ECU +12 in (20 AWG M22759/16): largest fuse 5 A" in i
               for i in hits(r, "FUSE", "error")[0]["items"])


def test_generic_tefzel_rated_low_end_with_advice():
    def edit(d):
        replace(d / "common.yml", "  W_ECU28:\n    category: bundle\n",
                "  W_ECU28:\n    category: bundle\n    type: Tefzel\n")
    r = build(edit)
    ecu = next(w for w in r["wires"] if w["name"] == "ECU +12 in")
    assert (ecu["wire_type"], ecu["allowed_a"]) == ("Tefzel", 7.0), ecu
    adv = [f for f in hits(r, "AMPACITY", "advice") if f["title"].startswith('"Tefzel" names no AS22759')]
    assert adv and len(adv[0]["items"]) == 1 and adv[0]["items"][0].endswith(" ECU +12 in"), adv


def test_wire_without_type_not_sized():
    def edit(d):
        replace(d / "design.yml", "default_wire_type: TXL\n", "")
    r = build(edit)
    warn = [f for f in hits(r, "AMPACITY", "warning") if "no wire type the tables cover" in f["title"]]
    assert warn and any("Fuel pump +12 (no wire type)" in i for i in warn[0]["items"]), warn
    assert any("no fuse limit" in f["title"] for f in hits(r, "FUSE", "warning"))
    assert not hits(r, "FUSE", "error")


def test_schematic_lines_clear():
    # No wire drawn through another item, and no line touching or overlying another wire's
    # line: a +12 V run drawn through a ground eyelet reads as a dead short, and wires stacked
    # on one line read as one wire with false splices.
    out = subprocess.run([sys.executable, HERE / "wireviz2tbh.py", "-p", EXAMPLE / "common.yml",
                          *[EXAMPLE / s for s in SHEETS], "-t", EXAMPLE / "topology.yml",
                          "-o", Path(tempfile.mkdtemp()) / "h.tbh"],
                         check=True, capture_output=True, text=True).stdout
    line = next(l for l in out.splitlines() if "wire runs placed" in l)
    assert "crossing other items: 0 " in line and line.endswith("touching another wire: 0"), line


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



def test_design_currents_written_to_tbh():
    """--write-currents stores the checks' per-wire current in wires.json, with its source."""
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        for f in ["common.yml", "topology.yml", "design.yml", *SHEETS]:
            shutil.copy(EXAMPLE / f, d / f)
        tbh, out = d / "h.tbh", d / "checks.json"
        subprocess.run([sys.executable, HERE / "wireviz2tbh.py", "-p", d / "common.yml",
                        *[d / s for s in SHEETS], "-t", d / "topology.yml", "-o", tbh, "--quick-schematic"],
                       check=True, capture_output=True)
        subprocess.run([sys.executable, HERE / "harness_checks.py", tbh, "--design", d / "design.yml",
                        "-o", out, "--write-currents"], check=True, capture_output=True)
        result = json.loads(out.read_text())
        with zipfile.ZipFile(tbh) as z:
            wires = {w["id"]: w for w in json.loads(z.read("wires.json"))}
        loaded = [r for r in result["wires"] if r["contributors"]]
        assert loaded, "the example has loads with datasheet current"
        for r in result["wires"]:
            w = wires[r["id"]]
            if r["contributors"]:
                assert w["currentA"] == r["current_a"]
                assert w["currentSource"].startswith("checks: ")
            else:
                assert "currentA" not in w and "currentSource" not in w
        # The file still validates.
        subprocess.run([sys.executable, HERE / "validate_tbh.py", tbh], check=True, capture_output=True)


def test_vehicle_layout_keys_validated():
    """layout.json "vehicle" on nodes and "vehiclePath" / "grommetPanels" on segments (the
    app's Vehicle tab) validate like the app reads them."""
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        for f in ["common.yml", "topology.yml", *SHEETS]:
            shutil.copy(EXAMPLE / f, d / f)
        tbh = d / "h.tbh"
        subprocess.run([sys.executable, HERE / "wireviz2tbh.py", "-p", d / "common.yml",
                        *[d / s for s in SHEETS], "-t", d / "topology.yml", "-o", tbh, "--quick-schematic"],
                       check=True, capture_output=True)

        def placed(entries, bad=False):
            layout = entries["layout.json"]
            layout["nodes"][0]["vehicle"] = [1, 2] if bad else [1200.5, -310, 640]
            layout["segments"][0]["vehiclePath"] = [[1300, -300, 600]]
            layout["segments"][0]["grommetPanels"] = ["firewall"]

        edit_tbh(tbh, placed)
        subprocess.run([sys.executable, HERE / "validate_tbh.py", tbh], check=True, capture_output=True)
        edit_tbh(tbh, lambda e: placed(e, bad=True))
        r = subprocess.run([sys.executable, HERE / "validate_tbh.py", tbh], capture_output=True, text=True)
        assert r.returncode != 0
        assert "layout.nodes[0].vehicle must be [x, y, z]" in r.stdout + r.stderr


def test_vehicle_components_validated():
    """layout.json "components" (parts added in the Vehicle tab) validate like the app reads them."""
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        for f in ["common.yml", "topology.yml", *SHEETS]:
            shutil.copy(EXAMPLE / f, d / f)
        tbh = d / "h.tbh"
        subprocess.run([sys.executable, HERE / "wireviz2tbh.py", "-p", d / "common.yml",
                        *[d / s for s in SHEETS], "-t", d / "topology.yml", "-o", tbh, "--quick-schematic"],
                       check=True, capture_output=True)

        def add(entries, face="end", twice=False):
            layout = entries["layout.json"]
            ecu = next(c["id"] for c in entries["connectors.json"] if c["label"] == "ECU-MAIN")
            component = {"id": "ecu-box", "name": "ECU", "size": [200, 150, 40], "flangeLengthMm": 220,
                         "ports": [{"id": "main", "name": "Main DB37", "kind": "connector", "face": face,
                                    "acrossMm": -25, "upMm": 5, "positionConfirmed": True, "connectorId": ecu},
                                   {"id": "map", "name": "MAP", "kind": "vacuum"}],
                         "vehicle": [1100, -300, 700], "up": [-1, 0, 0], "turnDeg": 90}
            layout["components"] = [component, dict(component)] if twice else [component]

        edit_tbh(tbh, add)
        subprocess.run([sys.executable, HERE / "validate_tbh.py", tbh], check=True, capture_output=True)
        for bad, message in [(lambda e: add(e, face="underneath"), 'unknown face "underneath"'),
                             (lambda e: add(e, twice=True), "component")]:
            edit_tbh(tbh, bad)
            r = subprocess.run([sys.executable, HERE / "validate_tbh.py", tbh], capture_output=True, text=True)
            assert r.returncode != 0, message
            assert message in r.stdout + r.stderr


def test_vehicle_seeded_from_topology():
    """The topology's vehicle block: components from the parts library with connectors on their
    ports, points, items at their branch, route pins with a path, all flagged as estimates."""
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        for f in ["common.yml", "topology.yml", *SHEETS]:
            shutil.copy(EXAMPLE / f, d / f)
        tbh = d / "h.tbh"

        def run():
            return subprocess.run([sys.executable, HERE / "wireviz2tbh.py", "-p", d / "common.yml",
                                   *[d / s for s in SHEETS], "-t", d / "topology.yml", "-o", tbh,
                                   "--quick-schematic"], capture_output=True, text=True)

        assert run().returncode == 0
        subprocess.run([sys.executable, HERE / "validate_tbh.py", tbh], check=True, capture_output=True)
        with zipfile.ZipFile(tbh) as z:
            harness = json.loads(z.read("harness.json"))
            layout = json.loads(z.read("layout.json"))
            connectors = {c["label"]: c["id"] for c in json.loads(z.read("connectors.json"))}
        assert harness["vehiclePackage"] == "chevrolet-corvair-1965-69-convertible"
        comps = {c["name"]: c for c in layout["components"]}
        assert sorted(comps) == ["Battery", "Eaton 31S", "MS3 ECU"]
        assert all(c["vehicleEstimated"] for c in comps.values())
        ecu = comps["MS3 ECU"]
        # Bottom on the firewall's cabin face (x 853), so the center is half the 67 mm height off it.
        assert ecu["vehicle"] == [886.5, 380.0, 614.0] and ecu["up"] == [1.0, 0.0, 0.0]
        plugged = {p["id"]: p.get("connectorId") for p in ecu["ports"]}
        assert plugged["main-db37"] == connectors["ECU-MAIN"] and plugged["ms3x-db37"] == connectors["MS3X"]
        nodes = {n["refId"]: n for n in layout["nodes"] if n["refId"]}
        # Turned 180 about +x: the end face looks toward -y, 80.5 mm from the center; the port is
        # 10.5 mm across (along -z) and -10.5 mm up (along +x) from the face's middle.
        main = nodes[connectors["ECU-MAIN"]]
        assert main["vehicle"] == [876.0, 299.5, 624.5], main
        assert "vehicleEstimated" not in main                 # follows its component
        branches = {n["id"]: n for n in layout["nodes"] if n["type"] == "branch"}
        engine = next(b for b in branches.values() if b["vehicle"] == [3600.0, -250.0, 625.0])
        assert engine["vehicleEstimated"]
        ckp = nodes[connectors["CKP"]]
        assert ckp["vehicle"] == engine["vehicle"] and ckp["vehicleEstimated"]   # at its branch
        assert nodes[connectors["INJ1"]]["vehicle"] == [4020.0, 330.0, 625.0]     # passenger side, rear
        pins = [a for a in layout["accessories"] if a["kind"] == "pin"]
        trunk = next(s for s in layout["segments"] if s["label"].startswith("Dash to driver side rail"))
        on_trunk = [a for a in pins if a["segmentId"] == trunk["id"]]
        assert len(on_trunk) == 6 and trunk["vehiclePath"] == [a["vehicle"] for a in on_trunk]
        assert [a["offsetMm"] for a in on_trunk] == sorted(a["offsetMm"] for a in on_trunk)
        up = next(s for s in layout["segments"] if s["label"].startswith("Rail to pass-through"))
        assert up["grommetPanels"] == ["bulkhead"] and "grommetPanels" not in trunk
        # The starter is on the transaxle, off the rail, not in the engine compartment.
        starter = nodes[connectors["STARTER"]]
        assert starter["vehicle"] == [3317.0, -200.0, 400.0], starter

        replace(d / "topology.yml", "ports: {conn-1: PDM}", "ports: {conn-9: PDM}")
        r = run()
        assert r.returncode != 0 and "has no port conn-9" in r.stdout + r.stderr


if __name__ == "__main__":   # last, so every test above is defined
    raise SystemExit(main())
