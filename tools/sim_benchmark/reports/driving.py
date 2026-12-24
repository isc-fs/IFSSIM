#!/usr/bin/env python3
"""Report ``driving``: where does the car go wide, brake late or oscillate?

    python3 tools/sim_benchmark/reports/driving.py <run> --out <dir> [--other <run>...]

Reads ``driving.json`` (driving_metrics.py) of a mission run: the car's line and the planned path on the
track, coloured by their distance to the centre line, and the speed and the steering along the way. With
``--other`` (the side it is compared with; its run of the same track and seed is used) it draws both sides.

The benchweb keeps a copy of this file, of map_drift.py, whose drawing it shares, and of format.py, to put
two jobs together (deploy/benchweb/update-schema.sh there). Standard library only.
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
    from .map_drift import AXIS, NOT_MEASURED, _along, _dots, _get, _line, _num, same_track
else:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from reports.format import Report, ReportError
    from reports.map_drift import AXIS, NOT_MEASURED, _along, _dots, _get, _line, _num, same_track

ID = "driving"
INPUT = "driving.json"
VERSION = 1
BANDS = ((0.0, 0.25, 0.3), (0.25, 0.5, 0.6), (0.5, math.inf, 1.0))  # metres from the centre line, and how strong the colour
STRETCH_M = 25
WORST = 10
TRACK = (("blue cones", 0, "$s4"), ("yellow cones", 1, "$s3"), ("orange cones", 2, "$s5"))


def load(run: Path) -> dict[str, Any]:
    try:
        rec = json.loads((run / INPUT).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise ReportError(f"{run / INPUT}: {e}") from e
    if not isinstance(rec, dict) or rec.get("version") != VERSION:
        raise ReportError(f"{INPUT} isn't format version {VERSION}, the one this report reads")
    return rec


def _rows(rec: dict[str, Any], table: str) -> list[dict[str, float | None]]:
    return [dict(zip(rec[table]["columns"], r)) for r in rec[table]["rows"]]


def _bands(rows: list[dict], what: str, colour: str, size: int) -> list[dict[str, Any]]:
    """A line on the track as dots, stronger and larger where it is further from the centre line."""
    out = []
    for i, (low, high, strength) in enumerate(BANDS):
        pts = [(r["x"], r["y"], r) for r in rows if r["center_m"] is not None and low <= r["center_m"] < high]
        if pts:
            t = _dots(pts, what, colour, "circle", size + 2 * i, opacity=strength, hoverinfo="text",
                      text=[f"{what}<br>{r['s_m']:.0f} m driven<br>{r['center_m']:.2f} m from the centre line" for *_, r in pts])
            t["name"] = f"{what}, " + (f"{low:g}–{high:g} m off" if high < math.inf else f"over {low:g} m off")
            t["marker"]["line"] = {"width": 0}
            out.append(t)
    return out


def _stretches(rows: list[dict]) -> dict[int, float]:
    """The largest distance to the centre line in each STRETCH_M driven."""
    out: dict[int, float] = {}
    for r in rows:
        if r["center_m"] is not None:
            k = int(r["s_m"] // STRETCH_M)
            out[k] = max(out.get(k, 0.0), r["center_m"])
    return out


ROWS = (("Car to the centre line, mean (m)", 2, ("center_m", "mean")), ("Car to the centre line, p95 (m)", 2, ("center_m", "p95")),
        ("Car to the centre line, max (m)", 2, ("center_m", "max")), ("Closest the car's centre gets to a cone (m)", 2, ("car_cone_m",)),
        ("Planned path to the centre line, mean (m)", 3, ("path_center_m", "mean")), ("Planned path to the centre line, p95 (m)", 3, ("path_center_m", "p95")),
        ("Updates with no path", 0, ("n_empty",)), ("Path ahead, mean (m)", 1, ("path_length_m", "mean")),
        ("Path ahead, shortest 5% (m)", 1, ("path_length_m", "p5")), ("Path moves between updates, mean (m)", 3, ("path_change_m", "mean")),
        ("Closest the path gets to a cone (m)", 2, ("path_cone_m",)),
        ("Car to its planned path, mean (m)", 2, ("path_m", "mean")), ("Car to its planned path, p95 (m)", 2, ("path_m", "p95")),
        ("Car to its planned path, max (m)", 2, ("path_m", "max")), ("Speed against the target, mean error (m/s)", 2, ("speed_err_mps", "mean")),
        ("Steering change per second (full locks)", 2, ("steer_rate",)), ("Highest sideways acceleration (m/s²)", 1, ("lat_acc_max_mps2",)),
        ("Where it stops after the finish (m)", 1, ("stop_m",)))  # the run ends at the finish line: never measured yet


def build(mine: dict[str, Any], out: Path, other: dict[str, Any] | None = None, why_alone: str = "") -> Path:
    """Write the report of one record, or of two. ``why_alone``: said when there should have been two."""
    if other is not None and not same_track(mine, other):
        other, why_alone = None, "The other side ran on a different track, so the two can't be put together."
    sides = [(mine, "yours" if other else "this run", "$s1", "solid")] + ([(other, "the other side", "$s5", "dash")] if other else [])
    cars = [_rows(rec, "car") for rec, *_ in sides]
    measured = [r for r in cars[0] if r["center_m"] is not None]
    title = "The car's distance to the centre line was " + NOT_MEASURED
    if measured:
        w = max(measured, key=lambda r: r["center_m"])
        theirs = f" ({_num(_get(other, 'center_m', 'mean'), 2, ' m')} on the other side)" if other else ""
        title = f"The car is {mine['center_m']['mean']:.2f} m from the centre line on average{theirs}; most, {w['center_m']:.2f} m, {w['s_m']:.0f} m into the run"
    r = Report(out, ID, title, mine["subject"])

    def card(label: str, digits: int, unit: str, *keys: str) -> None:
        v = _get(mine, *keys)
        r.metric(label, NOT_MEASURED if v is None else round(v, digits), "" if v is None else unit,
                 f"the other side: {_num(_get(other, *keys), digits)}" if other else "")

    card("Car to the centre line, mean", 2, "m", "center_m", "mean")
    card("Planned path to the centre line, mean", 3, "m", "path_center_m", "mean")
    card("Car to its planned path, mean", 2, "m", "path_m", "mean")
    card("Speed against the target, mean error", 2, "m/s", "speed_err_mps", "mean")
    card("Updates with no path", 0, "", "n_empty")

    if cars[0]:
        small = 0.6 if len(mine["track"]) > 100 else 1.0  # a long track's cones would hide each other
        data = [_dots(pts, name, colour, "circle-open", 8 * small) for name, c, colour in TRACK
                if (pts := [p for p in mine["track"] if (p[2] == c if c < 2 else p[2] >= 2)])]
        if other:
            data.append({"type": "scatter", "mode": "lines", "name": "car, the other side", "x": [c["x"] for c in cars[1]], "y": [c["y"] for c in cars[1]],
                         "hoverinfo": "text", "line": {"color": "$s5", "width": 2, "dash": "dash"},
                         "text": [f"the other side<br>{c['s_m']:.0f} m driven<br>{_num(c['center_m'], 2, ' m')} from the centre line" for c in cars[1]]})
        data += _bands(cars[0], "car", "$s1", 6) + _bands(_rows(mine, "plan"), "planned path", "$s2", 4)
        if measured:
            data.append(_dots([(w["x"], w["y"])], "", "$fg", "star-triangle-up-open", 15))
            data[-1]["name"] = f"widest: {w['center_m']:.2f} m"
        r.section("The car's line and the planned path", (why_alone + " " if why_alone else "") +
                  "Stronger where it is further from the centre line, half way between the blue and the yellow cones. The planned "
                  "path is shown 5 m ahead of the car: nearer, the planner bends it to the car. Zoom in to tell the two apart; click a name in the legend to hide it.",
                  r.chart("line", data, {
                      "xaxis": {**AXIS, "title": {"text": "x (m)"}}, "yaxis": {**AXIS, "title": {"text": "y (m)"}, "scaleanchor": "x"},
                      "legend": {"orientation": "h", "y": -0.15}, "margin": {"l": 50, "r": 10, "t": 10, "b": 40}, "hovermode": "closest"},
                      600, {"height": 560, "legend.y": -0.25}))

        def along(name: str, y: str, key: str, extra: tuple = (), zero: bool = True) -> str:
            data, layout = _along([*extra, *(_line(n, c, d, [p["s_m"] for p in rows], [p[key] for p in rows])
                                             for (_, n, c, d), rows in zip(sides, cars))], y)
            layout["yaxis"]["rangemode"] = "tozero" if zero else "normal"
            return r.chart(name, data, layout, 340, {"height": 330, "margin.t": 60, "legend.yanchor": "bottom", "legend.y": 1.02})

        by = [_stretches(c) for c in cars]
        shared = [k for k in by[0] if all(k in b for b in by)]
        order = sorted(shared, key=lambda k: -abs(by[0][k] - by[1][k]) if other else -by[0][k])[:WORST]
        r.section("Where it goes wide", "The car's distance to the centre line. " +
                  (f"The table has the {STRETCH_M} m stretches where the two sides differ most." if other
                   else f"The table has the {STRETCH_M} m stretches where it goes widest."), along("wide", "distance to the centre line (m)", "center_m"),
                  {"columns": ["Driven (m)", *(["Yours, max (m)", "The other side, max (m)", "Difference (m)"] if other else ["Max (m)"])],
                   "rows": [[f"{k * STRETCH_M}–{(k + 1) * STRETCH_M}", *(round(b[k], 2) for b in by),
                             *([round(by[0][k] - by[1][k], 2)] if other else [])] for k in order]})
        goal = _line("target" + (", yours" if other else ""), "$edge", "dot", [p["s_m"] for p in cars[0]], [p["target_mps"] for p in cars[0]])
        r.section("Speed", "Speed over a falling target is braking late.", along("speed", "speed (m/s)", "speed_mps", (goal,)))
    table = {"columns": ["", *("Yours", "The other side")] if other else ["", "This run"],
             "rows": [[label, *(_num(_get(rec, *keys), digits) for rec, *_ in sides)] for label, digits, keys in ROWS]}
    r.section("Steering, and all the numbers", "The steering command as a share of full lock, positive = left. A line that swings from "
              "side to side on a straight is the car oscillating." if cars[0] else "",
              along("steering", "steering command (share of full lock)", "steer", zero=False) if cars[0] else None, table)
    return r.write()


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("run", type=Path, help=f"a run's folder, with {INPUT}")
    ap.add_argument("--other", type=Path, nargs="+", default=[], help="the other side's runs; the one of the same track and seed counts")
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
