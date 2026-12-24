#!/usr/bin/env python3
"""How the car was driven: the planned path and the car against the track, from a mission run's recording.

    python3 driving_metrics.py <bag>    # where ROS is (the stack's container): the raw samples, as JSON

``run_mission_benchmark.py`` runs that in the stack's container, turns the samples into a record
(:func:`record`), keeps it as ``driving.json`` in the run's folder and adds its numbers (:func:`numbers`)
to ``results.json``. reports/driving.py draws it. All of it is over the part of the run in which the car moves.

- The **centre line** is half way between the blue and the yellow cones, an orange one
  counting as the colour next to it. Where a side has no cones (a skidpad's
  way in, past the finish) there is none, and nothing is measured against it.
- The **planned path** is put on the track from where the car really was at its scan, so SLAM's error isn't
  taken for the planner's. It is looked at AHEAD_M ahead of the car: nearer, the planner bends it to the car.
- The **car's distance to its planned path** is to the path planned AHEAD_M before, for the same reason: the
  newest path always starts next to the car. Both are in SLAM's map, as control has them.
- An **update with no path** is a map (``/Conos``) for which no ``/Path`` came.
- **How much the path moves** is the mean distance from a path to the one before, from AHEAD_M on.

Standard library only, but for reading the bag.
"""

from __future__ import annotations

import json
import math
import sys
from statistics import median
from typing import Any

FILE = "driving.json"
VERSION = 1
NS = 1_000_000_000
AHEAD_M = 5.0
STEP_M = 0.5  # the car is looked at this often
LINK_M = 7.5  # cones of a side further apart than this aren't neighbours
WIDE = 1.5  # cones across the track further apart than this many track widths aren't a pair
TURN_NS = NS // 10  # sideways acceleration is averaged over this
LAST_NS = NS // 2  # a map this close to the end of the recording may have had its path after it
BLUE, YELLOW = 0, 1  # fs_msgs/Cone

CAR = ("s_m", "x", "y", "center_m", "speed_mps", "target_mps", "steer")
PLAN = ("s_m", "x", "y", "center_m", "change_m", "length_m", "car_m")


def _yaw(q) -> float:
    return math.atan2(2 * (q.w * q.z + q.x * q.y), 1 - 2 * (q.y * q.y + q.z * q.z))


def read(bag: str) -> dict[str, Any]:
    """The samples :func:`record` needs, from a rosbag2 folder. Needs ROS."""
    import rosbag2_py
    from rclpy.serialization import deserialize_message
    from rosidl_runtime_py.utilities import get_message

    reader = rosbag2_py.SequentialReader()
    reader.open(rosbag2_py.StorageOptions(uri=bag, storage_id="mcap"), rosbag2_py.ConverterOptions("cdr", "cdr"))
    types = {t.name: get_message(t.type) for t in reader.get_all_topics_and_types()
             if t.name in {"/testing_only/odom", "/slam/pose", "/testing_only/track", "/Conos", "/Path",
                           "/control/v_set_mps", "/ctrl/cmd_internal"}}
    reader.set_filter(rosbag2_py.StorageFilter(topics=list(types)))
    out: dict[str, Any] = {"truth": [], "slam": [], "track": [], "scans": [], "paths": [], "target": [], "steer": []}
    now = 0  # the sim's time when a message without one was recorded: the last true pose's

    def ns(stamp) -> int:
        return stamp.sec * NS + stamp.nanosec

    while reader.has_next():
        topic, data, _ = reader.read_next()
        msg = deserialize_message(data, types[topic])
        if topic in ("/testing_only/odom", "/slam/pose"):
            p, v, t = msg.pose.pose, msg.twist.twist, ns(msg.header.stamp)
            out["slam" if topic == "/slam/pose" else "truth"].append(
                [t, p.position.x, p.position.y, _yaw(p.orientation), math.hypot(v.linear.x, v.linear.y)])
            now = now if topic == "/slam/pose" else t
        elif topic == "/testing_only/track":
            out["track"] = [[c.location.x, c.location.y, c.color] for c in msg.track]  # the first may be the last run's
        elif topic == "/Conos":
            if msg.markers:
                out["scans"].append(ns(msg.markers[0].header.stamp))
        elif topic == "/Path":
            out["paths"].append([ns(msg.header.stamp), [[round(p.pose.position.x, 3), round(p.pose.position.y, 3)] for p in msg.poses]])
        elif topic == "/control/v_set_mps":
            out["target"].append([now, msg.data])
        else:
            out["steer"].append([now, -msg.steering])  # the command is positive to the right; here left, as /steering_angle
    return out


def _to_link(p, a, b) -> tuple[float, float]:
    """How far ``p`` is from the line between two points, and where along it (0 to 1; outside, it is past an end)."""
    dx, dy = b[0] - a[0], b[1] - a[1]
    k = ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / ((dx * dx + dy * dy) or 1e-12)
    c = min(1.0, max(0.0, k))
    return math.hypot(p[0] - a[0] - c * dx, p[1] - a[1] - c * dy), k


def _neighbours(cones: list) -> list[tuple[int, int]]:
    """The links between the cones of one side: each cone's nearest, and the nearest on the other side of it. Both ends
    have to agree, or where a skidpad's circles meet, the last cone of one would be linked to the other across the track."""
    picks = []
    for i, a in enumerate(cones):
        near = sorted((d, j) for j, b in enumerate(cones) if j != i and (d := math.dist(a, b)) <= LINK_M)
        pick = {near[0][1]} if near else set()
        for j in list(pick):
            pick |= {next((k for _, k in near[1:] if (cones[k][0] - a[0]) * (cones[j][0] - a[0])
                           + (cones[k][1] - a[1]) * (cones[j][1] - a[1]) < 0), j)}
        picks.append(pick)
    return [(i, j) for i, pick in enumerate(picks) for j in pick if i < j and i in picks[j]]


class CentreLine:
    """Half way between the blue and the yellow cones, seen from the cones of each side."""

    def __init__(self, track: list[list[float]]) -> None:
        sides: list[list] = [[], []]
        coloured = [c for c in track if c[2] in (BLUE, YELLOW)]
        for c in track if coloured else []:  # an orange cone is on the side of the coloured one next to it
            sides[c[2] if c[2] in (BLUE, YELLOW) else min(coloured, key=lambda k: math.dist(k[:2], c[:2]))[2]].append((c[0], c[1]))
        links = [_neighbours(s) for s in sides]
        self.links: list[tuple] = []  # (a, b, a is an end, b is an end)
        if not all(links):
            return
        width = median(min(math.dist(a, b) for b in sides[1 - k]) for k in (0, 1) for a in sides[k])
        for k in (0, 1):
            mid: dict[int, tuple[float, float]] = {}
            for i, c in enumerate(sides[k]):
                d, at, a, b = min((*_to_link(c, sides[1 - k][m], sides[1 - k][n]), sides[1 - k][m], sides[1 - k][n]) for m, n in links[1 - k])
                at = min(1.0, max(0.0, at))
                if d <= WIDE * width:
                    mid[i] = ((c[0] + a[0] + at * (b[0] - a[0])) / 2, (c[1] + a[1] + at * (b[1] - a[1])) / 2)
            mine = [x for x in links[k] if x[0] in mid and x[1] in mid]
            count = [i for x in mine for i in x]
            self.links += [(mid[i], mid[j], count.count(i) < 2, count.count(j) < 2) for i, j in mine]

    def off(self, p) -> float | None:
        """How far ``p`` is from it; None past where it ends."""
        best = end = math.inf
        for a, b, a_end, b_end in self.links:
            d, k = _to_link(p, a, b)
            if (k < 0 and a_end) or (k > 1 and b_end):
                end = min(end, d)
            else:
                best = min(best, d)
        return best if best <= end + 0.5 and best < math.inf else None


def _ahead(path: list, metres: float) -> tuple[tuple[float, float], int] | None:
    """The point this far along a path, and the index of the next one; None when it is shorter."""
    for i, (a, b) in enumerate(zip(path, path[1:])):
        d = math.dist(a, b)
        if d and metres <= d:
            return (a[0] + metres / d * (b[0] - a[0]), a[1] + metres / d * (b[1] - a[1])), i + 1
        metres -= d
    return None


def _to_path(p, path: list) -> float | None:
    """How far ``p`` is from a path; None when it is past its end."""
    d, k, i = min((*_to_link(p, a, b), i) for i, (a, b) in enumerate(zip(path, path[1:])))
    return None if i == len(path) - 2 and k > 1 else d


def _stats(values: list) -> dict[str, float] | None:
    from perception_metrics import percentile  # here: read() runs from this file alone

    v = [x for x in values if x is not None]
    return {"mean": sum(v) / len(v), "p5": percentile(v, 5), "p95": percentile(v, 95), "max": max(v)} if v else None


def _latest(rows: list[list[float]]):
    """When -> the value at that time, of samples in order; asked in order too."""
    i = -1

    def at(t: float) -> float | None:
        nonlocal i
        while i + 1 < len(rows) and rows[i + 1][0] <= t:
            i += 1
        return rows[i][1] if i >= 0 else None

    return at


def record(raw: dict[str, Any], subject: str = "") -> dict[str, Any]:
    """driving.json, from :func:`read`'s samples. What wasn't recorded is None, never 0."""
    from slam_drift import _apply, _seen_from, _Truth, _wrap

    truth, centre = _Truth(raw["truth"]), CentreLine(raw["track"])
    cones = [c[:2] for c in raw["track"]]

    def gap(points) -> float | None:
        return min((math.dist(p, c) for p in points for c in cones), default=None)

    car, target, steer = [], _latest(raw["target"]), _latest(raw["steer"])
    for r, s in zip(truth.rows, truth.s):
        if truth.start <= r[0] <= truth.end and (not car or s >= car[-1][0] + STEP_M):
            car.append([s, r[1], r[2], centre.off(r[1:3]), r[4], target(r[0]), steer(r[0])])

    poses = {p[0]: tuple(p[1:4]) for p in raw["slam"]}
    paths = [(t, p) for t, p in raw["paths"] if t and truth.start <= t <= truth.end]  # an old pipeline's have no stamp
    plan, before, seen, closest = [], None, [], None
    for t, path in paths:
        pose, now = poses.get(t), truth.at(t)
        if pose is None or now is None or len(path) < 2:
            continue
        true, s, _ = now
        place = [_apply(true, _seen_from(pose, (x, y, 0.0)))[:2] for x, y in path]
        point, change = _ahead(place, AHEAD_M), None
        if before and point:
            moved = [d for p in path[point[1]:] if (d := _to_path(p, before)) is not None]
            change = sum(moved) / len(moved) if moved else None
        old = next((p for s0, p in reversed(seen) if s - s0 >= AHEAD_M), None)
        plan.append([s, *(point[0] if point else (None, None)), centre.off(point[0]) if point else None, change,
                     sum(map(math.dist, path, path[1:])), _to_path(pose, old) if old else None])
        g = gap(place)
        closest = g if closest is None else min(closest, g if g is not None else closest)
        before = path
        seen = [*seen[-200:], (s, path)]

    stamps = {t for t, _ in raw["paths"]}
    maps = [t for t in raw["scans"] if truth.start <= t <= truth.end - LAST_NS]
    moving = [r for r in truth.rows if truth.start <= r[0] <= truth.end]
    turns, i = [], 0
    for r in moving:
        while r[0] - moving[i][0] >= TURN_NS:
            turns.append(abs(r[4] * _wrap(r[3] - moving[i][3])) / ((r[0] - moving[i][0]) / NS))
            i += 1
    cmds = [v for t, v in raw["steer"] if truth.start <= t <= truth.end]
    goal = _latest(raw["target"])
    off_speed = [abs(r[4] - g) for r in moving if (g := goal(r[0])) is not None]

    def table(columns, rows):
        return {"columns": list(columns), "rows": [[None if v is None else round(v, 3) for v in r] for r in rows]}

    return {
        "version": VERSION, "subject": subject, "track": [[round(c[0], 3), round(c[1], 3), c[2]] for c in raw["track"]],
        "car": table(CAR, car), "plan": table(PLAN, plan),
        "center_m": _stats([r[3] for r in car]), "car_cone_m": gap(r[1:3] for r in car),
        "path_center_m": _stats([r[3] for r in plan]), "path_change_m": _stats([r[4] for r in plan]),
        "path_length_m": _stats([r[5] for r in plan]), "path_cone_m": closest, "path_m": _stats([r[6] for r in plan]),
        "n_empty": sum(t not in stamps for t in maps) if paths else None,
        "speed_err_mps": _stats(off_speed), "lat_acc_max_mps2": max(turns, default=None),
        # all the command's changes added up, over the time: the recording's times are too rough to divide each by its own
        "steer_rate": sum(abs(b - a) for a, b in zip(cmds, cmds[1:])) / ((truth.end - truth.start) / NS) if len(cmds) > 1 else None,
    }


def numbers(doc: dict[str, Any]) -> dict[str, float]:
    """The record's metrics by their names in the registry; one that wasn't measured isn't there."""
    def of(key: str, stat: str) -> float | None:
        return (doc[key] or {}).get(stat)

    out = {f"control/cross_track_{k}_m": of("center_m", k) for k in ("mean", "p95", "max")}
    out |= {f"control/path_dist_{k}_m": of("path_m", k) for k in ("mean", "p95", "max")}
    out |= {f"planning/path_center_dist_{k}_m": of("path_center_m", k) for k in ("mean", "p95")}
    out |= {"planning/n_plan_empty": doc["n_empty"], "planning/path_change_mean_m": of("path_change_m", "mean"),
            "planning/path_length_mean_m": of("path_length_m", "mean"), "planning/path_length_p5_m": of("path_length_m", "p5"),
            "planning/cone_dist_min_m": doc["path_cone_m"], "control/cone_dist_min_m": doc["car_cone_m"],
            "control/speed_err_mean_mps": of("speed_err_mps", "mean"), "control/steer_rate_mean_fracps": doc["steer_rate"],
            "control/lat_acc_max_mps2": doc["lat_acc_max_mps2"]}
    return {k: round(v, 4) for k, v in out.items() if v is not None}


if __name__ == "__main__":
    json.dump(read(sys.argv[1]), sys.stdout, separators=(",", ":"))
