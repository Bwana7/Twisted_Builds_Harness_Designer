# 1965 Corvair EFI harness: prototype P1

MegaSquirt MS3 (V3.57) + MS3X running six Bosch EV1 injectors sequentially and six smart coils
on a flat-six with Triumph 955 individual throttle bodies; power distribution through an Eaton
Bussmann 31S-002-0 sealed relay/fuse module under the dash and an Eaton RTMR 15305-5-2-4 in the
front compartment. Naturally aspirated phase.

**Prototype: do not crimp from this until the open items in `reference_notes.yml` are closed.**
Pinouts marked [VERIFY] are triangulated from published sources, not checked against the parts.

| File | What |
|---|---|
| `common.yml` | Every connector, splice, free end and wire bundle, with data status notes |
| `01_ecu_sensors.yml` | Sheet 1: MS3 main DB37 to sensors (crank on shielded twisted pair) |
| `02_injectors_coils.yml` | Sheet 2: MS3X to injectors, coils, cam sensor, oil temp, baro |
| `03_power_grounds.yml` | Sheet 3: 31S and RTMR relays for the EFI, ignition switch feed and relay, start circuit, ECU grounds |
| `topology.yml` | Loom branches for Harness Designer; every length is a 0 placeholder |
| `design.yml` | System voltage, insulation rating, fuel pressure, fuse in each relay output |
| `reference_notes.yml` | Status line, open items and sources for the reference page |
| `factory_parts.yml` | Factory electrical parts kept on the car (shop manual wiring, sizes estimated); `tools/library/merge_parts.py` writes them into the seed parts library |
| `aftermarket_parts.yml` | Aftermarket and fabricated parts for the EFI build, NA and turbo phase (build sheet, MS3X guide, harness design; sizes estimated); merged the same way |
| `build.sh` | Renders diagrams, builds and validates the `.tbh`, runs the design checks, writes the reference page |
| `build/` | Generated, not in git: SVG/HTML/TSV per sheet, `corvair_efi_P1.tbh`, `checks.json`, `reference/` |

Rebuild: `./build.sh` (needs WireViz and Graphviz). Open `build/corvair_efi_P1.tbh` in Harness
Designer, measure each loom branch on the car, and enter the lengths.
