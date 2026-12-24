#!/usr/bin/env python3
"""Report ``cones-gained-lost``: where a detector sees more or fewer cones than another one.

    python3 tools/sim_benchmark/reports/cones_gained_lost.py <perception run> --out <dir> [--other <run>...]

Reads ``perception_cones.json``, which every perception benchmark on a bag with ground truth writes
(perception_metrics.cone_record): each true cone in view of each scan, detected or not. With ``--other``
(the side it is compared with; the run of the same bag is used) it draws both sides, on the scans both
ran. With one run, or when the other side is too old to have the file, it draws that run alone.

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

ID = "cones-gained-lost"
INPUT = "perception_cones.json"
VERSION = 1
BANDS = (("0–10 m", -1.0, 10.0), ("10–20 m", 10.0, 20.0), ("beyond 20 m", 20.0, math.inf))  # as RANGE_BANDS
BIN_M = 2.0
OFTEN = 0.10  # a cone is seen more or less often from this difference in its share of scans
MIN_SCANS = 10  # and only with this many scans in view
COLOURS = {0: "blue", 1: "yellow", 2: "big orange", 3: "orange", 4: "unknown colour"}
NOT_MEASURED = "not measured"
NONE_THERE = f"{NOT_MEASURED}: no true cone that far was scored"

Seen = list[dict[int, tuple[float, bool]]]  # per cone: {time in ms: (distance, detected)}


def load(run: Path) -> dict[str, Any]:
    try:
        rec = json.loads((run / INPUT).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise ReportError(f"{run / INPUT}: {e}") from e
    if not isinstance(rec, dict) or rec.get("version") != VERSION:
        raise ReportError(f"{INPUT} isn't format version {VERSION}, the one this report reads")
    return rec


def _seen(rec: dict[str, Any]) -> Seen:
    ms = [round(t * 1000) for t in rec["t_s"]]
    return [{ms[s]: (r, bool(ok)) for s, r, ok in zip(c["scan"], c["range_m"], c["seen"])} for c in rec["cones"]]


def same_track(a: dict[str, Any], b: dict[str, Any]) -> bool:
    return len(a["cones"]) == len(b["cones"]) and all(
        math.hypot(p["x"] - q["x"], p["y"] - q["y"]) < 0.05 for p, q in zip(a["cones"], b["cones"]))


def recall(seen: Seen, lo: float = -1.0, hi: float = math.inf) -> tuple[float | None, int]:
    """(recall, true cones scored) for the cones over ``lo`` and up to ``hi`` metres away."""
    hits = [ok for c in seen for r, ok in c.values() if lo < r <= hi]
    return (sum(hits) / len(hits) if hits else None), len(hits)


def _pct(v: float | None) -> str:
    return NOT_MEASURED if v is None else f"{v * 100:.1f}%"


def _share(c: dict[int, tuple[float, bool]]) -> float | None:
    return sum(ok for _, ok in c.values()) / len(c) if c else None


def _marks(rec: dict[str, Any], idx: list[int], name: str, colour: str, symbol: str, size: int,
           text: list[str]) -> dict[str, Any]:
    return {"type": "scatter", "mode": "markers", "name": f"{name} ({len(idx)})",
            "x": [rec["cones"][i]["x"] for i in idx], "y": [rec["cones"][i]["y"] for i in idx],
            "text": [text[i] for i in idx], "hoverinfo": "text",
            "marker": {"color": colour, "symbol": symbol, "size": size, "line": {"width": 1.5, "color": colour}}}


def _scored(rec: dict[str, Any]) -> set[int]:
    """The scans with a true cone in view: the ones the benchmark's numbers count."""
    return {round(rec["t_s"][s] * 1000) for c in rec["cones"] for s in c["scan"]}


def _false(rec: dict[str, Any], times: set[int], name: str, colour: str) -> tuple[int, dict[str, Any]]:
    pts = [(x, y) for s, x, y, _ in rec["false"] if round(rec["t_s"][s] * 1000) in times]
    return len(pts), {"type": "scatter", "mode": "markers", "name": f"{name} ({len(pts)})", "visible": "legendonly",
                      "x": [p[0] for p in pts], "y": [p[1] for p in pts], "hoverinfo": "name",
                      "marker": {"color": colour, "symbol": "x-thin", "size": 6, "line": {"width": 1, "color": colour}}}


def _map(rec: dict[str, Any], groups: list[dict[str, Any]]) -> tuple[list[dict], dict]:
    car = [p or [None, None] for p in rec["car"]]
    path = {"type": "scatter", "mode": "lines", "name": "the car's path", "x": [p[0] for p in car],
            "y": [p[1] for p in car], "hoverinfo": "skip", "line": {"color": "$edge", "width": 1.5}}
    axis = {"gridcolor": "$line", "zeroline": False}
    return [path, *groups], {
        "xaxis": {**axis, "title": {"text": "x (m)"}},
        "yaxis": {**axis, "title": {"text": "y (m)"}, "scaleanchor": "x"},
        "legend": {"orientation": "h", "y": -0.15}, "margin": {"l": 50, "r": 10, "t": 10, "b": 40}, "hovermode": "closest"}


def _by_distance(sides: list[tuple[str, str, str, Seen]]) -> tuple[list[dict], dict]:
    data = []
    for name, colour, dash, seen in sides:
        far = max((r for c in seen for r, _ in c.values()), default=0.0)
        far = min(far, 500.0)  # an uploaded record can claim any range; one bin per 2 m of it
        rows = [(k * BIN_M, *recall(seen, k * BIN_M if k else -1.0, (k + 1) * BIN_M))
                for k in range(max(1, math.ceil(far / BIN_M)))]
        rows = [(lo, v, n) for lo, v, n in rows if v is not None]
        data.append({"type": "scatter", "mode": "lines+markers", "name": name, "x": [lo + BIN_M / 2 for lo, _, _ in rows],
                     "y": [round(v * 100, 2) for _, v, _ in rows], "hoverinfo": "text",
                     "text": [f"{name}<br>{lo:g}–{lo + BIN_M:g} m: {v * 100:.1f}% of {n}" for lo, v, n in rows],
                     "line": {"color": colour, "width": 2, "dash": dash}, "marker": {"size": 7}})
    return data, {"xaxis": {"title": {"text": "distance to the cone (m)"}, "gridcolor": "$line", "rangemode": "tozero"},
                  "yaxis": {"title": {"text": "recall (%)"}, "gridcolor": "$line", "range": [0, 103]},
                  "legend": {"orientation": "h", "y": 1.12}, "margin": {"l": 50, "r": 10, "t": 30, "b": 45}}


def _where(rec: dict[str, Any], i: int) -> str:
    c = rec["cones"][i]
    return f"cone {i}, {COLOURS.get(c['color'], '?')}, at ({c['x']:.1f}, {c['y']:.1f})"


def build(mine: dict[str, Any], out: Path, other: dict[str, Any] | None = None, why_alone: str = "") -> Path:
    """Write the report of one record, or of two. ``why_alone``: said when there should have been two."""
    if other is None:
        return _one(mine, out, why_alone)
    if not same_track(mine, other):
        return _one(mine, out, "The other side ran on a different track, so the two can't be put together.")
    a, b = _seen(mine), _seen(other)
    both = [sorted(set(p) & set(q)) for p, q in zip(a, b)]
    a = [{t: p[t] for t in ts} for p, ts in zip(a, both)]
    b = [{t: q[t] for t in ts} for q, ts in zip(b, both)]
    times = {round(t * 1000) for t in mine["t_s"]} & {round(t * 1000) for t in other["t_s"]}
    if not times:
        return _one(mine, out, "The two sides have no scan in common, so they can't be put together.")
    total = sum(map(len, both))
    gained = [sum(p[t][1] and not q[t][1] for t in ts) for p, q, ts in zip(a, b, both)]
    lost = [sum(q[t][1] and not p[t][1] for t in ts) for p, q, ts in zip(a, b, both)]
    groups: dict[str, list[int]] = {k: [] for k in ("same", "none", "more", "less", "only", "gone")}
    text = []
    for i, ts in enumerate(both):
        p, q = _share(a[i]), _share(b[i])
        if p is None or q is None:
            text.append("")
            continue  # never in view
        text.append(f"{_where(mine, i)}<br>in view in {len(ts)} scans<br>yours saw it in {p * 100:.0f}%, "
                    f"the other side in {q * 100:.0f}%<br>gained {gained[i]}, lost {lost[i]}")
        d = p - q
        kind = "none" if not p and not q else "only" if not q else "gone" if not p else \
            "same" if abs(d) < OFTEN or len(ts) < MIN_SCANS else "more" if d > 0 else "less"
        groups[kind].append(i)
    n_only, n_gone = len(groups["only"]), len(groups["gone"])
    r = Report(out, ID, f"Gained {sum(gained)} cone sightings and lost {sum(lost)}, of {total}; "
               f"{n_only} cone{'' if n_only == 1 else 's'} only yours saw, {n_gone} only the other side", mine["bag"])
    for name, lo, hi in (("all distances", -1.0, math.inf), *BANDS):
        (p, n), (q, _) = recall(a, lo, hi), recall(b, lo, hi)
        r.metric(f"Recall, {name}", _pct(p) if n else "–", "", f"the other side: {_pct(q)}" if n else NONE_THERE)
    scored = times & (_scored(mine) | _scored(other))
    fa, ta = _false(mine, scored, "false cones, yours", "$s1")
    fb, tb = _false(other, scored, "false cones, the other side", "$s5")
    if scored:
        r.metric("False cones per scan", round(fa / len(scored), 2), "", f"the other side: {fb / len(scored):.2f}")
    data, layout = _map(mine, [
        _marks(mine, groups["same"], "about the same", "$edge", "circle", 6, text),
        _marks(mine, groups["none"], "neither side saw", "$fg", "circle-open", 9, text),
        _marks(mine, groups["more"], "yours saw more often", "$s1", "triangle-up-open", 11, text),
        _marks(mine, groups["less"], "yours saw less often", "$s5", "triangle-down-open", 11, text),
        _marks(mine, groups["only"], "only yours saw", "$s1", "triangle-up", 14, text),
        _marks(mine, groups["gone"], "only the other side saw", "$s5", "triangle-down", 14, text), ta, tb])
    moved = sorted((i for i in range(len(both)) if gained[i] or lost[i]),
                   key=lambda i: (-abs(gained[i] - lost[i]), -gained[i] - lost[i], i))
    part = "" if len(times) == len(mine["t_s"]) == len(other["t_s"]) else \
        f" The sides ran {len(mine['t_s'])} and {len(other['t_s'])} scans; only the {len(times)} both ran count."
    r.section("Where the cones were gained and lost",
              f"A sighting is one true cone in view of one scan; gained means yours detected it and the other side "
              f"didn't. More or less often means a difference of {OFTEN * 100:.0f} points or more, in {MIN_SCANS} scans "
              "or more. The detector is partly random, so two runs of the same code differ a little too. False cones: "
              "click them in the legend." + part,
              r.chart("map", data, layout, 560, {"height": 460}),
              {"columns": ["Cone", "Colour", "x (m)", "y (m)", "Scans in view", "Yours saw (%)", "Other side saw (%)",
                           "Gained", "Lost"],
               "rows": [[i, COLOURS.get(mine["cones"][i]["color"], "?"), mine["cones"][i]["x"], mine["cones"][i]["y"],
                         len(both[i]), round(_share(a[i]) * 100, 1), round(_share(b[i]) * 100, 1), gained[i], lost[i]]
                        for i in moved]})
    data, layout = _by_distance([("yours", "$s1", "solid", a), ("the other side", "$s5", "dash", b)])
    r.section("Recall by distance", f"In steps of {BIN_M:g} m, on the same scans.",
              r.chart("distance", data, layout, 380, {"height": 320}))
    return r.write()


def _one(rec: dict[str, Any], out: Path, why_alone: str = "") -> Path:
    seen = _seen(rec)
    view = [i for i, c in enumerate(seen) if c]
    share = {i: _share(seen[i]) for i in view}
    never = [i for i in view if not share[i]]
    r = Report(out, ID, f"Saw {len(view) - len(never)} of the {len(view)} cones that came into view, "
               f"in {_pct(recall(seen)[0])} of their scans" if view else "No true cone came into view", rec["bag"])
    for name, lo, hi in (("all distances", -1.0, math.inf), *BANDS):
        v, n = recall(seen, lo, hi)
        r.metric(f"Recall, {name}", _pct(v) if n else "–", "", f"{n} sightings" if n else NONE_THERE)
    scored = _scored(rec)
    n_false, false = _false(rec, scored, "false cones", "$s5")
    if scored:
        r.metric("False cones per scan", round(n_false / len(scored), 2))
    text = [f"{_where(rec, i)}<br>in view in {len(c)} scans, seen in {share[i] * 100:.0f}%" if c else ""
            for i, c in enumerate(seen)]
    data, layout = _map(rec, [
        _marks(rec, [i for i in view if share[i] >= 0.9], "seen in 90% of its scans or more", "$s1", "circle", 7, text),
        _marks(rec, [i for i in view if 0 < share[i] < 0.9], "seen less often", "$s5", "triangle-down-open", 11, text),
        _marks(rec, never, "never seen", "$s5", "triangle-down", 14, text), false])
    r.section("Where the cones were missed", (why_alone + " " if why_alone else "") +
              "Each true cone that came into view, by the share of its scans that detected it. False cones: click them "
              "in the legend.",
              r.chart("map", data, layout, 560, {"height": 460}),
              {"columns": ["Cone", "Colour", "x (m)", "y (m)", "Scans in view", "Seen (%)"],
               "rows": [[i, COLOURS.get(rec["cones"][i]["color"], "?"), rec["cones"][i]["x"], rec["cones"][i]["y"],
                         len(seen[i]), round(share[i] * 100, 1)] for i in sorted(view, key=lambda i: (share[i], i))]})
    data, layout = _by_distance([("this run", "$s1", "solid", seen)])
    r.section("Recall by distance", f"In steps of {BIN_M:g} m.", r.chart("distance", data, layout, 380, {"height": 320}))
    return r.write()


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("run", type=Path, help=f"a perception run's folder, with {INPUT}")
    ap.add_argument("--other", type=Path, nargs="+", default=[], help="the other side's runs; the one of the same bag counts")
    ap.add_argument("--out", type=Path, required=True, help="the folder to write the report to")
    a = ap.parse_args(argv)
    try:
        mine = load(a.run)
        other = next((o for o in map(load, a.other) if o["bag"] == mine["bag"]), None)
        why = "The other side has no run of this bag to compare with." if a.other and other is None else ""
        print(f"Wrote {build(mine, a.out, other, why)}")
    except (ReportError, KeyError, IndexError, TypeError, ValueError) as e:
        print(f"{ID}: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
