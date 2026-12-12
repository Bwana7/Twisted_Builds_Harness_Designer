#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""harness_checks: best-practice rules and current-based wire sizing for a .tbh harness.

Reads a Harness Designer file plus three data files:
  partslib.yml  components: pin roles, datasheet currents and ratings, each with a source
  tables.yml    published sizing tables (ampacity, derating, fuse limit, voltage drop, resistance)
  design.yml    this harness: system voltage, insulation rating, operating point, fuses

Traces each load's current from its pins through splices to its source (relay output, ECU 5 V
reference) and to its return (ECU output or ground), sums current per wire, and runs the rules.
Findings name the table or datasheet they rest on. Missing datasheet data is reported, never guessed.

    python3 harness_checks.py harness.tbh --design design.yml -o checks.json
"""
from __future__ import annotations

import argparse
import datetime as dt
import json
import zipfile
from collections import defaultdict, deque
from pathlib import Path

import yaml

HERE = Path(__file__).resolve().parent
SOURCES_ROLES = {"relay_output", "vref_out", "power_source"}
GROUND_ROLES = {"ground_point", "power_ground", "ground"}


class Harness:
    def __init__(self, path: Path, lib: dict):
        with zipfile.ZipFile(path) as z:
            d = {n: json.loads(z.read(n)) for n in z.namelist() if n.endswith(".json")}
        self.lib = lib
        self.connectors = {c["id"]: c for c in d.get("connectors.json", [])}
        self.pins = {p["id"]: (c, p) for c in self.connectors.values() for p in c["pins"]}
        self.splices = {s["id"]: s for s in d.get("splices.json", [])}
        self.frees = {f["id"]: f for f in d.get("freeEnds.json", [])}
        self.wires = d.get("wires.json", [])
        self.wire_by_id = {w["id"]: w for w in self.wires}
        self.cables = d.get("cables.json", [])
        lay = d.get("layout.json", {})
        self.segments = {s["id"]: s for s in lay.get("segments", [])}
        self.layout_node_of_item = {}
        for n in lay.get("nodes", []):
            for ref in [n.get("refId")] + list(n.get("sharedRefIds", [])):
                if ref:
                    self.layout_node_of_item[ref] = n["id"]
        self.seg_adj = defaultdict(list)
        for s in self.segments.values():
            self.seg_adj[s["nodeA"]].append((s["id"], s["nodeB"]))
            self.seg_adj[s["nodeB"]].append((s["id"], s["nodeA"]))
        self.adj = defaultdict(list)
        for w in self.wires:
            a, b = self.node(w["endA"]), self.node(w["endB"])
            self.adj[a].append((w, b))
            self.adj[b].append((w, a))
        self._routes = {}

    # ---- nodes and roles
    @staticmethod
    def node(end: dict):
        if end["type"] == "pin":
            return ("pin", end["pinId"])
        if end["type"] == "splice":
            return ("splice", end["spliceId"])
        return ("free", end["freeEndId"])

    def item_id(self, node):
        if node[0] == "pin":
            return self.pins[node[1]][0]["id"]
        return node[1]

    def part_of(self, node):
        if node[0] == "pin":
            ref = self.pins[node[1]][0].get("partRef")
        elif node[0] == "free":
            ref = self.frees[node[1]].get("partRef")
        else:
            return None, None
        return (ref, self.lib["parts"].get(ref)) if ref else (None, None)

    def pin_info(self, node) -> dict:
        ref, part = self.part_of(node)
        if node[0] == "splice":
            return {"role": "splice"}
        if node[0] == "free":
            f = self.frees[node[1]]
            if part:
                return dict(part.get("pins", {}).get("1", {}))
            if f.get("symbol") in ("ground", "chassisGround"):
                return {"role": "ground_point"}
            return {"role": None}
        if not part:
            return {"role": None}
        label = self.pins[node[1]][1]["label"]
        return dict(part.get("pins", {}).get(label, {"role": None}))

    def role(self, node):
        return self.pin_info(node).get("role")

    def name(self, node) -> str:
        if node[0] == "pin":
            c, p = self.pins[node[1]]
            return f'{c["label"]}:{p["label"]}'
        if node[0] == "splice":
            return self.splices[node[1]]["label"]
        return self.frees[node[1]]["label"]

    # ---- electrical traversal through splices
    def reach(self, start, target_roles):
        """Paths from start to nodes with a target role, passing only through splices."""
        found = []
        parent = {start: None}
        q = deque([start])
        while q:
            n = q.popleft()
            for w, m in self.adj[n]:
                if m in parent:
                    continue
                parent[m] = (n, w)
                if self.role(m) in target_roles:
                    path, cur = [], m
                    while parent[cur]:
                        cur, wire = parent[cur][0], parent[cur][1]
                        path.append(wire)
                    found.append((m, path))
                elif m[0] == "splice":
                    q.append(m)
        return found

    def net_wires(self, start):
        """Every wire electrically joined to start through splices."""
        seen_n, seen_w = {start}, []
        q = deque([start])
        while q:
            n = q.popleft()
            for w, m in self.adj[n]:
                if w["id"] not in {x["id"] for x in seen_w}:
                    seen_w.append(w)
                if m not in seen_n:
                    seen_n.add(m)
                    if m[0] == "splice":
                        q.append(m)
        return seen_w

    # ---- layout routes
    def route(self, wire):
        if wire["id"] in self._routes:
            return self._routes[wire["id"]]
        a = self.layout_node_of_item.get(self.item_id(self.node(wire["endA"])))
        b = self.layout_node_of_item.get(self.item_id(self.node(wire["endB"])))
        result = None
        if a and b:
            parent = {a: None}
            q = deque([a])
            while q:
                n = q.popleft()
                if n == b:
                    break
                for sid_, m in self.seg_adj[n]:
                    if m not in parent:
                        parent[m] = (n, sid_)
                        q.append(m)
            if b in parent:
                segs, cur = [], b
                while parent[cur]:
                    cur, s = parent[cur]
                    segs.append(s)
                result = segs
        self._routes[wire["id"]] = result
        return result


def awg(wire):
    g = wire["gauge"]
    return int(g["value"]) if g["system"] == "awg" else None


def load_current(part: dict, design: dict):
    """(amps or None, basis, source, status) from datasheet data only."""
    if part is None:
        return None, "no library part", None, None
    if part.get("current_a") is not None:
        return float(part["current_a"]), part.get("basis", "datasheet"), part.get("source"), part.get("status")
    cb = part.get("current_by")
    if cb:
        var = cb["variable"]
        x = (design.get("operating_point") or {}).get(var)
        if x is None:
            return None, f"design.yml has no operating_point.{var}", cb.get("source"), cb.get("status")
        rows = sorted(cb["rows"], key=lambda r: r["at"])
        row = next((r for r in rows if r["at"] >= x), None)
        note = ""
        if row is None:
            row, note = rows[-1], f"; {x} is above the table, last row used"
        cols = cb.get("columns", {})
        value = max(row[k] for k in cols)
        basis = (f"datasheet row at {row['at']} (next listed point at or above {var} = {x}), "
                 f"highest of {', '.join(cols.values())} columns{note}")
        return float(value), basis, cb.get("source"), cb.get("status")
    return None, part.get("data_gap", "no datasheet current"), None, None


def run(h: Harness, tables: dict, design: dict) -> dict:
    lib = h.lib
    amp = tables["ampacity"]
    rating = int(design.get("insulation_rating_c", 125))
    amp_table = {int(k): v for k, v in amp["by_rating"][rating].items()}
    eng_factor = amp["engine_space_factor"][rating]
    findings = []

    def add(rule, severity, title, detail, items=(), cite=None):
        findings.append({"rule": rule, "severity": severity, "title": title, "detail": detail,
                         "items": list(items), "cite": cite})

    cur = defaultdict(float)          # wire id -> known amps
    unknown = defaultdict(set)        # wire id -> loads with unknown current
    contributors = defaultdict(list)  # wire id -> "load: amps"
    power = set()                     # wires carrying load current (for bundle counts)
    node_load = defaultdict(float)    # source/sink node -> known amps
    node_unknown = defaultdict(set)
    node_types = defaultdict(set)     # source/sink node -> load types (motor, inductive, ...)
    load_paths = []                   # (load name, amps, class, [wires]) for voltage drop
    gaps = defaultdict(list)          # part ref -> instances without datasheet current

    def charge(path, amps, who, power_path=True):
        for w in path:
            if amps is None:
                unknown[w["id"]].add(who)
            else:
                cur[w["id"]] += amps
                contributors[w["id"]].append(f"{who} {amps:g} A")
            if power_path:
                power.add(w["id"])

    # ---- enumerate loads
    load_nodes = []
    for c in h.connectors.values():
        for p in c["pins"]:
            load_nodes.append(("pin", p["id"]))
    for f in h.frees.values():
        load_nodes.append(("free", f["id"]))

    for n in load_nodes:
        info = h.pin_info(n)
        role = info.get("role")
        ref, part = h.part_of(n)
        if role not in ("supply", "switched_return", "power_return", "sensor_supply", "power_in"):
            continue
        who = h.name(n) if n[0] == "free" else h.pins[n[1]][0]["label"]
        if role == "power_in":
            amps, basis, src = info.get("current_a"), info.get("basis", ""), info.get("source")
        else:
            amps, basis, src, _ = load_current(part, design)
            if amps is None and part is not None and part.get("kind") in ("load", "sensor", "actuator"):
                if who not in gaps[ref]:
                    gaps[ref].append(who)
        targets = {"supply": SOURCES_ROLES, "sensor_supply": SOURCES_ROLES, "power_in": SOURCES_ROLES,
                   "switched_return": {"low_side_output"}, "power_return": GROUND_ROLES}[role]
        hits = h.reach(n, targets)
        if not hits:
            add("TRACE", "warning", f"{h.name(n)} has no path to a {'source' if 'supply' in role or role == 'power_in' else 'return'}",
                f"Role {role}: no {', '.join(sorted(targets))} reached through splices.", [h.name(n)])
            continue
        if len(hits) > 1:
            add("TRACE", "warning", f"{h.name(n)} reaches more than one {role} target",
                "Parallel paths; currents are charged to every path.", [h.name(m) for m, _ in hits])
        for target, path in hits:
            node_types[target].add((part or {}).get("load_type"))
            charge(path, amps, who)
            if amps is None:
                node_unknown[target].add(who)
            else:
                node_load[target] += amps
            if role in ("supply", "power_in", "switched_return", "power_return") and amps is not None:
                cls = (part or {}).get("vdrop_class", "critical")
                load_paths.append((who, amps, cls, path))

    # ---- relay coils: coil current from the relay datasheet, CTL pin to its driver
    for c in h.connectors.values():
        ref = c.get("partRef")
        part = lib["parts"].get(ref) if ref else None
        if not part or part.get("kind") != "pdm":
            continue
        relay = lib["parts"].get(part.get("relay"), {})
        coil = (relay.get("coil_current_a") or {}).get("value")
        for p in c["pins"]:
            if part["pins"].get(p["label"], {}).get("role") != "relay_coil_ctl":
                continue
            n = ("pin", p["id"])
            for target, path in h.reach(n, {"low_side_output", "trigger"}):
                charge(path, coil, f'{c["label"]} {p["label"]} coil', power_path=False)
                node_load[target] += coil or 0

    # ---- rule: twisted / shielded cables run whole
    # Each conductor's route starts and ends with the breakout stub to its own pin or splice; the
    # twist and shield can only run on the trunk between breakouts, so compare trunks.
    for cb in h.cables:
        routes = {wid: h.route(h.wire_by_id[wid]) for wid in cb["wireIds"]}
        names = {wid: h.wire_by_id[wid]["name"] for wid in cb["wireIds"]}
        if any(r is None for r in routes.values()):
            add("CABLE-ROUTE", "warning", f"{cb['label']}: a conductor is not placed in the layout", "", names.values())
            continue
        trunks = {wid: frozenset(r[1:-1]) for wid, r in routes.items()}
        if len(set(trunks.values())) > 1:
            base = max(trunks.values(), key=len)
            short = [names[w] for w, s in trunks.items() if s != base]
            add("CABLE-ROUTE", "error", f"{cb['label']} would split: its conductors take different trunks",
                f"Feed every conductor from the same breakout so the twist and shield cover the whole run. "
                f"Different: {', '.join(short)}.", names.values(),
                "Best practice for twisted/shielded cables (Harness Designer's CableSplit compares full routes).")
        else:
            add("CABLE-ROUTE", "ok", f"{cb['label']}: all conductors share one trunk between breakouts",
                "Harness Designer 0.1.1 compares full routes including the breakout stubs, so it still lists "
                "this cable when conductors end on different items at the same branch.", names.values())

    # ---- rule: shield drained at one end, at the ECU
    for cb in h.cables:
        if not cb.get("shieldWireId"):
            continue
        sw = h.wire_by_id[cb["shieldWireId"]]
        ends = [h.node(sw["endA"]), h.node(sw["endB"])]
        connected = [e for e in ends if not (e[0] == "free" and h.frees[e[1]]["kind"] in ("bare", "cut"))]
        if len(connected) != 1:
            add("SHIELD-DRAIN", "error", f"{cb['label']}: shield connected at {len(connected)} ends",
                "Drain a signal shield at one end only, at the ECU, to avoid a ground loop.", [sw["name"]])
            continue
        e = connected[0]
        _, part = h.part_of(e)
        at_ecu = bool(part and part.get("kind") == "ecu" and h.role(e) in ("ground", "sensor_ground"))
        add("SHIELD-DRAIN", "ok" if at_ecu else "warning",
            f"{cb['label']}: shield drained at {h.name(e)}" + ("" if at_ecu else " (not an ECU ground pin)"),
            "", [sw["name"]])

    # ---- rule: sensor returns go to the ECU sensor ground only
    bad, good = [], 0
    for n in load_nodes:
        if h.role(n) != "sensor_return":
            continue
        hits = h.reach(n, {"sensor_ground"} | GROUND_ROLES)
        roles = {h.role(m) for m, _ in hits}
        if roles == {"sensor_ground"}:
            good += 1
        else:
            bad.append(f"{h.name(n)} reaches {', '.join(sorted(r or 'nothing' for r in roles)) or 'nothing'}")
    if bad:
        add("SENSOR-RETURN", "error", "Sensor returns that do not end only at the ECU sensor ground",
            "Keep sensor returns off power grounds: run them to the ECU sensor-ground pin.", bad)
    if good:
        add("SENSOR-RETURN", "ok", f"{good} sensor returns end only at the ECU sensor ground", "")

    # ---- rule: ECU output and reference limits
    for n in list(node_load) + list(node_unknown):
        info = h.pin_info(n)
        if info.get("role") not in ("low_side_output", "vref_out") or "rating_a" not in info:
            continue
        load, rate = node_load.get(n, 0.0), info["rating_a"]
        unk = sorted(node_unknown.get(n, []))
        src = lib["sources"].get(info.get("source"), {}).get("title", info.get("source"))
        sev = "error" if load > rate else ("info" if unk else "ok")
        detail = f"{load:.3g} A known against {rate:g} A rated ({src}, {info.get('status', '')})."
        if unk:
            detail += f" Not counted (no datasheet current): {', '.join(unk)}."
        if any("coil" in x for x in contributors_for(h, n, contributors)):
            detail += " Relay coil current is the datasheet coil rating; the R1 coil resistor's current is not counted."
        add("ECU-OUTPUT", sev, f"{h.name(n)}: {load:.3g} A of {rate:g} A", detail, [h.name(n)])

    # ---- rules: relay outputs, PDM terminals, fuses
    fuses = {k: float(v) for k, v in (design.get("fuses") or {}).items()}
    over = tables["overcurrent"]
    for c in h.connectors.values():
        part = lib["parts"].get(c.get("partRef") or "")
        if not part or part.get("kind") != "pdm":
            continue
        relay = lib["parts"].get(part.get("relay"), {})
        contact = (relay.get("contact_rating_a") or {}).get("value")
        motor = (relay.get("motor_rating_a") or {}).get("value")
        term = (part.get("terminal_rating_a") or {}).get("value")
        for p in c["pins"]:
            if part["pins"].get(p["label"], {}).get("role") != "relay_output":
                continue
            n = ("pin", p["id"])
            key = f'{c["label"]}:{p["label"]}'
            load, unk = node_load.get(n, 0.0), sorted(node_unknown.get(n, []))
            if not load and not unk:
                continue
            tail = f" Not counted (no datasheet current): {', '.join(unk)}." if unk else ""
            motor_load = "motor" in node_types.get(n, set())
            if contact is not None:
                over_motor = motor_load and motor is not None and load > motor
                sev = "error" if load > contact else ("warning" if over_motor else ("info" if unk else "ok"))
                kind = "motor load" if motor_load else "load"
                add("RELAY", sev, f"{key}: {load:.3g} A {kind} on a {contact:g} A contact",
                    f"Song Chuan rates the contact {contact:g} A resistive; a distributor datasheet lists the 303 "
                    f"series at {motor:g} A for motor loads.{tail}", [key])
            if term is not None and load > term:
                add("PDM-TERMINAL", "error", f"{key}: {load:.3g} A over the {term:g} A terminal rating", "", [key])
            fuse = fuses.get(key)
            if fuse is None:
                add("FUSE", "warning", f"{key}: no fuse rating in design.yml", "Add it under fuses:.", [key])
                continue
            if load > fuse:
                add("FUSE", "error", f"{key}: {load:.3g} A load on a {fuse:g} A fuse", "The fuse will open.", [key])
            elif load > 0.8 * fuse:
                add("FUSE", "advice", f"{key}: load is {100 * load / fuse:.0f}% of the {fuse:g} A fuse",
                    "Little margin for start-up surge. Advisory shop practice, not a table rule.", [key])
            limit_pct = over["max_fuse_percent_of_table"]
            unprotected, unrated = [], []
            for w in h.net_wires(n):
                g = awg(w)
                if g in amp_table:
                    if fuse > amp_table[g] * limit_pct / 100:
                        unprotected.append(f'{w["circuitId"]} {w["name"]} ({g} AWG)')
                else:
                    unrated.append(f'{w["circuitId"]} {w["name"]} ({g} AWG)')
            if unprotected:
                add("FUSE", "error", f"{key}: {fuse:g} A fuse is too big for some wires",
                    f"33 CFR 183.455 allows at most {limit_pct}% of the Table 5 rating.", unprotected,
                    tables["sources"][over["source"]]["title"])
            if unrated:
                add("FUSE", "warning", f"{key}: {len(unrated)} wires below the table's smallest size",
                    f"Table 5 starts at {amp['smallest_rated_awg']} AWG, so the {fuse:g} A fuse's protection of "
                    f"these wires can't be checked against it. Fuse them separately or size them up.", unrated,
                    tables["sources"][over["source"]]["title"])

    # ---- rule: ampacity with engine-space and bundle derating
    seg_power = defaultdict(int)
    for w in h.wires:
        if w["id"] in power:
            for s in h.route(w) or []:
                seg_power[s] += 1

    def bundle_factor(n):
        for row in amp["bundle_factor"]:
            if row["min"] <= n <= row["max"]:
                return row["factor"]
        return 1.0

    wire_rows = []
    for w in h.wires:
        g = awg(w)
        route = h.route(w) or []
        engine = any(h.segments[s].get("zone") == "engine" for s in route)
        crowd = max((seg_power[s] for s in route), default=1 if w["id"] in power else 0)
        bf = bundle_factor(crowd) if w["id"] in power else 1.0
        factor = (eng_factor if engine else 1.0) * bf
        amps = cur.get(w["id"], 0.0)
        unk = sorted(unknown.get(w["id"], []))
        allowed = amp_table.get(g, None)
        allowed = allowed * factor if allowed is not None else None
        min_awg = None
        if amps >= amp["exempt_below_amps"]:
            for gg in sorted(amp_table, reverse=True):
                if amp_table[gg] * factor >= amps:
                    min_awg = gg
                    break
        status = "ok"
        if amps and allowed is not None and amps > allowed:
            status = "over"
        elif amps >= amp["exempt_below_amps"] and allowed is None:
            status = "unrated"
        elif unk and w["id"] in power:
            status = "incomplete"
        wire_rows.append({
            "id": w["id"], "circuitId": w.get("circuitId", ""), "name": w["name"], "awg": g,
            "current_a": round(amps, 3), "unknown_loads": unk, "contributors": contributors.get(w["id"], []),
            "engine_space": engine, "bundle_count": crowd if w["id"] in power else 0,
            "factor": round(factor, 3), "allowed_a": round(allowed, 1) if allowed is not None else None,
            "min_awg": min_awg, "status": status,
            "route_length_mm": round(sum(h.segments[s]["lengthMm"] for s in route), 1) if route else None,
        })
    over_rows = [r for r in wire_rows if r["status"] == "over"]
    if over_rows:
        add("AMPACITY", "error", f"{len(over_rows)} wires carry more than their derated rating",
            "Table 5 rating x engine-space factor x bundle factor.",
            [f'{r["circuitId"]} {r["name"]}: {r["current_a"]} A > {r["allowed_a"]} A' for r in over_rows],
            tables["sources"][amp["source"]]["title"])
    unrated_rows = [r for r in wire_rows if r["status"] == "unrated"]
    if unrated_rows:
        add("AMPACITY", "warning", f"{len(unrated_rows)} wires carry 1 A or more below the table's smallest size",
            f"Table 5 starts at {amp['smallest_rated_awg']} AWG.",
            [f'{r["circuitId"]} {r["name"]} ({r["awg"]} AWG, {r["current_a"]} A)' for r in unrated_rows],
            tables["sources"][amp["source"]]["title"])
    sized = [r for r in wire_rows if r["current_a"] >= amp["exempt_below_amps"] and r["status"] == "ok"]
    if sized:
        add("AMPACITY", "ok", f"{len(sized)} wires with known current are within their derated rating", "",
            [f'{r["circuitId"]} {r["name"]}: {r["current_a"]} A of {r["allowed_a"]} A ({r["awg"]} AWG, min {r["min_awg"]})'
             for r in sized], tables["sources"][amp["source"]]["title"])

    # ---- rule: voltage drop (needs measured lengths)
    res = {int(k): v["r75"] for k, v in tables["resistance"]["ohm_per_kft"].items()}
    vlimits = tables["voltage_drop"]["limits_percent"]
    volts = float(design.get("system_voltage", 12))
    pending, vd_rows = [], []
    by_id = {r["id"]: r for r in wire_rows}
    for who, amps, cls, path in load_paths:
        lens = [by_id[w["id"]]["route_length_mm"] for w in path]
        if any(not ln for ln in lens):
            pending.append(who)
            continue
        drop = sum(cur[w["id"]] * res.get(awg(w), float("nan")) / 1000 * (by_id[w["id"]]["route_length_mm"] / 304.8)
                   for w in path)
        pct = 100 * drop / volts
        vd_rows.append(f"{who}: {pct:.1f}% (limit {vlimits[cls]}%)")
        if pct > vlimits[cls]:
            add("VOLTAGE-DROP", "error", f"{who}: {pct:.1f}% drop over the {vlimits[cls]}% limit",
                "Harness wires only; chassis or engine ground returns are not modeled.", [who],
                tables["sources"][tables["voltage_drop"]["source"]]["title"])
    if pending:
        add("VOLTAGE-DROP", "info", f"Voltage drop pending for {len(set(pending))} circuits",
            "Their routes include loom segments with no measured length yet.", sorted(set(pending)),
            tables["sources"][tables["voltage_drop"]["source"]]["title"])

    # ---- data needed
    for ref, who in sorted(gaps.items()):
        part = lib["parts"].get(ref, {})
        add("DATA", "info", f"No datasheet current: {part.get('description', ref)}",
            part.get("data_gap", ""), who)

    order = {"error": 0, "warning": 1, "advice": 2, "info": 3, "ok": 4}
    findings.sort(key=lambda f: (order[f["severity"]], f["rule"]))
    summary = defaultdict(int)
    for f in findings:
        summary[f["severity"]] += 1
    return {
        "generated": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "design": design, "insulation_rating_c": rating,
        "summary": dict(summary), "findings": findings, "wires": wire_rows,
        "sources": {**tables["sources"], **lib["sources"]},
    }


def contributors_for(h, node, contributors):
    out = []
    for w, _ in h.adj[node]:
        out += contributors.get(w["id"], [])
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("tbh", type=Path)
    ap.add_argument("--design", type=Path, required=True)
    ap.add_argument("--parts", type=Path, default=HERE / "partslib.yml")
    ap.add_argument("--tables", type=Path, default=HERE / "tables.yml")
    ap.add_argument("-o", "--output", type=Path, required=True)
    ap.add_argument("--strict", action="store_true", help="exit 1 when there are errors")
    args = ap.parse_args(argv)
    lib = yaml.safe_load(args.parts.read_text())
    tables = yaml.safe_load(args.tables.read_text())
    design = yaml.safe_load(args.design.read_text())
    result = run(Harness(args.tbh, lib), tables, design)
    args.output.write_text(json.dumps(result, indent=2))
    s = result["summary"]
    print(f"{args.output}: " + ", ".join(f"{s.get(k, 0)} {k}" for k in ("error", "warning", "advice", "info", "ok")))
    for f in result["findings"]:
        if f["severity"] in ("error", "warning", "advice"):
            print(f"  {f['severity'].upper():8} {f['rule']:14} {f['title']}")
    return 1 if args.strict and s.get("error") else 0


if __name__ == "__main__":
    raise SystemExit(main())
