#!/usr/bin/env python3
"""Time per stage and from LiDAR scan to steering command, from a mission run's recording.

    python3 timing_metrics.py <bag>    # where ROS is (the stack's container): the raw samples, as JSON

``run_mission_benchmark.py`` runs that in the stack's container, turns the samples into a record
(:func:`record`), keeps it as ``timing.json`` in the run's folder and adds its numbers
(:func:`numbers`) to ``results.json``. The bag benchmarks write a ``timing.json`` too
(:func:`bag_record`), with the one stage they run. reports/timing.py draws it.

- A **stage**'s time is what the node measures itself, in every message of the recording.
- The **total** of a scan goes from the scan's stamp to the first steering command that carries it
  (``/ctrl/cmd_internal``'s header: control copies it from ``/Path``, and planning from ``/Conos``).
  It is in the sim's time and includes the waiting between stages. A pipeline from before that has
  empty stamps: its total is left out ("not measured"), never 0.
- ``from_arrival`` of a scan starts when the pipeline receives it (the recording has no point clouds, so
  latency_probe.py listens during the run): the part software can change.

Standard library only, but for reading the bag.
"""

from __future__ import annotations

import json
import math
import sys
from bisect import bisect_left, bisect_right
from statistics import median
from typing import Any

FILE = "timing.json"
VERSION = 1
SCAN_MS = 100.0  # the LiDAR scans at 10 Hz: a total over this is still being worked on when the next scan comes
STAGES = {  # name in the metrics -> the topic with its time
    "perception": "/cone_detection/latency_ms",
    "slam": "/cone_slam/latency_ms",
    "planning": "/path_planning/latency_ms",
    "control": "/control/latency_ms",
    "odom": "/odom_diag/latency_ms",
}
PARTS = {  # of perception: shown in the report, no metrics of their own
    "ground": ("/cone_detection/ground_ms", "/cone_detection/ransac_ms"),  # the second in older pipelines
    "clustering": ("/cone_detection/dbscan_ms",),
    "fit": ("/cone_detection/fit_ms",),
}
STAMPED = ("/Conos_raw", "/Conos", "/Path", "/ctrl/cmd_internal")
CLOCK_HALF = 30  # clock messages looked at on each side of a moment (60 a second)
NS = 1_000_000_000

Samples = list[list[float]]  # [when it was recorded in ns, value]


def read(bag: str) -> dict[str, Any]:
    """The samples :func:`record` needs, from a rosbag2 folder. Needs ROS."""
    import rosbag2_py
    from rclpy.serialization import deserialize_message
    from rosidl_runtime_py.utilities import get_message

    reader = rosbag2_py.SequentialReader()
    reader.open(rosbag2_py.StorageOptions(uri=bag, storage_id="mcap"), rosbag2_py.ConverterOptions("cdr", "cdr"))
    timed = {*STAGES.values(), *(t for ts in PARTS.values() for t in ts)}
    types = {t.name: get_message(t.type) for t in reader.get_all_topics_and_types()
             if t.name in {"/clock", "/odom", *timed, *STAMPED}}
    reader.set_filter(rosbag2_py.StorageFilter(topics=list(types)))
    out: dict[str, Any] = {"clock": [], "speed": [], "ms": {}, "stamps": {}}

    def ns(stamp) -> int:
        return stamp.sec * NS + stamp.nanosec

    while reader.has_next():
        topic, data, at = reader.read_next()
        msg = deserialize_message(data, types[topic])
        if topic == "/clock":
            out["clock"].append([at, ns(msg.clock)])
        elif topic == "/odom":
            out["speed"].append([at, round(math.hypot(msg.twist.twist.linear.x, msg.twist.twist.linear.y), 2)])
        elif topic in timed:
            out["ms"].setdefault(topic, []).append([at, msg.data])
        else:
            markers = getattr(msg, "markers", None)
            stamp = ns(markers[0].header.stamp if markers else msg.header.stamp) if markers != [] else 0
            # a marker array starts with the marker that clears the last one
            out["stamps"].setdefault(topic, []).append([at, stamp, len(markers) - 1 if markers else 0])
    return out


def sim_time(clock: Samples):
    """When something was recorded -> the sim's time then, in ns. The recorder gets ``/clock`` some
    ms early or late, now and then many at once, so it takes the middle offset of the second around it.
    Without a ``/clock`` (the car) the two are the same."""
    def convert(t: float) -> float:
        i = bisect_left(clock, t, key=_at)
        near = clock[max(0, i - CLOCK_HALF): i + CLOCK_HALF]
        return t + median(s - a for a, s in near) if near else t

    return convert


def stats(values: list[float]) -> dict[str, float] | None:
    """Mean, p99 and max; None for no values."""
    from perception_metrics import percentile  # here: read() runs from this file alone

    if not values:
        return None
    return {"mean": round(sum(values) / len(values), 3), "p99": round(percentile(values, 99), 3),
            "max": round(max(values), 3), "n": len(values)}


def _at(sample: list[float]) -> float:
    return sample[0]


def _near(series: Samples, t: float, before: bool) -> float | None:
    """The value published with a message recorded at ``t``: the last up to it, or the first from it.
    2 ms for the two arriving in the other order; None when there is none within a scan."""
    i = bisect_right(series, t + 2e6, key=_at) - 1 if before else bisect_left(series, t - 2e6, key=_at)
    return series[i][1] if 0 <= i < len(series) and abs(series[i][0] - t) < SCAN_MS * 1e6 else None


COLUMNS = ("t_s", "total", "before", "perception", "slam", "planning", "control", "between",
           "cones", "near_cones", "speed_mps", "from_arrival")


def record(raw: dict[str, Any], subject: str = "") -> dict[str, Any]:
    """timing.json of a mission run, from :func:`read`'s samples. ``before``: from the scan's stamp until
    the detector starts on it; ``between``: the other waiting. The stages and the two add up to the total.
    ``from_arrival``: from the pipeline's receipt of the scan until the receipt of its first command, in the
    computer's own time, not the sim's, as latency_probe.py's total (``raw["arrivals"]`` is what that heard)."""
    ms, stamps = raw["ms"], raw["stamps"]
    series = {k: ms.get(t, []) for k, t in STAGES.items()}
    series |= {k: next((ms[t] for t in ts if ms.get(t)), []) for k, ts in PARTS.items()}
    first: dict[str, dict[int, list]] = {}  # topic -> {scan: its first message}
    for topic in STAMPED:
        first[topic] = {}
        for m in stamps.get(topic, []):
            if m[1]:
                first[topic].setdefault(m[1], m)
    raws, maps, paths, cmds = (first[t] for t in STAMPED)
    to_sim = sim_time(raw["clock"])
    heard: dict[str, dict[int, int]] = {}  # topic -> {scan: when the probe first received it}
    for topic in ("/lidar_points", "/ctrl/cmd_internal"):
        heard[topic] = {}
        for at, stamp, _ in raw.get("arrivals", {}).get("stamps", {}).get(topic, []):
            heard[topic].setdefault(stamp, at)
    arrived, answered = heard.values()
    paths_at = [[m[0], m[0]] for m in stamps.get("/Path", [])]
    start = min((m[0] for ms_ in stamps.values() for m in ms_), default=0)
    rows = []
    for scan, (at, _, cones) in sorted(raws.items()):
        row: dict[str, Any] = dict.fromkeys(COLUMNS)
        row |= {"t_s": (at - start) / NS, "cones": cones, "perception": _near(series["perception"], at, True),
                "speed_mps": _near(raw["speed"], at, True)}
        if scan in maps:
            at_map = maps[scan][0]
            row |= {"near_cones": maps[scan][2], "slam": _near(series["slam"], at_map, True)}
            path_at = paths[scan][0] if scan in paths else _near(paths_at, at_map, False)
            if path_at is not None:
                row["planning"] = _near(series["planning"], path_at, False)
        if scan in cmds:
            row["total"] = (to_sim(cmds[scan][0]) - scan) / 1e6
            row["control"] = _near(series["control"], cmds[scan][0], False)
            work = [row[k] for k in ("perception", "slam", "planning", "control")]
            if None not in work:
                row["before"] = (to_sim(at) - scan) / 1e6 - row["perception"]
                row["between"] = row["total"] - row["before"] - sum(work)
        if scan and scan in arrived and scan in answered:
            row["from_arrival"] = (answered[scan] - arrived[scan]) / 1e6
        rows.append([None if row[c] is None else round(row[c], 2) for c in COLUMNS])
    stages = {k: s for k, v in series.items() if (s := stats([x for _, x in v]))}
    totals = [(to_sim(m[0]) - scan) / 1e6 for scan, m in cmds.items()]
    doc = {"version": VERSION, "subject": subject, "kind": "mission", "stages": stages,
           "scans": {"columns": list(COLUMNS), "rows": rows}}
    if totals:
        stages["total"] = stats(totals)
        doc["n_over"] = sum(t > SCAN_MS for t in totals)
        # once it drives: a newer scan's path arrived before control's next command, or there was no path
        doc["n_no_command"] = sum(min(cmds) < s < max(cmds) and s not in cmds for s in raws)
    return doc


def bag_record(stage: str, columns: dict[str, list], subject: str) -> dict[str, Any]:
    """timing.json of a bag benchmark, which runs one stage alone. ``columns``: ``t_s``, the stage's time
    under its own name, its parts, and what describes a scan. The first scan is left out: it also
    compiles the code."""
    n = len(columns["t_s"])
    timed = {k: [v for v in columns[k][1:] if v is not None] for k in (stage, *PARTS) if k in columns}
    return {"version": VERSION, "subject": subject, "kind": "bag",
            "stages": {k: s for k, v in timed.items() if (s := stats(v))},
            "scans": {"columns": list(columns),
                      "rows": [[None if v is None else round(v, 2) for v in (c[i] for c in columns.values())]
                               for i in range(1, n)]}}


def numbers(doc: dict[str, Any]) -> dict[str, float]:
    """The record's metrics by their names in the registry; one that wasn't measured isn't there."""
    out: dict[str, float] = {}
    for key, name in {**{k: k for k in STAGES}, "total": "e2e"}.items():
        for stat in ("mean", "p99", "max") if key in doc["stages"] else ():
            out[f"latency/{name}_{stat}_ms"] = doc["stages"][key][stat]
    if "n_over" in doc:
        out["latency/n_e2e_over_100ms"] = doc["n_over"]
    return out


if __name__ == "__main__":
    json.dump(read(sys.argv[1]), sys.stdout, separators=(",", ":"))
