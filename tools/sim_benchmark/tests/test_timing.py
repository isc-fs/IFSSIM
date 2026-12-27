"""The time per stage and from scan to command, on recordings small enough to work out by hand."""

import json
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE))

import timing_metrics as tm  # noqa: E402
from reports import timing as rep  # noqa: E402

MS = 1_000_000
WALL = 5_000 * tm.NS  # the recorder's clock is far from the sim's
SCANS = 20
# of one scan, ms after its stamp: detection's cones out, the map out, the path out, the first command
CONES, MAP, PATH, CMD = 50, 58, 64, 80


def raw(slow: dict[int, float] | None = None, stamped: bool = True, lost: tuple[int, ...] = (), clock_jitter=lambda i: 0) -> dict:
    """A scan every 100 ms: detection 10 ms, SLAM 5, planning 4, control 1 and the filter 0.2. SLAM takes
    ``slow[scan]`` ms longer, which delays what comes after. ``lost`` scans get no command of their own."""
    slow = slow or {}
    out = {"clock": [[WALL + i * 10 * MS + clock_jitter(i) * MS, i * 10 * MS] for i in range(SCANS * 10 + 100)],
           "speed": [[WALL, 3.0]], "ms": {t: [] for t in tm.STAGES.values()}, "stamps": {t: [] for t in tm.STAMPED}}
    for n in range(SCANS):
        stamp, late = (n + 1) * 100 * MS, slow.get(n, 0)

        def at(ms):
            return WALL + stamp + ms * MS

        out["speed"].append([at(0), 5.0])
        out["ms"]["/cone_detection/latency_ms"].append([at(CONES - 0.5), 10.0])
        out["stamps"]["/Conos_raw"].append([at(CONES), stamp, 7])
        out["ms"]["/cone_slam/latency_ms"].append([at(MAP + late - 0.5), 5.0 + late])
        out["stamps"]["/Conos"].append([at(MAP + late), stamp, 30])
        out["stamps"]["/Path"].append([at(PATH + late), stamp if stamped else 0, 0])
        out["ms"]["/path_planning/latency_ms"].append([at(PATH + late + 0.5), 4.0])
        for k in range(2):  # control repeats a path's scan until the next one
            if n not in lost:
                out["stamps"]["/ctrl/cmd_internal"].append([at(CMD + late + 25 * k), stamp if stamped else 0, 0])
            out["ms"]["/control/latency_ms"].append([at(CMD + late + 25 * k + 0.5), 1.0])
        out["ms"]["/odom_diag/latency_ms"].append([at(1), 0.2])
    return out


def scans(doc):
    return [dict(zip(doc["scans"]["columns"], r)) for r in doc["scans"]["rows"]]


def test_the_total_is_from_the_scans_stamp_to_its_first_command():
    doc = tm.record(raw())
    n = tm.numbers(doc)
    assert n["latency/e2e_mean_ms"] == n["latency/e2e_p99_ms"] == n["latency/e2e_max_ms"] == pytest.approx(80)
    assert n["latency/n_e2e_over_100ms"] == 0 and doc["n_no_command"] == 0
    assert (n["latency/perception_p99_ms"], n["latency/slam_p99_ms"], n["latency/planning_p99_ms"],
            n["latency/control_p99_ms"], n["latency/odom_p99_ms"]) == (10, 5, 4, 1, 0.2)
    # 50 ms until the cones are out, 10 of them detection's; then 8 - 5, 6 - 4 and 16 - 1 of waiting
    assert scans(doc)[3] == {"t_s": 0.3, "total": 80, "before": 40, "perception": 10, "slam": 5, "planning": 4,
                             "control": 1, "between": 20, "cones": 7, "near_cones": 30, "speed_mps": 5.0,
                             "from_arrival": None}


def test_a_scan_over_100_ms_is_counted_and_moves_p99_as_numpy_does():
    doc = tm.record(raw({4: 40, 9: 20}))  # totals 120 and 100: exactly 100 is still in time
    n = tm.numbers(doc)
    assert n["latency/n_e2e_over_100ms"] == 1 and n["latency/e2e_max_ms"] == 120
    assert n["latency/e2e_mean_ms"] == pytest.approx((18 * 80 + 120 + 100) / 20)
    assert n["latency/e2e_p99_ms"] == pytest.approx(100 + 0.81 * 20)  # 0.99 * 19 = 18.81
    assert n["latency/slam_max_ms"] == 45


def test_an_older_pipeline_is_not_measured_never_zero():
    r = raw(stamped=False)
    del r["ms"]["/odom_diag/latency_ms"]
    n = tm.numbers(tm.record(r))
    assert not [k for k in n if "e2e" in k or "odom" in k]
    assert n["latency/slam_p99_ms"] == 5  # the stages it does time are
    assert scans(tm.record(r))[3]["planning"] == 4
    assert tm.numbers(tm.record({"clock": [], "speed": [], "ms": {}, "stamps": {}})) == {}


def test_a_scan_without_a_command_isnt_a_total():
    doc = tm.record(raw(lost=(0, 6)))
    assert doc["stages"]["total"]["n"] == SCANS - 2
    assert doc["n_no_command"] == 1  # the first came before it drove


def test_late_clock_messages_dont_move_the_total():
    # every other message 4 ms late, and the recorder gets 20 of them at once
    doc = tm.record(raw(clock_jitter=lambda i: (100 - i) * 10 if 80 <= i < 100 else 4 * (i % 2 and i % 3 == 0)))
    assert tm.numbers(doc)["latency/e2e_max_ms"] == pytest.approx(80, abs=0.1)


def test_a_bag_benchmark_times_its_stage_without_the_first_scan():
    doc = tm.bag_record("perception", {"t_s": [0, 0.1, 0.2], "perception": [900.0, 10.0, 20.0], "ground": [1, 2, None],
                                       "cones": [3, 4, 5]}, "bag")
    assert doc["stages"]["perception"] == {"mean": 15, "p99": 19.9, "max": 20, "n": 2}
    assert doc["stages"]["ground"]["n"] == 1 and "cones" not in doc["stages"]
    assert doc["scans"]["rows"] == [[0.1, 10, 2, 4], [0.2, 20, None, 5]]


# --------------------------------------------------------------------- the report
def report(tmp_path, doc):
    (tmp_path / tm.FILE).write_text(json.dumps(doc))
    assert rep.main([str(tmp_path), "--out", str(tmp_path / "out")]) == 0
    return json.loads((tmp_path / "out" / "report.json").read_text())


def section(doc, title):
    [s] = [s for s in doc["sections"] if s["title"] == title]
    return s


def test_the_report_says_which_stage_makes_the_slowest_late(tmp_path):
    doc = report(tmp_path, tm.record(raw({n: 40 for n in range(5)}), "autocross · seed1"))
    assert doc["title"] == "120 ms from scan to steering command at p99; 5 of 20 scans over 100 ms"
    said = section(doc, "What the slowest scans had in common")
    assert "The slowest 5 of 20" in said["text"] and "What grew most is SLAM: 45 ms, against 5." in said["text"]
    assert ["SLAM (ms)", 45, 5, 40] in said["table"]["rows"] and ["Mapped cones near the car", 30, 30, 0] in said["table"]["rows"]
    slowest = section(doc, "The slowest scans")["table"]
    assert [r[1] for r in slowest["rows"]] == [120] * 5


def test_the_report_of_an_older_pipeline_says_not_measured(tmp_path):
    r = raw(stamped=False)
    del r["ms"]["/odom_diag/latency_ms"]
    doc = report(tmp_path, tm.record(r))
    assert [m["value"] for m in doc["metrics"]] == ["not measured", "not measured"]
    rows = {row[0]: row[1:] for row in section(doc, "Time per stage")["table"]["rows"]}
    assert rows["Total, scan to steering command"] == rows["Odometry filter"] == ["not measured"] * 3 + [0]
    assert rows["SLAM"] == [5, 5, 5, 20]


def test_the_report_of_a_bag_has_its_stage_alone(tmp_path):
    n = 30
    doc = report(tmp_path, tm.bag_record("slam", {"t_s": [i / 10 for i in range(n)], "slam": [float(i) for i in range(n)],
                                                  "cones": [5] * n, "map_cones": list(range(n))}, "a bag"))
    assert doc["title"] == "SLAM: 28.7 ms at p99" and not doc["metrics"]
    assert "runs one stage alone" in section(doc, "Time per stage")["text"]


def test_a_recording_without_scans_still_makes_a_report(tmp_path):
    assert report(tmp_path, tm.record({"clock": [], "speed": [], "ms": {}, "stamps": {}}))["title"] == "No scan was timed"


def test_a_run_with_the_filter_alone_still_has_a_title(tmp_path):
    r = {"clock": [], "speed": [], "ms": {"/odom_diag/latency_ms": [[WALL, 0.2]]}, "stamps": {}}
    assert report(tmp_path, tm.record(r))["title"] == "No scan was timed"


def test_from_arrival_is_the_probes_own_time_from_the_scan_to_its_first_command():
    r, t = raw(lost=(2,)), 9_000 * tm.NS  # not the recorder's clock, nor the sim's
    r["arrivals"] = {"stamps": {
        "/lidar_points": [[t + n * 100 * MS, (n + 1) * 100 * MS, 0] for n in range(SCANS) if n != 4],
        "/ctrl/cmd_internal": [[t + n * 100 * MS + d * MS, (n + 1) * 100 * MS, 0]
                               for n in range(SCANS) if n != 2 for d in (30, 55)]}}
    got = [s["from_arrival"] for s in scans(tm.record(r))]
    assert got[:6] == [30, 30, None, 30, None, 30]  # no command; the probe missed the scan


def test_the_report_of_a_run_with_arrivals_names_the_time_from_arrival(tmp_path):
    r = raw({n: 40 for n in range(5)})
    r["arrivals"] = {"stamps": {
        "/lidar_points": [[n * 100 * MS, (n + 1) * 100 * MS, 0] for n in range(SCANS)],
        "/ctrl/cmd_internal": [[n * 100 * MS + 30 * MS, (n + 1) * 100 * MS, 0] for n in range(SCANS)]}}
    doc = report(tmp_path, tm.record(r, "autocross · seed1"))
    rows = section(doc, "What the slowest scans had in common")["table"]["rows"]
    assert ["Scan arrival to steering command (ms)", 30, 30, 0] in rows
