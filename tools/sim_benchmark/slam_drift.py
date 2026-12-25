#!/usr/bin/env python3
"""SLAM's and the odometry's error against the car's true path, from a mission run's recording or a bag.

    python3 slam_drift.py <bag>    # where ROS is (the stack's container): the raw samples, as JSON

``run_mission_benchmark.py`` runs that in the stack's container, turns the samples into a record
(:func:`record`), keeps it as ``map_drift.json`` in the run's folder and adds its numbers (:func:`numbers`)
to ``results.json``. ``run_slam_benchmark.py`` gives :func:`record` the samples of its replay.
reports/map_drift.py draws it. All of it is over the part of the run in which the car moves.

- **SLAM's error** is between each pose it publishes and where the car was at that scan. Its map starts
  where the car stood, so the true pose at the first pose puts both in the track's frame.
- A **jump** is how much that error changes from one pose to the next: the pose moved, the car didn't.
- The **odometry's drift** is how far off it is after each 100 m driven, starting afresh every metre, so
  it doesn't depend on where the run starts. A run under 100 m has none ("not measured").
- A **lap** ends where the car comes back to a place it passed, in the same direction (each circle of a
  skidpad is one). Heading drift is the change of the odometry's heading error over a lap.

Standard library only, but for reading the bag.
"""

from __future__ import annotations

import json
import math
import sys
from bisect import bisect_left
from typing import Any

FILE = "map_drift.json"
VERSION = 1
NS = 1_000_000_000
MOVING_MPS = 0.5
DRIFT_M = 100.0
STEP_M, SMOOTH_M = 1.0, 10.0
LAP_MIN_M, LAP_NEAR_M, LAP_TURN = 30.0, 2.0, math.radians(45)

Pose = tuple[float, float, float]  # x, y, yaw
COLUMNS = ("s_m", "x", "y", "slam_x", "slam_y", "err_m", "yaw_err_deg", "jump_m")


def _yaw(q) -> float:
    return math.atan2(2 * (q.w * q.z + q.x * q.y), 1 - 2 * (q.y * q.y + q.z * q.z))


def odom_row(m) -> list[float]:
    """An Odometry message as [stamp in ns, x, y, yaw, speed]."""
    p, v, t = m.pose.pose, m.twist.twist.linear, m.header.stamp
    return [t.sec * NS + t.nanosec, p.position.x, p.position.y, _yaw(p.orientation), math.hypot(v.x, v.y)]


def read(bag: str) -> dict[str, Any]:
    """The samples :func:`record` needs, from a rosbag2 folder. Needs ROS."""
    import rosbag2_py
    from rclpy.serialization import deserialize_message
    from rosidl_runtime_py.utilities import get_message

    names = {"/testing_only/odom": "truth", "/slam/pose": "slam", "/odom": "odom"}
    reader = rosbag2_py.SequentialReader()
    reader.open(rosbag2_py.StorageOptions(uri=bag, storage_id="mcap"), rosbag2_py.ConverterOptions("cdr", "cdr"))
    types = {t.name: get_message(t.type) for t in reader.get_all_topics_and_types()
             if t.name in {*names, "/Conos", "/testing_only/track", "/odom_diag/slip_flag"}}
    reader.set_filter(rosbag2_py.StorageFilter(topics=list(types)))
    out: dict[str, Any] = {"truth": [], "slam": [], "odom": [], "track": [], "map": {}}
    while reader.has_next():
        topic, data, _ = reader.read_next()
        msg = deserialize_message(data, types[topic])
        if topic in names:
            out[names[topic]].append(odom_row(msg))
        elif topic == "/testing_only/track":
            out["track"] = [[c.location.x, c.location.y, c.color] for c in msg.track]
        elif topic == "/Conos":  # the cones near the car, by their id in the map: the last place of each is kept
            for m in msg.markers:
                if m.action != 3:  # the marker that clears the last ones
                    out["map"][m.id] = [m.pose.position.x, m.pose.position.y]
        elif out["odom"]:  # published right after the /odom it is about
            out["odom"][-1][5:] = [bool(msg.data)]
    out["map"] = list(out["map"].values())
    return out


def _wrap(a: float) -> float:
    return math.atan2(math.sin(a), math.cos(a))


def _apply(t: Pose, p: Pose) -> Pose:
    """``p``, given in the frame ``t``, in the frame ``t`` is given in."""
    c, s = math.cos(t[2]), math.sin(t[2])
    return t[0] + c * p[0] - s * p[1], t[1] + s * p[0] + c * p[1], t[2] + p[2]


def _seen_from(t: Pose, p: Pose) -> Pose:
    """``p`` in the frame ``t``; the reverse of :func:`_apply`."""
    c, s, x, y = math.cos(t[2]), math.sin(t[2]), p[0] - t[0], p[1] - t[1]
    return c * x + s * y, -s * x + c * y, _wrap(p[2] - t[2])


class _Truth:
    """Where the car was, how far it had driven and how fast it went, at any time of the run."""

    def __init__(self, rows: list[list[float]]) -> None:
        self.rows = sorted(rows)
        self.t = [r[0] for r in self.rows]
        self.s = [0.0]
        for a, b in zip(self.rows, self.rows[1:]):
            moved = math.hypot(b[1] - a[1], b[2] - a[2]) if max(a[4], b[4]) > MOVING_MPS else 0.0
            self.s.append(self.s[-1] + moved)
        moving = [r[0] for r in self.rows if r[4] > MOVING_MPS]
        self.start, self.end = (moving[0], moving[-1]) if moving else (math.inf, -math.inf)

    def at(self, t: float) -> tuple[Pose, float, float] | None:
        """(pose, distance driven, speed) at ``t``; None outside the recording."""
        if not self.t or not self.t[0] <= t <= self.t[-1]:
            return None
        i = max(1, bisect_left(self.t, t)) if len(self.t) > 1 else 0
        a, b = self.rows[i - 1] if i else self.rows[0], self.rows[i]
        k = (t - a[0]) / (b[0] - a[0]) if b[0] > a[0] else 0.0
        x, y, v = (a[j] + k * (b[j] - a[j]) for j in (1, 2, 4))
        s0 = self.s[i - 1] if i else 0.0
        return (x, y, a[3] + k * _wrap(b[3] - a[3])), s0 + k * (self.s[i] - s0), v


def _odom_samples(truth: _Truth, odom: list[list]) -> list[tuple[float, Pose, Pose]]:
    """(distance driven, true pose, odometry's pose), every STEP_M. The odometry's heading error is averaged over
    SMOOTH_M around: ``/odom`` runs some 60 ms behind the truth, so in a car that weaves, its heading at one
    moment is off by a degree that isn't drift (and would count as 1.7 m after 100)."""
    out: list[tuple[float, Pose, Pose]] = []
    for r in odom:
        if truth.start <= r[0] <= truth.end and (now := truth.at(r[0])) and (not out or now[1] >= out[-1][0] + STEP_M):
            out.append((now[1], now[0], (r[1], r[2], r[3])))
    off, smooth = [_wrap(o[2] - t[2]) for _, t, o in out], []
    k = int(SMOOTH_M / STEP_M / 2)
    for i, (s, true, o) in enumerate(out):
        near = [_wrap(v - off[i]) for v in off[max(0, i - k): i + k + 1]]
        smooth.append((s, true, (o[0], o[1], true[2] + off[i] + sum(near) / len(near))))
    return smooth


def drift(samples: list[tuple[float, Pose, Pose]]) -> list[tuple[float, float]]:
    """(distance driven, how far off the odometry is after its last DRIFT_M, in metres per 100 m)."""
    out, i = [], 0
    for s, true, odo in samples:
        while i + 1 < len(samples) and s - samples[i + 1][0] >= DRIFT_M:
            i += 1
        s0, true0, odo0 = samples[i]
        if s - s0 >= DRIFT_M:
            a, b = _seen_from(true0, true), _seen_from(odo0, odo)
            out.append((s, math.hypot(a[0] - b[0], a[1] - b[1]) * 100.0 / (s - s0)))
    return out


def lap_turns(samples: list[tuple[float, Pose, Pose]]) -> list[float]:
    """The change of the odometry's heading error over each lap, in degrees."""
    out, start = [], 0
    for j, (s, true, odo) in enumerate(samples):
        near = [(d, i) for i in range(start, j) if s - samples[i][0] >= LAP_MIN_M
                and (d := math.hypot(true[0] - samples[i][1][0], true[1] - samples[i][1][1])) < LAP_NEAR_M
                and abs(_wrap(true[2] - samples[i][1][2])) < LAP_TURN]
        if near:
            _, i = min(near)
            out.append(math.degrees(_wrap((odo[2] - samples[i][2][2]) - (true[2] - samples[i][1][2]))))
            start = j
    return out


def _spread(values: list[float]) -> dict[str, float]:
    from perception_metrics import percentile  # here: read() runs from this file alone

    return {"mean": sum(values) / len(values), "p95": percentile(values, 95), "max": max(values)}


def _lined_up_errors(rows: list[list[float]]) -> list[float]:
    """How far each of SLAM's positions is from the true one (:data:`COLUMNS`) once its whole path is shifted and
    turned onto the true path as well as it goes: the error of the path's shape, without where the map was put."""
    n = len(rows)
    tx, ty, sx, sy = (sum(r[i] for r in rows) / n for i in (1, 2, 3, 4))
    pairs = [(r[3] - sx, r[4] - sy, r[1] - tx, r[2] - ty) for r in rows]
    a = math.atan2(sum(x * v - y * u for x, y, u, v in pairs), sum(x * u + y * v for x, y, u, v in pairs))
    c, s = math.cos(a), math.sin(a)
    return [math.hypot(c * x - s * y - u, s * x + c * y - v) for x, y, u, v in pairs]


def record(raw: dict[str, Any], subject: str = "", kind: str = "mission") -> dict[str, Any]:
    """map_drift.json, from :func:`read`'s samples. ``raw["origin"]`` is where SLAM's map starts, when known.
    A part that wasn't recorded is None or missing, never 0."""
    from slam_metrics import MapPoint, aggregate_map_match

    truth = _Truth(raw["truth"])
    doc: dict[str, Any] = {"version": VERSION, "subject": subject, "kind": kind, "slam": None, "odom": None, "map": None,
                           "track": [[round(c[0], 3), round(c[1], 3), c[2]] for c in raw["track"]],
                           "path": {"columns": list(COLUMNS), "rows": []}, "drift": []}
    origin = raw.get("origin")
    rows, before = [], None
    for t, *pose, _ in sorted(raw["slam"]):
        now = truth.at(t)
        if now is None:
            continue
        true, s, _ = now
        if origin is None:  # the car stands still until SLAM is ready, so this is where its map starts
            origin = _apply(true, _seen_from(tuple(pose), (0.0, 0.0, 0.0)))
        x, y, yaw = _apply(origin, tuple(pose))
        off = (x - true[0], y - true[1])
        if truth.start <= t <= truth.end:
            jump = math.hypot(off[0] - before[0], off[1] - before[1]) if before else 0.0
            rows.append([s, true[0], true[1], x, y, math.hypot(*off), math.degrees(_wrap(yaw - true[2])), jump])
        before = off
    if rows:
        err, turn = [r[5] for r in rows], [abs(r[6]) for r in rows]
        doc["path"]["rows"] = [[round(v, 3) for v in r] for r in rows]
        doc["slam"] = {"err_m": _spread(err), "yaw_err_deg": _spread(turn), "jump_max_m": max(r[7] for r in rows), "n": len(rows)}
        if len(rows) >= 3:  # fewer line up onto almost anything: it would read as no error
            doc["slam"]["aligned_err_mean_m"] = sum(_lined_up_errors(rows)) / len(rows)
    if raw["map"] and origin and raw["track"]:
        cones = [_apply(origin, (x, y, 0.0))[:2] for x, y in raw["map"]]
        m = aggregate_map_match([MapPoint(c[0], c[1]) for c in raw["track"]], [MapPoint(*c) for c in cones])
        doc["map"] = {"cones": [[round(x, 3), round(y, 3), m.pairs.get(i, -1)] for i, (x, y) in enumerate(cones)],
                      "true": m.gt_cones, "matched": m.matched, "false": m.false_positive, "err_mean_m": m.mean_match_err_m}
    moving = [(r, now) for r in raw["odom"] if truth.start <= r[0] <= truth.end and (now := truth.at(r[0]))]
    if moving:
        samples = _odom_samples(truth, raw["odom"])
        off_by, turns = drift(samples), lap_turns(samples)
        slip = [r[5] for r, _ in moving if len(r) > 5]
        doc["drift"] = [[round(s, 1), round(d, 3)] for s, d in off_by]
        doc["odom"] = {"speed_err_mps": _spread([abs(r[4] - v) for r, (_, _, v) in moving]),
                       "drift_per_100m_m": sum(d for _, d in off_by) / len(off_by) if off_by else None,
                       "yaw_drift_per_lap_deg": sum(map(abs, turns)) / len(turns) if turns else None, "laps": len(turns),
                       "slip_frac": sum(slip) / len(slip) if slip else None}
    return doc


def numbers(doc: dict[str, Any]) -> dict[str, float]:
    """The record's metrics by their names in the registry; one that wasn't measured isn't there. SLAM's have
    their own names in a driving run (``@driving``): there it works on its own detections, so they change much
    more from run to run than on a bag, and need another tolerance. On a bag they are ``@scans``: until 2026-12-24
    the bag benchmark's was ``slam/pos_err_mean_m``, over every sample of the true pose with SLAM's last pose held
    in between, so it also had how far the car drove since the last scan."""
    out: dict[str, float | None] = {}
    if (s := doc["slam"]) and doc["kind"] == "bag":
        out |= {f"slam/pos_err_{k}@scans_m": v for k, v in s["err_m"].items()} | {"slam/pos_jump_max_m": s["jump_max_m"]}
        out["slam/pos_err_aligned_mean@scans_m"] = s.get("aligned_err_mean_m")
    elif s:
        out |= {f"slam/pos_err_{k}@driving_m": v for k, v in s["err_m"].items()}
        out |= {"slam/yaw_err_mean@driving_deg": s["yaw_err_deg"]["mean"], "slam/pos_jump_max@driving_m": s["jump_max_m"]}
    if (m := doc["map"]) and doc["kind"] != "bag":
        out |= {"slam/map_recall@driving_frac": m["matched"] / m["true"], "slam/n_map_false_pos@driving": m["false"]}
    if o := doc["odom"]:
        out |= {"odom/drift_per_100m_m": o["drift_per_100m_m"], "odom/speed_err_mean_mps": o["speed_err_mps"]["mean"],
                "odom/speed_err_p95_mps": o["speed_err_mps"]["p95"], "odom/yaw_drift_per_lap_deg": o["yaw_drift_per_lap_deg"],
                "odom/slip_frac": o["slip_frac"]}
    return {k: round(v, 4) for k, v in out.items() if v is not None}


if __name__ == "__main__":
    json.dump(read(sys.argv[1]), sys.stdout, separators=(",", ":"))
