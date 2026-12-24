#!/usr/bin/env python3
"""Report ``map-drift``: where does SLAM lose the car?

    python3 tools/sim_benchmark/reports/map_drift.py <run> --out <dir> [--other <run>...]

Reads ``map_drift.json`` (slam_drift.py), of a SLAM bag benchmark or a mission run: SLAM's map over the
true cones, its position error along the track, and the odometry's drift. With ``--other`` (the side it
is compared with; its run of the same bag, or track and seed, is used) it draws both sides.

The benchweb keeps a copy of this file and of format.py, to put two jobs together
(deploy/benchweb/update-schema.sh there). Standard library only.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path
from typing import Any

if __package__:
    from .format import Report, ReportError
else:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from reports.format import Report, ReportError

ID = "map-drift"
INPUT = "map_drift.json"
VERSION = 1
GATE_M = 0.5  # a mapped cone this close to a true one is that cone (slam_metrics.aggregate_map_match)
STRETCH_M = 25
WORST = 10
NOT_MEASURED = "not measured"
AXIS = {"gridcolor": "$line", "zeroline": False}


def load(run: Path) -> dict[str, Any]:
    try:
        rec = json.loads((run / INPUT).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise ReportError(f"{run / INPUT}: {e}") from e
    if not isinstance(rec, dict) or rec.get("version") != VERSION:
        raise ReportError(f"{INPUT} isn't format version {VERSION}, the one this report reads")
    return rec


def same_track(a: dict[str, Any], b: dict[str, Any]) -> bool:
    return len(a["track"]) == len(b["track"]) and all(
        math.hypot(p[0] - q[0], p[1] - q[1]) < 0.05 for p, q in zip(a["track"], b["track"]))


def _path(rec: dict[str, Any]) -> list[dict[str, float]]:
    return [dict(zip(rec["path"]["columns"], r)) for r in rec["path"]["rows"]]


def _get(rec: dict[str, Any], *keys: str) -> float | None:
    v: Any = rec
    for k in keys:
        v = v.get(k) if isinstance(v, dict) else None
    return v


def _num(v: float | None, digits: int, unit: str = "") -> str:
    return NOT_MEASURED if v is None else f"{v:.{digits}f}{unit}"


def _dots(pts: list, name: str, colour: str, symbol: str, size: int, **more: Any) -> dict[str, Any]:
    return {"type": "scatter", "mode": "markers", "name": f"{name} ({len(pts)})", "x": [p[0] for p in pts],
            "y": [p[1] for p in pts], "hoverinfo": "name",
            "marker": {"color": colour, "symbol": symbol, "size": size, "line": {"width": 1.5, "color": colour}}, **more}


def _side(rec: dict[str, Any], name: str, colour: str, shape: str, small: float) -> list[dict[str, Any]]:
    """One side on the map: where SLAM put the car and the cones, and where it was most wrong."""
    path = _path(rec)
    of = f", {name}" if name else ""
    out = [{"type": "scatter", "mode": "lines", "name": f"where SLAM put the car{of}", "x": [p["slam_x"] for p in path],
            "y": [p["slam_y"] for p in path], "hoverinfo": "text", "line": {"color": colour, "width": 1.5},
            "text": [f"{p['s_m']:.0f} m driven{of}<br>off by {p['err_m']:.2f} m" for p in path]}]
    if rec["map"]:
        cones = rec["map"]["cones"]
        out += [_dots([c for c in cones if c[2] >= 0], f"mapped cones{of}", colour, "circle", 5 * small),
                _dots([c for c in cones if c[2] < 0], f"false cones{of}", colour, "x-thin", 9 * small)]
    if path:
        w = max(path, key=lambda p: p["err_m"])
        out.append(_dots([(w["x"], w["y"])], f"most wrong{of}: {w['err_m']:.2f} m", colour, shape, 15))
        out[-1]["name"] = f"most wrong{of}: {w['err_m']:.2f} m"
    return out


def _along(data: list[dict], y: str) -> tuple[list[dict], dict]:
    return data, {"xaxis": {**AXIS, "title": {"text": "distance driven (m)"}, "rangemode": "tozero"},
                  "yaxis": {**AXIS, "title": {"text": y}, "rangemode": "tozero"},
                  "legend": {"orientation": "h", "y": 1.12}, "margin": {"l": 50, "r": 10, "t": 30, "b": 45}}


def _line(name: str, colour: str, dash: str, x: list, y: list) -> dict[str, Any]:
    return {"type": "scatter", "mode": "lines", "name": name, "x": x, "y": y, "line": {"color": colour, "width": 2, "dash": dash}}


def _stretches(path: list[dict[str, float]]) -> dict[int, float]:
    """The mean error in each STRETCH_M driven."""
    by: dict[int, list[float]] = {}
    for p in path:
        by.setdefault(int(p["s_m"] // STRETCH_M), []).append(p["err_m"])
    return {k: sum(v) / len(v) for k, v in by.items()}


ROWS = (("SLAM position error, mean (m)", 2, ("slam", "err_m", "mean")), ("SLAM position error, p95 (m)", 2, ("slam", "err_m", "p95")),
        ("SLAM position error, max (m)", 2, ("slam", "err_m", "max")), ("SLAM heading error, mean (°)", 2, ("slam", "yaw_err_deg", "mean")),
        ("SLAM heading error, max (°)", 2, ("slam", "yaw_err_deg", "max")), ("Largest sudden jump (m)", 2, ("slam", "jump_max_m")),
        ("True cones in the map", 0, ("map", "matched")), ("False cones in the map", 0, ("map", "false")),
        ("Error of the mapped cones, mean (m)", 2, ("map", "err_mean_m")),
        ("Odometry drift per 100 m (m)", 2, ("odom", "drift_per_100m_m")), ("Odometry speed error, mean (m/s)", 3, ("odom", "speed_err_mps", "mean")),
        ("Odometry speed error, p95 (m/s)", 3, ("odom", "speed_err_mps", "p95")),
        ("Odometry heading drift per lap (°)", 2, ("odom", "yaw_drift_per_lap_deg")), ("Time flagged as slipping (%)", 0, ("odom", "slip_frac")))


def build(mine: dict[str, Any], out: Path, other: dict[str, Any] | None = None, why_alone: str = "") -> Path:
    """Write the report of one record, or of two. ``why_alone``: said when there should have been two."""
    if other is not None and not same_track(mine, other):
        other, why_alone = None, "The other side ran on a different track, so the two can't be put together."
    sides = [(mine, "yours" if other else "this run", "$s1", "solid")] + ([(other, "the other side", "$s5", "dash")] if other else [])
    path = _path(mine)
    title = "SLAM's position was " + NOT_MEASURED
    if path:
        w = max(path, key=lambda p: p["err_m"])
        theirs = f" ({_num(_get(other, 'slam', 'err_m', 'mean'), 2, ' m')} on the other side)" if other else ""
        title = f"SLAM is off by {mine['slam']['err_m']['mean']:.2f} m on average{theirs}; most, {w['err_m']:.2f} m, {w['s_m']:.0f} m into the run"
    r = Report(out, ID, title, mine["subject"])

    def card(label: str, digits: int, unit: str, *keys: str) -> None:
        v = _get(mine, *keys)
        r.metric(label, NOT_MEASURED if v is None else round(v, digits), "" if v is None else unit,
                 f"the other side: {_num(_get(other, *keys), digits)}" if other else "")

    card("SLAM position error, mean", 2, "m", "slam", "err_m", "mean")
    card("Largest sudden jump", 2, "m", "slam", "jump_max_m")
    card(f"True cones in the map, of {len(mine['track'])}", 0, "", "map", "matched")
    card("False cones in the map", 0, "", "map", "false")
    card("Odometry drift per 100 m", 2, "m", "odom", "drift_per_100m_m")

    if path:
        small = 0.6 if len(mine["track"]) > 100 else 1.0  # a long track's cones would hide each other
        found = {c[2] for c in mine["map"]["cones"]} if mine["map"] else set()
        data = [{"type": "scatter", "mode": "lines", "name": "where the car was", "x": [p["x"] for p in path], "y": [p["y"] for p in path],
                 "hoverinfo": "skip", "line": {"color": "$edge", "width": 4}, "opacity": 0.5},
                _dots(mine["track"], "true cones", "$edge", "circle-open", 9 * small)]
        if mine["map"]:
            lost = [c for i, c in enumerate(mine["track"]) if i not in found]
            data.append(_dots(lost, "not in the map" + (", yours" if other else ""), "$fg", "circle-open", 13, visible="legendonly"))
        for rec, name, colour, _ in reversed(sides):
            data += _side(rec, name if other else "", colour, "star-triangle-up-open" if rec is mine else "star-triangle-down-open", small)
        r.section("The map and the true cones", (why_alone + " " if why_alone else "") +
                  f"A mapped cone counts as true within {GATE_M:g} m of a true one, so where SLAM is off by more, its cones there "
                  "are false and the true ones missing. Click a name in the legend to hide it.",
                  r.chart("map", data, {
                      "xaxis": {**AXIS, "title": {"text": "x (m)"}}, "yaxis": {**AXIS, "title": {"text": "y (m)"}, "scaleanchor": "x"},
                      "legend": {"orientation": "h", "y": -0.15}, "margin": {"l": 50, "r": 10, "t": 10, "b": 40}, "hovermode": "closest"},
                      600, {"height": 520, "legend.y": -0.3}))

        paths = [_path(rec) for rec, *_ in sides]
        by = [_stretches(p) for p in paths]
        shared = [k for k in by[0] if all(k in b for b in by)]
        # with two sides, the stretches they differ most in; else the worst
        order = sorted(shared, key=lambda k: -abs(by[0][k] - by[1][k]) if other else -by[0][k])[:WORST]
        r.section("Position error along the track", "At each scan, SLAM's position against where the car was then. A step is a sudden jump. "
                  + ("The benchmark's own SLAM position error is larger: between scans it keeps SLAM's last position while the "
                     "car moves on. " if mine["kind"] == "bag" else "")
                  + (f"The table has the {STRETCH_M} m stretches where the two sides differ most." if other
                     else f"The table has the {STRETCH_M} m stretches where it is most wrong."),
                  r.chart("error", *_along([_line(n, c, d, [p["s_m"] for p in ps], [p["err_m"] for p in ps])
                                            for (_, n, c, d), ps in zip(sides, paths)], "SLAM position error (m)"), 380, {"height": 320}),
                  {"columns": ["Driven (m)", *(["Yours (m)", "The other side (m)", "Difference (m)"] if other else ["Mean error (m)"])],
                   "rows": [[f"{k * STRETCH_M}–{(k + 1) * STRETCH_M}", *(round(b[k], 2) for b in by),
                             *([round(by[0][k] - by[1][k], 2)] if other else [])] for k in order]})

    table = {"columns": ["", *("Yours", "The other side")] if other else ["", "This run"],
             "rows": [[label, *(_num(v * 100 if keys[-1] == "slip_frac" and v is not None else v, digits)
                                for v in (_get(rec, *keys) for rec, *_ in sides))] for label, digits, keys in ROWS]}
    lines = [_line(n, c, d, [p[0] for p in rec["drift"]], [p[1] for p in rec["drift"]]) for rec, n, c, d in sides if rec["drift"]]
    r.section("Odometry drift, and all the numbers", "How far off the odometry alone is after its last 100 m, wherever the car was." if lines else
              "The odometry's drift needs 100 m driven with the odometry recorded, or the pipeline's own filter in a bag benchmark.",
              r.chart("drift", *_along(lines, "drift over the last 100 m (m)"), 340, {"height": 300}) if lines else None, table)
    return r.write()


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("run", type=Path, help=f"a run's folder, with {INPUT}")
    ap.add_argument("--other", type=Path, nargs="+", default=[], help="the other side's runs; the one of the same bag, or track and seed, counts")
    ap.add_argument("--out", type=Path, required=True, help="the folder to write the report to")
    a = ap.parse_args(argv)
    try:
        mine = load(a.run)
        other = next((o for o in map(load, a.other) if o["subject"] == mine["subject"]), None)
        why = f"The other side has no run of {mine['subject']} to compare with." if a.other and other is None else ""
        print(f"Wrote {build(mine, a.out, other, why)}")
    except (ReportError, KeyError, IndexError, TypeError, ValueError) as e:
        print(f"{ID}: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
