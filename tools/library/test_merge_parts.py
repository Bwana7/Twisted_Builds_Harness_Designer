# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/library: merging component parts into the seed library."""
import json
import shutil
from pathlib import Path

import pytest
import yaml

import merge_parts as mp

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "resources" / "default-library"
FACTORY = ROOT / "examples" / "corvair" / "factory_parts.yml"


def copy_seed(tmp_path):
    lib, hist = tmp_path / "library.json", tmp_path / "seed-history.json"
    shutil.copy(SEED / "library.json", lib)
    shutil.copy(SEED / "seed-history.json", hist)
    return lib, hist


def test_shipped_seed_matches_the_factory_list(tmp_path):
    """factory_parts.yml and library.json agree: someone edited one without the other otherwise."""
    lib, hist = copy_seed(tmp_path)
    mp.main([str(FACTORY), "--library", str(lib), "--history", str(hist)])
    assert lib.read_text() == (SEED / "library.json").read_text()
    assert hist.read_text() == (SEED / "seed-history.json").read_text()


def test_factory_parts_are_estimates_with_sources_except_documented_sizes():
    seed = json.loads((SEED / "library.json").read_text())
    parts = {p["partNumber"]: p for p in seed["componentParts"]}
    spec = yaml.safe_load(FACTORY.read_text())
    note = spec["defaults"]["estimate_note"]
    for entry in spec["parts"]:
        part = parts[entry["partNumber"]]
        assert part["ports"] and all(p["kind"] == "connector" for p in part["ports"])
        assert (note in part["source"]) != bool(entry.get("sizeFromDocument")), part["partNumber"]
    battery = parts["BCI Group 24 battery"]
    assert battery["size"] == [260, 173, 225] and "BCI" in battery["source"]
    assert "passenger front corner" in battery["mountingNotes"]


def test_merge_adds_then_files_changed_parts_under_a_revision(tmp_path):
    lib, hist = copy_seed(tmp_path)
    src = tmp_path / "parts.yml"
    entry = {"partNumber": "TEST-1", "description": "Test part", "size": [10, 20, 30],
             "source": "Test drawing", "ports": [{"id": "a", "name": "A"}]}
    src.write_text(yaml.safe_dump({"defaults": {"manufacturer": "Maker", "estimate_note": "Measure."},
                                   "parts": [entry]}))
    mp.main([str(src), "--library", str(lib), "--history", str(hist)])
    part = next(p for p in json.loads(lib.read_text())["componentParts"] if p["partNumber"] == "TEST-1")
    assert part["manufacturer"] == "Maker" and part["source"] == "Test drawing Measure."
    assert part["ports"] == [{"id": "a", "name": "A", "kind": "connector"}]
    # Changed: the old version must go into the history, so a revision is required.
    entry["size"] = [11, 20, 30]
    src.write_text(yaml.safe_dump({"defaults": {"manufacturer": "Maker"}, "parts": [entry]}))
    with pytest.raises(SystemExit):
        mp.main([str(src), "--library", str(lib), "--history", str(hist)])
    mp.main([str(src), "--library", str(lib), "--history", str(hist), "--revision", "99"])
    history = json.loads(hist.read_text())
    slot = next(v for v in history["versions"] if v["seedRevision"] == 99)
    assert [p["size"] for p in slot["componentParts"]] == [[10, 20, 30]]
    assert next(p for p in json.loads(lib.read_text())["componentParts"]
                if p["partNumber"] == "TEST-1")["size"] == [11, 20, 30]


def test_bad_entries_are_refused(tmp_path):
    with pytest.raises(SystemExit):
        mp.to_part({"partNumber": "X", "description": "x", "size": [1, 0, 1], "source": "s", "ports": []}, {})
    with pytest.raises(SystemExit):
        mp.to_part({"partNumber": "X", "description": "x", "size": [1, 1, 1], "source": "s",
                    "ports": [{"id": "a", "kind": "wire"}]}, {})
    with pytest.raises(SystemExit):
        mp.to_part({"partNumber": "X", "description": "x", "size": [1, 1, 1], "source": "s",
                    "ports": [{"id": "a"}, {"id": "a"}]}, {})
