#!/usr/bin/env python3
"""Report ``perception-sanity``: what each stage of cone detection did to one LiDAR scan.

    python3 tools/sim_benchmark/reports/perception_sanity.py <perception run folder> --out <dir>

Reads ``perception_sanity.json``, which every perception benchmark records (perception_sanity.py,
one scan through the production detector with each stage's result kept), and draws Sergio Jimenez's
three sanity charts, brought over from IFS-DV-BENCHWEB #5:

* ground removal: ground, the points sent to clustering, and what each filter removed;
* clustering: those points by DBSCAN cluster, each cluster's fate on hover;
* cone fit: one fitted cluster at a time, both templates over its points in 3D, and height against
  distance from each fit's axis.

Nothing is computed here but the drawing: every number is the one in the file. All of it is in the
frame the cone fit runs in (sensor xy origin, the fitted ground plane at z = 0).
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path, PurePosixPath
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from reports.format import SERIES, Report, ReportError  # noqa: E402

ID = "perception-sanity"
INPUT = "perception_sanity.json"
VERSION = 1
ROLES = (  # (role, legend name, colour, marker size, marker shape: roles don't rely on colour alone)
    ("ground", "ground", "$edge", 1.3, "circle"),  # and which method: ground_name()
    ("above", "sent to clustering", "$s1", 2.0, "circle"),
    ("flat", "removed: flat-cell filter", "$s4", 2.2, "square"),
    ("veto", "removed: tall-column veto", "$s5", 2.2, "diamond"),
    ("guard", "removed: DBSCAN guard", "$s2", 2.2, "x"),
)
TEMPLATE = {"small": "$s4", "big": "$s5"}
MAX_FIT_CLUSTERS = 12
# a phone's chart is taller than wide: look from further away, so the scan fits
PHONE = {"height": 460, "scene.camera.eye": {"x": 1.8, "y": 1.8, "z": 1.8}}
LEGEND = {"orientation": "h", "x": 0, "y": 0, "yanchor": "top", "itemsizing": "constant"}


def _axis(title: str) -> dict[str, Any]:
    return {"title": {"text": title}, "gridcolor": "$line", "zerolinecolor": "$line"}


SCENE = {"aspectmode": "data", "xaxis": _axis("x [m]"), "yaxis": _axis("y [m]"), "zaxis": _axis("z above ground [m]")}


def _num(v: Any) -> float | None:
    try:
        v = float(v)
    except (TypeError, ValueError):
        return None
    return v if math.isfinite(v) else None


def _pick(pts: dict[str, list], keep: list[int]) -> dict[str, list]:
    return {k: [pts[k][i] for i in keep] for k in ("x", "y", "z")}


def ground_name(scan: dict) -> str:
    """How the scan's ground was found (records from before ``ground_method`` was kept: RANSAC)."""
    method = str(scan.get("ground_method") or "ransac")
    return "RANSAC" if method == "ransac" else method


# ---------------------------------------------------------------- charts
def ground_removal(rec: dict) -> tuple[list, dict]:
    pts, scan = rec["points"], rec["scan"]
    data = []
    for role, name, colour, size, symbol in ROLES:
        keep = [i for i, r in enumerate(pts["role"]) if r == role]
        if not keep:
            continue
        # the ground is thinned for drawing; its legend counts all of it
        n = int(scan.get("n_ground", len(keep))) if role == "ground" else len(keep)
        if role == "ground":
            name += f" ({ground_name(scan)}{' inliers' if ground_name(scan) == 'RANSAC' else ''})"
        data.append({
            "type": "scatter3d", "mode": "markers", **_pick(pts, keep), "name": f"{name} ({n:,})",
            "marker": {"size": size, "color": colour, "symbol": symbol},
            "hoverinfo": "skip" if role == "ground" else "x+y+z+name",
        })
    return data, {"scene": SCENE, "legend": LEGEND, "margin": {"l": 0, "r": 0, "t": 10, "b": 0}}


def clustering(rec: dict) -> tuple[list, dict]:
    pts = rec["points"]
    info = {c["label"]: c for c in rec["clusters"]}
    by_label: dict[int, list[int]] = {}
    for i, (role, label) in enumerate(zip(pts["role"], pts["cluster"])):
        if role == "above":
            by_label.setdefault(int(label), []).append(i)
    data = []
    for i, label in enumerate(sorted(by_label)):
        keep, noise = by_label[label], label == -1
        name = "DBSCAN noise" if noise else f"cluster {label}"
        data.append({
            "type": "scatter3d", "mode": "markers", **_pick(pts, keep), "name": name,
            "marker": {"size": 1.8 if noise else 2.6, "color": "$edge" if noise else SERIES[i % len(SERIES)]},
            "hovertext": f"{name}<br>{len(keep)} points<br>{info.get(label, {}).get('fate', '')}",
            "hoverinfo": "text", "showlegend": False,
        })
    acc = [c for c in info.values() if c.get("accepted") and _num(c.get("a")) is not None]
    if acc:
        data.append({
            "type": "scatter3d", "mode": "markers", "name": f"accepted cones ({len(acc)}), at ground level",
            "x": [c["a"] for c in acc], "y": [c["b"] for c in acc], "z": [0.0] * len(acc),
            "marker": {"size": 5, "symbol": "diamond", "color": "$title"}, "showlegend": True,
            "hovertext": [f"cone from cluster {c['label']}: {c['fate']}" for c in acc], "hoverinfo": "text",
        })
    return data, {"scene": SCENE, "legend": LEGEND, "margin": {"l": 0, "r": 0, "t": 10, "b": 0}}


def _cone(a: float, b: float, c: float, d: float, n_theta: int = 36, n_z: int = 10) -> dict[str, list]:
    theta = [2.0 * math.pi * i / (n_theta - 1) for i in range(n_theta)]
    zs = [d * i / (n_z - 1) for i in range(n_z)]
    rs = [max(0.0, (d - z) / c) for z in zs]
    return {"x": [[round(a + r * math.cos(t), 4) for t in theta] for r in rs],
            "y": [[round(b + r * math.sin(t), 4) for t in theta] for r in rs],
            "z": [[round(z, 4)] * n_theta for z in zs]}


def fitted_clusters(rec: dict) -> list[dict]:
    """Accepted cones first, nearest first: the ones SLAM consumes."""
    fitted = [c for c in rec["clusters"] if c.get("fitted")]
    fitted.sort(key=lambda c: (not c.get("accepted"), _num(c.get("range_m")) or 1e9))
    return fitted[:MAX_FIT_CLUSTERS]


def cone_fit(rec: dict) -> tuple[list, dict, dict]:
    """The chart, its layout, and the layout changes for a phone (the two halves one over the other)."""
    pts = rec["points"]
    data: list[dict] = []
    spans, notes = [], []
    fitted = fitted_clusters(rec)
    for k, c in enumerate(fitted):
        vis, lo = k == 0, len(data)
        mine = [i for i, (r, lab) in enumerate(zip(pts["role"], pts["cluster"])) if r == "above" and lab == c["label"]]
        used = _pick(pts, [i for i in mine if pts["fit_used"][i]])
        culled = _pick(pts, [i for i in mine if not pts["fit_used"][i]])
        data.append({"type": "scatter3d", "mode": "markers", **used, "name": "points used by the fit",
                     "marker": {"size": 3.5, "color": "$fg"}, "visible": vis})
        data.append({"type": "scatter3d", "mode": "markers", **culled, "name": "culled (below floor margin)",
                     "marker": {"size": 3, "color": "$edge"}, "visible": vis})
        models, r_max = [], 0.0
        for kind in ("small", "big"):
            t = (c.get("templates") or {}).get(kind) or {}
            a, b, cc, d = (_num(t.get(x)) for x in "abcd")
            if a is None or b is None or cc is None or d is None or cc <= 0:
                continue
            chosen = c.get("chosen") == kind and c.get("path") != "collinear"
            models.append((kind, a, b, cc, d, chosen, _num(t.get("rmse_mm"))))
            r_max = max([r_max, d / cc] + [math.hypot(x - a, y - b) for x, y in zip(used["x"], used["y"])])
        own = [_num(c.get(x)) for x in "abcd"]
        if c.get("path") == "collinear" and None not in own and own[2] > 0:
            models.append(("pipeline", *own, True, _num(c.get("rmse_mm"))))
        r_max *= 1.1
        for kind, a, b, cc, d, chosen, rmse in models:
            colour = TEMPLATE.get(kind, "$s1")
            name = f"{kind} template c={cc:.2f} d={d:.2f}: RMSE {rmse:.0f} mm" if rmse is not None else kind
            name += " ← pipeline" if chosen else ""
            data.append({"type": "surface", **_cone(a, b, cc, d), "name": name, "opacity": 0.4 if chosen else 0.16,
                         "showscale": False, "colorscale": [[0, colour], [1, colour]], "hoverinfo": "name",
                         "visible": vis, "showlegend": True})
            r = [round(math.hypot(x - a, y - b), 4) for x, y in zip(used["x"], used["y"])]
            data.append({"type": "scatter", "mode": "markers", "x": r, "y": used["z"], "name": f"points vs {kind} axis",
                         "marker": {"color": colour, "size": 5, "opacity": 0.8,
                                    "symbol": "circle" if kind == "small" else "diamond"},
                         "visible": vis, "showlegend": False})
            data.append({"type": "scatter", "mode": "lines", "x": [0.0, r_max], "y": [d, d - cc * r_max],
                         "name": f"{kind}: z = {d:.2f} − {cc:.2f}·r",
                         "line": {"color": colour, "width": 3 if chosen else 1.5, "dash": "solid" if chosen else "dot"},
                         "visible": vis, "showlegend": False})
        data.append({"type": "scatter", "mode": "lines", "x": [0.0, r_max], "y": [0.0, 0.0], "name": "ground",
                     "line": {"color": "$edge", "dash": "dash", "width": 1}, "visible": vis, "showlegend": False,
                     "hoverinfo": "skip"})
        spans.append((lo, len(data)))
        rng = _num(c.get("range_m"))
        notes.append(f"cluster {c['label']}" + (f" at {rng:.1f} m" if rng is not None else "")
                     + f" · {c.get('fate') or ''}<br>pipeline: {c.get('path', '?')} → {c.get('chosen', '?')}")
    buttons = [{
        "label": f"cluster {c['label']}"
        + (f" · {rng:.1f} m" if (rng := _num(c.get("range_m"))) is not None else "")
        + (" ✓" if c.get("accepted") else ""),
        "method": "update",
        "args": [{"visible": [lo <= i < hi for i in range(len(data))]}, {"annotations[0].text": note}],
    } for c, (lo, hi), note in zip(fitted, spans, notes)]
    layout = {
        "scene": {**SCENE, "domain": {"x": [0.0, 0.55], "y": [0.0, 0.86]}},
        "xaxis": {**_axis("distance from each fit's axis (a, b) [m]"), "domain": [0.63, 1.0], "zeroline": False},
        "yaxis": {**_axis("z above ground [m]"), "domain": [0.08, 0.86], "anchor": "x", "zeroline": False},
        "legend": {**LEGEND, "y": -0.04},
        "margin": {"l": 10, "r": 10, "t": 10, "b": 10},
        "hovermode": "closest",
        "updatemenus": [{"buttons": buttons, "x": 0.0, "y": 1.0, "xanchor": "left", "yanchor": "top",
                         "showactive": False, "bgcolor": "$card", "bordercolor": "$edge", "font": {"color": "$fg"}}],
        "annotations": [{"text": notes[0] if notes else "", "showarrow": False, "xref": "paper", "yref": "paper",
                         "x": 0.25, "y": 1.0, "xanchor": "left", "yanchor": "top", "align": "left"}],
    }
    narrow = {"height": 860, "scene.domain.x": [0, 1], "scene.domain.y": [0.42, 0.84], "xaxis.domain": [0.14, 1],
              "yaxis.domain": [0.08, 0.38], "annotations[0].x": 0, "annotations[0].y": 0.93,
              "annotations[0].font.size": 10}
    return data, layout, narrow


# ---------------------------------------------------------------- the report
def subject(run: Path, scan: dict) -> str:
    """Which bag, from the benchmark's results.json next to the scan, and which of its scans."""
    try:
        bag = json.loads((run / "results.json").read_text(encoding="utf-8")).get("bag") or ""
    except (OSError, ValueError, AttributeError):
        bag = ""
    name = PurePosixPath(str(bag).replace("\\", "/")).name
    return " · ".join(x for x in (name, f"scan {scan.get('index', '?')}") if x)


def build(run: Path, out: Path) -> Path:
    try:
        rec = json.loads((run / INPUT).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise ReportError(f"{run / INPUT}: {e}") from e
    if rec.get("version") != VERSION:
        raise ReportError(f"{INPUT} is format version {rec.get('version')!r}; this report reads version {VERSION}")
    scan, clusters = rec["scan"], rec["clusters"]
    real = [c for c in clusters if c.get("label") != -1]
    n_clusters = int(scan.get("n_clusters", len(real)))
    n_accepted = int(scan.get("n_accepted", sum(bool(c.get("accepted")) for c in real)))
    r = Report(out, ID, f"{n_accepted} of {n_clusters} clusters became cones", subject(run, scan))
    for label, key, unit, note in (
        ("Points in the scan", "n_input", "", "after the range crop"),
        ("Ground points", "n_ground", "", f"removed by {ground_name(scan)}"),
        ("Points clustered", "n_clustered", "", "sent to DBSCAN"),
        ("Cone fits", "n_fitted", "", "clusters that reached the fit"),
        ("Cones accepted", "n_accepted", "", "passed the residual gate"),
        ("Sensor height", "sensor_height_m", "m", "above the fitted ground"),
    ):
        if _num(scan.get(key)) is not None:
            r.metric(label, scan[key], unit, note)
    if not rec["points"]["x"]:
        r.section("The scan is empty", "No point was left after the range crop, so there is nothing to draw.")
        return r.write()

    removed = [f"{n:,} by {w}" for n, w in ((scan.get("n_flat_dropped"), "the flat-cell filter"),
                                           (scan.get("n_vetoed"), "the tall-column veto"),
                                           (scan.get("n_guard_dropped"), "the DBSCAN guard")) if n]
    stride = int(scan.get("ground_stride") or 1)
    data, layout = ground_removal(rec)
    r.section(f"Ground removal left {int(scan.get('n_clustered') or 0):,} points to cluster",
              "The scan in 3D. The ground should lie flat at z = 0, and no cone should be drawn as ground. "
              + (f"Also removed: {', '.join(removed)}. " if removed else "")
              + (f"Ground drawn 1 in {stride}. " if stride > 1 else "") + "Drag to rotate, scroll to zoom.",
              r.chart("ground", data, layout, 560, PHONE))
    data, layout = clustering(rec)
    r.section(f"Clustering found {n_clusters} clusters",
              "The points sent to clustering, a colour per DBSCAN cluster (colours repeat; grey is noise). Hover a "
              "cluster for its fate: accepted, or the gate that dropped it. The table says the same.",
              r.chart("clusters", data, layout, 560, PHONE),
              {"columns": ["Cluster", "Points", "Range (m)", "Height (m)", "What happened"],
               "rows": [["noise" if c["label"] == -1 else c["label"], c.get("n_points"), c.get("range_m"),
                         c.get("height_m"), c.get("fate")] for c in clusters]})
    fitted = [c for c in clusters if c.get("fitted")]
    if not fitted:
        r.section("No cluster reached the cone fit", "Every cluster was dropped before the fit; the table above says why.")
        return r.write()
    shown = fitted_clusters(rec)
    rmse = [v for c in fitted if c.get("accepted") and (v := _num(c.get("rmse_mm"))) is not None]
    data, layout, narrow = cone_fit(rec)
    r.section(f"Accepted cones fit within {max(rmse):.0f} mm RMSE" if rmse else "No cone fit was accepted",
              "One fitted cluster at a time (✓ = accepted), with both cone templates over its points: the pipeline's "
              "choice is the stronger one. The profile shows height against distance from each fit's axis; a good fit "
              "puts the points on its line."
              + (f" Showing {len(shown)} of {len(fitted)} fits, accepted and nearest first."
                 if len(shown) < len(fitted) else ""),
              r.chart("fit", data, layout, 620, narrow))
    return r.write()


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("run", type=Path, help=f"a perception run's folder, with {INPUT}")
    ap.add_argument("--out", type=Path, required=True, help="the folder to write the report to")
    a = ap.parse_args(argv)
    try:
        print(f"Wrote {build(a.run, a.out)}")
    except ReportError as e:
        print(f"perception-sanity: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
