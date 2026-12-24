"""The metrics cone by cone and the report "cones gained and lost", on made-up scans with a known answer."""

from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import perception_metrics as pm  # noqa: E402
import run_reports as rr  # noqa: E402
from reports import cones_gained_lost as cgl  # noqa: E402
from reports import format as rf  # noqa: E402

# the car stands still; the cones are 5, 10, 15 and 19 m ahead, and one behind it that is never in view
WORLD = [pm.WorldCone(5, 0, 0), pm.WorldCone(10, 0, 1), pm.WorldCone(15, 0, 0), pm.WorldCone(19, 0, 2),
         pm.WorldCone(-5, 0, 1)]


def frames(scans: list[set[int]], false: dict[int, list[tuple[float, float]]] | None = None, range_m: float = 20.0):
    """One frame per scan, detecting the cones of ``WORLD`` in the set exactly where they are."""
    pose = pm.SimpleNamespace(pose=pm.SimpleNamespace(pose=pm.SimpleNamespace(
        position=pm.SimpleNamespace(x=0.0, y=0.0), orientation=pm.SimpleNamespace(w=1.0, x=0.0, y=0.0, z=0.0))))
    out = []
    for k, ids in enumerate(scans):
        pred = [pm.Cone2D(WORLD[i].x, WORLD[i].y) for i in sorted(ids)]
        pred += [pm.Cone2D(x, y) for x, y in (false or {}).get(k, [])]
        out.append(pm.evaluate_frame(t_s=100 + k / 10, latency_ms=1.0, n_points=1, pred=pred,
                                     gt=pm.world_cones_to_body(WORLD, pose, range_m=range_m), gate_m=1.5))
    return out


def record(scans, false=None) -> dict:
    fs = frames(scans, false)
    return json.loads(json.dumps(pm.cone_record(fs, [(0.0, 0.0, 0.0)] * len(fs), WORLD, "accel_1")))


A = [{0, 1, 2}, {0, 1}, {0, 1, 2}, {0, 1, 2}]
B = [{0, 1, 3}, {0, 1}, {0}, {0, 1}]


# ---------------------------------------------------------------------------- the metrics
def test_cone_metrics_have_the_known_answer():
    m = pm.cone_metrics(pm.sightings(frames(A)))
    assert m["recall_0_10m"] == 1.0  # 10 m is still the near band
    assert m["recall_10_20m"] == pytest.approx(3 / 8)  # 15 m: 3 of 4; 19 m: 0 of 4
    assert m["mean_first_seen_m"] == pytest.approx(10.0)  # 5, 10 and 15; the one at 19 m never was
    assert m["cones_never_seen"] == 1  # and the one behind the car never was in view
    assert m["flicker"] == pytest.approx(1 / 8)  # 3 + 3 + 2 detections with a next scan; one was missed in it


def test_what_was_not_scored_is_none_and_never_zero():
    m = pm.cone_metrics(pm.sightings(frames(A)))
    assert m["recall_over_20m"] is None
    assert set(pm.cone_metrics({}).values()) == {None}
    far = pm.cone_metrics(pm.sightings(frames(A, range_m=12.0)))
    assert far["recall_10_20m"] is None and far["recall_0_10m"] == 1.0


def test_a_gap_in_view_is_not_flicker():
    assert pm.cone_metrics({0: [(0, 9.0, True), (5, 9.0, False)]})["flicker"] is None


def test_p99():
    assert pm.percentile(range(101), 99) == 99 and pm.percentile([1.0, 2.0], 50) == 1.5
    assert pm.percentile([], 99) is None and pm.percentile([7.0], 99) == 7.0


def test_the_numbers_there_were_stay_the_same():
    agg = pm.aggregate_metrics(frames(A, {0: [(3.0, 5.0)]}))
    assert agg["recall"] == pytest.approx(11 / 16) and agg["total_fp"] == 1 and "flicker" not in agg


def test_false_cones_are_put_on_the_track():
    fs = frames([{0}], {0: [(2.0, 1.0)]})
    rec = pm.cone_record(fs, [(10.0, 20.0, pm.math.pi / 2)], WORLD, "b")
    assert rec["false"] == [[0, 9.0, 22.0, False]]  # 2 m ahead and 1 m left of a car that looks along +y


# ---------------------------------------------------------------------------- the report
def test_two_sides(tmp_path):
    cgl.build(record(A, {1: [(3, 5)]}), tmp_path, record(B))
    doc = rf.check(tmp_path)
    # gained: cone 1 once, cone 2 three times; lost: cone 3 once; 4 cones x 4 scans in view
    assert doc["title"] == "Gained 4 cone sightings and lost 1, of 16; 1 cone only yours saw, 1 only the other side"
    assert doc["subject"] == "accel_1"
    cards = {m["label"]: (m["value"], m["note"]) for m in doc["metrics"]}
    assert cards["Recall, 10–20 m"] == ("37.5%", "the other side: 12.5%")
    assert cards["Recall, beyond 20 m"] == ("–", "not measured: no true cone that far was scored")
    assert cards["False cones per scan"] == (0.25, "the other side: 0.00")
    rows = doc["sections"][0]["table"]["rows"]
    assert [r[0] for r in rows] == [2, 1, 3] and rows[0][-4:] == [75.0, 0.0, 3, 0]
    names = [t["name"] for t in json.loads((tmp_path / "figures/map.json").read_text())["data"]]
    assert "only yours saw (1)" in names and "only the other side saw (1)" in names


def test_the_same_run_twice_gains_and_loses_nothing(tmp_path):
    cgl.build(record(A), tmp_path, record(A))
    assert rf.check(tmp_path)["title"].startswith("Gained 0 cone sightings and lost 0, of 16")


def test_only_the_scans_both_ran_count(tmp_path):
    cgl.build(record(A), tmp_path, record(B[:2]))
    doc = rf.check(tmp_path)
    assert "of 8;" in doc["title"] and "ran 4 and 2 scans; only the 2 both ran" in doc["sections"][0]["text"]


def test_one_run_and_two_that_cant_be_put_together(tmp_path):
    cgl.build(record(A), tmp_path / "one")
    assert rf.check(tmp_path / "one")["title"] == \
        "Saw 3 of the 4 cones that came into view, in 68.8% of their scans"
    moved = record(B)
    moved["cones"][0]["x"] += 1
    cgl.build(record(A), tmp_path / "track", moved)
    assert "different track" in rf.check(tmp_path / "track")["sections"][0]["text"]
    cgl.build({**record([]), "cones": []}, tmp_path / "empty")
    assert rf.check(tmp_path / "empty")["title"] == "No true cone came into view"


def test_run_reports_puts_the_other_side_in(tmp_path):
    for name, scans in (("mine", A), ("other", B)):
        d = tmp_path / name / "perception" / "base_1"
        d.mkdir(parents=True)
        (d / cgl.INPUT).write_text(json.dumps(record(scans)))
    args = [str(tmp_path / "mine"), "--only", cgl.ID, "--no-page"]
    assert rr.main([*args, "--compare", str(tmp_path / "other"), "--out", str(tmp_path / "two")]) == 0
    assert rr.main([*args, "--out", str(tmp_path / "alone")]) == 0
    titles = [rf.check(next((tmp_path / o / cgl.ID).iterdir()))["title"] for o in ("two", "alone")]
    assert titles[0].startswith("Gained 4") and titles[1].startswith("Saw 3 of the 4")


def test_an_absurd_range_does_not_make_absurd_bins() -> None:
    from reports.cones_gained_lost import _by_distance

    data, _ = _by_distance([("yours", "#000", "solid", [{0: (1e12, True)}])])
    assert len(data[0]["x"]) <= 250
