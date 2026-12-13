#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tbh_reference: write a one-page HTML harness reference from a .tbh file.

Reads the .tbh (the same data Harness Designer loads), plus optional WireViz SVG sheets and a
notes YAML (status, open items, sources), and writes index.html with: the sheet diagrams,
connector pinouts, splices and grounds, cables, a filterable cut list and the open items.

    python3 tbh_reference.py harness.tbh --svg build/01.svg --svg build/02.svg \
        --notes reference_notes.yml -o build/reference
"""
from __future__ import annotations

import argparse
import html
import json
import shutil
import zipfile
from pathlib import Path

import yaml

# Harness Designer standard codes -> swatch colors (src/app/ui/WireColors.cpp)
SWATCH = {
    "BLK": "#1a1a1a", "BRN": "#7b4a24", "RED": "#d62728", "ORN": "#ff8c1a", "YEL": "#f2d21b",
    "GRN": "#2ca02c", "BLU": "#1f5fd6", "VIO": "#8e44ad", "GRY": "#8c8c8c", "WHT": "#f5f5f5",
    "PNK": "#f48fb1", "TAN": "#d2b48c", "LT GRN": "#90ee90", "DK GRN": "#1b5e20",
    "LT BLU": "#81c3f5", "DK BLU": "#0d2b6b",
}
e = html.escape


def load(path: Path) -> dict:
    with zipfile.ZipFile(path) as z:
        return {n: json.loads(z.read(n)) for n in z.namelist() if n.endswith(".json")}


def swatch(base: str, stripe: str) -> str:
    b = SWATCH.get(base.upper(), base if base.startswith("#") else "#ccc")
    s = SWATCH.get(stripe.upper(), stripe if stripe.startswith("#") else "") if stripe else ""
    style = f"background:{b}" + (f";--st:{s}" if s else "")
    cls = "sw st" if s else "sw"
    text = base + (f"/{stripe}" if stripe else "")
    return f'<span class="{cls}" style="{e(style)}"></span>{e(text)}'


def gauge(g: dict) -> str:
    return f'{g["value"]:g}' + ("" if g["system"] == "awg" else " mm²")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("tbh", type=Path)
    ap.add_argument("--svg", action="append", type=Path, default=[], help="WireViz sheet SVGs, in sheet order")
    ap.add_argument("--notes", type=Path)
    ap.add_argument("--checks", type=Path, help="checks.json from harness_checks.py")
    ap.add_argument("-o", "--outdir", type=Path, required=True)
    args = ap.parse_args(argv)

    d = load(args.tbh)
    notes = yaml.safe_load(args.notes.read_text()) if args.notes else {}
    checks = json.loads(args.checks.read_text()) if args.checks else None
    wire_check = {w["id"]: w for w in (checks or {}).get("wires", [])}
    h = d["harness.json"]
    conns = d.get("connectors.json", [])
    wires = d.get("wires.json", [])
    splices = d.get("splices.json", [])
    frees = d.get("freeEnds.json", [])
    cables = d.get("cables.json", [])
    sheets = d.get("schematic.json", {}).get("sheets", [])

    conn_by_id = {c["id"]: c for c in conns}
    pin_by_id = {p["id"]: (c, p) for c in conns for p in c["pins"]}
    item_label = {s["id"]: s["label"] for s in splices} | {f["id"]: f["label"] for f in frees}
    cable_of = {}
    for cb in cables:
        for wid in cb["wireIds"]:
            cable_of[wid] = cb["label"]
        if cb.get("shieldWireId"):
            cable_of[cb["shieldWireId"]] = cb["label"] + " (shield)"

    def end_text(end: dict, short=False) -> str:
        if end["type"] == "pin":
            c, p = pin_by_id[end["pinId"]]
            return f'{c["label"]}:{p["label"]}' + ("" if short or not p["circuitText"] else f' ({p["circuitText"]})')
        key = end.get("spliceId") or end.get("freeEndId")
        return item_label.get(key, key)

    def other_end(w, item_id, pin_id=None):
        a, b = w["endA"], w["endB"]
        def is_here(x):
            if x["type"] == "pin":
                return x["pinId"] == pin_id
            return (x.get("spliceId") or x.get("freeEndId")) == item_id
        return b if is_here(a) else a

    wires_at_pin: dict[str, list] = {}
    wires_at_item: dict[str, list] = {}
    for w in wires:
        for end in (w["endA"], w["endB"]):
            if end["type"] == "pin":
                wires_at_pin.setdefault(end["pinId"], []).append(w)
            else:
                wires_at_item.setdefault(end.get("spliceId") or end.get("freeEndId"), []).append(w)

    def wire_cells(w, other):
        return (f'<td>{e(w["circuitId"])}</td><td>{e(w["name"])}</td>'
                f'<td>{swatch(w["baseColor"], w["stripeColor"])}</td><td>{gauge(w["gauge"])}</td>'
                f'<td>{e(end_text(other))}</td>')

    # ---- connector pinouts
    def pinout(c) -> str:
        rows = []
        for p in c["pins"]:
            ws = wires_at_pin.get(p["id"], [])
            for i, w in enumerate(ws):
                first = i == 0
                rows.append("<tr>" + (f'<td>{e(p["label"])}</td><td>{e(p["circuitText"])}</td>' if first
                                      else "<td></td><td></td>") + wire_cells(w, other_end(w, c["id"], p["id"])) + "</tr>")
        unused = sum(1 for p in c["pins"] if p["id"] not in wires_at_pin)
        foot = f'<p class="fine">{len(c["pins"]) - unused} of {len(c["pins"])} pins used.</p>' if unused else ""
        note = f'<p class="note">{e(c["notes"])}</p>' if c.get("notes") else ""
        return (f'<article class="card"><h3>{e(c["label"])}</h3><p class="sub">{e(c["description"])}</p>{note}'
                f'<table class="stack"><thead><tr><th>Pin</th><th>Function</th><th>Circuit</th><th>Wire</th>'
                f'<th>Color</th><th>AWG</th><th>Other end</th></tr></thead><tbody>{"".join(rows)}</tbody></table>{foot}</article>')

    big = [c for c in conns if len(c["pins"]) > 4 or c["label"] in ("PDM",)]
    small = [c for c in conns if c not in big]

    # ---- splices and free ends
    def junction(item, kind) -> str:
        ws = wires_at_item.get(item["id"], [])
        rows = "".join("<tr>" + wire_cells(w, other_end(w, item["id"])) + "</tr>" for w in ws)
        return (f'<article class="card"><h3>{e(item["label"])}</h3><p class="sub">{e(kind)} · {len(ws)} wires</p>'
                f'<table class="stack"><thead><tr><th>Circuit</th><th>Wire</th><th>Color</th><th>AWG</th>'
                f'<th>Other end</th></tr></thead><tbody>{rows}</tbody></table></article>')

    # ---- cut list
    def amps_cell(w):
        c = wire_check.get(w["id"])
        if not c:
            return "<td></td><td></td>"
        txt = f'{c["current_a"]:g} A' if c["current_a"] else ""
        if c["unknown_loads"]:
            txt += (" + " if txt else "") + f'{len(c["unknown_loads"])} unknown'
        cls = {"over": "bad", "unrated": "warn", "incomplete": "mut"}.get(c["status"], "")
        mn = f'{c["min_awg"]}' if c["min_awg"] else ""
        return f'<td class="{cls}">{e(txt)}</td><td>{e(mn)}</td>'

    cut_rows = "".join(
        f'<tr><td>{e(w["circuitId"])}</td><td>{e(w["name"])}</td><td>{e(end_text(w["endA"], True))}</td>'
        f'<td>{e(end_text(w["endB"], True))}</td><td>{gauge(w["gauge"])}</td>{amps_cell(w)}'
        f'<td>{swatch(w["baseColor"], w["stripeColor"])}</td><td>{e(cable_of.get(w["id"], ""))}</td></tr>'
        for w in wires)

    # design checks
    checks_html = ""
    if checks:
        sev_names = {"error": "Errors", "warning": "Warnings", "advice": "Advice", "info": "Info", "ok": "Passed"}
        counts = "".join(f'<div class="ck {k}"><b>{checks["summary"].get(k, 0)}</b><span>{v}</span></div>'
                         for k, v in sev_names.items())

        def finding(f):
            items = "".join(f"<li>{e(i)}</li>" for i in f["items"])
            cite = f'<p class="cite">Basis: {e(f["cite"])}</p>' if f.get("cite") else ""
            det = f'<p>{e(f["detail"])}</p>' if f["detail"] else ""
            return (f'<article class="fd {f["severity"]}"><h3><span class="tag">{e(f["severity"])}</span>'
                    f'{e(f["title"])}</h3>{det}{"<ul>" + items + "</ul>" if items else ""}{cite}</article>')
        top = [f for f in checks["findings"] if f["severity"] in ("error", "warning", "advice")]
        info = [f for f in checks["findings"] if f["severity"] == "info"]
        ok = [f for f in checks["findings"] if f["severity"] == "ok"]
        d = checks.get("design", {})
        op = ", ".join(f"{k} = {v}" for k, v in (d.get("operating_point") or {}).items())
        checks_html = (f'<div class="cks">{counts}</div>'
                       f'<p class="lede">Rules re-run on every build from the parts library, the published tables and '
                       f'design.yml ({d.get("system_voltage", 12)} V system; wire types: '
                       f'{e(", ".join(f"{k} ({v})" for k, v in checks.get("wire_types", {}).items()))}'
                       f'{", " + e(op) if op else ""}). Datasheet values only.</p>'
                       f'{"".join(finding(f) for f in top)}'
                       f'<details><summary>Info ({len(info)}): data needed and pending checks</summary>{"".join(finding(f) for f in info)}</details>'
                       f'<details><summary>Passed ({len(ok)})</summary>{"".join(finding(f) for f in ok)}</details>')

    # ---- cables
    cable_rows = "".join(
        f'<tr><td>{e(cb["label"])}</td><td>{"twisted" if cb.get("twisted", True) else "straight"}'
        f'{", shielded" if cb.get("shieldWireId") else ""}, {e(cb.get("source", "built"))}</td>'
        f'<td>{len(cb["wireIds"])}</td><td>{e(cb.get("notes", ""))}</td></tr>' for cb in cables)

    # ---- diagrams
    args.outdir.mkdir(parents=True, exist_ok=True)
    tabs, panes = [], []
    for i, svg in enumerate(args.svg):
        shutil.copy(svg, args.outdir / svg.name)
        name = sheets[i]["name"] if i < len(sheets) else svg.stem
        short = name.split(" - ")[-1] if " - " in name else name
        tabs.append(f'<button type="button" role="tab" id="tab{i}" aria-selected="{str(i == 0).lower()}" '
                    f'data-i="{i}">{e(short)}</button>')
        panes.append(f'<div class="pane" data-i="{i}"{"" if i == 0 else " hidden"}>'
                     f'<img src="{e(svg.name)}" alt="Wiring diagram: {e(name)}" loading="lazy">'
                     f'<a class="open" href="{e(svg.name)}">Open {e(short)} full size</a></div>')

    items = notes.get("open_items", [])
    open_html = "".join(f'<li><b>{e(o["title"])}.</b> {e(o["detail"])}</li>' for o in items)
    src_html = "".join(
        f'<li><a href="{e(s["url"])}">{e(s["title"])}</a></li>' if s.get("url") else f'<li>{e(s["title"])}</li>'
        for s in notes.get("sources", [])
    )
    n_shield = sum(1 for cb in cables if cb.get("shieldWireId"))
    figures = [(len(wires), "circuits"), (len(conns), "connectors"), (len(splices), "splices"),
               (n_shield, "shielded cables"), (len(sheets), "sheets"), (len(items), "open items")]
    fig_html = "".join(f'<div><b>{n}</b><span>{e(t)}</span></div>' for n, t in figures)
    title = f'{h.get("name", "Harness")} {h.get("revision", "")}'.strip()

    page = TEMPLATE
    for k, v in {
        "{{TITLE}}": e(title),
        "{{DESC}}": e(h.get("description", "")),
        "{{STATUS}}": e(notes.get("status", "")),
        "{{FIGURES}}": fig_html,
        "{{TABS}}": "".join(tabs),
        "{{PANES}}": "".join(panes),
        "{{OPEN}}": open_html,
        "{{CHECKS}}": checks_html or "<p class='lede'>No checks file given.</p>",
        "{{BIG}}": "".join(pinout(c) for c in big),
        "{{SMALL}}": "".join(pinout(c) for c in small),
        "{{SPLICES}}": "".join(junction(s, "Splice") for s in splices),
        "{{FREES}}": "".join(junction(f, {"ringTerminal": "Ring terminal", "eyelet": "Eyelet", "bare": "Bare end",
                                          "flyingLead": "Flying lead", "cut": "Cut"}[f["kind"]]) for f in frees),
        "{{CABLES}}": cable_rows,
        "{{CUT}}": cut_rows,
        "{{NWIRES}}": str(len(wires)),
        "{{SOURCES}}": src_html,
        "{{TBH}}": e(args.tbh.name),
    }.items():
        page = page.replace(k, v)
    (args.outdir / "index.html").write_text(page)
    print(f"{args.outdir / 'index.html'}: {len(wires)} circuits, {len(conns)} connectors, {len(args.svg)} sheets")
    return 0


TEMPLATE = """<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{{TITLE}}</title>
<meta name="claude:search" content="A wiring harness reference for an EFI conversion: tabbed wiring diagrams, connector pinout tables, splice and ground tables, and a filterable cut list. Styled like an engineering datasheet with a blue title strip. Also called a harness book, pinout sheet or wiring reference.">
<link rel="preconnect" href="https://fonts.googleapis.com"><link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
<link href="https://fonts.googleapis.com/css2?family=Inter:wght@400;600&family=Space+Grotesk:wght@600&display=swap" rel="stylesheet">
<style>
:root{color-scheme:light dark;--bg:light-dark(#fff,#0a0d18);--ink:light-dark(#0b0b0c,#e8ebf5);--zone:light-dark(#eef2ff,#141a2e);--line:light-dark(#c9d2ee,#2a3352);--acc:#1240e0;--mut:light-dark(#4a5170,#9aa3c4)}
:root[data-theme=light]{color-scheme:light}:root[data-theme=dark]{color-scheme:dark}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.55 Inter,system-ui,sans-serif;overflow-x:clip}
h1,h2,h3{font-family:"Space Grotesk",Inter,sans-serif;font-weight:600;line-height:1.05;margin:0}
.wrap{max-width:1240px;margin:0 auto;padding:0 20px}
pre,.scroll{overflow-x:auto}code{overflow-wrap:anywhere}html{scroll-padding-top:72px}
table{border-collapse:collapse;width:100%;font-size:14px}th,td{text-align:start;padding:5px 8px;border-bottom:1px solid var(--line);vertical-align:top}th{font-weight:600;color:var(--mut)}
@media(max-width:600px){table{font-size:13px}.stack thead{display:none}.stack tr{display:grid;padding-block:10px}.stack td{display:flow-root;border:0;padding:3px 0;padding-inline-start:8em;text-align:start}.stack td::before{content:attr(data-l);float:inline-start;width:7.5em;margin-inline-start:-8em;white-space:normal;color:var(--mut)}.stack td:empty{display:none}}
@media (prefers-reduced-motion:reduce){*,*::before,*::after{animation:none!important;transition:none!important}}
</style><script>new MutationObserver(()=>{for(const c of document.querySelectorAll('.stack td:not([data-l])')){let i=0,p=c;while(p=p.previousElementSibling)i+=p.colSpan;c.dataset.l=c.closest('table').rows[0].cells[i]?.textContent||''}}).observe(document,{childList:true,subtree:true})</script></head><body>

<style>
.strip{background:var(--acc);color:#fff;padding:26px 0 22px}
.strip h1{font-size:clamp(32px,5vw,48px)}
.strip p{margin:10px 0 0;max-width:70ch;color:#dfe6ff}
.status{font-weight:600;color:#fff!important}
.figs{display:flex;flex-wrap:wrap;gap:8px 28px;margin-top:18px}
.figs div{display:flex;align-items:baseline;gap:6px}.figs b{font:600 28px "Space Grotesk",sans-serif}.figs span{color:#dfe6ff;font-size:14px}
nav.scroll{display:flex;gap:4px;white-space:nowrap;border-bottom:1px solid var(--line);background:var(--bg)}
nav a{flex:none;padding:12px 12px;color:var(--ink);text-decoration:none;font-weight:600;font-size:14px}
nav a:hover,nav a:focus-visible{color:var(--acc)}
@media(min-width:900px){nav.scroll{position:sticky;top:0;z-index:2}}
</style>
<header class="strip"><div class="wrap">
<h1>{{TITLE}}</h1>
<p>{{DESC}}</p>
<p class="status">{{STATUS}}</p>
<div class="figs">{{FIGURES}}</div>
</div></header>
<nav class="scroll wrap" aria-label="Sections"><a href="#diagrams">Diagrams</a><a href="#checks">Design checks</a><a href="#open">Before you crimp</a><a href="#pinouts">ECU and PDM pinouts</a><a href="#devices">Device pinouts</a><a href="#junctions">Splices and grounds</a><a href="#cutlist">Cut list</a><a href="#build">Rebuild</a><a href="#sources">Sources</a></nav>

<style>
section{padding:34px 0}section h2{font-size:clamp(24px,3vw,32px);margin-bottom:6px}.lede{color:var(--mut);margin:0 0 18px;max-width:70ch}
.tabs{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:10px}
.tabs button{font:600 15px Inter,sans-serif;min-height:44px;padding:0 16px;border:1px solid var(--line);background:var(--zone);color:var(--ink);border-radius:6px;cursor:pointer}
.tabs button[aria-selected=true]{background:var(--acc);border-color:var(--acc);color:#fff}
.tabs button:focus-visible,.fit:focus-visible{outline:3px solid var(--acc);outline-offset:2px}
.pane{background:#fff;border:1px solid var(--line);border-radius:8px;overflow:auto;max-height:72vh}
.pane img{display:block;width:100%;height:auto}.pane.big img{width:auto;max-width:none}
.open{display:inline-block;margin:8px 12px;color:#1240e0;font-weight:600}
.fit{font:600 14px Inter,sans-serif;min-height:44px;padding:0 14px;border:1px solid var(--line);background:transparent;color:var(--ink);border-radius:6px;cursor:pointer;margin-inline-start:auto}
</style>
<section id="diagrams"><div class="wrap">
<h2>Wiring diagrams</h2>
<p class="lede">Rendered by WireViz from the YAML sheets. Stripes show tracer colors; the dashed boxes are wire bundles, the solid ones shielded twisted cables.</p>
<div class="tabs" role="tablist">{{TABS}}<button type="button" class="fit" id="fit" aria-pressed="false">Actual size</button></div>
{{PANES}}
</div></section>

<style>
.cks{display:flex;flex-wrap:wrap;gap:8px;margin:4px 0 14px}.ck{display:flex;align-items:baseline;gap:6px;padding:8px 12px;border-radius:6px;background:var(--zone)}
.ck b{font:600 24px "Space Grotesk",sans-serif}.ck span{font-size:14px;color:var(--mut)}
.ck.error b,.fd.error .tag{color:#c81e1e}.ck.warning b,.fd.warning .tag{color:#b45309}.ck.advice b,.fd.advice .tag{color:#1240e0}.ck.ok b,.fd.ok .tag{color:#15803d}
.fd{border:1px solid var(--line);border-inline-start:4px solid var(--line);border-radius:6px;padding:12px 14px;margin:10px 0}
.fd.error{border-inline-start-color:#c81e1e}.fd.warning{border-inline-start-color:#d97706}.fd.advice{border-inline-start-color:#1240e0}.fd.ok{border-inline-start-color:#15803d}
.fd h3{font-size:18px;display:flex;gap:10px;align-items:baseline;flex-wrap:wrap}.tag{font:600 13px Inter,sans-serif;text-transform:capitalize}
.fd p{margin:6px 0;font-size:15px}.fd ul{margin:6px 0;padding-inline-start:20px;font-size:14px}.cite{color:var(--mut);font-size:13px!important}
details{margin:10px 0}summary{cursor:pointer;font-weight:600;min-height:44px;display:flex;align-items:center}
td.bad{color:#c81e1e;font-weight:600}td.warn{color:#b45309;font-weight:600}td.mut{color:var(--mut)}
</style>
<section id="checks"><div class="wrap">
<h2>Design checks</h2>
{{CHECKS}}
</div></section>

<style>
#open{background:var(--zone)}#open ol{margin:0;padding-inline-start:22px;display:grid;gap:10px;max-width:90ch}#open li::marker{color:var(--acc);font-weight:600}
</style>
<section id="open"><div class="wrap">
<h2>Before you crimp: open items</h2>
<p class="lede">Each item names what to check and where. Pinouts here come from sources, not from your parts.</p>
<ol>{{OPEN}}</ol>
</div></section>

<style>
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,520px),1fr));gap:18px}
.card{border:1px solid var(--line);border-radius:8px;padding:16px;background:var(--bg)}
.card h3{font-size:22px}.sub{margin:4px 0 8px;color:var(--mut);font-size:14px}
.note{margin:0 0 10px;font-size:14px;background:var(--zone);padding:8px 10px;border-radius:6px}
.fine{font-size:13px;color:var(--mut);margin:8px 0 0}
.sw{display:inline-block;width:14px;height:14px;border-radius:3px;border:1px solid #0006;vertical-align:-2px;margin-inline-end:6px}
.sw.st{background-image:linear-gradient(135deg,transparent 38%,var(--st) 38% 62%,transparent 62%)}
</style>
<section id="pinouts"><div class="wrap">
<h2>ECU and PDM pinouts</h2>
<p class="lede">Used pins only; every wire on a pin gets its own row. The PDM is listed by relay function until its cavities are mapped.</p>
<div class="grid">{{BIG}}</div>
</div></section>

<section id="devices"><div class="wrap">
<h2>Device pinouts</h2>
<p class="lede">Injectors, coils and sensors. Sensor and coil pin names are placeholders until parts are chosen.</p>
<div class="grid">{{SMALL}}</div>
</div></section>

<section id="junctions"><div class="wrap">
<h2>Splices, grounds and leads</h2>
<p class="lede">Every wire meeting at each splice, ring terminal and flying lead. The sensor return splice goes back to ECU pin 7 only.</p>
<div class="grid">{{SPLICES}}{{FREES}}</div>
<h3 style="margin:26px 0 8px;font-size:22px">Cables</h3>
<table class="stack"><thead><tr><th>Cable</th><th>Construction</th><th>Conductors</th><th>Notes</th></tr></thead><tbody>{{CABLES}}</tbody></table>
</div></section>

<style>
.filter{display:flex;gap:10px;align-items:center;flex-wrap:wrap;margin-bottom:12px}
.filter input{font:16px Inter,sans-serif;min-height:44px;padding:0 12px;border:1px solid var(--line);border-radius:6px;background:var(--bg);color:var(--ink);width:min(100%,360px)}
.filter input:focus-visible{outline:3px solid var(--acc);outline-offset:1px}
#count{color:var(--mut);font-size:14px}
</style>
<section id="cutlist"><div class="wrap">
<h2>Cut list</h2>
<p class="lede">All {{NWIRES}} circuits. Lengths come from Harness Designer once the loom segments are measured.</p>
<div class="filter"><label for="q" class="sub" style="margin:0">Filter</label><input id="q" type="search" placeholder="Circuit, wire, connector, color" autocomplete="off"><span id="count"></span></div>
<table class="stack" id="cut"><thead><tr><th>Circuit</th><th>Wire</th><th>From</th><th>To</th><th>AWG</th><th>Current</th><th>Min AWG</th><th>Color</th><th>Cable</th></tr></thead><tbody>{{CUT}}</tbody></table>
</div></section>

<style>
#build{background:var(--zone)}pre{background:var(--bg);border:1px solid var(--line);border-radius:8px;padding:14px;font-size:13px;margin:0}
.cmd{position:relative;margin-top:10px}.copy{position:absolute;top:8px;inset-inline-end:8px;font:600 13px Inter,sans-serif;min-height:36px;padding:0 12px;border:1px solid var(--line);border-radius:6px;background:var(--zone);color:var(--ink);cursor:pointer}
</style>
<section id="build"><div class="wrap">
<h2>Rebuild from the YAML</h2>
<p class="lede">The YAML sheets are the source of truth. Edit them, then render the diagrams, regenerate the Harness Designer file ({{TBH}}) and this page. Measure and enter the loom lengths in Harness Designer.</p>
<div class="cmd"><button class="copy" type="button">Copy</button><pre><code>cd examples/corvair
./build.sh</code></pre></div>
</div></section>

<style>#sources ul{margin:0;padding-inline-start:20px;display:grid;gap:6px}#sources a{color:var(--acc);font-weight:600}footer{padding:24px 0 40px;color:var(--mut);font-size:13px}</style>
<section id="sources"><div class="wrap">
<h2>Sources</h2>
<ul>{{SOURCES}}</ul>
</div></section>
<footer class="wrap">Generated by tools/wireviz2tbh/tbh_reference.py from {{TBH}}.</footer>

<script>{
const tabs=[...document.querySelectorAll('[role=tab]')],panes=[...document.querySelectorAll('.pane')],fit=document.getElementById('fit');
function show(i){tabs.forEach(t=>t.setAttribute('aria-selected',String(t.dataset.i==i)));panes.forEach(p=>p.hidden=p.dataset.i!=i)}
tabs.forEach(t=>t.addEventListener('click',()=>show(t.dataset.i)));
fit.addEventListener('click',()=>{const on=fit.getAttribute('aria-pressed')!=='true';fit.setAttribute('aria-pressed',String(on));fit.textContent=on?'Fit to width':'Actual size';panes.forEach(p=>p.classList.toggle('big',on))});
const q=document.getElementById('q'),rows=[...document.querySelectorAll('#cut tbody tr')],count=document.getElementById('count');
function filter(){const v=q.value.trim().toLowerCase();let n=0;rows.forEach(r=>{const m=!v||r.textContent.toLowerCase().includes(v);r.hidden=!m;if(m)n++});count.textContent=n+' of '+rows.length+' circuits'}
q.addEventListener('input',filter);filter();
document.querySelectorAll('.copy').forEach(b=>b.addEventListener('click',async()=>{try{await navigator.clipboard.writeText(b.nextElementSibling.textContent);b.textContent='Copied'}catch(err){b.textContent='Select and copy'}setTimeout(()=>b.textContent='Copy',1800)}));
}</script>
</body></html>
"""

if __name__ == "__main__":
    raise SystemExit(main())
