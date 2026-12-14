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
AFTERMARKET = ROOT / "examples" / "corvair" / "aftermarket_parts.yml"


def copy_seed(tmp_path):
    lib, hist = tmp_path / "library.json", tmp_path / "seed-history.json"
    shutil.copy(SEED / "library.json", lib)
    shutil.copy(SEED / "seed-history.json", hist)
    return lib, hist


@pytest.mark.parametrize("parts", [FACTORY, AFTERMARKET], ids=lambda p: p.stem)
def test_shipped_seed_matches_the_part_list(tmp_path, parts):
    """The part lists and library.json agree: someone edited one without the other otherwise."""
    lib, hist = copy_seed(tmp_path)
    mp.main([str(parts), "--library", str(lib), "--history", str(hist)])
    assert lib.read_text() == (SEED / "library.json").read_text()
    assert hist.read_text() == (SEED / "seed-history.json").read_text()


def test_aftermarket_parts_cite_the_build_and_flag_unchosen_parts():
    seed = json.loads((SEED / "library.json").read_text())
    parts = {p["partNumber"]: p for p in seed["componentParts"]}
    spec = yaml.safe_load(AFTERMARKET.read_text())
    note = spec["defaults"]["estimate_note"]
    numbers = [e["partNumber"] for e in spec["parts"]]
    # Nothing already in the seed from another list, and no maker numbers made up: only the
    # confirmed injector and the build sheet's chosen pump carry one.
    factory = {e["partNumber"] for e in yaml.safe_load(FACTORY.read_text())["parts"]}
    assert not factory & set(numbers)
    assert not {"MS3 V3.57 + MS3X", "31S-002-0", "15305-5-2-4"} & set(numbers)
    assert [n for n in numbers if not n.startswith("Corvair EFI")] == ["0 280 155 890", "GSS342G3", "SNDH-H3P-G01"]
    for entry in spec["parts"]:
        part = parts[entry["partNumber"]]
        assert note in part["source"], part["partNumber"]  # every size is an estimate
        assert part["ports"] and part.get("mountingNotes"), part["partNumber"]
        assert any(s in part["source"] for s in ("Build sheet", "Harness design", "Aaron")), part["partNumber"]
        if "(not chosen)" in part["partNumber"]:
            assert part["manufacturer"] == "Not chosen yet", part["partNumber"]
    assert sum(n.startswith("Corvair EFI turbo: ") for n in numbers) == 6
    coil = parts["Corvair EFI: smart coil, GM LS family (donor)"]
    notes = coil["ports"][0]["notes"]
    assert "B signal ground to the ECU sensor ground" in notes and "D +12 V" in notes and "Haltech" in notes
    assert parts["GSS342G3"]["size"][:2] == [39, 39]
    crank = parts["SNDH-H3P-G01"]
    assert crank["manufacturer"] == "Honeywell" and "DT06-3S" in crank["ports"][0]["notes"] + crank["ports"][0]["name"]
    # Withdrawn parts are out of the seed, and their last versions are in the history, so an
    # unchanged copy in a user library is dropped.
    history = json.loads((SEED / "seed-history.json").read_text())
    filed = {p["partNumber"] for v in history["versions"] for p in v["componentParts"]}
    for number in spec["withdrawn"]:
        assert number not in parts and number in filed


def test_withdrawn_parts_leave_the_seed_under_a_revision(tmp_path):
    lib, hist = copy_seed(tmp_path)
    src = tmp_path / "parts.yml"
    keep = {"partNumber": "TEST-1", "description": "Test part", "size": [10, 20, 30],
            "source": "Test drawing", "ports": [{"id": "a", "name": "A"}]}
    src.write_text(yaml.safe_dump({"parts": [keep, dict(keep, partNumber="TEST-2")]}))
    mp.main([str(src), "--library", str(lib), "--history", str(hist)])
    src.write_text(yaml.safe_dump({"withdrawn": ["TEST-2"], "parts": [keep]}))
    with pytest.raises(SystemExit):  # the old version has to be filed somewhere
        mp.main([str(src), "--library", str(lib), "--history", str(hist)])
    mp.main([str(src), "--library", str(lib), "--history", str(hist), "--revision", "99"])
    numbers = [p["partNumber"] for p in json.loads(lib.read_text())["componentParts"]]
    assert "TEST-1" in numbers and "TEST-2" not in numbers
    slot = next(v for v in json.loads(hist.read_text())["versions"] if v["seedRevision"] == 99)
    assert [p["partNumber"] for p in slot["componentParts"]] == ["TEST-2"]
    # Listed and withdrawn at once is a mistake.
    src.write_text(yaml.safe_dump({"withdrawn": ["TEST-1"], "parts": [keep]}))
    with pytest.raises(SystemExit):
        mp.main([str(src), "--library", str(lib), "--history", str(hist), "--revision", "99"])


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
