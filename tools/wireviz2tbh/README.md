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
| `harness_checks.py` | Best-practice rules and current-based wire sizing over a `.tbh` (see below). Writes `checks.json`. |
| `tbh_reference.py` | Writes an HTML reference from a `.tbh` (+ `checks.json`): diagrams, design checks, pinouts, splices, cables, cut list with current and minimum gauge. |
| `test_checks.py` | Scenario tests: breaks the Corvair example on purpose and asserts the right rule fires. |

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

## Design checks (`harness_checks.py`)

Inputs: the `.tbh`, `partslib.yml` (components), `tables.yml` (published tables) and the harness's
`design.yml` (system voltage, insulation rating, operating point, fuses). Components are identified
by `pn:` on the WireViz part, which the bridge stores as `partRef` in the `.tbh` (an extra key
Harness Designer keeps on save).

Each load's datasheet current is traced from its pins through splices to its source (relay output,
ECU 5 V reference) and its return (ECU output or ground), and summed per wire. Rules:

| Rule | Checks | Basis |
|---|---|---|
| CABLE-ROUTE | Twisted/shielded cables run whole: no mid-run split, no early breakout, shield drain follows the run, untwisted fan-out past each breakout within `max_untwisted_mm` | Best practice; limit from a named source (VERIFY) |
| SHORT | No supply wired to ground without a load between (a net of conductors alone holding both); names the nearest ground and the conductor path | Electrical |
| WIRE-COLOR | Advice only: a ground colour on a +12 V net or a supply colour on a ground net (documentation, not a fault) | Shop convention (`design.yml` `color_convention`) |
| SHIELD-DRAIN | Shield connected at one end only, at an ECU ground | Best practice |
| SENSOR-RETURN | Sensor returns end only at the ECU sensor ground | Best practice |
| ECU-OUTPUT | Load on each ECU output / 5 V reference within its rating | ECU manual |
| RELAY, PDM-TERMINAL | Relay contact and module terminal ratings | Relay datasheet, Eaton |
| FUSE | Load within fuse; fuse at most 150% of Table 5 for every wire it protects | 33 CFR 183.455 |
| AMPACITY | Current within Table 5 x engine-space factor x bundle factor; minimum AWG | 33 CFR 183.425 |
| VOLTAGE-DROP | 3% critical / 10% non-critical, once loom lengths are measured | ABYC E-11, Southwire 50040 |
| DATA | Parts with no datasheet current, listed instead of guessed | — |

Data policy: datasheet values only, each with a source and status (`allow_calculated: false`).
Advisory findings (e.g. fuse margin) are labelled as shop practice, not table rules.

### Porting to Harness Designer (C++)

The rules read only `.tbh` data plus the three YAML files, so they map onto `tbh_core/calc` and the
Problems panel (`Problem::Kind`): add `partRef` to the model, load the parts library and tables
beside the user's parts library, run the trace in `calc`, and emit findings as problems. `test_checks.py` scenarios become the unit-test fixtures.

#### Twisted and shielded cables (replaces `CableSplit`)

Harness Designer 0.1.1's `CableSplit` compares each conductor's whole route, breakout stubs
included, so it reports every normal breakout where the conductors end on different items (a
pin and two splices, say), and the 45 missing-length warnings sit in the same list with the
same icon. Steps 1 to 4 are now in the app: `findProblems`, the Problems panel and a `maxUntwistedMm`
harness setting; `LayoutGraph::route` routing a cable as one unit; `cableRouteFix` behind the
Problems line's right-click menu. The port should:

1. **Classify.** A cable's run is the set of segments every conductor uses. Report as errors:
   *mid-run split* (a conductor leaves the run and rejoins it, or there is no common run; name
   the conductors off the majority run), *early breakout* (past the breakout a conductor
   crosses more than its own stub), *shield off the run*, and *fan-out over the limit*.
   Fan-out with unmeasured stubs is "incomplete", not an error.
2. **Rank.** Give `Problem` a severity (error, warning, incomplete). Errors sort first; the
   segments-without-length problems collapse into one incomplete line with a count.
3. **Prevent.** Route a cable as one unit: compute the run once between its two breakout
   nodes and give every conductor that run plus its own stub, so automatic routing cannot split
   it. Only a manual route override can, and then step 1 reports it.
4. **Fix.** On a mid-run split, offer "Route with the cable": replace the stray conductor's
   route with the majority run plus its own stubs (one undo step). Early breakout and long
   fan-out are design changes (move the splice or the breakout); the problem names where.

## Schematic drawing

Harness Designer draws each wire out of its ends, along one vertical run, and back; without a
stored run it puts the run halfway between the ends, which lands on whatever column lies in
between (a +12 V run through the engine-ground eyelet looked like a dead short). The bridge
therefore stores every wire's run position (a schematic placement keyed by the wire id) and the
sheet it is drawn on (`<wire id>#sheet`, the sheet whose YAML holds the connection). Runs are
chosen so that no wire crosses another item and no line touches or overlies a line of a
different net; splices, free ends or small connectors that still block are moved down and the
runs chosen again. The bridge prints both counts; `test_checks.py` requires zero. `--quick-schematic`
skips the run search (tests that only read the checks use it). Geometry
mirrors `src/app/schematic/SchematicItems` (item outlines plus 8 px), so a change there should be
copied here. The app's own wire router should get the same rule (port note).

## Topology file

```yaml
units: in
branches: {B_ECU: {x: 0, y: 0}, B_ENGINE: {x: 800, y: 0}}
segments: [{a: B_ECU, b: B_ENGINE, length: 0, label: "ECU to engine"}]
attach:   {B_ECU: [ECU-MAIN], B_ENGINE: [SP_SGND, CKP]}   # item -> branch it breaks out of
# branches may carry zone: engine (applies engine-space derating to wires routed through them)
itemLengths: {CKP: 14}                                    # optional breakout lengths
notes: [{x: 0, y: -400, text: "Lengths are placeholders"}]
```

## Limits (prototype)

- Not yet checked by opening the files in the Qt app: `validate_tbh.py` mirrors the reader
  rules at commit a375889, but a GUI open is the real test.
- Schematic placements are a simple column grid; drag items into place in the app.
- Connector, terminal and seal part data stay empty; WireViz `mpn` fills `partNumber` only.
- One-way: edits made in Harness Designer are not written back to the YAML.
