#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a Harness Designer vehicle package from factory underbody dimensions and a body survey.

1. Underbody reference points: the factory tram table (plan distances between body holes, left to
   right and side to side, and heights above the factory datum) is solved by least squares for
   each point's fore-aft position and half-width. The residuals show how well the printed
   dimensions agree with each other.
2. Body points measured on the car (survey CSV, inches): x along a floor centerline from the
   plumb line of a reference point, y across from the centerline (+ to the right, passenger
   side), z up from the floor. Rows that name a reference point (`ref`) tie the floor to the
   factory datum (a plane fitted to their height differences) and check the survey against the
   factory geometry.
3. Rough-in estimates (CSV, inches, optional): body points and parts placed from tape readings,
   photos and inference before they are surveyed, each with its error band and its basis. x is in
   package coordinates (from the factory origin point), or along a tape laid beside the car when
   meta.yml has estimates_frame: a factory point read on that tape (x_tie_ref, x_tie_tape_in) ties
   the two. z is above the factory datum. A survey row with the same id replaces the estimate.
4. Panels (YAML) through measured, estimated or reference points; a panel goes in once all its
   points exist. The build reports how far each panel's corners are from one flat plane.

Package coordinates: millimeters, x rearward from the factory origin point, y right, z up from
the factory datum. Factory and estimated points are [VERIFY]; measured points are [CONFIRMED].

  build_package.py fisher_underbody.yml --survey survey.csv --estimates estimates.csv \\
      --panels panels.yml --meta meta.yml -o package.json
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import re
import sys
from pathlib import Path

import yaml

MM = 25.4


# ------------------------------------------------------------------ factory tram table
def solve_underbody(table: dict):
    order = table["order"]
    origin = table["origin"]
    pts = table["points"]
    eqs = table["horizontal"]
    # unknowns: x of every point but the origin, then w (half-width) of every point
    xs = [p for p in order if p != origin]
    idx = {("x", p): i for i, p in enumerate(xs)}
    idx.update({("w", p): len(xs) + i for i, p in enumerate(order)})
    n = len(idx)
    # starting guess: points 25 in apart, half-width 18 in
    v = [0.0] * n
    for k, p in enumerate(order):
        if p != origin:
            v[idx[("x", p)]] = 25.0 * k
        v[idx[("w", p)]] = 18.0

    def get(kind, p):
        if kind == "x" and p == origin:
            return 0.0
        return v[idx[(kind, p)]]

    def residuals_and_jacobian():
        res, jac = [], []
        for e in eqs:
            row = [0.0] * n
            if e["kind"] == "across":
                res.append(2 * get("w", e["a"]) - e["in"])
                row[idx[("w", e["a"])]] = 2.0
            else:
                a, b = e["a"], e["b"]
                dx = get("x", a) - get("x", b)
                sgn = 1.0 if e["kind"] == "opposite" else -1.0
                dw = get("w", a) + sgn * get("w", b)
                d = math.hypot(dx, dw)
                res.append(d - e["in"])
                if a != origin:
                    row[idx[("x", a)]] += dx / d
                if b != origin:
                    row[idx[("x", b)]] -= dx / d
                row[idx[("w", a)]] += dw / d
                row[idx[("w", b)]] += sgn * dw / d
            jac.append(row)
        return res, jac

    for _ in range(50):
        r, J = residuals_and_jacobian()
        # normal equations J^T J d = -J^T r
        A = [[sum(J[k][i] * J[k][j] for k in range(len(J))) for j in range(n)] for i in range(n)]
        g = [-sum(J[k][i] * r[k] for k in range(len(J))) for i in range(n)]
        d = gauss(A, g)
        for i in range(n):
            v[i] += d[i]
        if max(abs(x) for x in d) < 1e-9:
            break
    r, _ = residuals_and_jacobian()
    coords = {p: (get("x", p), get("w", p), pts[p]["z"]) for p in order}
    report = [(e["id"], e["in"], ri) for e, ri in zip(eqs, r)]
    return coords, report


def gauss(A, b):
    n = len(b)
    M = [row[:] + [b[i]] for i, row in enumerate(A)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(M[r][c]))
        if abs(M[p][c]) < 1e-12:
            raise SystemExit("underbody table does not fix every point (singular system)")
        M[c], M[p] = M[p], M[c]
        for r in range(n):
            if r != c:
                f = M[r][c] / M[c][c]
                for k in range(c, n + 1):
                    M[r][k] -= f * M[c][k]
    return [M[i][n] / M[i][i] for i in range(n)]


# ------------------------------------------------------------------ survey
def inches(text: str):
    """12.375, 12 3/8, 12-3/8 or 3/8 -> float inches; blank -> None."""
    t = (text or "").strip().replace('"', "")
    if not t:
        return None
    m = re.fullmatch(r"(-?)(\d+(?:\.\d+)?)?(?:[ -]?(\d+)/(\d+))?", t)
    if not m or (m.group(2) is None and m.group(3) is None):
        raise ValueError(f"not a length in inches: {text!r}")
    sign = -1 if m.group(1) else 1
    whole = float(m.group(2) or 0)
    frac = int(m.group(3)) / int(m.group(4)) if m.group(3) else 0.0
    return sign * (whole + frac)


def read_survey(path: Path):
    rows = []
    with path.open(newline="") as f:
        for line, row in enumerate(csv.DictReader(f), start=2):
            row = {k: (v or "").strip() for k, v in row.items() if k}
            if not row.get("id") or row["id"].startswith("#"):
                continue
            try:
                vals = {k: inches(row.get(k, "")) for k in ("x_in", "y_in", "z_in", "dx_in", "dy_in", "dz_in", "tol_in")}
            except ValueError as e:
                raise SystemExit(f"{path.name} line {line}: {e}")
            row.update(vals)
            rows.append(row)
    return rows


def fit_datum(refs):
    """Floor-to-datum offset as a plane a + b x + c y from (x, y, offset) samples."""
    if not refs:
        return None
    if len(refs) < 3:
        a = sum(o for _, _, o in refs) / len(refs)
        return lambda x, y: a
    A = [[1.0, x, y] for x, y, _ in refs]
    b = [o for _, _, o in refs]
    AtA = [[sum(A[k][i] * A[k][j] for k in range(len(A))) for j in range(3)] for i in range(3)]
    Atb = [sum(A[k][i] * b[k] for k in range(len(A))) for i in range(3)]
    try:
        a0, b0, c0 = gauss(AtA, Atb)
    except SystemExit:  # all samples on a line: fall back to the mean
        a0, b0, c0 = sum(b) / len(b), 0.0, 0.0
    return lambda x, y: a0 + b0 * x + c0 * y


def ref_point(coords, ref: str):
    """'td-L' -> factory (x, y, z) in inches."""
    m = re.fullmatch(r"([a-z]+)-([LR])", ref)
    if not m or m.group(1) not in coords:
        raise SystemExit(f"unknown reference point {ref!r} (use e.g. td-L, mg-R)")
    x, w, z = coords[m.group(1)]
    return x, (-w if m.group(2) == "L" else w), z


def flatness(pts):
    """Largest distance (same units as pts) of the corners from their best plane (Newell normal)."""
    n = [0.0, 0.0, 0.0]
    for i, a in enumerate(pts):
        b = pts[(i + 1) % len(pts)]
        n[0] += (a[1] - b[1]) * (a[2] + b[2])
        n[1] += (a[2] - b[2]) * (a[0] + b[0])
        n[2] += (a[0] - b[0]) * (a[1] + b[1])
    ln = math.sqrt(sum(c * c for c in n))
    if ln < 1e-9:
        return float("inf")  # corners on a line
    n = [c / ln for c in n]
    c = [sum(p[k] for p in pts) / len(pts) for k in range(3)]
    return max(abs(sum((p[k] - c[k]) * n[k] for k in range(3))) for p in pts)


def mirrored(pid: str):
    if pid.endswith("-L"):
        return pid[:-2] + "-R"
    if pid.endswith("-R"):
        return pid[:-2] + "-L"
    return None


# ------------------------------------------------------------------ main
def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("underbody", type=Path, help="factory tram table (YAML)")
    ap.add_argument("--survey", type=Path, help="body survey (CSV, inches)")
    ap.add_argument("--estimates", type=Path, help="rough-in estimates (CSV, inches; x frame per meta.yml)")
    ap.add_argument("--panels", type=Path, help="panels through point ids (YAML)")
    ap.add_argument("--meta", type=Path, required=True, help="package id, name, years, notes (YAML)")
    ap.add_argument("-o", "--output", type=Path, required=True)
    args = ap.parse_args(argv)

    table = yaml.safe_load(args.underbody.read_text())
    coords, report = solve_underbody(table)
    src = table["source"]
    print(f"underbody: {len(coords)} points from {len(report)} dimensions; residuals (printed - solved):")
    for k, d, r in report:
        print(f"  {k:>2} {d:9.4f} in  {-r:+.4f} in ({-r * MM:+.1f} mm)")
    worst = max(abs(r) for _, _, r in report)
    print(f"  largest {worst:.4f} in ({worst * MM:.1f} mm); the manual's tolerance is 1/16 in (1.6 mm)")

    meta = yaml.safe_load(args.meta.read_text())
    sources = [{"id": src["id"], "title": src["title"], "detail": src["detail"]}]
    points = []
    have = {}
    for key in table["order"]:
        x, w, z = coords[key]
        p = table["points"][key]
        for side, sgn in (("L", -1), ("R", 1)):
            pid = f"{key}-{side}"
            mm = [round(x * MM, 1), round(sgn * w * MM, 1), round(z * MM, 1)]
            note = f"Solved from the tram table: x {x:.3f} in, half-width {w:.3f} in; height {p.get('z_dim', '')} {z} in."
            if p.get("note"):
                note += " " + p["note"]
            points.append({"id": pid, "name": f"{p['name']} {side}", "mm": mm, "status": "verify",
                           "source": src["id"], "note": note})
            have[pid] = "verify"

    parts = []
    xyz = {p["id"]: [v / MM for v in p["mm"]] for p in points}  # inches, for the flatness check
    if args.survey:
        survey = read_survey(args.survey)
        origin_ref = meta.get("survey_origin")  # e.g. fs: x measured from the plumb line of fs
        if not origin_ref or origin_ref not in coords:
            raise SystemExit("meta.yml: survey_origin must name an underbody point (e.g. fs)")
        x0 = coords[origin_ref][0]
        sources.append({"id": "survey", "title": meta.get("survey_title", "Body survey on the car"),
                        "detail": meta.get("survey_detail", args.survey.name)})
        refs, checks = [], []
        for row in survey:
            if row.get("ref") and row["x_in"] is not None and row["y_in"] is not None and row["z_in"] is not None:
                fx, fy, fz = ref_point(coords, row["ref"])
                X = row["x_in"] + x0
                refs.append((X, row["y_in"], row["z_in"] - fz))
                checks.append((row["ref"], X - fx, row["y_in"] - fy))
        datum = fit_datum(refs)
        if checks:
            print(f"survey: {len(checks)} reference points measured; plan difference from the factory geometry:")
            for ref, dx, dy in checks:
                print(f"  {ref:6} x {dx:+.3f} in ({dx * MM:+.1f} mm), y {dy:+.3f} in ({dy * MM:+.1f} mm)")
        given = {row["id"] for row in survey if row["x_in"] is not None}
        measured = 0
        for row in survey:
            if row.get("ref") or row["x_in"] is None or row["y_in"] is None or row["z_in"] is None:
                continue
            if datum is None:
                raise SystemExit("survey: measure at least one reference point (ref column) to tie the floor to the datum")
            X, Y = row["x_in"] + x0, row["y_in"]
            Z = row["z_in"] - datum(X, Y)
            kind = row.get("kind") or "point"
            twins = [(row["id"], Y)]
            twin = mirrored(row["id"])
            if row.get("mirror", "").lower() in ("yes", "y", "1", "true") and twin and twin not in given:
                twins.append((twin, -Y))
            for pid, y in twins:
                if kind == "part":
                    size = [row["dx_in"], row["dy_in"], row["dz_in"]]
                    if None in size:
                        raise SystemExit(f"survey: part {pid} needs dx_in, dy_in and dz_in")
                    parts.append({"id": pid, "name": row.get("name") or pid, "group": row.get("group", ""),
                                  "center": [round(X * MM, 1), round(y * MM, 1), round(Z * MM, 1)],
                                  "size": [round(s * MM, 1) for s in size], "status": "confirmed",
                                  "source": "survey"})
                else:
                    points.append({"id": pid, "name": row.get("name") or pid,
                                   "mm": [round(X * MM, 1), round(y * MM, 1), round(Z * MM, 1)],
                                   "status": "confirmed", "source": "survey",
                                   **({"note": row["note"]} if row.get("note") else {})})
                    have[pid] = "confirmed"
                    xyz[pid] = [X, y, Z]
                measured += 1
        print(f"survey: {measured} points and parts placed")

    if args.estimates:
        est = read_survey(args.estimates)
        given = {row["id"] for row in est}
        placed_parts = {q["id"] for q in parts}
        used, replaced = 0, []
        x_off = 0.0
        frame = meta.get("estimates_frame")
        if frame:
            tie = frame["x_tie_ref"]
            if tie not in coords:
                raise SystemExit(f"estimates_frame: {tie!r} is not an underbody point")
            x_off = coords[tie][0] - float(frame["x_tie_tape_in"])
            print(f"estimates: tape x {frame['x_tie_tape_in']} at {tie} -> package x = tape x {x_off:+.2f} in")
        for row in est:
            if None in (row["x_in"], row["y_in"], row["z_in"]):
                raise SystemExit(f"{args.estimates.name}: estimate {row['id']} needs x_in, y_in and z_in")
            if not row.get("basis") or row["tol_in"] is None:
                raise SystemExit(f"{args.estimates.name}: estimate {row['id']} needs tol_in and basis")
            kind = row.get("kind") or "point"
            twins = [(row["id"], row["y_in"])]
            twin = mirrored(row["id"])
            if row.get("mirror", "").lower() in ("yes", "y", "1", "true") and twin and twin not in given:
                twins.append((twin, -row["y_in"]))
            note = f"Rough-in estimate, within {row['tol_in']:g} in: {row['basis']}"
            for pid, y in twins:
                if pid in have or pid in placed_parts:
                    replaced.append(pid)
                    continue
                X, Z = row["x_in"] + x_off, row["z_in"]
                if kind == "part":
                    size = [row["dx_in"], row["dy_in"], row["dz_in"]]
                    if None in size:
                        raise SystemExit(f"{args.estimates.name}: part {pid} needs dx_in, dy_in and dz_in")
                    parts.append({"id": pid, "name": row.get("name") or pid, "group": row.get("group", ""),
                                  "center": [round(X * MM, 1), round(y * MM, 1), round(Z * MM, 1)],
                                  "size": [round(v * MM, 1) for v in size], "status": "verify",
                                  "source": "rough-in"})
                else:
                    points.append({"id": pid, "name": row.get("name") or pid,
                                   "mm": [round(X * MM, 1), round(y * MM, 1), round(Z * MM, 1)],
                                   "status": "verify", "source": "rough-in", "note": note})
                    have[pid] = "estimate"
                    xyz[pid] = [X, y, Z]
                used += 1
        sources.append({"id": "rough-in", "title": meta.get("estimates_title", "Rough-in estimates"),
                        "detail": meta.get("estimates_detail", args.estimates.name)})
        print(f"estimates: {used} points and parts placed; {len(replaced)} replaced by the survey"
              + (f" ({', '.join(replaced)})" if replaced else ""))

    panels, waiting = [], []
    if args.panels:
        for pnl in yaml.safe_load(args.panels.read_text()).get("panels", []):
            missing = [p for p in pnl["points"] if p not in have]
            if missing:
                waiting.append((pnl["id"], missing))
                continue
            kinds = {have[p] for p in pnl["points"]}
            status = "confirmed" if kinds == {"confirmed"} else "verify"
            source = "survey" if status == "confirmed" else ("rough-in" if "estimate" in kinds else src["id"])
            panels.append({"id": pnl["id"], "name": pnl["name"], "group": pnl.get("group", ""),
                           "points": pnl["points"], "status": status, "source": source})
            off = flatness([xyz[p] for p in pnl["points"]])
            if off > 0.25:
                print(f"  {pnl['id']}: corners up to {off:.2f} in ({off * MM:.0f} mm) off one plane"
                      " (the view draws it as a fan of triangles)")
        print(f"panels: {len(panels)} built, {len(waiting)} waiting for points")
        for pid, missing in waiting:
            print(f"  {pid}: needs {', '.join(missing)}")

    package = {
        "formatVersion": 1,
        "id": meta["id"], "name": meta["name"], "make": meta.get("make", ""), "model": meta.get("model", ""),
        "bodyStyle": meta.get("bodyStyle", ""), "yearFrom": meta.get("yearFrom", 0), "yearTo": meta.get("yearTo", 0),
        "demo": False, "notes": meta.get("notes", "").strip(),
        "sources": sources, "points": points, "panels": panels, "parts": parts, "looms": [], "connectors": [],
    }
    args.output.write_text(json.dumps(package, indent=1) + "\n")
    print(f"wrote {args.output}")


if __name__ == "__main__":
    sys.exit(main())
