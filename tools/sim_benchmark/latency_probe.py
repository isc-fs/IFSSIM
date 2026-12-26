#!/usr/bin/env python3
"""From the moment a LiDAR scan reaches the pipeline to the first steering command that uses it.

    python3 latency_probe.py <arrivals.json>    # where ROS is: listens until Ctrl-C, then writes the file

``run_onboard_replay.py --latency`` runs that next to the pipeline's nodes while it replays a recording,
and turns what it heard into ``latency.json`` (:func:`record`). It measures; it decides nothing.

- Both ends are taken by this one process, on the computer that runs the pipeline, in the computer's
  own time: when the middleware received each message, so this process being busy doesn't count.
- A command belongs to the scan whose stamp it carries (the stamp goes scan -> ``/Conos_raw`` ->
  ``/Conos`` -> ``/Path`` -> ``/ctrl/cmd_internal``). The stamp is only a name here: its time isn't used.
- Counted: every scan from the car's first movement until just before the end.
- **Over** a limit (50 and 100 ms, or the ones asked for): the first command came too late, or never came: the
  scan was skipped (perception keeps only the newest, SLAM gave no map for it, planning keeps the last 10), a
  newer path replaced its path before control woke up, or planning gave no path for it. Without those, a
  pipeline that drops its slow scans would look fast.
- ``run_onboard_replay.py --check`` is the benchmark's timing check: :func:`not_measured` says when the replay
  can't be trusted, and :func:`result` is its ``results.json``. For information: it passes or fails nothing.

Standard library only, but for listening.
"""

from __future__ import annotations

import json
import struct
import sys
import time
from collections import Counter
from collections.abc import Sequence
from typing import Any

from timing_metrics import NS, STAGES, STAMPED, _near, stats

FILE = "latency.json"
VERSION = 1
LIMITS_MS = (50.0, 100.0)  # the team's limit (a 20 Hz scan), and the time between the car's scans (10 Hz)
SCAN = "/lidar_points"
RPM = "/motor_rpm"
EMPTY = "/path_planning/empty"  # planning says it for every scan it works on: 1 for no path
MOVING_RPM = 50.0  # the motor above this for MOVING_N messages in a row: the car has started
MOVING_N = 20  # /motor_rpm comes at 100 Hz
TAIL_S = 0.5  # the replay's clock stops with the recording: the last scans can't get a command

COLUMNS = ("t_s", "outcome", "total", "perception", "slam", "planning", "timer_wait", "control", "decode",
           "messages", "cones")
# decode: from the arrival until the detector's own time starts, nearly all of it unpacking the points.
# timer_wait: from the path until control's 40 Hz timer. messages: the rest: passing messages
# between the nodes, unpacking them, and waiting for a node that is busy with something else.
WORK = ("perception", "slam", "planning", "control")
PARTS = ("decode", "perception", "slam", "planning", "timer_wait", "control", "messages")  # they add up to total
STOPPED_S = 2.0  # the commands ending this long before the scans do: control stopped during the replay


def header_stamp(data: bytes, markers: bool = False) -> tuple[int, int]:
    """(scan stamp in ns, markers after the first) from a serialized message, without decoding the rest.
    ``markers``: a MarkerArray, whose first marker has the stamp; else the message starts with its header."""
    order = "<" if data[1] & 1 else ">"
    at, extra = 4, 0  # after the 4 bytes that say how it is encoded
    if markers:
        (n,) = struct.unpack_from(order + "I", data, at)
        if not n:
            return 0, 0
        at, extra = 8, n - 1  # it starts with the marker that clears the last ones
    sec, nanosec = struct.unpack_from(order + "iI", data, at)
    return sec * NS + nanosec, extra


def listen(out: str) -> None:
    """Note every message's arrival until interrupted, then write them. Needs ROS."""
    import signal

    import rclpy
    from fs_msgs.msg import ControlCommand
    from nav_msgs.msg import Path as PathMsg
    from rclpy.executors import ExternalShutdownException, SingleThreadedExecutor
    from rclpy.qos import QoSProfile, ReliabilityPolicy
    from sensor_msgs.msg import PointCloud2
    from std_msgs.msg import Float32
    from visualization_msgs.msg import MarkerArray

    class Executor(SingleThreadedExecutor):
        """Hands the callback (message, info): Humble's own drops the info, which has the arrival time."""

        def _take_subscription(self, sub):
            with sub.handle:
                return sub.handle.take_message(sub.msg_type, sub.raw)

    raw: dict[str, Any] = {"ms": {}, "stamps": {}, "rpm": [], "empty": [], "sent": []}

    def arrived(info: dict[str, int]) -> int:
        return info.get("received_timestamp") or time.time_ns()

    def on_stamped(topic: str, markers: bool):
        rows = raw["stamps"].setdefault(topic, [])

        def note(got) -> None:
            data, info = got
            at = arrived(info)
            rows.append([at, *header_stamp(data, markers)])
            if topic == SCAN:
                raw["sent"].append([at, info.get("source_timestamp", 0)])

        return note

    def on_value(rows: list):
        def note(got) -> None:
            data, info = got
            rows.append([arrived(info), struct.unpack_from("<f" if data[1] & 1 else ">f", data, 4)[0]])

        return note

    signal.signal(signal.SIGTERM, signal.default_int_handler)
    rclpy.init()
    node = rclpy.create_node("latency_probe")
    newest = QoSProfile(depth=10, reliability=ReliabilityPolicy.BEST_EFFORT)
    every = QoSProfile(depth=200, reliability=ReliabilityPolicy.RELIABLE)
    node.create_subscription(PointCloud2, SCAN, on_stamped(SCAN, False), newest, raw=True)
    for topic, kind in zip(STAMPED, (MarkerArray, MarkerArray, PathMsg, ControlCommand), strict=True):
        node.create_subscription(kind, topic, on_stamped(topic, kind is MarkerArray), every, raw=True)
    for topic in STAGES.values():
        node.create_subscription(Float32, topic, on_value(raw["ms"].setdefault(topic, [])), every, raw=True)
    node.create_subscription(Float32, EMPTY, on_value(raw["empty"]), every, raw=True)
    node.create_subscription(Float32, RPM, on_value(raw["rpm"]), newest, raw=True)
    executor = Executor()
    executor.add_node(node)
    print("listening", flush=True)
    try:
        executor.spin()
    except (KeyboardInterrupt, ExternalShutdownException):
        pass
    finally:
        with open(out, "w") as fh:
            json.dump(raw, fh, separators=(",", ":"))
        print("wrote", out, flush=True)


def first_movement(rpm: list[list[float]]) -> float | None:
    """When the car started: the first of ``MOVING_N`` messages in a row with the motor turning."""
    run = 0
    for i, (_, value) in enumerate(rpm):
        run = run + 1 if abs(value) > MOVING_RPM else 0
        if run == MOVING_N:
            return rpm[i - MOVING_N + 1][0]
    return None


def unplanned(maps: dict[int, list], paths: dict[int, list], empty: list[list[float]]) -> set[int]:
    """The scans whose map planning never looked at. It works in order and drops the oldest when it falls
    behind, so of the scans between two paths, the newest are the ones it found no path for."""
    out: set[int] = set()
    none_at = [at for at, value in empty if value]
    waiting: list[int] = []
    since = 0.0
    for scan in [*sorted(maps), None]:
        if scan is not None and scan not in paths:
            waiting.append(scan)
            continue
        until = paths[scan][0] if scan is not None else float("inf")
        looked_at = sum(since < at < until for at in none_at)
        out |= set(waiting[: max(0, len(waiting) - looked_at)])
        waiting, since = [], until
    return out


def record(raw: dict[str, Any], limits_ms: Sequence[float] = LIMITS_MS,
           scans_in_bag: int | None = None) -> dict[str, Any]:
    """latency.json, from what :func:`listen` heard. ``over`` has the counts for each limit."""
    first: dict[str, dict[int, list]] = {}  # topic -> {scan: its first message}
    for topic in (SCAN, *STAMPED):
        first[topic] = {}
        for m in raw["stamps"].get(topic, []):
            if m[1]:
                first[topic].setdefault(m[1], m)
    scans, raws, maps, paths, cmds = (first[t] for t in (SCAN, *STAMPED))
    series = {k: raw["ms"].get(STAGES[k], []) for k in WORK}
    commands = raw["stamps"].get("/ctrl/cmd_internal", [])
    dropped = unplanned(maps, paths, raw.get("empty", []))
    start = first_movement(raw["rpm"])
    end = commands[-1][0] - TAIL_S * NS if commands else 0
    t0 = min((m[0] for m in scans.values()), default=0)

    rows = []
    for scan, (at, *_) in sorted(scans.items(), key=lambda kv: kv[1][0]):
        if start is None or not start <= at <= end:
            continue
        row: dict[str, Any] = dict.fromkeys(COLUMNS)
        row["t_s"] = (at - t0) / NS
        if scan in raws:
            row |= {"cones": raws[scan][2], "perception": _near(series["perception"], raws[scan][0], True)}
            if row["perception"] is not None:
                row["decode"] = (raws[scan][0] - at) / 1e6 - row["perception"]
        if scan in maps:
            row["slam"] = _near(series["slam"], maps[scan][0], True)
        if scan in paths:
            row["planning"] = _near(series["planning"], paths[scan][0], False)
        if scan in cmds:
            row |= {"outcome": "timed", "total": (cmds[scan][0] - at) / 1e6,
                    "control": _near(series["control"], cmds[scan][0], False)}
            if scan in paths and row["control"] is not None:
                row["timer_wait"] = max(0.0, (cmds[scan][0] - paths[scan][0]) / 1e6 - row["control"])
                work = [row[k] for k in WORK]
                if None not in work:
                    row["messages"] = row["total"] - row["decode"] - row["timer_wait"] - sum(work)
        else:
            row["outcome"] = ("replaced" if scan in paths
                              else "skipped" if scan not in maps or scan in dropped else "no_path")
        rows.append(row)

    timed = [r for r in rows if r["outcome"] == "timed"]
    n = Counter(r["outcome"] for r in rows)
    worst = max(timed, key=lambda r: r["total"], default=None)

    def over(limit: float) -> dict[str, int]:
        late = sum(r["total"] > limit for r in timed)
        calm = sum(r["total"] - (r["timer_wait"] or 0) > limit for r in timed)
        never = n["skipped"] + n["replaced"] + n["no_path"]  # no command at all
        return {"total": late + never, "late": late, "skipped": n["skipped"], "replaced": n["replaced"],
                "no_path": n["no_path"], "late_without_timer": calm, "total_without_timer": calm + never}

    def shown(row: dict[str, Any]) -> list:
        return [round(v, 3) if isinstance(v, float) else v for v in row.values()]

    return {
        "version": VERSION,
        "scans": {"in_bag": scans_in_bag, "arrived": len(scans), "counted": len(rows), "timed": len(timed),
                  "no_path": n["no_path"],
                  # perception answered a scan this process never got: it can't be timed
                  "missed_by_probe": len(raws.keys() - scans.keys())},
        "over": {f"{limit:g}": over(limit) for limit in limits_ms},
        "commands": {"all": len(commands), "from_a_path": sum(1 for c in commands if c[1])},
        "moved_at_s": None if start is None else round((start - t0) / NS, 2),
        "ms": {k: s for k in COLUMNS[2:-1] if (s := stats([r[k] for r in rows if r[k] is not None]))},
        # not in the total: from the player handing over a scan until it arrived
        "transport_ms": stats([(at - sent) / 1e6 for at, sent in raw.get("sent", []) if sent]),
        "worst_scan": None if worst is None else dict(zip(COLUMNS, shown(worst), strict=True)),
        "rows": {"columns": list(COLUMNS), "rows": [shown(r) for r in rows]},
    }


def not_measured(raw: dict[str, Any], doc: dict[str, Any], died: Sequence[str]) -> str | None:
    """Why this replay says nothing about the timing, or None. A node that stops takes its scans with it
    without a trace (the counted window ends at the last command), so that is never a result."""
    if died:
        return f"{', '.join(died)} died during the replay"
    scans = [m[0] for m in raw["stamps"].get(SCAN, [])]
    commands = [m[0] for m in raw["stamps"].get("/ctrl/cmd_internal", [])]
    if not scans:
        return "no LiDAR scan arrived"
    if not commands:
        return "control sent no command"
    if (gap := (max(scans) - max(commands)) / NS) > STOPPED_S:
        return f"control stopped sending commands {gap:.0f} s before the recording ended"
    if doc["moved_at_s"] is None:
        return "the car never moves in this recording"
    if not doc["scans"]["timed"]:
        return "no scan got a steering command"
    return None


def clustering(configured: str | None, min_samples: int | None, log: str, has_dbscan: bool) -> dict[str, Any] | None:
    """The clustering backend perception used: its setting, unless it fell back (cone_detection/clustering/
    dbscan.py: pypi needs the ``dbscan`` package, grid needs min_samples 2, else sklearn)."""
    if not configured:
        return None
    used = configured
    if used == "pypi" and (not has_dbscan or "cluster_backend=pypi unavailable" in log):
        used = "grid"
    if used == "grid" and min_samples not in (None, 2):
        used = "sklearn"
    return {"configured": configured, "used": used}


def result(doc: dict[str, Any] | None, not_checked: str | None = None) -> dict[str, Any]:
    """The timing check's ``results.json``. With ``not_checked`` (why) there are no numbers."""
    out: dict[str, Any] = {"version": VERSION, "not_checked": not_checked, "limits_ms": list(LIMITS_MS)}
    if not_checked or doc is None:
        return out
    scans, worst, replay = doc["scans"], doc["worst_scan"], doc.get("replay") or {}
    parts = {k: worst[k] for k in PARTS if worst.get(k) is not None}
    slowest = max(parts, key=parts.__getitem__) if parts else None
    return out | {
        "counted": scans["counted"], "timed": scans["timed"], "scans_in_bag": scans["in_bag"],
        "arrived": scans["arrived"], "over": doc["over"],
        "total_ms": doc["ms"].get("total"), "timer_wait_ms": doc["ms"].get("timer_wait"),
        "ms": {k: doc["ms"][k] for k in PARTS if k in doc["ms"]},
        "worst": {"total_ms": worst["total"], "timer_wait_ms": worst["timer_wait"], "slowest": slowest,
                  "slowest_ms": parts.get(slowest) if slowest else None, "at_s": worst["t_s"]},
        "clustering": replay.get("clustering"), "cpu_wait": replay.get("cpu_wait"),
    }


def describe(doc: dict[str, Any]) -> str:
    """The record in a few lines, for the terminal."""
    s, ms = doc["scans"], doc["ms"]
    out = [f"scans: {s['counted']} counted of {s['arrived']} that arrived ({s['in_bag']} in the recording), "
           f"{s['timed']} got a command, {s['no_path']} gave no path",
           f"commands: {doc['commands']['all']}, {doc['commands']['from_a_path']} of them from a path"]
    out += [f"over {limit} ms: {o['total']} ({o['late']} late, {o['skipped']} skipped, {o['replaced']} replaced, "
            f"{o['no_path']} no path); without the timer's wait: {o['total_without_timer']}"
            for limit, o in doc["over"].items()]
    out += [f"  {k:<11} mean {v['mean']:7.2f}  p99 {v['p99']:7.2f}  max {v['max']:7.2f} ms" for k, v in ms.items()]
    if doc["worst_scan"]:
        out.append(f"worst scan: {doc['worst_scan']}")
    return "\n".join(out)


if __name__ == "__main__":
    listen(sys.argv[1])
