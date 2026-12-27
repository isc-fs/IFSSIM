"""From a scan's arrival to its first command, on arrivals small enough to work out by hand."""

import json
import struct
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE))

import latency_probe as lp  # noqa: E402
import run_onboard_replay as replay  # noqa: E402

MS = 1_000_000
T0 = 1_700_000_000 * lp.NS  # the computer's time
STAMP = 1_600_000_000 * lp.NS  # the recording's, far from it
SCANS = 40
MOVES = 10  # the car starts just before this scan


def raw(slow=None, skipped=(), replaced=(), no_path=(), unplanned=()):
    """A scan every 100 ms. Its cones come 8 ms after it (6 of work), the map 6 later (5), the path 4 later (3)
    and the command 12 later (1): 30 in all. ``slow[scan]`` ms more of SLAM delays what follows."""
    slow = slow or {}
    out = {"ms": {t: [] for t in lp.STAGES.values()}, "stamps": {t: [] for t in (lp.SCAN, *lp.STAMPED)},
           "rpm": [[T0 + i * 10 * MS, 0.0 if i < MOVES * 10 - 1 else 900.0] for i in range(SCANS * 10)], "sent": [], "empty": []}
    stamps, ms = out["stamps"], out["ms"]
    last = None
    for n in range(SCANS):
        at, stamp, late = T0 + n * 100 * MS, STAMP + n * 100 * MS, slow.get(n, 0)

        def after(t, at=at):
            return at + int(t * MS)

        stamps[lp.SCAN].append([at, stamp, 0])
        out["sent"].append([at, after(-2)])
        if n not in skipped:
            ms["/cone_detection/latency_ms"].append([after(7.9), 6.0])
            stamps["/Conos_raw"].append([after(8), stamp, 12])
            ms["/cone_slam/latency_ms"].append([after(13.9 + late), 5.0 + late])
            stamps["/Conos"].append([after(14 + late), stamp, 30])
            if n in no_path:
                out["empty"].append([after(18), 1.0])
            elif n not in unplanned:
                stamps["/Path"].append([after(18 + late), stamp, 0])
                ms["/path_planning/latency_ms"].append([after(18.1 + late), 3.0])
                if n not in replaced:
                    last = stamp
        for k in range(3):  # control repeats the newest path's scan, or an empty stamp before the first one
            stamps["/ctrl/cmd_internal"].append([after(30 + late + 20 * k), last or 0, 0])
            ms["/control/latency_ms"].append([after(30.1 + late + 20 * k), 1.0])
    return out


def rows(doc):
    return [dict(zip(doc["rows"]["columns"], r, strict=True)) for r in doc["rows"]["rows"]]


def test_the_total_is_from_arrival_and_the_parts_add_up_to_it():
    doc = lp.record(raw())
    assert doc["ms"]["total"] | {"n": 0} == {"mean": 30, "p99": 30, "max": 30, "n": 0}
    row = rows(doc)[0]
    assert (row["perception"], row["slam"], row["planning"], row["control"]) == (6, 5, 3, 1)
    assert row["timer_wait"] == pytest.approx(11)  # 12 ms from the path to the command, 1 of them control's work
    assert (row["decode"], row["messages"]) == (2, 2)
    assert row["cones"] == 12
    assert doc["transport_ms"]["mean"] == 2
    assert not any(doc["over"]["50"].values())


def test_scans_before_the_car_moves_and_at_the_very_end_are_not_counted():
    doc = lp.record(raw(slow={3: 90}), scans_in_bag=50)
    # it moves 10 ms before scan 10; the last command is 70 ms after scan 39, and 500 ms before that is scan 34
    assert doc["scans"] == {"in_bag": 50, "arrived": 40, "counted": 25, "timed": 25, "no_path": 0, "missed_by_probe": 0}
    assert doc["moved_at_s"] == pytest.approx(0.99)
    assert doc["over"]["50"]["total"] == 0


def test_a_late_a_skipped_a_replaced_scan_and_one_without_a_path_are_over():
    doc = lp.record(raw(slow={15: 21, 16: 30}, skipped=(18, 19), replaced=(21,), no_path=(23,)))
    assert doc["over"]["50"] == {"total": 6, "late": 2, "skipped": 2, "replaced": 1, "no_path": 1,
                                 "late_without_timer": 0, "total_without_timer": 4}
    assert (doc["scans"]["counted"], doc["scans"]["timed"], doc["scans"]["no_path"]) == (25, 21, 1)
    assert doc["worst_scan"]["total"] == 60 and doc["worst_scan"]["slam"] == 35


def test_a_map_planning_never_looked_at_is_skipped_not_without_a_path():
    # planning falls behind, drops 14 and 15, then finds no path for 16
    doc = lp.record(raw(unplanned=(14, 15), no_path=(16, 25)))
    assert [r["t_s"] for r in rows(doc) if r["outcome"] == "skipped"] == [1.4, 1.5]
    over = doc["over"]["50"]
    assert doc["scans"]["no_path"] == over["no_path"] == over["skipped"] == 2 and over["total"] == 4


def test_a_scan_slam_gave_no_map_for_is_over_not_only_without_a_path():
    heard = raw()
    for topic in ("/Conos", "/Path", "/ctrl/cmd_internal"):
        stamp = heard["stamps"]["/Conos_raw"][20][1]
        heard["stamps"][topic] = [m for m in heard["stamps"][topic] if m[1] != stamp]
    doc = lp.record(heard)
    over = doc["over"]["50"]
    assert over["skipped"] == over["total"] == over["total_without_timer"] == 1 and doc["scans"]["no_path"] == 0


def test_a_replay_that_cant_be_measured_says_why():
    heard = raw()
    assert lp.not_measured(heard, lp.record(heard), []) is None
    assert lp.not_measured(heard, lp.record(heard), ["slam_node"]) == "slam_node died during the replay"
    cut = raw()
    last = cut["stamps"][lp.SCAN][-1][0]
    cut["stamps"]["/ctrl/cmd_internal"] = [m for m in cut["stamps"]["/ctrl/cmd_internal"] if m[0] < last - 3 * lp.NS]
    assert "control stopped sending commands" in lp.not_measured(cut, lp.record(cut), [])
    silent = raw()
    silent["stamps"]["/ctrl/cmd_internal"] = []
    assert lp.not_measured(silent, lp.record(silent), []) == "control sent no command"


def test_the_checks_result_has_the_worst_scan_and_its_slowest_stage():
    doc = lp.record(raw(slow={15: 75}))
    doc["replay"] = {"clustering": {"configured": "pypi", "used": "grid"}, "cpu_wait": 0.01}
    out = lp.result(doc)
    assert out["not_checked"] is None and out["over"]["50"]["total"] == out["over"]["50"]["late"] == 1
    assert out["worst"]["total_ms"] == out["total_ms"]["max"] and out["worst"]["slowest"] in lp.PARTS
    assert out["clustering"]["used"] == "grid"
    assert lp.result(None, "why")["not_checked"] == "why" and "over" not in lp.result(None, "why")


def test_the_clustering_backend_is_the_one_that_ran():
    fell = "WARNING cluster_backend=pypi unavailable (ModuleNotFoundError()); falling back"
    assert lp.clustering("pypi", 2, fell, True)["used"] == "grid"
    assert lp.clustering("pypi", 2, "", False)["used"] == "grid"
    assert lp.clustering("pypi", 3, "", False)["used"] == "sklearn"
    assert lp.clustering("pypi", 2, "", True)["used"] == "pypi"
    assert lp.clustering(None, 2, "", True) is None


def test_exactly_the_limit_is_not_over_and_a_slow_stage_is_over_without_the_timer():
    assert lp.record(raw(slow={15: 20}))["over"]["50"]["late"] == 0
    assert lp.record(raw(slow={15: 35}))["over"]["50"]["late_without_timer"] == 1


def test_each_limit_has_its_count_and_a_scan_without_a_command_is_over_all():
    heard = raw(slow={15: 25, 16: 75}, skipped=(18,))
    assert {k: o["total"] for k, o in lp.record(heard)["over"].items()} == {"50": 3, "100": 2}
    assert {k: o["late"] for k, o in lp.record(heard, [40, 200])["over"].items()} == {"40": 2, "200": 0}


def test_a_scan_the_probe_never_got_is_said():
    heard = raw()
    del heard["stamps"][lp.SCAN][20]
    doc = lp.record(heard)
    assert doc["scans"]["missed_by_probe"] == 1 and doc["over"]["50"]["total"] == 0


def test_no_commands_or_no_movement_count_nothing():
    silent = raw()
    silent["stamps"]["/ctrl/cmd_internal"] = []
    still = raw()
    still["rpm"] = [[t, 0.0] for t, _ in still["rpm"]]
    for doc in (lp.record(silent), lp.record(still), lp.record({"ms": {}, "stamps": {}, "rpm": []})):
        assert doc["scans"]["counted"] == 0 and doc["worst_scan"] is None and "total" not in doc["ms"]
        json.dumps(doc)
        assert lp.describe(doc)


def test_a_blip_of_the_motor_is_not_movement():
    assert lp.first_movement([[i, 900.0 if i in (3, 4) or i >= 50 else 0.0] for i in range(100)]) == 50


@pytest.mark.parametrize("order,encoding", [("<", b"\x00\x01\x00\x00"), (">", b"\x00\x00\x00\x00")])
def test_the_stamp_is_read_without_decoding_the_message(order, encoding):
    header = struct.pack(order + "iI", 12, 34)
    assert lp.header_stamp(encoding + header + b"rest") == (12 * lp.NS + 34, 0)
    assert lp.header_stamp(encoding + struct.pack(order + "I", 5) + header, markers=True) == (12 * lp.NS + 34, 4)
    assert lp.header_stamp(encoding + struct.pack(order + "I", 0), markers=True) == (0, 0)


def test_overrides_reach_their_node_and_a_typo_stops_the_replay(tmp_path, monkeypatch):
    files = replay._write_node_params(tmp_path, {"cone_detection": {"max_range_m": 20.0}})
    assert json.loads(files["cone_detection_node"].read_text()) == {
        "cone_detection_node": {"ros__parameters": {"max_range_m": 20.0}}}

    started = []
    monkeypatch.setattr(replay, "_popen", lambda cmd, log: started.append(cmd) or type("P", (), {"pid": 1})())
    replay._start_nodes(tmp_path, files)
    with_file = [c for c in started if "--params-file" in c]
    assert len(started) == 5 and len(with_file) == 1 and "cone_detection_node" in with_file[0]

    result = type("R", (), {"returncode": 0, "stdout": "  max_range_m\n  use_sim_time\n", "stderr": ""})()
    monkeypatch.setattr(replay, "_run", lambda cmd, timeout: result)
    replay._check_overrides({"cone_detection": {"max_range_m": 20.0}})
    with pytest.raises(RuntimeError, match="max_rnge_m"):
        replay._check_overrides({"cone_detection": {"max_rnge_m": 20.0}})
