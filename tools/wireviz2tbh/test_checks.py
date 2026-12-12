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
from pathlib import Path

HERE = Path(__file__).resolve().parent
EXAMPLE = HERE.parent.parent / "examples" / "corvair"
SHEETS = ["01_ecu_sensors.yml", "02_injectors_coils.yml", "03_power_grounds.yml"]


def build(edit=None) -> dict:
    """Copy the example, apply edit(dir), build the .tbh and run the checks. Returns checks.json."""
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        for f in ["common.yml", "topology.yml", "design.yml", *SHEETS]:
            shutil.copy(EXAMPLE / f, d / f)
        if edit:
            edit(d)
        tbh, out = d / "h.tbh", d / "checks.json"
        subprocess.run([sys.executable, HERE / "wireviz2tbh.py", "-p", d / "common.yml",
                        *[d / s for s in SHEETS], "-t", d / "topology.yml", "-o", tbh],
                       check=True, capture_output=True)
        subprocess.run([sys.executable, HERE / "validate_tbh.py", tbh], check=True, capture_output=True)
        subprocess.run([sys.executable, HERE / "harness_checks.py", tbh, "--design", d / "design.yml",
                        "-o", out], check=True, capture_output=True)
        return json.loads(out.read_text())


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
