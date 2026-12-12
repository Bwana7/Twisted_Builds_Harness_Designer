#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Rebuild everything from the YAML: WireViz diagrams + BOMs, the Harness Designer file,
# a validation pass, and the HTML reference page. Needs WireViz and Graphviz (dot).
set -e
cd "$(dirname "$0")"
TOOLS=../../tools/wireviz2tbh
SHEETS="01_ecu_sensors 02_injectors_coils 03_power_grounds"
OUT=build/corvair_efi_P1.tbh
mkdir -p build

for s in $SHEETS; do
  # common.yml defines every part, so WireViz lists the ones each sheet doesn't use; quiet that.
  wireviz -p common.yml -f hpst -o build "$s.yml" > build/"$s".log
  echo "rendered build/$s.svg"
done

python3 "$TOOLS/wireviz2tbh.py" -p common.yml \
  01_ecu_sensors.yml 02_injectors_coils.yml 03_power_grounds.yml \
  -t topology.yml -o "$OUT" --revision P1 \
  --name "1965 Corvair EFI harness" --wire-type TXL \
  --description "MS3/MS3X sequential EFI and coil-on-plug on Triumph 955 ITBs. Generated from WireViz sheets; loom lengths are 0 placeholders."

python3 "$TOOLS/validate_tbh.py" "$OUT"

python3 "$TOOLS/harness_checks.py" "$OUT" --design design.yml -o build/checks.json --write-currents

python3 "$TOOLS/tbh_reference.py" "$OUT" \
  --svg build/01_ecu_sensors.svg --svg build/02_injectors_coils.svg --svg build/03_power_grounds.svg \
  --notes reference_notes.yml --checks build/checks.json -o build/reference
