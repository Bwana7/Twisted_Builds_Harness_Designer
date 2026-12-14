#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the Corvair body package from the underbody chart, the survey and the rough-in estimates (see survey.md).
# Default output: the app's vehicles folder, where it replaces the built-in package.
set -e
cd "$(dirname "$0")"
OUT="${1:-$HOME/.local/share/Twisted Builds/Harness Designer/vehicles/chevrolet-corvair-1965-69-convertible.json}"
mkdir -p "$(dirname "$OUT")"
python3 ../../../tools/body_survey/build_package.py fisher_underbody.yml \
  --survey survey.csv --estimates estimates.csv --panels panels.yml --skin skin.yml --meta meta.yml -o "$OUT"
