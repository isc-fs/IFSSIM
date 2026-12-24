"""The planned path and the car against the track, on runs small enough to work out by hand."""

import json
import math
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE))

import driving_metrics as dm  # noqa: E402
from reports import driving as rep  # noqa: E402

MPS = 5.0


def raw(car=lambda s: 0.0, path=lambda s, x: 0.0, metres=60, target=6.0, steer=lambda i: 0.0, skip=(), start=(10.0, -4.0, 1.0)) -> dict:
    """2 s standing, then ``metres`` at 5 m/s along a straight 3 m wide that goes on for 20 m more. The car is ``car(s)``
    left of the centre and the path planned at ``s`` is ``path(s, x)`` left of it at ``x``. SLAM is right, in a map of its own."""
    from slam_drift import _apply, _seen_from

    zero = (0.0, 0.0, 0.0)

    def at(s, y):  # on the track
        return _apply(start, (s, y, 0.0))

    def mapped(s, y):  # in SLAM's map, which starts where the car stood
        return _seen_from(at(0, car(0)), at(s, y))

    out = {"truth": [], "slam": [], "scans": [], "paths": [], "target": [], "steer": [],
           "track": [[*at(x, y)[:2], c] for x in range(-5, metres + 21, 5) for y, c in ((1.5, dm.BLUE), (-1.5, dm.YELLOW))]}
    assert mapped(0, car(0)) == pytest.approx(zero)
    for i in range(int((2 + metres / MPS) * 100) + 1):
        t, s = i * dm.NS // 100, max(0.0, (i / 100 - 2) * MPS)
        out["truth"].append([t, *at(s, car(s)), MPS if s else 0.0])
        out["target"].append([t, target])
        if i % 10 == 0:
            out["steer"].append([t, steer(i // 10)])
            out["slam"].append([t, *mapped(s, car(s)), 0.0])
            out["scans"].append(t)
            if i // 10 not in skip:
                out["paths"].append([t, [mapped(s + x, path(s, s + x))[:2] for x in range(13)]])
    return out


def test_a_car_on_the_centre_line_has_no_error():
    n = dm.numbers(dm.record(raw()))
    zero = ("control/cross_track_mean_m", "control/cross_track_max_m", "control/path_dist_max_m", "planning/path_center_dist_p95_m",
            "planning/n_plan_empty", "planning/path_change_mean_m", "control/steer_rate_mean_fracps", "control/lat_acc_max_mps2")
    assert [n[k] for k in zero] == pytest.approx([0] * len(zero), abs=1e-3)
    assert n["planning/path_length_mean_m"] == n["planning/path_length_p5_m"] == pytest.approx(12)
    assert n["control/speed_err_mean_mps"] == pytest.approx(1) and n["control/cone_dist_min_m"] == pytest.approx(1.5, abs=0.02)


def test_the_path_and_the_car_are_told_apart():
    # the path is 0.2 m to the left, the car 0.5: 0.3 between them
    n = dm.numbers(dm.record(raw(car=lambda s: 0.5, path=lambda s, x: 0.2)))
    assert n["control/cross_track_mean_m"] == pytest.approx(0.5, abs=1e-3)
    assert n["planning/path_center_dist_mean_m"] == pytest.approx(0.2, abs=1e-3)
    assert n["control/path_dist_mean_m"] == pytest.approx(0.3, abs=1e-3)
    assert n["planning/cone_dist_min_m"] == pytest.approx(1.3, abs=0.02)


def test_a_path_that_bends_to_the_car_doesnt_hide_its_distance():
    # each path starts at the car, 0.5 m off, and is on the centre line from 4 m on, as the planner's are
    doc = dm.record(raw(car=lambda s: 0.5, path=lambda s, x: 0.5 * max(0.0, 1 - (x - s) / 4)))
    n = dm.numbers(doc)
    assert n["control/path_dist_mean_m"] == pytest.approx(0.5, abs=1e-3)
    assert n["planning/path_center_dist_p95_m"] == pytest.approx(0, abs=1e-3)


def test_slams_error_isnt_taken_for_the_planners():
    r = raw()
    for row in r["slam"]:  # the map slides 1 m to the side: the car, the cones and so the path with it
        row[2] += 1
    for _, p in r["paths"]:
        p[:] = [(x, y + 1) for x, y in p]
    assert dm.numbers(dm.record(r))["planning/path_center_dist_mean_m"] == pytest.approx(0, abs=1e-3)


def test_a_path_that_jumps_from_side_to_side():
    n = dm.numbers(dm.record(raw(path=lambda s, x: 0.1 if round(s * 2) % 2 else -0.1)))
    assert n["planning/path_change_mean_m"] == pytest.approx(0.2, abs=0.005)


def test_updates_with_no_path_are_counted_while_it_moves():
    # 20 maps while it stands, then one each 0.5 m; the last ones may have had their path after the recording
    n = dm.numbers(dm.record(raw(skip={3, 50, 51, 90, 140})))
    assert n["planning/n_plan_empty"] == 3


def test_steering_and_sideways_acceleration():
    n = dm.numbers(dm.record(raw(steer=lambda i: 0.1 * (i % 2))))  # 0.1 of full lock ten times a second
    assert n["control/steer_rate_mean_fracps"] == pytest.approx(1, abs=0.02)
    r = raw()
    for row in r["truth"]:  # turning at 0.4 rad/s
        row[3] = 0.4 * row[0] / dm.NS
    assert dm.numbers(dm.record(r))["control/lat_acc_max_mps2"] == pytest.approx(MPS * 0.4, abs=0.01)


def test_the_centre_line_of_a_circle_and_past_its_ends():
    ring = [[r * math.cos(a), r * math.sin(a), c] for r, c in ((8.5, dm.BLUE), (11.5, dm.YELLOW)) for a in (k * math.tau / 24 for k in range(24))]
    line = dm.CentreLine(ring[::-1])  # the order of the cones doesn't matter
    assert line.off((10, 0)) == pytest.approx(0, abs=0.05) and line.off((0, 13)) == pytest.approx(3, abs=0.1)
    straight = dm.CentreLine([[x, y, c] for x in range(0, 50, 5) for y, c in ((1.5, 0), (-1.5, 1))])
    assert straight.off((20, 4)) == pytest.approx(4)  # off the track it is still measured
    assert straight.off((-6, 0)) is None and straight.off((52, 0)) is None
    assert dm.CentreLine([[0, 0, 0]]).off((0, 0)) is None


def test_the_centre_line_where_a_skidpads_circles_meet():
    # the gates' orange cones stand where the inner circles nearly touch
    rows = [r.split(",") for r in (HERE.parents[1] / "Content/tracks/skidpad.csv").read_text().splitlines()]
    colours = {"blue": dm.BLUE, "yellow": dm.YELLOW, "big_orange": 2}
    line = dm.CentreLine([[float(r[1]), float(r[2]), colours[r[0]]] for r in rows if r[0] in colours])
    r, turns = 9.125, [math.radians(a) for a in range(0, 360, 5)]
    off = [line.off((15 + r * math.cos(a), side + r * math.sin(a))) for side in (-r, r) for a in turns]
    assert None not in off and max(off) < 0.25  # not 0: between cones 4 m apart the line is straight


def test_what_wasnt_recorded_is_missing_never_zero():
    assert dm.numbers(dm.record({k: [] for k in raw()})) == {}
    r = raw()
    r["paths"] = [[0, p] for _, p in r["paths"]]  # a pipeline from before its paths had a stamp
    n = dm.numbers(dm.record(r))
    assert not [k for k in n if k.startswith("planning/") or "path_dist" in k] and "control/cross_track_mean_m" in n
    n = dm.numbers(dm.record({**raw(), "track": [], "target": [], "steer": []}))
    assert not {"control/cross_track_mean_m", "control/cone_dist_min_m", "control/speed_err_mean_mps", "control/steer_rate_mean_fracps"} & set(n)


# --------------------------------------------------------------------- the report
def report(tmp_path, mine, *others):
    for name, doc in zip(("mine", "a", "b"), (mine, *others)):
        (tmp_path / name).mkdir()
        (tmp_path / name / dm.FILE).write_text(json.dumps(doc))
    other = ["--other", *(str(tmp_path / n) for n in ("a", "b")[:len(others)])] if others else []
    assert rep.main([str(tmp_path / "mine"), "--out", str(tmp_path / "out"), *other]) == 0
    return json.loads((tmp_path / "out" / "report.json").read_text())


def wide(at, off=0.8):
    return lambda s: off if at < s < at + 5 else 0.1


def test_one_run_says_where_it_goes_widest(tmp_path):
    doc = report(tmp_path, dm.record(raw(car=wide(30)), "x · seed1"))
    assert "most, 0.80 m, 3" in doc["title"] and doc["subject"] == "x · seed1"
    assert [s["title"] for s in doc["sections"]] == ["The car's line and the planned path", "Where it goes wide", "Speed", "Steering, and all the numbers"]
    assert doc["sections"][1]["table"]["rows"][0] == ["25–50", 0.8]
    names = [t["name"] for t in json.loads((tmp_path / "out" / "figures" / "line.json").read_text())["data"]]
    assert "car, 0–0.25 m off" in names and "car, over 0.5 m off" in names
    assert ["Where it stops after the finish (m)", "not measured"] in doc["sections"][-1]["table"]["rows"]


def test_two_runs_are_put_together_by_what_they_drove(tmp_path):
    doc = report(tmp_path, dm.record(raw(car=wide(30)), "x · seed1"), dm.record(raw(), "x · seed2"), dm.record(raw(car=wide(5)), "x · seed1"))
    assert "on the other side" in doc["title"]
    assert [r[0] for r in doc["sections"][1]["table"]["rows"][:2]] == ["0–25", "25–50"]
    assert all(m["note"].startswith("the other side: ") for m in doc["metrics"])


def test_no_match_or_another_track_leaves_mine_alone_and_says_so(tmp_path):
    mine = dm.record(raw(), "x · seed1")
    assert "has no run of x · seed1" in report(tmp_path, mine, dm.record(raw(), "x · seed2"))["sections"][0]["text"]
    rep.build(mine, tmp_path / "alone", {**mine, "track": mine["track"][1:]})
    assert "different track" in json.loads((tmp_path / "alone" / "report.json").read_text())["sections"][0]["text"]


def test_a_run_with_nothing_measured_still_makes_a_report(tmp_path):
    doc = report(tmp_path, dm.record({k: [] for k in raw()}, "x"))
    assert doc["title"].endswith("was not measured") and {m["value"] for m in doc["metrics"]} == {"not measured"}
    assert all(r[1] == "not measured" for r in doc["sections"][-1]["table"]["rows"])
