#!/usr/bin/env python3
"""Report ``timing``: which stage makes the pipeline late?

    python3 tools/sim_benchmark/reports/timing.py <run> --out <dir>

Reads ``timing.json`` (timing_metrics.py): the time each stage took and, in a mission run, the time
of every scan from the LiDAR to the steering command. Shows mean, p99 and max, the scans over 100 ms,
and what the slowest scans had in common. Standard library only.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path
from statistics import median
from typing import Any

if __package__:
    from .format import Report, ReportError
else:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from reports.format import Report, ReportError

ID = "timing"
INPUT = "timing.json"
VERSION = 1
SCAN_MS = 100
NOT_MEASURED = "not measured"
# what a scan's total is made of, in the order it happens: (key, name, colour)
PIECES = (("before", "Before detection: the scan and its transport", "$line"), ("perception", "Detection", "$s1"),
          ("slam", "SLAM", "$s2"), ("planning", "Planning", "$s4"), ("control", "Control", "$s5"),
          ("between", "Waiting between stages", "$edge"))
NAMES = {"total": "Total, scan to steering command", "from_arrival": "Scan arrival to steering command",
         **{k: n for k, n, _ in PIECES}, "odom": "Odometry filter",
         "ground": "Detection: ground removal", "clustering": "Detection: clustering", "fit": "Detection: cone fit",
         "cones": "Cones in the scan", "map_cones": "Cones in the map",
         "near_cones": "Mapped cones near the car", "points": "LiDAR points", "speed_mps": "Speed (m/s)",
         "t_s": "Time into the recording (s)"}
ABOUT = ("cones", "map_cones", "near_cones", "points", "speed_mps", "t_s")  # what a scan was like, not a time
MIN_SLOW = 5


def load(run: Path) -> dict[str, Any]:
    try:
        rec = json.loads((run / INPUT).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise ReportError(f"{run / INPUT}: {e}") from e
    if not isinstance(rec, dict) or rec.get("version") != VERSION:
        raise ReportError(f"{INPUT} isn't format version {VERSION}, the one this report reads")
    return rec


def split(scans: list[dict[str, Any]], key: str) -> tuple[list[dict], list[dict]]:
    """(the slowest 1% by ``key``, at least MIN_SLOW, slowest first; the others)."""
    rows = sorted((s for s in scans if s.get(key) is not None), key=lambda s: -s[key])
    n = min(max(MIN_SLOW, math.ceil(len(rows) / 100)), len(rows) // 2)
    return rows[:n], rows[n:]


def common(slow: list[dict], rest: list[dict], columns: list[str]) -> list[tuple[str, float, float]]:
    """(column, median in the slow scans, median in the others) for each column both have."""
    out = []
    for c in columns:
        a, b = ([s[c] for s in rows if s.get(c) is not None] for rows in (slow, rest))
        if a and b:
            out.append((c, median(a), median(b)))
    return out


def build(rec: dict[str, Any], out: Path) -> Path:
    stages, columns = rec["stages"], rec["scans"]["columns"]
    scans = [dict(zip(columns, r)) for r in rec["scans"]["rows"]]
    mission = rec["kind"] == "mission"
    pieces = [p for p in PIECES if p[0] in columns and any(s[p[0]] is not None for s in scans)]
    key = "total"
    if "total" not in stages:  # rank by the time measured: one stage, or all of an older pipeline's
        key = "sum"
        for s in scans:
            parts = [s.get(k) for k, _, _ in pieces]
            s["sum"] = sum(parts) if parts and None not in parts else None
    slow, rest = split(scans, key)
    alike = common(slow, rest, [c for c in columns if c != "total"])
    grew = max(((a - b, c, a, b) for c, a, b in alike if c in {k for k, _, _ in pieces}), default=None)

    title = "No scan was timed"
    if "total" in stages:
        t = stages["total"]
        title = f"{t['p99']:.0f} ms from scan to steering command at p99; {rec['n_over']} of {t['n']} scans over {SCAN_MS} ms"
    elif stages:
        title = "; ".join(f"{NAMES[k]}: {stages[k]['p99']:.1f} ms at p99" for k, _, _ in pieces if k in stages) or title
    r = Report(out, ID, title, rec["subject"])
    if mission:
        t = stages.get("total")
        r.metric("Total, p99", t["p99"] if t else NOT_MEASURED, "ms" if t else "",
                 f"mean {t['mean']}, max {t['max']}" if t else "this pipeline's commands don't say which scan they come from")
        r.metric(f"Scans over {SCAN_MS} ms", rec["n_over"] if t else NOT_MEASURED, "", f"of {t['n']}" if t else "")
        if t:
            r.metric("Scans without a command of their own", rec["n_no_command"], "", "the next command used a newer scan or an older path")

    timed = [k for k in ("total", *(k for k, _, _ in PIECES), "odom", "ground", "clustering", "fit")
             if k in stages or (mission and k in ("total", "odom"))]
    r.section("Time per stage", "Mean, p99 and max, in milliseconds. " + (
        "The total isn't the sum of the stages: it has the waiting too, and it is from the scan's own time to the first "
        "steering command that used it. The odometry filter runs beside the stages, and its time is per message of it."
        if mission else "This benchmark runs one stage alone, so there is no total. Without the first scan, which also "
        "compiles the code."), None,
        {"columns": ["Stage", "Mean (ms)", "p99 (ms)", "Max (ms)", "Measured"],
         "rows": [[NAMES[k], *((stages[k][s] for s in ("mean", "p99", "max", "n")) if k in stages else [NOT_MEASURED] * 3 + [0])]
                  for k in timed]})

    if slow:
        axis = {"gridcolor": "$line", "zeroline": False}
        lines = [("total", NAMES["total"], "$fg")] if key == "total" else []
        data = [{"type": "scatter", "mode": "markers" if k == "total" else "lines", "name": n, "x": [s["t_s"] for s in scans],
                 "y": [s[k] for s in scans], "line": {"color": c, "width": 1}, "marker": {"color": c, "size": 4}}
                for k, n, c in (*lines, *(p for p in pieces if p[0] not in ("before", "between")))]
        layout = {"xaxis": {**axis, "title": {"text": NAMES["t_s"]}}, "yaxis": {**axis, "title": {"text": "ms"}, "rangemode": "tozero"},
                  "legend": {"orientation": "h", "y": -0.2}, "margin": {"l": 50, "r": 10, "t": 10, "b": 40}}
        if key == "total":
            layout["shapes"] = [{"type": "line", "xref": "paper", "x0": 0, "x1": 1, "y0": SCAN_MS, "y1": SCAN_MS,
                                 "line": {"color": "$bad", "width": 1, "dash": "dash"}}]
        r.section("Every scan", f"The dashed line is {SCAN_MS} ms, when the next scan comes." if key == "total" else "",
                  r.chart("scans", data, layout, 420, {"height": 360}))

        said = ""
        if grew and grew[0] > 0:
            said = f" What grew most is {NAMES[grew[1]][:1].lower() + NAMES[grew[1]][1:]}: {grew[2]:.0f} ms, against {grew[3]:.0f}." \
                if not NAMES[grew[1]].startswith("SLAM") else f" What grew most is SLAM: {grew[2]:.0f} ms, against {grew[3]:.0f}."
        r.section("What the slowest scans had in common",
                  f"The slowest {len(slow)} of {len(slow) + len(rest)} scans against the others, by their medians.{said}", None,
                  {"columns": ["", f"The slowest {len(slow)}", "The others", "Difference"],
                   "rows": [[NAMES[c] + ("" if c in ABOUT else " (ms)"), round(a, 1), round(b, 1), round(a - b, 1)] for c, a, b in alike]})
        bars = [{"type": "bar", "orientation": "h", "name": n, "x": [s[k] for s in slow],
                 "y": [f"{s['t_s']:.1f} s" for s in slow], "marker": {"color": c}} for k, n, c in pieces]
        cols = [c for c in ("t_s", key, *(k for k, _, _ in pieces), *ABOUT[:-1]) if c in slow[0]]
        cols = [c for c in cols if c != "sum" or len(pieces) > 1]
        head = {**{k: f"{n.split(':')[0]} (ms)" for k, n, _ in pieces}, "total": "Total (ms)", "sum": "Stages (ms)", "t_s": "At (s)"}
        r.section("The slowest scans", "Slowest first, by when they came.",
                  r.chart("slowest", bars, {
                      "barmode": "stack", "xaxis": {**axis, "title": {"text": "ms"}},
                      "yaxis": {"autorange": "reversed", "type": "category", "title": {"text": "time into the recording"}},
                      "legend": {"orientation": "h", "y": -0.2}, "margin": {"l": 70, "r": 10, "t": 10, "b": 40}},
                      120 + 26 * len(slow), {"height": 200 + 26 * len(slow)}),
                  {"columns": [head.get(c, NAMES.get(c, c)) for c in cols],
                   "rows": [[None if s[c] is None else round(s[c], 1) for c in cols] for s in slow]})
    return r.write()


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("run", type=Path, help=f"a run's folder, with {INPUT}")
    ap.add_argument("--out", type=Path, required=True, help="the folder to write the report to")
    a = ap.parse_args(argv)
    try:
        print(f"Wrote {build(load(a.run), a.out)}")
    except (ReportError, KeyError, IndexError, TypeError, ValueError) as e:
        print(f"{ID}: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
