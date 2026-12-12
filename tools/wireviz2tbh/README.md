# wireviz2tbh: WireViz ⇄ Harness Designer bridge

Use [WireViz](https://github.com/wireviz/WireViz) YAML as the connectivity source of truth and
Harness Designer for the physical loom. WireViz draws clean connectivity diagrams and handles
shields and pinouts in plain text you can diff; Harness Designer adds what WireViz has no model
for: branch points, segment lengths, bundle diameters, sleeving and the build package.

```
YAML sheets ──► wireviz ──────────► SVG/PNG diagrams + BOM per sheet
     │
     └──────► wireviz2tbh.py ─────► harness.tbh (schema 4) ──► Harness Designer
                   ▲                       │
         topology.yml (loom)               ├──► validate_tbh.py (load rules, no Qt needed)
                                           └──► tbh_reference.py ──► one-page HTML reference
```

## Tools

| Script | Does |
|---|---|
| `wireviz2tbh.py` | WireViz YAML sheets (+ shared `--prepend` file) + loom topology → `.tbh`. One schematic sheet per YAML file; items used on several sheets are shared (`alsoOn`). |
| `validate_tbh.py` | Checks a `.tbh` against the reader's rules: field types, enums, ids, references, cable and layout integrity (a port of `src/core/io/HarnessJson.cpp` `checkIntegrity()`). |
| `tbh_reference.py` | Writes an HTML reference from a `.tbh`: diagrams, pinouts, splices, cables, filterable cut list, open items, sources. |

Requires Python 3.10+, PyYAML, WireViz 0.4 and Graphviz.

## Conventions read from the WireViz data

- `style: simple` connectors become splices or free ends by their `type`: `Splice …` → splice,
  `Ring terminal …` → ringTerminal, `Eyelet …` → eyelet, `Bare …` → bare, anything else →
  flyingLead. `(ground)`, `(chassis)` or `(power)` in the type sets the schematic symbol.
- A cable that is not `category: bundle` becomes a cable entity when it has a `shield` or its
  `type` contains `twist`; `bought` in the type marks a bought cable.
- A shield connection (`s`) becomes the cable's shield wire. An end left open becomes a bare
  free end, placed in the layout at the item most of the cable's conductors share.
- Wire names come from `wirelabels`, colors from WireViz codes (base + first tracer), gauges
  from `gauge: 20 AWG` / mm². Circuit ids are numbered C001… in file order.
- Ids are uuid5 values of the WireViz designators, so re-running on edited YAML keeps the ids
  of unchanged items and the extracted JSON diffs cleanly.
- Sheet files carry only `metadata` and `connections`; put every connector and cable in the
  prepended file (YAML concatenation would let a later `connectors:` key replace an earlier one).

## Topology file

```yaml
units: in
branches: {B_ECU: {x: 0, y: 0}, B_ENGINE: {x: 800, y: 0}}
segments: [{a: B_ECU, b: B_ENGINE, length: 0, label: "ECU to engine"}]
attach:   {B_ECU: [ECU-MAIN], B_ENGINE: [SP_SGND, CKP]}   # item -> branch it breaks out of
itemLengths: {CKP: 14}                                    # optional breakout lengths
notes: [{x: 0, y: -400, text: "Lengths are placeholders"}]
```

## Limits (prototype)

- Not yet checked by opening the files in the Qt app: `validate_tbh.py` mirrors the reader
  rules at commit a375889, but a GUI open is the real test.
- Schematic placements are a simple column grid; drag items into place in the app.
- Connector, terminal and seal part data stay empty; WireViz `mpn` fills `partNumber` only.
- One-way: edits made in Harness Designer are not written back to the YAML.
