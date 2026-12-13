# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/body_survey: the underbody solve and a synthetic survey through the Corvair data."""
import csv
import json
from pathlib import Path

import yaml

import build_package as bp

BODY = Path(__file__).resolve().parents[2] / "examples" / "corvair" / "body"


def test_underbody_dimensions_agree_within_the_manual_tolerance():
    coords, report = bp.solve_underbody(yaml.safe_load((BODY / "fisher_underbody.yml").read_text()))
    assert max(abs(r) for _, _, r in report) < 1 / 16       # the manual's 1/16 in
    assert coords["fb"][0] == 0
    assert [coords[p][0] for p in ("sr", "fs", "td", "mg", "rc")] == sorted(coords[p][0] for p in ("sr", "fs", "td", "mg", "rc"))
    assert abs(2 * coords["fs"][1] - 27.5625) < 0.02         # K, across


def test_inches_reads_fractions():
    assert bp.inches("12 3/8") == 12.375 and bp.inches("12-3/8") == 12.375 and bp.inches("-3/8") == -0.375
    assert bp.inches("") is None


def test_survey_ties_floor_to_datum_and_builds_panels(tmp_path):
    table = yaml.safe_load((BODY / "fisher_underbody.yml").read_text())
    coords, _ = bp.solve_underbody(table)
    x0 = coords["fs"][0]
    lift = 10.0                                              # floor 10 in below the datum
    rows = []
    for key in ("td", "mg"):
        x, w, z = coords[key]
        for side, s in (("L", -1), ("R", 1)):
            rows.append({"id": f"ref-{key}-{side}", "kind": "point", "ref": f"{key}-{side}",
                         "x_in": f"{x - x0:.4f}", "y_in": f"{s * w:.4f}", "z_in": f"{z + lift:.4f}"})
    for pid, x, y, z in (("fc-floor-front-L", -20, -20, 30), ("fc-floor-rear-L", 10, -20, 30)):
        rows.append({"id": pid, "kind": "point", "x_in": str(x), "y_in": str(y), "z_in": str(z), "mirror": "yes"})
    rows.append({"id": "fc-floor-rear-R", "kind": "point", "x_in": "10", "y_in": "21", "z_in": "30"})  # measured, not mirrored
    survey = tmp_path / "survey.csv"
    with survey.open("w", newline="") as f:
        w = csv.DictWriter(f, lineterminator='\n', fieldnames=["id", "name", "group", "kind", "ref", "x_in", "y_in", "z_in", "mirror",
                                          "dx_in", "dy_in", "dz_in", "note"])
        w.writeheader()
        w.writerows(rows)
    out = tmp_path / "pkg.json"
    bp.main([str(BODY / "fisher_underbody.yml"), "--survey", str(survey), "--panels", str(BODY / "panels.yml"),
             "--meta", str(BODY / "meta.yml"), "-o", str(out)])
    pkg = json.loads(out.read_text())
    pts = {p["id"]: p for p in pkg["points"]}
    p = pts["fc-floor-front-L"]
    assert p["status"] == "confirmed"
    assert abs(p["mm"][0] - (-20 + x0) * 25.4) < 0.2 and abs(p["mm"][2] - (30 - lift) * 25.4) < 0.2
    assert pts["fc-floor-front-R"]["mm"][1] == -p["mm"][1]           # mirrored twin
    assert abs(pts["fc-floor-rear-R"]["mm"][1] - 21 * 25.4) < 0.2    # its own measurement wins
    assert [q["id"] for q in pkg["panels"]] == ["fc-floor"]
    assert pkg["panels"][0]["status"] == "confirmed"
