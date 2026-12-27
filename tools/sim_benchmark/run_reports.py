#!/usr/bin/env python3
"""Make the reports of finished benchmark runs: the scripts under ``reports:`` in bench.yaml.

    python3 tools/sim_benchmark/run_reports.py tools/sim_benchmark/results/sim_bag/<run>
    python3 tools/sim_benchmark/run_reports.py <run A> <run B> --out compared   # side by side
    python3 tools/sim_benchmark/run_reports.py <yours> --compare <the other side> --out compared  # in one chart
    python3 tools/sim_benchmark/run_reports.py bundle.tar.gz --out from-the-benchweb
    python3 tools/sim_benchmark/run_reports.py --list

Looks through the folders (or benchweb results bundles) for runs that have a report's input file,
runs its script on each, and writes ``<out>/<report>/<run>/report.json`` with its figures,
``<out>/reports.json`` (what was made, and what failed) and ``<out>/index.html``, a page to open
here. ``--out`` is ``<first folder>/reports`` unless given.

The benchweb's runner runs this at the end of every benchmark job and uploads the result, so a
report looks the same there and here. A new report is one script and an entry in bench.yaml:
reports/format.py says what it writes. Exit code: 0, or 1 when a report failed.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path, PurePosixPath
from typing import Any

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from launch import manifest as mf  # noqa: E402
from reports import format as rf  # noqa: E402

SKIP = {".git", ".bench", "__pycache__", "reports", "node_modules", "sim_crashes"}
MAX_MEMBER = 64 * 1024 * 1024
TIMEOUT_S = 300


def find_runs(root: Path, name: str) -> list[Path]:
    """The folders under ``root`` that hold ``name``, not looking into code checkouts."""
    out = []
    for here, dirs, files in os.walk(root):
        dirs[:] = sorted(d for d in dirs if d not in SKIP and not d.startswith("bench-dv-stack-")
                         and not (Path(here) / d / ".git").exists())
        if name in files:
            out.append(Path(here))
    return out


def unpack(bundle: Path, into: Path) -> Path:
    """The ``results/`` files of a benchweb bundle (plain files with safe names only)."""
    into.mkdir(parents=True, exist_ok=True)
    with tarfile.open(bundle, "r:*") as t:
        for m in t:
            p = PurePosixPath(m.name)
            if not m.isfile() or m.size > MAX_MEMBER or p.is_absolute() or ".." in p.parts \
                    or "\\" in m.name or ":" in m.name or p.parts[:1] != ("results",):
                continue
            f = t.extractfile(m)
            if f is not None:
                dest = into.joinpath(*p.parts[1:])
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(f.read())
    return into


def slug(text: str) -> str:
    return re.sub(r"[^A-Za-z0-9._-]+", "-", text).strip("-.") or "run"


def make(report: mf.ReportDef, script: Path, runs: list[Path], dest: Path,
         others: list[Path] | None = None) -> str | None:
    """Run one report script; None, or what went wrong."""
    shutil.rmtree(dest, ignore_errors=True)
    dest.mkdir(parents=True)
    try:
        r = subprocess.run([sys.executable, str(script), *map(str, runs), "--out", str(dest),
                            *(["--other", *map(str, others)] if others else [])], capture_output=True,
                           text=True, encoding="utf-8", errors="replace", timeout=TIMEOUT_S,
                           env={**os.environ, "PYTHONIOENCODING": "utf-8"})
        if r.returncode != 0:
            return (r.stderr or r.stdout).strip()[-1500:] or f"exit {r.returncode}"
        doc = rf.check(dest)
        if doc["id"] != report.name:
            return f"report.json says id {doc['id']!r}, bench.yaml says {report.name!r}"
    except subprocess.TimeoutExpired:
        return f"stopped after {TIMEOUT_S} s"
    except (OSError, rf.ReportError) as e:
        return str(e)
    return None


def script_path(m: mf.Manifest, script: str) -> Path:
    """Where a report's script is. bench.yaml names it from the repository's root; Mission Control's
    container has no repository, only tools/ (at /ifssim_tools) with this file in it."""
    path = m.root / script
    parts = Path(script).parts
    if not path.is_file() and parts[:1] == ("tools",):
        return HERE.parent.joinpath(*parts[1:])
    return path


def run(m: mf.Manifest, roots: list[tuple[str, Path]], out: Path, only: list[str] | None = None,
        compare: Path | None = None) -> list[dict[str, Any]]:
    """Every report of the runs under ``roots`` ((name, folder) pairs); what was made, in order. ``compare``:
    the other side, for the reports that take one."""
    made: list[dict[str, Any]] = []
    for name, rep in m.reports.items():
        if only and name not in only:
            continue
        found: list[tuple[str, Path]] = []
        for root_name, root in roots:
            for folder in find_runs(root, rep.input):
                rel = folder.relative_to(root).as_posix()
                label = root_name if rel == "." else f"{root_name}/{rel}" if len(roots) > 1 else rel
                found.append((label, folder))
        jobs = [(label, [folder]) for label, folder in found]
        if rep.runs == "all" and found:
            jobs = [("all", [folder for _, folder in found])]
        others = find_runs(compare, rep.input) if compare and rep.compares else []
        used: set[str] = set()
        for label, folders in jobs:
            s = base = slug(label)
            k = 2
            while s in used:
                s, k = f"{base}-{k}", k + 1
            used.add(s)
            error = make(rep, script_path(m, rep.script), folders, out / name / s, others)
            made.append({"id": name, "run": label, "path": f"{name}/{s}", "error": error})
            print(f"{name}: {label}: " + (f"FAILED: {error}" if error else "ok"), flush=True)
    return made


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folders", nargs="*", type=Path, help="results folders, or .tar.gz results bundles")
    ap.add_argument("--out", type=Path, help="where to write (default: reports/ in the first folder)")
    ap.add_argument("--only", nargs="+", metavar="REPORT", help="only these reports")
    ap.add_argument("--compare", type=Path, metavar="OTHER",
                    help="results folder or bundle of the side it is compared with, for reports that show both together")
    ap.add_argument("--no-page", action="store_true", help="no index.html (the benchweb draws the reports itself)")
    ap.add_argument("--list", action="store_true", help="the reports there are, and what they read")
    a = ap.parse_args(argv)
    for stream in (sys.stdout, sys.stderr):  # a run's name or a script's error can hold any character
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")
    m = mf.load(HERE.parents[1])
    if a.list:
        for r in m.reports.values():
            print(f"{r.name}: {r.title}\n    {r.about}\n    from {', '.join(r.benchmarks)}, runs with {r.input}")
        return 0
    if not a.folders:
        ap.error("give a results folder or a bundle (or --list)")
    unknown = sorted(set(a.only or ()) - set(m.reports))
    if unknown:
        ap.error(f"no report called {', '.join(unknown)} (there are: {', '.join(m.reports)})")
    if a.out is None and not a.folders[0].is_dir():
        ap.error("--out is needed for a bundle")
    out = (a.out or a.folders[0] / "reports").resolve()
    with tempfile.TemporaryDirectory(prefix="reports-") as tmp:
        def opened(f: Path, i: str) -> tuple[str, Path]:
            if f.is_dir():
                return f.resolve().name, f.resolve()
            if f.is_file() and tarfile.is_tarfile(f):
                return f.name.split(".")[0], unpack(f, Path(tmp) / i)
            ap.error(f"{f}: not a folder or a results bundle")

        roots = [opened(f, str(i)) for i, f in enumerate(a.folders)]
        made = run(m, roots, out, a.only, opened(a.compare, "other")[1] if a.compare else None)
    if not made:
        print("No run here has what a report needs.")
        return 0
    (out / "reports.json").write_text(json.dumps({"format": rf.FORMAT, "reports": made}, indent=2), encoding="utf-8")
    good = [out / x["path"] for x in made if not x["error"]]
    if good and not a.no_page:
        print(f"Open {rf.local_page(out, good)}")
    return 1 if any(x["error"] for x in made) else 0


if __name__ == "__main__":
    sys.exit(main())
