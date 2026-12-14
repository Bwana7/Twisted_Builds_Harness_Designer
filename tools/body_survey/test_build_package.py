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
    for pid, x, y, z in (("fc-floor-bend-L", -20, -20, 30), ("fc-step-bottom-L", 10, -20, 30)):
        rows.append({"id": pid, "kind": "point", "x_in": str(x), "y_in": str(y), "z_in": str(z), "mirror": "yes"})
    rows.append({"id": "fc-step-bottom-R", "kind": "point", "x_in": "10", "y_in": "21", "z_in": "30"})  # measured, not mirrored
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
    p = pts["fc-floor-bend-L"]
    assert p["status"] == "confirmed"
    assert abs(p["mm"][0] - (-20 + x0) * 25.4) < 0.2 and abs(p["mm"][2] - (30 - lift) * 25.4) < 0.2
    assert pts["fc-floor-bend-R"]["mm"][1] == -p["mm"][1]            # mirrored twin
    assert abs(pts["fc-step-bottom-R"]["mm"][1] - 21 * 25.4) < 0.2  # its own measurement wins
    assert [q["id"] for q in pkg["panels"]] == ["fc-floor"]
    assert pkg["panels"][0]["status"] == "confirmed"


def test_estimates_fill_in_and_the_survey_replaces_them(tmp_path):
    table = yaml.safe_load((BODY / "fisher_underbody.yml").read_text())
    coords, _ = bp.solve_underbody(table)
    x0 = coords["fs"][0]
    # shipped estimates alone: every panel builds, every panel is flat, nothing is confirmed
    out = tmp_path / "est.json"
    bp.main([str(BODY / "fisher_underbody.yml"), "--estimates", str(BODY / "estimates.csv"),
             "--panels", str(BODY / "panels.yml"), "--meta", str(BODY / "meta.yml"), "-o", str(out)])
    pkg = json.loads(out.read_text())
    panel_ids = [q["id"] for q in yaml.safe_load((BODY / "panels.yml").read_text())["panels"]]
    assert [q["id"] for q in pkg["panels"]] == panel_ids
    assert all(q["status"] == "verify" and q["source"] == "rough-in" for q in pkg["panels"])
    pts = {p["id"]: p for p in pkg["points"]}
    for q in pkg["panels"]:
        assert bp.flatness([[v / bp.MM for v in pts[i]["mm"]] for i in q["points"]]) < 0.05
    assert pts["cab-floor-front-R"]["mm"][1] == -pts["cab-floor-front-L"]["mm"][1]       # mirrored
    assert "within 1.5 in" in pts["cab-floor-front-L"]["note"]
    # estimates' x is Aaron's tape, tied to the package frame by the mg hole read on it
    x_off = coords["mg"][0] - 119.25
    assert abs(pts["hub-front-L"]["mm"][0] - (28.75 + x_off) * 25.4) < 0.2
    assert abs(pts["hub-rear-L"]["mm"][0] - pts["hub-front-L"]["mm"][0] - 107.75 * 25.4) < 0.2
    assert {"wheelhouse-front-L", "wheelhouse-front-R", "engine"} <= {q["id"] for q in pkg["parts"]}
    assert "rough-in" in {s["id"] for s in pkg["sources"]}

    # one measured point replaces its estimate; the panels through it stay [VERIFY] (other corners estimated)
    survey = tmp_path / "survey.csv"
    x, w, z = coords["td"]
    with survey.open("w", newline="") as f:
        wr = csv.DictWriter(f, lineterminator="\n", fieldnames=["id", "kind", "ref", "x_in", "y_in", "z_in", "mirror"])
        wr.writeheader()
        wr.writerow({"id": "ref-td-L", "kind": "point", "ref": "td-L", "x_in": f"{x - x0:.4f}", "y_in": f"{-w:.4f}", "z_in": f"{z:.4f}"})
        wr.writerow({"id": "cab-floor-front-L", "kind": "point", "x_in": "20", "y_in": "-25", "z_in": "8"})
    bp.main([str(BODY / "fisher_underbody.yml"), "--survey", str(survey), "--estimates", str(BODY / "estimates.csv"),
             "--panels", str(BODY / "panels.yml"), "--meta", str(BODY / "meta.yml"), "-o", str(out)])
    pkg = json.loads(out.read_text())
    pts = {p["id"]: p for p in pkg["points"]}
    assert pts["cab-floor-front-L"]["status"] == "confirmed"
    assert abs(pts["cab-floor-front-L"]["mm"][0] - (20 + x0) * 25.4) < 0.2
    assert pts["cab-floor-front-R"]["status"] == "verify"                               # not measured: estimate stays
    assert [p["id"] for p in pkg["points"]].count("cab-floor-front-L") == 1
    assert {q["id"]: q["status"] for q in pkg["panels"]}["cab-floor-L"] == "verify"


def test_skin_wraps_the_body_and_leaves_the_openings_open(tmp_path):
    table = yaml.safe_load((BODY / "fisher_underbody.yml").read_text())
    coords, _ = bp.solve_underbody(table)
    x_off = coords["mg"][0] - 119.25
    out = tmp_path / "skin.json"
    bp.main([str(BODY / "fisher_underbody.yml"), "--estimates", str(BODY / "estimates.csv"),
             "--panels", str(BODY / "panels.yml"), "--skin", str(BODY / "skin.yml"),
             "--meta", str(BODY / "meta.yml"), "-o", str(out)])
    text = out.read_text()
    pkg = json.loads(text)
    assert len(text.splitlines()) < 6000                      # the skins' number lists are packed, not one per line
    skins = {s["id"]: s for s in pkg["skins"]}
    assert set(skins) == {"body-exterior", "top-exterior"}
    for s in skins.values():
        assert s["status"] == "verify" and s["source"] == "rough-in"
        assert len(s["vertices"]) % 3 == 0 and len(s["triangles"]) % 3 == 0
        assert max(s["triangles"]) < len(s["vertices"]) // 3 and min(s["triangles"]) >= 0

    def tape(s):  # vertices back in the tape frame, inches
        v = s["vertices"]
        return [(v[i] / bp.MM - x_off, v[i + 1] / bp.MM, v[i + 2] / bp.MM) for i in range(0, len(v), 3)]

    body, top = tape(skins["body-exterior"]), tape(skins["top-exterior"])
    assert abs(min(p[0] for p in body)) < 0.1 and abs(max(p[0] for p in body) - 176) < 0.1
    assert abs(max(abs(p[1]) for p in body) - 34.85) < 0.05   # published width at the crease
    assert abs(min(p[2] for p in body) - 6.75) < 0.05         # Aaron's rocker height
    assert abs(max(p[2] for p in top) - 50.5) < 0.05
    # The front wheel opening is open: nothing on the side below the arch between x 20 and 38.
    assert not [p for p in body if 20 < p[0] < 38 and abs(p[1]) > 30 and p[2] < 21]
    # The cabin is open inside the belt: no body triangle there.
    t = skins["body-exterior"]["triangles"]
    for i in range(0, len(t), 3):
        cx = sum(body[k][0] for k in t[i:i + 3]) / 3
        cy = sum(body[k][1] for k in t[i:i + 3]) / 3
        assert not (55 < cx < 130 and abs(cy) < 20)
    # Every panel corner lies inside the skin.
    _, outside = bp.loft_skin(yaml.safe_load((BODY / "skin.yml").read_text()))
    pts = {p["id"]: [v / bp.MM for v in p["mm"]] for p in pkg["points"]}
    for q in pkg["panels"]:
        for pid in q["points"]:
            x, y, z = pts[pid]
            assert outside(x - x_off, y, z) < 0.5, pid
