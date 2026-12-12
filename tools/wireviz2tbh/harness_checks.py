#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""harness_checks: best-practice rules and current-based wire sizing for a .tbh harness.

Reads a Harness Designer file plus three data files:
  partslib.yml  components: pin roles, datasheet currents and ratings, each with a source
  tables.yml    published sizing tables by wire family (ampacity, derating, fuse limit, voltage drop,
                resistance); each wire is rated by its wire type: SAE J1128 (TXL/GXL/SXL) or AS22759
  design.yml    this harness: system voltage, default wire type, operating point, fuses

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
        self.wire_type_names = {t["id"]: t.get("name", "") for t in d.get("library.json", {}).get("wireTypes", [])}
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
        override = wire.get("routeSegmentIds") or []
        if a and b and override:
            # Manual route, as in Harness Designer: used only if it is a connected path a -> b.
            cur = a
            for sid_ in override:
                s = self.segments.get(sid_)
                if not s or cur not in (s["nodeA"], s["nodeB"]):
                    cur = None
                    break
                cur = s["nodeB"] if s["nodeA"] == cur else s["nodeA"]
            result = list(override) if cur == b else None
            self._routes[wire["id"]] = result
            return result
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


def awg_text(g) -> str:
    """AWG as written on wire: 0, -1, -2, -3 are 1/0 to 4/0."""
    return f"{1 - g}/0" if g is not None and g <= 0 else str(g)


class WireRater:
    """Ampacity, largest fuse and resistance for a wire, from its wire type's family in tables.yml.

    The family comes from the name of the library wire type the wire points to (wireTypeId), else
    design.yml default_wire_type. Nothing is rated for a wire whose type no family covers."""

    def __init__(self, tables: dict, type_names: dict, design: dict):
        self.t = tables
        self.fams = tables.get("wire_families", {})
        self.type_names = type_names            # wireTypeId -> wire type name
        self.default = str(design.get("default_wire_type") or "")
        self._ratings = {}

    def type_name(self, w) -> tuple[str, str]:
        tid = w.get("wireTypeId") or ""
        if tid:
            return self.type_names.get(tid, tid), "file"
        return (self.default, "design.yml default_wire_type") if self.default else ("", "")

    def family(self, w):
        """(family key or None, wire type name, True if only a generic name matched)."""
        name, _ = self.type_name(w)
        up = name.upper()
        if up:
            for field, generic in (("names", False), ("generic_names", True)):
                for key, fam in self.fams.items():
                    if any(n.upper() in up for n in fam.get(field, [])):
                        return key, name, generic
        return None, name, False

    @staticmethod
    def _column(table: dict, rating_c) -> dict:
        """The table column for the highest temperature not above the insulation rating."""
        cols = [c for c in table if int(c) <= int(rating_c)]
        return {int(g): v for g, v in table[max(cols, key=int)].items()} if cols else {}

    def ratings(self, key) -> dict:
        """AWG -> (single-conductor amps, derate rule, [source keys], basis) for a family."""
        if key not in self._ratings:
            fam, out = self.fams[key], {}
            for block in fam["ampacity"]:
                srcs = block["source"] if isinstance(block["source"], list) else [block["source"]]
                if block.get("table") == "cfr_table5":
                    vals = self._column(self.t["ampacity"]["by_rating"], fam["rating_c"])
                elif block.get("table") == "faa_table11_10":
                    vals = self._column(self.t["faa_table11_10"]["by_conductor_c"], fam["rating_c"])
                else:
                    vals = {int(g): v for g, v in block["amps"].items()}
                for g, a in vals.items():
                    out.setdefault(g, (float(a), block["derate"], srcs, block.get("basis", "")))
            self._ratings[key] = out
        return self._ratings[key]

    def factor(self, key, derate: str, engine: bool, crowd: int, power: bool) -> float:
        """Derating applied to a family's rating: Table 5 notes 1 and 2 for 'cfr', none otherwise."""
        if derate != "cfr":
            return 1.0
        amp = self.t["ampacity"]
        esf = amp["engine_space_factor"]
        cols = [c for c in esf if int(c) <= int(self.fams[key]["rating_c"])]
        f = esf[max(cols, key=int)] if engine and cols else 1.0
        if power:
            for row in amp["bundle_factor"]:
                if row["min"] <= crowd <= row["max"]:
                    f *= row["factor"]
                    break
        return f

    def fuse_limit(self, key, g):
        """(largest fuse in A, source key, rule text) or None if no table covers this size."""
        for block in self.fams[key].get("overcurrent", []):
            if block.get("rule") == "cfr150":
                table = self._column(self.t["ampacity"]["by_rating"], self.fams[key]["rating_c"])
                pct = self.t["overcurrent"]["max_fuse_percent_of_table"]
                if g in table:
                    return table[g] * pct / 100, block["source"], f"{pct}% of the 33 CFR Table 5 rating"
            else:
                fm = block["fuse_max"]
                fm = self.t[fm]["fuse_max"] if isinstance(fm, str) else fm
                fm = {int(k): v for k, v in fm.items()}
                if g in fm:
                    return float(fm[g]), block["source"], "FAA AC 43.13-1B Table 11-4 fuse column"
        return None

    def ohm_per_kft(self, key, g):
        """Resistance at 75 C in ohm/1000 ft, or None. A 20 C table value is scaled by copper's
        temperature coefficient: resistance in proportion to (234.5 C + T), annealed copper."""
        r = self.fams[key]["resistance"]
        table = self.t[r["table"]]
        if "hot" in r:
            row = {int(k): v for k, v in table["ohm_per_kft"].items()}.get(g)
            return row[r["hot"]] if row else None
        v = {int(k): x for k, x in table[r["at_20c"]].items()}.get(g)
        return v * (234.5 + 75) / (234.5 + 20) if v is not None else None

    def range_text(self, key) -> str:
        sizes = sorted(self.ratings(key), reverse=True)
        return f"{awg_text(sizes[0])} to {awg_text(sizes[-1])} AWG" if sizes else "no sizes"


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
    rater = WireRater(tables, h.wire_type_names, design)
    src_title = lambda k: tables["sources"][k]["title"]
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
    # The conductors of a twisted or shielded cable must share one unbroken run (the jacket,
    # twist and shield) and separate only at a breakout at each end, each conductor then taking
    # a single stub to its own pin or splice. Three failures are distinct:
    #   mid-run split  a conductor leaves the shared run and rejoins it (or there is none);
    #   early breakout a conductor's tail past the breakout crosses more than its own stub,
    #                  i.e. it runs untwisted along a loom branch;
    #   long fan-out   the stub lengths past a breakout exceed design max_untwisted_mm.
    # Harness Designer 0.1.1's CableSplit compares whole routes, stubs included, so it flags
    # every normal breakout where conductors end on different items; this rule does not.
    seg_len = lambda sid_: float(h.segments[sid_].get("lengthMm") or 0)
    items_at = defaultdict(list)
    for item, node in h.layout_node_of_item.items():
        lbl = (h.connectors.get(item) or h.splices.get(item) or h.frees.get(item) or {}).get("label")
        if lbl:
            items_at[node].append(lbl)

    def seg_name(sid_):
        sg = h.segments[sid_]
        if sg.get("label"):
            return sg["label"]
        ends = items_at.get(sg["nodeA"], []) + items_at.get(sg["nodeB"], [])
        return f"stub to {'/'.join(ends)}" if ends else sid_[:8]
    limit = design.get("max_untwisted_mm")
    limit_needed = []
    for cb in h.cables:
        if not (cb.get("twisted") or cb.get("shieldWireId")):
            continue
        kind = "twisted" if cb.get("twisted") else "shielded"
        routes = {wid: h.route(h.wire_by_id[wid]) for wid in cb["wireIds"]}
        names = {wid: h.wire_by_id[wid]["name"] for wid in cb["wireIds"]}
        if any(r is None for r in routes.values()):
            add("CABLE-ROUTE", "warning", f"{cb['label']}: a conductor is not routed in the layout",
                "The run cannot be checked until every conductor has a route.", names.values())
            continue
        if len(routes) < 2:
            continue
        shared = set.intersection(*(set(r) for r in routes.values()))
        fix = (f"Fix: route every conductor of {cb['label']} along one run and separate them only "
               f"at the ends.")
        if not shared:
            add("CABLE-ROUTE", "error", f"{cb['label']} splits: its conductors share no run at all",
                f"The {kind} cable cannot exist as one piece. {fix}", names.values())
            continue
        split, tails = [], defaultdict(list)          # tails[end node] = [(wid, [segments])]
        for wid, r in routes.items():
            idx = [i for i, sid_ in enumerate(r) if sid_ in shared]
            if idx != list(range(idx[0], idx[-1] + 1)):
                split.append(names[wid])
                continue
            # (tail, shared segment it meets, tail segment next to that shared segment)
            for tail, edge, inner in ((r[:idx[0]], r[idx[0]], r[idx[0] - 1] if idx[0] else None),
                                      (r[idx[-1] + 1:], r[idx[-1]], r[idx[-1] + 1] if idx[-1] + 1 < len(r) else None)):
                if not tail:
                    continue
                a, b = h.segments[edge], h.segments[inner]
                node = ({a["nodeA"], a["nodeB"]} & {b["nodeA"], b["nodeB"]}).pop()
                tails[node].append((wid, tail))
        if split:
            # Name the conductors that leave the run: the majority run is the segments used by
            # more than half the conductors; a conductor that misses part of it, or leaves it and
            # comes back, is the one off course. For a pair the majority is both, so both are named.
            use = defaultdict(int)
            for r in routes.values():
                for sid_ in set(r):
                    use[sid_] += 1
            major = {sid_ for sid_, n in use.items() if n * 2 > len(routes)}
            off = []
            for wid, r in routes.items():
                idx = [i for i, sid_ in enumerate(r) if sid_ in major]
                if not major <= set(r) or not idx or idx != list(range(idx[0], idx[-1] + 1)):
                    off.append(names[wid])
            split = off or split
            add("CABLE-ROUTE", "error",
                f"{cb['label']} splits mid-run: {', '.join(split)} leave{'s' if len(split) == 1 else ''} "
                f"the cable and rejoin{'s' if len(split) == 1 else ''} it",
                f"The {kind} pair or shield would separate between the breakouts. {fix}", split)
            continue
        early = [f"{names[w]} ({len(t)} segments: {' > '.join(seg_name(x) for x in t)})"
                 for lst in tails.values() for w, t in lst if len(t) > 1]
        if early:
            add("CABLE-ROUTE", "error", f"{cb['label']} breaks out early: conductors run outside the cable",
                f"Past the breakout these conductors cross loom segments, untwisted and unshielded, "
                f"before reaching their pin or splice. Move the breakout to the branch where they end, "
                f"or move their splice to the breakout. {fix}", early)
            continue
        problems = False
        if cb.get("shieldWireId"):
            sr = h.route(h.wire_by_id[cb["shieldWireId"]])
            if sr is not None and not shared <= set(sr):
                problems = True
                add("CABLE-ROUTE", "error", f"{cb['label']}: the shield drain leaves the cable run",
                    "The drain must follow the shield to its drained end.", [h.wire_by_id[cb["shieldWireId"]]["name"]])
        run_desc = (f"{len(shared)} shared segment{'s' if len(shared) != 1 else ''}, breakouts at "
                    f"{len(tails)} end{'s' if len(tails) != 1 else ''}")
        for node, lst in tails.items():
            last_shared = next(x for x in shared if node in (h.segments[x]["nodeA"], h.segments[x]["nodeB"]))
            where = f"after {seg_name(last_shared)}"
            unmeasured = [names[w] for w, t in lst if any(seg_len(x) <= 0 for x in t)]
            fan = max(sum(seg_len(x) for x in t) for _, t in lst)
            if unmeasured:
                problems = True
                limit_needed.append(cb["label"])
                add("CABLE-ROUTE", "warning",
                    f"{cb['label']}: untwisted fan-out {where} not verified ({len(unmeasured)} stubs have no length)",
                    "The twist ends at this breakout; each stub to a pin or splice is untwisted. Enter the "
                    "stub lengths so the fan-out can be checked against max_untwisted_mm.", unmeasured)
            elif limit is None:
                problems = True
                limit_needed.append(cb["label"])
                add("CABLE-ROUTE", "warning", f"{cb['label']}: fan-out {where} is {fan:.0f} mm; no limit set",
                    "Set max_untwisted_mm in design.yml to check it.", [names[w] for w, _ in lst])
            elif fan > float(limit):
                problems = True
                add("CABLE-ROUTE", "error", f"{cb['label']}: fan-out {where} is {fan:.0f} mm, over the "
                    f"{float(limit):.0f} mm limit", "Shorten the stubs: bring the splice or pin closer to the "
                    "breakout, or carry the cable further.", [names[w] for w, _ in lst],
                    design.get("max_untwisted_source"))
        add("CABLE-ROUTE", "ok", f"{cb['label']}: conductors{' and shield' if cb.get('shieldWireId') else ''} "
            f"stay together ({run_desc})" + (" - see the fan-out items above" if problems else ""),
            "No mid-run split and no early breakout.", names.values())
    if limit_needed and limit is None:
        add("CABLE-ROUTE", "warning", "No untwisted fan-out limit set (design.yml max_untwisted_mm)",
            "Needed to check how far conductors run untwisted past a breakout. VERIFY the value against "
            "a named source (IPC/WHMA-A-620 for the build class, or the ECU or sensor maker's wiring "
            "guidance) and record it as max_untwisted_source.", sorted(set(limit_needed)))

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

    # ---- rule: no supply wired to ground without a load between (dead short)
    # A net is everything joined by conductors alone: wires meeting at a shared pin, splice or
    # free end. A load's feed and return pins are different nets, so current through a load
    # never joins them; a net holding both a +12 V / 5 V source or feed and a ground therefore
    # has no load between them. Wire colour is checked after, as documentation only.
    POSITIVE = {"relay_output", "supply", "power_in", "vref_out", "sensor_supply"}
    NEGATIVE = GROUND_ROLES | {"sensor_ground", "sensor_return", "power_return"}
    parent = {}

    def root(n):
        parent.setdefault(n, n)
        while parent[n] != n:
            parent[n] = parent[parent[n]]
            n = parent[n]
        return n

    for w in h.wires:
        parent[root(h.node(w["endA"]))] = root(h.node(w["endB"]))
    nets = defaultdict(lambda: {"nodes": set(), "wires": []})
    for w in h.wires:
        net = nets[root(h.node(w["endA"]))]
        net["nodes"].update((h.node(w["endA"]), h.node(w["endB"])))
        net["wires"].append(w)
    shorts = 0
    convention = design.get("color_convention") or {}
    supply_bases = set(convention.get("supply", []))
    ground_bases = set(convention.get("ground", []))
    miscolored = []
    for net in nets.values():
        roles = {n: h.role(n) for n in net["nodes"]}
        rank = {"relay_output": 0, "vref_out": 1, "power_in": 2, "supply": 3, "sensor_supply": 4}
        pos = [h.name(n) for n, r in sorted(roles.items(), key=lambda kv: (rank.get(kv[1], 9), h.name(kv[0])))
               if r in POSITIVE]
        neg = sorted(h.name(n) for n, r in roles.items() if r in NEGATIVE)
        if pos and neg:
            shorts += 1
            # Name the ground nearest the main source, and the conductors between them.
            src = min((n for n, r in roles.items() if r in POSITIVE),
                      key=lambda n: (rank.get(roles[n], 9), h.name(n)))
            back, todo, hit = {src: None}, deque([src]), None
            while todo and hit is None:
                n = todo.popleft()
                for w, m in sorted(h.adj[n], key=lambda wm: h.name(wm[1])):
                    if m not in back:
                        back[m] = (n, w)
                        if roles.get(m) in NEGATIVE:
                            hit = m
                            break
                        todo.append(m)
            path, at = [], hit                  # (not "cur": that name holds wire currents)
            while back[at]:
                prev, w = back[at]
                path = [w["name"], h.name(at)] + path
                at = prev
            add("SHORT", "error", f"Dead short: {h.name(src)} is wired to {h.name(hit)}",
                f"No load between them: {' -> '.join([h.name(src)] + path)}. The whole net joins "
                f"supply ({', '.join(pos)}) to ground ({', '.join(neg)}). Find the wire that lands on "
                f"the wrong pin, splice or eyelet.",
                sorted({w["name"] for w in net["wires"]}))
            continue
        kind = "supply" if any(r in {"relay_output", "supply", "power_in"} for r in roles.values()) else \
            "ground" if neg else None
        for w in net["wires"]:
            base = w.get("baseColor", "")
            if kind == "supply" and base in ground_bases:
                miscolored.append((w, f"{base} on the +12 V net of {pos[0]}"))
            elif kind == "ground" and base in supply_bases:
                miscolored.append((w, f"{base} on the ground net of {neg[0]}"))
    if not shorts:
        add("SHORT", "ok", f"No supply is wired to ground without a load ({len(nets)} nets checked)", "")
    if convention:
        for w, why in miscolored:
            add("WIRE-COLOR", "advice", f"{w['name']}: {why}",
                "Documentation only, not an electrical fault (SHORT checks the connections). A supply "
                "colour on a ground wire, or the reverse, invites a miswire at the bench.", [w["name"]],
                "Shop colour convention (design.yml color_convention)")
        if not miscolored:
            add("WIRE-COLOR", "ok", "Supply and ground wires follow the colour convention",
                f"supply: {', '.join(sorted(supply_bases))}; ground: {', '.join(sorted(ground_bases))}")
    else:
        add("WIRE-COLOR", "info", "No colour convention set (design.yml color_convention)", "")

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
            unprotected, unrated, used = [], [], []
            for w in h.net_wires(n):
                g = awg(w)
                fam, tname, _ = rater.family(w)
                who = f'{w["circuitId"]} {w["name"]} ({awg_text(g)} AWG {tname or "no wire type"})'
                lim = rater.fuse_limit(fam, g) if fam and g is not None else None
                if lim is None:
                    unrated.append(who)
                    continue
                if lim[1] not in used:
                    used.append(lim[1])
                if fuse > lim[0]:
                    unprotected.append(f"{who}: largest fuse {lim[0]:g} A, {lim[2]}")
            if unprotected:
                add("FUSE", "error", f"{key}: {fuse:g} A fuse is too big for some wires",
                    "Each wire's limit comes from the table for its wire type.", unprotected,
                    "; ".join(src_title(s) for s in used))
            if unrated:
                add("FUSE", "warning", f"{key}: {len(unrated)} wires with no fuse limit for their size and type",
                    f"No table in tables.yml gives a largest fuse for these, so the {fuse:g} A fuse's protection "
                    f"of them can't be checked. Set their wire type, fuse them separately or size them up.", unrated)

    # ---- rule: ampacity, by each wire's wire type family (tables.yml wire_families)
    seg_power = defaultdict(int)
    for w in h.wires:
        if w["id"] in power:
            for s in h.route(w) or []:
                seg_power[s] += 1

    exempt = amp["exempt_below_amps"]
    wire_rows, untyped, generic, hot_faa, srcs_used = [], [], defaultdict(list), [], []
    for w in h.wires:
        g = awg(w)
        route = h.route(w) or []
        engine = any(h.segments[s].get("zone") == "engine" for s in route)
        is_power = w["id"] in power
        crowd = max((seg_power[s] for s in route), default=1 if is_power else 0)
        amps = cur.get(w["id"], 0.0)
        unk = sorted(unknown.get(w["id"], []))
        fam, tname, is_generic = rater.family(w)
        who = f'{w.get("circuitId", "")} {w["name"]}'
        allowed = factor = min_awg = basis_src = None
        if fam is None:
            if amps >= exempt or is_power:
                untyped.append(f"{who} ({tname or 'no wire type'})")
        else:
            if is_generic:
                generic[tname].append(who)
            ratings = rater.ratings(fam)
            row = ratings.get(g)
            if row is not None:
                factor = rater.factor(fam, row[1], engine, crowd, is_power)
                allowed = row[0] * factor
                basis_src = row[2]
                for s in row[2]:
                    if s not in srcs_used:
                        srcs_used.append(s)
                if engine and row[1] == "none" and (amps >= exempt or is_power):
                    hot_faa.append(who)
            if amps >= exempt:
                for gg in sorted(ratings, reverse=True):
                    rr = ratings[gg]
                    if rr[0] * rater.factor(fam, rr[1], engine, crowd, is_power) >= amps:
                        min_awg = gg
                        break
        status = "ok"
        if amps and allowed is not None and amps > allowed:
            status = "over"
        elif amps >= exempt and allowed is None:
            status = "unrated"
        elif unk and is_power:
            status = "incomplete"
        wire_rows.append({
            "id": w["id"], "circuitId": w.get("circuitId", ""), "name": w["name"], "awg": g,
            "wire_type": tname, "family": fam, "rating_sources": basis_src or [],
            "current_a": round(amps, 3), "unknown_loads": unk, "contributors": contributors.get(w["id"], []),
            "engine_space": engine, "bundle_count": crowd if is_power else 0,
            "factor": round(factor, 3) if factor is not None else None,
            "allowed_a": round(allowed, 1) if allowed is not None else None,
            "min_awg": awg_text(min_awg) if min_awg is not None else None, "status": status,
            "route_length_mm": round(sum(h.segments[s]["lengthMm"] for s in route), 1) if route else None,
        })
    cite_used = "; ".join(src_title(s) for s in srcs_used) or None
    over_rows = [r for r in wire_rows if r["status"] == "over"]
    if over_rows:
        add("AMPACITY", "error", f"{len(over_rows)} wires carry more than their derated rating",
            "Rating from the table for each wire's type, times its derating (33 CFR Table 5 engine-space and "
            "bundle factors for SAE J1128; none for FAA Table 11-10, which is already for a large bundle).",
            [f'{r["circuitId"]} {r["name"]} ({awg_text(r["awg"])} AWG {r["wire_type"]}): '
             f'{r["current_a"]} A > {r["allowed_a"]} A' for r in over_rows], cite_used)
    unrated_rows = [r for r in wire_rows if r["status"] == "unrated" and r["family"]]
    if unrated_rows:
        add("AMPACITY", "warning", f"{len(unrated_rows)} wires carry 1 A or more at a size their type's table lacks",
            "; ".join(f"{k}: {rater.range_text(k)}" for k in sorted({r['family'] for r in unrated_rows})) + ".",
            [f'{r["circuitId"]} {r["name"]} ({awg_text(r["awg"])} AWG {r["wire_type"]}, {r["current_a"]} A)'
             for r in unrated_rows], cite_used)
    if untyped:
        add("AMPACITY", "warning", f"{len(untyped)} power or loaded wires have no wire type the tables cover",
            "Give them a wire type in the file (one whose name holds TXL, GXL, SXL, J1128, M22759/16, /18, /32 "
            "or /34), or set default_wire_type in design.yml. They are not sized.", untyped)
    for tname, who in sorted(generic.items()):
        add("AMPACITY", "advice", f'"{tname}" names no AS22759 detail spec: rated as tin-coated 150 C',
            "The AS22759 ETFE slash sheets on NASA's parts list are rated 150 C or 200 C, so the 150 C column "
            "is the low end, but the table assumes copper conductor. VERIFY the slash sheet and put it in the "
            "wire type name: /16, /18, /32 and /34 are tin-coated copper; high-strength alloy sheets are not covered.",
            who, src_title("NEPP-AS22759"))
    if hot_faa:
        add("AMPACITY", "advice", f"{len(hot_faa)} AS22759 wires run through the engine zone",
            "FAA Table 11-10 ratings assume a 70 C ambient (note 1). VERIFY the ambient along these routes; "
            "if it can run hotter, size up or reroute.", hot_faa, src_title("FAA-AC43-13"))
    sized = [r for r in wire_rows if r["current_a"] >= exempt and r["status"] == "ok"]
    if sized:
        add("AMPACITY", "ok", f"{len(sized)} wires with known current are within their derated rating", "",
            [f'{r["circuitId"]} {r["name"]}: {r["current_a"]} A of {r["allowed_a"]} A '
             f'({awg_text(r["awg"])} AWG {r["wire_type"]}, min {r["min_awg"]})' for r in sized], cite_used)

    # ---- rule: voltage drop (needs measured lengths and a resistance for every wire's type and size)
    vlimits = tables["voltage_drop"]["limits_percent"]
    volts = float(design.get("system_voltage", 12))
    pending, no_res, vd_rows = [], [], []
    by_id = {r["id"]: r for r in wire_rows}
    for who, amps, cls, path in load_paths:
        lens = [by_id[w["id"]]["route_length_mm"] for w in path]
        if any(not ln for ln in lens):
            pending.append(who)
            continue
        ohms = [rater.ohm_per_kft(by_id[w["id"]]["family"], awg(w)) if by_id[w["id"]]["family"] else None
                for w in path]
        if any(r is None for r in ohms):
            no_res.append(who)
            continue
        drop = sum(cur[w["id"]] * r / 1000 * (by_id[w["id"]]["route_length_mm"] / 304.8)
                   for w, r in zip(path, ohms))
        pct = 100 * drop / volts
        vd_rows.append(f"{who}: {pct:.1f}% (limit {vlimits[cls]}%)")
        if pct > vlimits[cls]:
            add("VOLTAGE-DROP", "error", f"{who}: {pct:.1f}% drop over the {vlimits[cls]}% limit",
                "Harness wires only; chassis or engine ground returns are not modeled.", [who],
                tables["sources"][tables["voltage_drop"]["source"]]["title"])
    if no_res:
        add("VOLTAGE-DROP", "warning", f"Voltage drop not checked for {len(set(no_res))} circuits",
            "Some wire on the path has no resistance for its wire type and size in tables.yml.", sorted(set(no_res)))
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
        "design": design,
        "wire_types": dict(sorted(defaultdict_count(r["wire_type"] or "none" for r in wire_rows).items())),
        "summary": dict(summary), "findings": findings, "wires": wire_rows,
        "sources": {**tables["sources"], **lib["sources"]},
    }


def defaultdict_count(items):
    out = defaultdict(int)
    for i in items:
        out[i] += 1
    return out


def contributors_for(h, node, contributors):
    out = []
    for w, _ in h.adj[node]:
        out += contributors.get(w["id"], [])
    return out


def write_currents(tbh: Path, wire_rows: list) -> int:
    """Store each wire's design current in the .tbh (wires.json currentA/currentSource), so
    Harness Designer can size bulkhead contacts. A wire gets one only when loads with
    datasheet current pass through it; loads without one are named in the source. Other
    wires lose any value an earlier run wrote. Returns the number of wires given a current."""
    rows = {r["id"]: r for r in wire_rows}
    with zipfile.ZipFile(tbh) as z:
        entries = {n: z.read(n) for n in z.namelist()}
    wires = json.loads(entries["wires.json"])
    given = 0
    for w in wires:
        r = rows.get(w["id"])
        w.pop("currentA", None)
        w.pop("currentSource", None)
        if not r or not r["contributors"]:
            continue
        source = "checks: " + ", ".join(r["contributors"])
        if r["unknown_loads"]:
            source += "; no datasheet current for " + ", ".join(sorted(r["unknown_loads"]))
        w["currentA"] = r["current_a"]
        w["currentSource"] = source
        given += 1
    entries["wires.json"] = (json.dumps(wires, indent=4, sort_keys=True, ensure_ascii=False) + "\n").encode()
    tmp = tbh.with_suffix(tbh.suffix + ".tmp")
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in entries.items():
            z.writestr(name, data)
    tmp.replace(tbh)
    return given


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("tbh", type=Path)
    ap.add_argument("--design", type=Path, required=True)
    ap.add_argument("--parts", type=Path, default=HERE / "partslib.yml")
    ap.add_argument("--tables", type=Path, default=HERE / "tables.yml")
    ap.add_argument("-o", "--output", type=Path, required=True)
    ap.add_argument("--strict", action="store_true", help="exit 1 when there are errors")
    ap.add_argument("--write-currents", action="store_true",
                    help="store each wire's design current in the .tbh for Harness Designer")
    args = ap.parse_args(argv)
    lib = yaml.safe_load(args.parts.read_text())
    tables = yaml.safe_load(args.tables.read_text())
    design = yaml.safe_load(args.design.read_text())
    result = run(Harness(args.tbh, lib), tables, design)
    args.output.write_text(json.dumps(result, indent=2))
    if args.write_currents:
        n = write_currents(args.tbh, result["wires"])
        print(f"{args.tbh}: design current stored on {n} wires")
    s = result["summary"]
    print(f"{args.output}: " + ", ".join(f"{s.get(k, 0)} {k}" for k in ("error", "warning", "advice", "info", "ok")))
    for f in result["findings"]:
        if f["severity"] in ("error", "warning", "advice"):
            print(f"  {f['severity'].upper():8} {f['rule']:14} {f['title']}")
    return 1 if args.strict and s.get("error") else 0


if __name__ == "__main__":
    raise SystemExit(main())
