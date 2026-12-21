"""A job's results bundle, and the manifest of what stays on the runner.

The bundle (a .tar.gz, decision B6) carries what the analysis pages need::

    results.json      every run's results.json, keyed by run, and totals (the benchweb indexes its numbers)
    report.json       the run's report, when a benchmark wrote one
    summary.md        a table of the runs
    job.json          the job, the code it ran (commits), the runner, how it ended
    spec.json         the spec as run
    bags.json         what stayed on the runner (bags, big files): ``ifs-runner`` sends them on request
    logs/job.log      the job's log
    maps/             every picture the runs drew
    results/reports/  the benchmark reports (IFSSIM's run_reports.py), shown on the job's page
    results/          the run folders' small files (manifest.json, laps.csv, telemetry.csv, ...)

Bags (rosbag2 folders, .mcap, .db3, .bag) and any file over 20 MiB stay on disk, listed in
bags.json by a name the benchweb asks for.
"""

from __future__ import annotations

import json
import os
import re
import tarfile
import time
from pathlib import Path
from typing import Any

SMALL = 20 * 1024 * 1024
TOTAL = 256 * 1024 * 1024
BAG_SUFFIXES = {".mcap", ".db3", ".bag"}
KEEP_SUFFIXES = {".json", ".xml", ".csv", ".md", ".txt", ".log", ".png", ".svg", ".jpg", ".jpeg", ".html", ".yaml",
                 ".yml", ".tsv"}
PICTURES = {".png", ".svg", ".jpg", ".jpeg"}
SKIP_DIRS = {".git", "__pycache__"}
# run_mission_benchmark.py: mission/<mission>_<track>/<code>/seed<k>
MISSION_RUN = re.compile(r"^mission/([^/]+)/([^/]+)/(seed\d+)$")


def _is_bag_dir(d: Path) -> bool:
    try:
        names = os.listdir(d)
    except OSError:
        return False
    return "metadata.yaml" in names and any(Path(n).suffix in BAG_SUFFIXES for n in names)


def _size(p: Path) -> int:
    if p.is_file():
        return p.stat().st_size
    return sum(f.stat().st_size for f in p.rglob("*") if f.is_file())


def scan(results: Path) -> tuple[list[Path], list[dict[str, Any]]]:
    """(small files for the bundle, bags and big files that stay), paths relative to ``results``."""
    small: list[Path] = []
    bags: list[dict[str, Any]] = []
    total = 0
    if not results.is_dir():
        return small, bags
    for root, dirs, files in os.walk(results):
        here = Path(root)
        keep = []
        for d in sorted(dirs):
            # caches, git checkouts (run_spec's pipeline worktree), and the copy of the pipeline and
            # bridge the benchmark's own stack runs from (bench-dv-stack-*): none of it is a result
            if d in SKIP_DIRS or d.startswith("bench-dv-stack-") or (here / d / ".git").exists():
                continue
            if _is_bag_dir(here / d):
                rel = (here / d).relative_to(results).as_posix()
                bags.append({"name": rel, "path": rel, "kind": "dir", "bytes": _size(here / d)})
            else:
                keep.append(d)
        dirs[:] = keep
        for f in sorted(files):
            p = here / f
            rel = p.relative_to(results)
            try:
                size = p.stat().st_size
            except OSError:
                continue
            if p.suffix in BAG_SUFFIXES or size > SMALL or (p.suffix not in KEEP_SUFFIXES and size > 1024 * 1024):
                bags.append({"name": rel.as_posix(), "path": rel.as_posix(), "kind": "file", "bytes": size})
            elif p.suffix in KEEP_SUFFIXES and total + size <= TOTAL:
                small.append(rel)
                total += size
            elif p.suffix in KEEP_SUFFIXES:
                bags.append({"name": rel.as_posix(), "path": rel.as_posix(), "kind": "file", "bytes": size,
                             "why": "the bundle was full"})
    return small, bags


def run_key(rel_dir: str) -> str:
    """A run's key in results.json: its folder, without the code commit, so the same run on
    other code has the same key."""
    m = MISSION_RUN.match(rel_dir)
    if m:
        return f"mission/{m.group(1)}/{m.group(3)}"
    return rel_dir


def runs(results: Path, small: list[Path]) -> dict[str, dict[str, Any]]:
    out: dict[str, dict[str, Any]] = {}
    for rel in small:
        if rel.name != "results.json" or rel.parent == Path("."):
            continue
        try:
            doc = json.loads((results / rel).read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        key = run_key(rel.parent.as_posix())
        while key in out:
            key += "+"
        man = results / rel.parent / "manifest.json"
        info: dict[str, Any] = {"folder": rel.parent.as_posix(), "results": doc}
        try:
            m = json.loads(man.read_text(encoding="utf-8"))
            info["outcome"] = m.get("outcome")
            info["error"] = m.get("error")
            info["code"] = m.get("code")
        except (OSError, ValueError):
            pass
        out[key] = info
    return out


def summary_md(job: dict[str, Any], state: str, code: dict[str, Any], rs: dict[str, dict[str, Any]],
               bags: list[dict[str, Any]]) -> str:
    lines = [f"# Job {job.get('id')}: {job.get('label') or ''}".rstrip(), "",
             f"State: **{state}**", ""]
    for repo, c in code.items():
        lines.append(f"- {repo}: {c.get('asked')} -> `{(c.get('commit') or '')[:12]}`")
    lines.append("")
    tests = {k: r for k, r in rs.items() if "tests" in (r.get("results") or {}) or "exit_code" in (r.get("results") or {})}
    if tests:  # a test suite's runs (a vhil_suite job)
        lines += ["| Run | Outcome | Tests | Passed | Failed | Errors | Skipped | Time (s) |",
                  "|---|---|---|---|---|---|---|---|"]
        for key, r in tests.items():
            res = r.get("results") or {}
            lines.append(f"| {key} | {r.get('outcome') or ''} | " + " | ".join(
                str(res.get(k, "")) for k in ("tests", "passed", "failures", "errors", "skipped", "duration_s")) + " |")
        rs = {k: r for k, r in rs.items() if k not in tests}
        lines.append("")
    if rs:
        lines += ["| Run | Outcome | Best lap (s) | Total (s) | DOO | Off track |", "|---|---|---|---|---|---|"]
        for key, r in rs.items():
            res = r.get("results") or {}

            def num(k: str) -> str:
                v = res.get(k)
                return f"{v:.3f}" if isinstance(v, float) else ("" if v is None else str(v))
            lines.append(f"| {key} | {r.get('outcome') or ''} | {num('race/lap_time_best_s')} | "
                         f"{num('race/total_time_s')} | {num('race/n_doo')} | {num('race/n_off_track')} |")
    elif not tests:
        lines.append("No run wrote results.")
    if bags:
        lines += ["", f"{len(bags)} bag(s) or big file(s) kept on the runner (bags.json)."]
    return "\n".join(lines) + "\n"


def build(jobdir: Path, job: dict[str, Any], state: str, code: dict[str, Any], extra: dict[str, Any]) -> tuple[Path, list[dict]]:
    """Write ``jobdir/bundle.tar.gz`` and ``jobdir/bags.json``; returns both."""
    results = jobdir / "results"
    small, bags = scan(results)
    rs = runs(results, small)
    finished = sum(1 for r in rs.values() if r.get("outcome") == "finished")
    results_doc = {"runs": {k: r["results"] for k, r in rs.items()},
                   "totals": {"runs": len(rs), "finished": finished}}
    job_doc = {"job": {k: job.get(k) for k in ("id", "type", "label", "requested_by", "created_at")},
               "state": state, "code": code, "runs": {k: {x: r.get(x) for x in ("folder", "outcome", "error", "code")}
                                                     for k, r in rs.items()},
               "bundled_at": time.time(), **extra}
    (jobdir / "bags.json").write_text(json.dumps(bags, indent=2))
    out = jobdir / "bundle.tar.gz"
    tmp = out.with_suffix(".tmp")

    def add_bytes(t: tarfile.TarFile, name: str, data: bytes) -> None:
        info = tarfile.TarInfo(name)
        info.size = len(data)
        info.mtime = int(time.time())
        import io
        t.addfile(info, io.BytesIO(data))

    with tarfile.open(tmp, "w:gz") as t:
        add_bytes(t, "results.json", json.dumps(results_doc, indent=2).encode())
        add_bytes(t, "job.json", json.dumps(job_doc, indent=2, default=str).encode())
        add_bytes(t, "summary.md", summary_md(job, state, code, rs, bags).encode())
        add_bytes(t, "bags.json", json.dumps(bags, indent=2).encode())
        if (jobdir / "spec.json").is_file():
            t.add(jobdir / "spec.json", "spec.json")
        if (jobdir / "job.log").is_file():
            t.add(jobdir / "job.log", "logs/job.log")
        reports = sorted((r for r in small if r.name == "report.json" and r.parts[0] != "reports"), key=lambda r: len(r.parts))
        if reports:
            t.add(results / reports[0], "report.json")
        for rel in small:
            if rel.suffix in PICTURES and rel.parts[0] != "reports":
                t.add(results / rel, "maps/" + rel.as_posix().replace("/", "__"))
            t.add(results / rel, "results/" + rel.as_posix())
    os.replace(tmp, out)
    return out, bags
