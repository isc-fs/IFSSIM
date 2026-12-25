"""SLAM's error, its map and the odometry's drift, on runs small enough to work out by hand."""

import json
import math
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE))

import slam_drift as sd  # noqa: E402
from reports import map_drift as rep  # noqa: E402

MPS = 5.0
R = 100 / (2 * math.pi)  # a circle of 100 m


def circle(s: float, start=(10.0, -4.0, 1.0), radius: float = R):
    """The pose after ``s`` metres on a circle to the left, that starts at ``start``."""
    return sd._apply(start, (radius * math.sin(s / radius), radius * (1 - math.cos(s / radius)), s / radius))


def raw(metres: float = 230, scale: float = 1.0, slam_off=lambda s: (0.0, 0.0), slip=False, speed_off=0.0) -> dict:
    """2 s standing, then ``metres`` at 5 m/s, truth and odometry at 100 Hz and SLAM at 10 Hz. The odometry takes
    each metre for ``scale`` of them; SLAM's map starts where the car stood and is off by ``slam_off(metres driven)``."""
    out = {"truth": [], "slam": [], "odom": [], "track": [], "map": []}
    zero = (0.0, 0.0, 0.0)
    for i in range(int((2 + metres / MPS) * 100) + 1):
        t, s = i * sd.NS // 100, max(0.0, (i / 100 - 2) * MPS)
        v = MPS if s else 0.0
        out["truth"].append([t, *circle(s), v])
        out["odom"].append([t, *circle(s * scale, zero, R * scale), v + speed_off, slip])
        if i % 10 == 0:
            x, y, yaw = circle(s, zero)
            dx, dy = slam_off(s)
            out["slam"].append([t, x + dx, y + dy, yaw, 0.0])
    for s, colour in ((10, 0), (40, 1), (70, 0)):  # one mapped twice, one 2 m off
        x, y, _ = circle(s)
        out["track"].append([x, y, colour])
    for s, dx in ((10, 0.1), (10, 0.3), (40, 0.0), (70, 2.0)):
        x, y, _ = circle(s, zero)
        out["map"].append([x + dx, y])
    return out


def test_a_perfect_run_in_a_map_that_starts_elsewhere_has_no_error():
    n = sd.numbers(sd.record(raw()))
    zero = ("slam/pos_err_mean@driving_m", "slam/pos_err_max@driving_m", "slam/yaw_err_mean@driving_deg", "slam/pos_jump_max@driving_m",
            "odom/drift_per_100m_m", "odom/speed_err_p95_mps", "odom/yaw_drift_per_lap_deg", "odom/slip_frac")
    assert [n[k] for k in zero] == pytest.approx([0] * len(zero), abs=2e-3)
    assert n["slam/map_recall@driving_frac"] == pytest.approx(2 / 3, abs=1e-4) and n["slam/n_map_false_pos@driving"] == 2


def test_the_error_the_jump_and_where_they_are():
    doc = sd.record(raw(slam_off=lambda s: (0.3, 0.4) if s > 100 else (0.0, 0.0)))
    n = sd.numbers(doc)
    assert n["slam/pos_err_max@driving_m"] == n["slam/pos_jump_max@driving_m"] == pytest.approx(0.5, abs=1e-3)
    assert n["slam/pos_err_mean@driving_m"] == pytest.approx(0.5 * 130 / 230, abs=0.01)  # standing doesn't count
    first = next(r for r in doc["path"]["rows"] if r[5] > 0.1)
    assert 100 < first[0] <= 101


def test_the_odometrys_drift_and_speed():
    # each metre taken for 1.02: a circle 2% bigger, whose 100 m end back where they started
    n = sd.numbers(sd.record(raw(scale=1.02, speed_off=0.2, slip=True)))
    assert n["odom/drift_per_100m_m"] == pytest.approx(0, abs=0.05)
    assert n["odom/speed_err_mean_mps"] == pytest.approx(0.2) and n["odom/slip_frac"] == 1
    # on a straight they don't cancel out: 2 m
    straight = raw(150)
    for k, scale in (("truth", 1), ("odom", 1.02)):
        for r in straight[k]:
            r[1:4] = [max(0.0, (r[0] / sd.NS - 2) * MPS) * scale, 0.0, 0.0]
    assert sd.numbers(sd.record(straight))["odom/drift_per_100m_m"] == pytest.approx(2, abs=0.05)


def test_a_car_that_weaves_isnt_odometry_that_drifts():
    r = raw()
    for o in r["odom"]:  # a heading a degree off to each side every 4 m, as /odom's delay makes it
        o[3] += math.radians(math.sin((o[0] / sd.NS - 2) * MPS * math.pi / 2))
    assert sd.numbers(sd.record(r))["odom/drift_per_100m_m"] < 0.3


def test_a_lap_ends_where_the_car_comes_back_to():
    r = raw()  # 230 m: two laps of 100
    for o in r["odom"]:
        o[3] += math.radians(3) * max(0.0, (o[0] / sd.NS - 2) * MPS) / 100
    doc = sd.record(r)
    assert doc["odom"]["laps"] == 2 and doc["odom"]["yaw_drift_per_lap_deg"] == pytest.approx(3, abs=0.1)


def test_what_wasnt_recorded_is_missing_never_zero():
    n = sd.numbers(sd.record(raw(60)))
    assert "odom/drift_per_100m_m" not in n and "odom/yaw_drift_per_lap_deg" not in n and "odom/speed_err_mean_mps" in n
    r = raw()
    r |= {"odom": [], "slam": [], "map": []}
    assert sd.numbers(sd.record(r)) == {}
    assert sd.numbers(sd.record({"truth": [], "slam": [], "odom": [], "track": [], "map": []})) == {}
    old = raw()
    old["odom"] = [o[:5] for o in old["odom"]]  # no slip flag
    assert "odom/slip_frac" not in sd.numbers(sd.record(old))


def test_a_bag_has_its_own_names_and_the_origin_slam_says():
    r = raw(slam_off=lambda s: (0.3, 0.4))  # off from the start: only the origin tells
    assert sd.numbers(sd.record(r))["slam/pos_err_mean@driving_m"] == pytest.approx(0, abs=1e-3)
    doc = sd.record({**r, "origin": circle(0)}, "bag", "bag")
    assert doc["slam"]["err_m"]["mean"] == pytest.approx(0.5, abs=1e-3)
    n = sd.numbers(doc)
    assert {k for k in n if k.startswith("slam/")} == {"slam/pos_jump_max_m", "slam/pos_err_aligned_mean@scans_m",
                                                          *(f"slam/pos_err_{k}@scans_m" for k in ("mean", "p95", "max"))}
    # what the report shows, at each scan: the metres driven between two scans aren't in it
    assert n["slam/pos_err_mean@scans_m"] == pytest.approx(0.5, abs=1e-3) == n["slam/pos_err_max@scans_m"]


# --------------------------------------------------------------------- the report
def report(tmp_path, mine, *others):
    for name, doc in zip(("mine", "a", "b"), (mine, *others)):
        (tmp_path / name).mkdir()
        (tmp_path / name / sd.FILE).write_text(json.dumps(doc))
    other = ["--other", *(str(tmp_path / n) for n in ("a", "b")[:len(others)])] if others else []
    assert rep.main([str(tmp_path / "mine"), "--out", str(tmp_path / "out"), *other]) == 0
    return json.loads((tmp_path / "out" / "report.json").read_text())


def test_one_run_says_where_it_was_most_wrong(tmp_path):
    doc = report(tmp_path, sd.record(raw(slam_off=lambda s: (0.8, 0.6) if 50 < s < 60 else (0.0, 0.0)), "x · seed1"))
    assert doc["title"].startswith("SLAM is off by 0.04 m on average; most, 1.00 m, 5") and doc["subject"] == "x · seed1"
    assert [s["title"] for s in doc["sections"]] == ["The map and the true cones", "Position error along the track",
                                                     "Odometry drift, and all the numbers"]
    assert doc["sections"][1]["table"]["rows"][0][0] == "50–75"


def test_two_runs_are_put_together_by_what_they_drove(tmp_path):
    mine = sd.record(raw(slam_off=lambda s: (0.0, 0.5) if s > 1 else (0.0, 0.0)), "x · seed1")
    doc = report(tmp_path, mine, sd.record(raw(), "x · seed2"), sd.record(raw(slam_off=lambda s: (0, 1.0) if s > 1 else (0, 0)), "x · seed1"))
    assert "on average (1.0" in doc["title"] or "on average (0.99" in doc["title"]
    assert doc["sections"][1]["table"]["columns"][1:] == ["Yours (m)", "The other side (m)", "Difference (m)"]
    assert {m["label"]: m["note"] for m in doc["metrics"]}["Largest sudden jump"] == "the other side: 1.00"


def test_no_match_or_another_track_leaves_mine_alone_and_says_so(tmp_path):
    mine = sd.record(raw(), "x · seed1")
    assert "has no run of x · seed1" in report(tmp_path, mine, sd.record(raw(), "x · seed2"))["sections"][0]["text"]
    moved = {**mine, "track": [[x + 1, y, c] for x, y, c in mine["track"]]}
    rep.build(mine, tmp_path / "alone", moved)
    assert "different track" in json.loads((tmp_path / "alone" / "report.json").read_text())["sections"][0]["text"]


def test_a_run_with_nothing_measured_still_makes_a_report(tmp_path):
    doc = report(tmp_path, sd.record({"truth": [], "slam": [], "odom": [], "track": [], "map": []}, "x"))
    assert doc["title"] == "SLAM's position was not measured" and {m["value"] for m in doc["metrics"]} == {"not measured"}
    assert all(r[1] == "not measured" for r in doc["sections"][-1]["table"]["rows"])


def test_a_map_put_down_shifted_and_turned_has_no_error_once_lined_up():
    r = raw() | {"origin": (10.0 + 0.3, -4.0, 1.0 + 0.05)}  # SLAM's map taken to start where it didn't
    n = sd.numbers(sd.record(r, kind="bag"))
    assert n["slam/pos_err_mean@scans_m"] > 0.2
    assert n["slam/pos_err_aligned_mean@scans_m"] == pytest.approx(0, abs=1e-3)


def test_two_samples_are_too_few_to_line_up():
    r = raw()
    moving = [row for row in r["slam"] if sd.record(r | {"slam": [row]}, kind="bag")["slam"]]
    n = sd.numbers(sd.record(r | {"slam": moving[:2]}, kind="bag"))
    assert "slam/pos_err_mean@scans_m" in n and "slam/pos_err_aligned_mean@scans_m" not in n
