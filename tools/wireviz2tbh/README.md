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
- Wire type: a name from `tables.yml` `wire_families` found in the cable's `type` (`TXL`,
  `M22759/16`, `Tefzel`…), else `--wire-type`. Each type used goes into the file's library
  (`library.json`) and its wires point to it by `wireTypeId`, as when picked in the app.
- Ids are uuid5 values of the WireViz designators, so re-running on edited YAML keeps the ids
  of unchanged items and the extracted JSON diffs cleanly.
- Sheet files carry only `metadata` and `connections`; put every connector and cable in the
  prepended file (YAML concatenation would let a later `connectors:` key replace an earlier one).

## Design checks (`harness_checks.py`)

Inputs: the `.tbh`, `partslib.yml` (components), `tables.yml` (published tables) and the harness's
`design.yml` (system voltage, `default_wire_type` for wires the file leaves untyped, operating
point, fuses). Components are identified
by `pn:` on the WireViz part, which the bridge stores as `partRef` in the `.tbh` (an extra key
Harness Designer keeps on save).

Each load's datasheet current is traced from its pins through splices to its source (relay output,
ECU 5 V reference) and its return (ECU output or ground), and summed per wire. With
`--write-currents` that sum is stored on each wire in the `.tbh` (`currentA`, with `currentSource`
naming the loads and any without datasheet current), where Harness Designer shows it and sizes
bulkhead contacts from it; wires with no datasheet load get none. Rules:

| Rule | Checks | Basis |
|---|---|---|
| CABLE-ROUTE | Twisted/shielded cables run whole: no mid-run split, no early breakout, shield drain follows the run, untwisted fan-out past each breakout within `max_untwisted_mm` | Best practice; limit from a named source (VERIFY) |
| SHORT | No supply wired to ground without a load between (a net of conductors alone holding both); names the nearest ground and the conductor path | Electrical |
| WIRE-COLOR | Advice only: a ground colour on a +12 V net or a supply colour on a ground net (documentation, not a fault) | Shop convention (`design.yml` `color_convention`) |
| SHIELD-DRAIN | Shield connected at one end only, at an ECU ground | Best practice |
| SENSOR-RETURN | Sensor returns end only at the ECU sensor ground | Best practice |
| ECU-OUTPUT | Load on each ECU output / 5 V reference within its rating | ECU manual |
| RELAY, PDM-TERMINAL | Relay contact and module terminal ratings | Relay datasheet, Eaton |
| FUSE | Load within fuse; fuse no larger than the limit for each wire's type and size | 33 CFR 183.455 (J1128, 18 AWG up); FAA AC 43.13-1B Table 11-4 (J1128 20-22, AS22759) |
| AMPACITY | Current within the rating for each wire's type and size, derated; minimum AWG | See wire families below |
| VOLTAGE-DROP | 3% critical / 10% non-critical, once loom lengths are measured | ABYC E-11; Southwire 50040 or FAA Table 11-10 resistance |
| DATA | Parts with no datasheet current, listed instead of guessed | — |

Data policy: datasheet values only, each with a source and status (`allow_calculated: false`).
Advisory findings (e.g. fuse margin) are labelled as shop practice, not table rules.

### Wire families (`tables.yml`)

Each wire is rated by its wire type's family. A wire whose type no family names is not sized
(a warning lists it).

| Family | Names | Ampacity | Derating | Largest fuse | Resistance |
|---|---|---|---|---|---|
| SAE-J1128 (125 C XLPE) | TXL, GXL, SXL, J1128 | 18 AWG to 4/0: 33 CFR Table 5, 125 C column. 22 and 20 AWG: single conductor in free air at 30 C, the lower of Multi/Cable and Remington (11 A, 14 A) | Table 5 note 1 (engine zone) x note 2 (bundle) | 18 AWG up: 150% of Table 5. 22, 20: FAA Table 11-4 (5 A) | Southwire 50040, 75 C |
| AS22759-TIN-150 (Tefzel) | M22759/16, /18, /32, /34 (generic: Tefzel, ETFE) | 24 AWG to 4/0: FAA AC 43.13-1B Table 11-10, 150 C column | None: the table is for a large bundle at 70 C ambient and 60,000 ft | FAA Table 11-4, 22 to 2 AWG | Table 11-10 at 20 C, scaled to 75 C |

No standard rates SAE J1128 below 18 AWG, so its 22 and 20 AWG ratings are makers' reference
data; at 18 and 16 AWG the same tables are 7-20% below Table 5. AS22759 wires through the engine
zone get advice to confirm the ambient there is within Table 11-10's 70 C. A generic "Tefzel" is
rated at 150 C, the lowest rating among the AS22759 ETFE sheets on NASA's parts list, with advice to
name the slash sheet (the table assumes copper, not the high-strength alloy sheets). The FAA's
two copies disagree on the 1 and 0 AWG rows of Table 11-4, so those are left out.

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
chosen so that no wire crosses another item and no two wires' lines touch or overlie, whatever
their circuits (stacked wires read as one wire with false splices); splices, free ends or small
connectors that still block are moved down and the runs chosen again (of two items each in the
way of the other's wire, only the lower). A splice or free end with two or more wires on one side
gives each its own entry, 20 px apart, as the app draws it (a splice bar; a bar across an eyelet's
lead), ordered by where the wires' other ends are. The bridge prints both counts; `test_checks.py` requires zero. `--quick-schematic`
skips the run search (tests that only read the checks use it). Geometry
mirrors `src/app/schematic/SchematicItems` (item outlines plus 8 px), so a change there should be
copied here. The app has the same rule as **Arrange > Untangle Wire Runs** (`calc::untangleRuns`); it
moves wire runs only, never items.

## Topology file

```yaml
units: in
branches: {B_ECU: {x: 0, y: 0}, B_ENGINE: {x: 800, y: 0}}
segments: [{a: B_ECU, b: B_ENGINE, length: 0, label: "ECU to engine"}]
attach:   {B_ECU: [ECU-MAIN], B_ENGINE: [SP_SGND, CKP]}   # item -> branch it breaks out of
# branches may carry zone: engine (applies engine-space derating to wires routed through them)
itemLengths: {CKP: 14}                                    # optional breakout lengths
notes: [{x: 0, y: -400, text: "Lengths are placeholders"}]
vehicle_package: chevrolet-corvair-1965-69-convertible    # optional: the body (resources/vehicles)
max_support_spacing: 18                                   # optional, in `units`
```

An optional `vehicle:` block seeds first-estimate places in that body, in its millimeters
(x rearward, y + toward the passenger side, z up). Everything it places is written with
`vehicleEstimated: true`, so the app flags it until it is placed by hand or confirmed:

```yaml
vehicle:
  components:                 # parts from resources/default-library/library.json
    ECU:
      part: MS3 V3.57 + MS3X  # componentParts partNumber
      name: MS3 ECU
      at: [853, 380, 614]     # a point on the surface it mounts on
      normal: [1, 0, 0]       # that surface's normal: the part's bottom sits on it
      turn: 180               # degrees about the normal (as the app's Turn)
      ports: {main-db37: ECU-MAIN, ms3x-db37: MS3X}   # library port -> harness connector
  points: {B_ECU: [870, -50, 600], INJ1: [4020, 330, 625]}   # branches and items
  routes:
    - a: B_ECU                # a topology segment, by its ends
      b: B_PASSTHRU
      grommets: [bulkhead]    # panels it passes through (grommetPanels)
      pins:                   # points its route must pass, in order from a
        - {at: [952.6, -50, 370.7], panel: toe-board, note: Down the toe board.}
```

A connector in a component port sits on the port (same math as the app's
`componentPortPoints`). An item with no point sits where the point it hangs off is (its
branch); branches are only placed when listed. A segment with pins gets a route through
them (`vehiclePath`); Along panels in the Vehicle view then routes every segment along the
panels through its pins.

## Limits (prototype)

- Not yet checked by opening the files in the Qt app: `validate_tbh.py` mirrors the reader
  rules at commit a375889, but a GUI open is the real test.
- Schematic placements are a simple column grid; drag items into place in the app.
- Connector, terminal and seal part data stay empty; WireViz `mpn` fills `partNumber` only.
- One-way: edits made in Harness Designer are not written back to the YAML.
