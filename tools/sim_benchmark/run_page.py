#!/usr/bin/env python3
"""One HTML page of a local run's results, uploaded or not: the answer first, then laps, maps,
main numbers and the benchmark reports, as the benchweb's result page shows them. It opens with no
internet (the charts' library is written into it).

    python3 tools/sim_benchmark/run_page.py <queue id>

Writes ``<results>/.bench/queue/<id>/results.html`` (and the reports beside it, under ``reports/``).
Mission Control runs it for the sim's "Open results". Standard library only, plus PyYAML for bench.yaml.
"""

from __future__ import annotations

import argparse
import base64
import csv
import json
import math
import sys
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from launch import localq as lq  # noqa: E402
from reports import format as rf  # noqa: E402

PAGE = "results.html"
PATH_STEP_M = 0.5  # a point of the path is kept this far from the last one kept
MAX_PATH_POINTS = 6000
MAX_PICTURE = 2 * 1024 * 1024


def _read(path: Path) -> dict[str, Any]:
    doc = lq.read_json(path)
    return doc if isinstance(doc, dict) else {}


def _rows(path: Path) -> list[dict[str, str]]:
    try:
        with path.open(newline="", encoding="utf-8", errors="replace") as f:
            return list(csv.DictReader(f))
    except OSError:
        return []


def _points(path: Path, keys: tuple[str, ...]) -> list[list[float]]:
    out = []
    for r in _rows(path):
        try:
            out.append([float(r[k]) for k in keys])
        except (KeyError, TypeError, ValueError):
            continue
    return out


def _thin(points: list[list[float]]) -> list[list[float]]:
    """The path for the map: spaced by distance, so corners keep their shape however long the run."""
    kept = points[:1]
    for p in points[1:]:
        if math.dist(p, kept[-1]) >= PATH_STEP_M:
            kept.append(p)
    if len(kept) > MAX_PATH_POINTS:
        step = len(kept) / MAX_PATH_POINTS
        kept = [kept[int(i * step)] for i in range(MAX_PATH_POINTS)]
    if points and points[-1] != kept[-1]:
        kept.append(points[-1])
    return [[round(x, 2), round(y, 2)] for x, y in kept]


def _map(folder: Path, label: str) -> dict[str, Any]:
    path = _thin(_points(folder / "telemetry.csv", ("x", "y")))
    pictures = []
    for p in sorted(folder.rglob("*")):
        if p.suffix.lower() in (".png", ".jpg", ".jpeg", ".svg") and p.is_file() and p.stat().st_size <= MAX_PICTURE:
            ext = p.suffix.lower()[1:]
            mime = {"svg": "svg+xml", "jpg": "jpeg"}.get(ext, ext)
            pictures.append(f"data:image/{mime};base64,{base64.b64encode(p.read_bytes()).decode()}")
    return {"label": label, "cones": _points(folder / "cones.csv", ("x", "y", "color")), "path": path,
            "pictures": pictures}


def _missions(results: Path, folders: list[Path]) -> tuple[list[dict], list[dict]]:
    """(one table per scenario with its maps, every run's numbers)."""
    by: dict[str, list[tuple[Path, dict, dict]]] = {}
    for f in folders:
        rel = f.relative_to(results).parts
        if rel[0] == "mission" and len(rel) == 4:
            by.setdefault(rel[1], []).append((f, _read(f / "results.json"), _read(f / "manifest.json")))
    groups, runs = [], []
    for scenario, seeds in sorted(by.items()):
        rows, maps = [], []
        for folder, n, man in seeds:
            seed = folder.name.removeprefix("seed")
            finished = bool(n.get("race/finished"))
            error = str(man.get("error") or "").split("\n")[0][:160]
            word = "finished" if finished else (man.get("outcome") or "did not finish")
            laps = [t for [t] in _points(folder / "laps.csv", ("time_s",))]
            rows.append([f"seed {seed}", f"{word}: {error}" if error else word, n.get("race/lap_time_best_s"),
                         ", ".join(str(round(t, 3)) for t in laps) or n.get("race/n_laps"), n.get("race/n_doo"),
                         n.get("race/n_off_track"), n.get("race/penalty_s"), n.get("race/total_time_s")])
            maps.append(_map(folder, f"seed {seed}"))
            runs.append({"finished": finished, **n})
        sc = seeds[0][2].get("scenario") or {}
        mission = str(sc.get("event") or scenario.split("_", 1)[0])
        track = (sc.get("track") or {}).get("name") or scenario.split("_", 1)[-1]
        groups.append({"title": f"{mission.capitalize()} · {track}", "maps": maps, "rows": rows,
                       "columns": ["Seed", "Finished", "Best lap (s)", "Laps", "Cones down", "Off course",
                                   "Penalty (s)", "Total (s)"]})
    return groups, runs


def _get(doc: dict, path: str) -> Any:
    for k in path.split("."):
        doc = doc.get(k) if isinstance(doc, dict) else None
    return doc


def _pct(v: Any) -> Any:
    return round(100 * v, 1) if isinstance(v, (int, float)) else None


# a bag benchmark's main numbers: column -> where results.json has it
BAG_NUMBERS = {
    "perception": ("Cone detection", [
        ("Cones per scan", "mean_cones_per_frame"), ("Recall (%)", "gt_metrics.recall"),
        ("Precision (%)", "gt_metrics.precision"), ("Position error (m)", "gt_metrics.mean_match_err_m"),
        ("Time per scan (ms)", "mean_latency_ms"), ("p99 (ms)", "p99_latency_ms")]),
    "slam": ("SLAM", [
        ("Position error (m)", "slam_at_cones.mean_err_m"), ("p95 (m)", "slam_at_cones.p95_err_m"),
        ("True cones", "map.gt_cones"), ("Mapped", "map.matched"), ("False cones", "map.false_positive"),
        ("Scan p99 (ms)", "scan_ms.p99")]),
}


def _bags(results: Path, folders: list[Path]) -> tuple[list[dict], list[tuple[str, bool]]]:
    """(tables of the runs that aren't missions, (benchmark, finished) of each)."""
    tables: dict[str, dict] = {}
    done: list[tuple[str, bool]] = []
    for f in folders:
        if f.relative_to(results).parts[0] == "mission":
            continue
        for name, b in (_read(f / "session.json").get("benchmarks") or {}).items():
            done.append((name, b.get("status") == "finished"))
        for path in sorted(f.rglob("results.json")):
            d = _read(path)
            module = str(d.get("module") or "")
            if module in BAG_NUMBERS:
                title, cols = BAG_NUMBERS[module]
                values = [_pct(_get(d, k)) if "(%)" in c else _get(d, k) for c, k in cols]
            else:  # a benchmark this page doesn't know: its "area/name" numbers
                flat = {k: v for k, v in d.items() if "/" in k and isinstance(v, (int, float))}
                if not flat:
                    continue
                title, cols = module or f.parent.name, [(k, k) for k in flat]
                values = list(flat.values())
            bag = Path(str(d.get("bag") or f.name)).name
            t = tables.setdefault(title, {"title": title, "columns": ["Bag", *(c for c, _ in cols)],
                                          "rows": [], "maps": []})
            t["rows"].append([bag, *values])
    return list(tables.values()), done


def _verdict(job: dict, runs: list[dict], bags: list[tuple[str, bool]], found: bool) -> tuple[str, str]:
    state = job.get("state")
    error = str((job.get("status") or {}).get("error") or "").split("\n")[0]
    parts, level = [], "ok"
    if runs:
        ok = sum(r["finished"] for r in runs)
        parts.append(f"{ok} of {len(runs)} runs finished")
        best = [r["race/lap_time_best_s"] for r in runs if r.get("race/lap_time_best_s")]
        if best:
            parts.append(f"best lap {round(min(best), 3)} s")
        parts.append(f"cones down {sum(int(r.get('race/n_doo') or 0) for r in runs)}")
        level = "ok" if ok == len(runs) else "bad"
    for word, want in (("failed", False), ("finished", True)):
        if names := [n for n, ok in bags if ok is want]:
            parts.append(f"{', '.join(names)} {word}")
            level = level if want else "bad"
    if state == "cancelled":
        parts, level = ["Cancelled", *parts], "warn"
    elif state == "failed":
        parts, level = [f"Failed: {error}" if error else "Failed", *parts], "bad"
    elif not found:
        parts, level = ["No results were written"], "bad"
    return " · ".join(parts) or "Finished", level


def _reports(root: Path, results: Path, folders: list[Path], out: Path) -> tuple[list[dict], list[str]]:
    """The benchmark reports of these runs (run_reports.py): (their data, what failed). Kept once all
    are made; while one fails they are made again the next time."""
    listing = out / "reports.json"
    kept = _read(listing).get("reports")
    if kept is None or any(r.get("error") for r in kept):
        import run_reports  # noqa: PLC0415
        from launch import manifest as mf  # noqa: PLC0415

        out.mkdir(parents=True, exist_ok=True)
        roots = [(f.relative_to(results).as_posix(), f) for f in folders]
        made = run_reports.run(mf.load(root), roots, out)
        listing.write_text(json.dumps({"format": rf.FORMAT, "reports": made}, indent=2), encoding="utf-8")
    made = _read(listing).get("reports") or []
    data, failed = [], [f"{r['id']}: {r['error'].splitlines()[-1]}" for r in made if r.get("error")]
    for r in made:
        if not r.get("error"):
            try:
                data += rf.page_data([out / r["path"]])
            except (OSError, ValueError) as e:
                failed.append(f"{r['id']}: {e}")
    return data, failed


def _versions(folders: list[Path]) -> list[str]:
    """"sim 3e100af", "pipeline 6d7228e (uncommitted changes)", from the runs' manifests."""
    code = next((c for f in folders if (c := _read(f / "manifest.json").get("code"))), {})
    out = []
    for name, key in (("sim", "ifssim"), ("pipeline", "pipeline")):
        v = code.get(key) or {}
        if v.get("sha"):
            out.append(f"{name} {v['sha'][:7]}" + (" (uncommitted changes)" if v.get("dirty") else ""))
    return out


def facts(results: Path, jid: str) -> dict[str, Any]:
    """The page's answer and each mission run, without drawing the page (Mission Control's job
    page); KeyError when there is no such job."""
    job = lq.job(results, jid)
    if job is None:
        raise KeyError(jid)
    folders = lq.run_folders(results, jid)
    _, runs = _missions(results, folders)
    _, bags = _bags(results, folders)
    verdict, level = _verdict(job, runs, bags, bool(folders))
    out = []
    for f in folders:
        rel = f.relative_to(results)
        if rel.parts[0] != "mission" or len(rel.parts) != 4:
            continue
        n, man = _read(f / "results.json"), _read(f / "manifest.json")
        finished = bool(n.get("race/finished"))
        out.append({"scenario": rel.parts[1], "seed": f.name.removeprefix("seed"), "finished": finished,
                    "outcome": "finished" if finished else str(man.get("outcome") or "did not finish"),
                    "best_lap": n.get("race/lap_time_best_s"), "cones": n.get("race/n_doo"), "folder": rel.as_posix()})
    return {"verdict": verdict, "level": level, "runs": out, "sub": " · ".join(_versions(folders))}


def write(results: Path, jid: str, root: Path) -> Path:
    """``<results>/.bench/queue/<jid>/results.html``; KeyError when there is no such job."""
    job = lq.job(results, jid)
    if job is None:
        raise KeyError(jid)
    qdir = lq.queue_dir(results) / jid
    folders = lq.run_folders(results, jid)
    groups, runs = _missions(results, folders)
    bag_groups, bags = _bags(results, folders)
    reports, failed = _reports(root, results, folders, qdir / "reports") if folders else ([], [])
    verdict, level = _verdict(job, runs, bags, bool(folders))
    sub = [str(job.get("created") or "")[:16].replace("T", " ") + " UTC", *_versions(folders)]
    page = rf.render({"reports": reports, "run": {
        "title": job.get("name") or jid, "verdict": verdict, "level": level, "sub": " · ".join(sub),
        "groups": groups + bag_groups, "failed": failed}})
    out = qdir / PAGE
    tmp = qdir / f".{PAGE}.tmp"
    tmp.write_text(page, encoding="utf-8")
    tmp.replace(out)
    # written by the backend's container: the host's user must be able to replace them
    for p in [out, qdir / "reports", *(qdir / "reports").rglob("*")]:
        if p.exists():
            lq._adopt(p)
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("job", help="the queue id (run_spec.py --status lists them)")
    ap.add_argument("--results", type=Path, default=HERE / "results", help="the results folder")
    a = ap.parse_args(argv)
    try:
        out = write(a.results.resolve(), a.job, HERE.parents[1])
    except KeyError:
        print(f"no queued spec {a.job}", file=sys.stderr)
        return 1
    print(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
