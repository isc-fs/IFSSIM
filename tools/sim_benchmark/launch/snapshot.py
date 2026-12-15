"""``run_spec.py --snapshot``: the working copy as a commit on a hidden ref, for a benchweb job.

Mission Control's backend runs in a container with neither this checkout's git nor the user's
credentials, so the Benchmarks page has the host take the snapshot (tools/ifsbench/snapshot.py,
which needs only the standard library) and write what it did to ``<results>/.bench/snapshot.json``::

    {"id": ..., "state": "running" | "done" | "failed", "login": ..., "started": t, "finished": t,
     "code": {"ifssim": "refs/bench/<login>/<id>@<sha>", "pipeline": ...},
     "records": [the bodies of POST /api/snapshots], "error": ..., "files": n}

The backend reads it back, records the snapshots in the benchweb and puts ``code`` in the job.
"""

from __future__ import annotations

import importlib.util
import json
import sys
import time
from pathlib import Path
from typing import Any

from . import localq as lq

CODE_KEYS = ("ifssim", "pipeline")


def load_lib(tools: Path | None = None) -> Any:
    """tools/ifsbench/snapshot.py by its path: the package's __init__ wants httpx, this doesn't."""
    path = (tools or Path(__file__).resolve().parents[2]) / "ifsbench" / "snapshot.py"
    spec = importlib.util.spec_from_file_location("ifsbench_snapshot", path)
    mod = importlib.util.module_from_spec(spec)
    sys.modules["ifsbench_snapshot"] = mod
    spec.loader.exec_module(mod)
    return mod


def code_of(snap: Any) -> dict[str, str]:
    """The code fields a snapshot fills: its own kind's, and its submodules' (the pipeline in IFSSIM)."""
    code = {snap.kind: snap.code} if snap.kind in CODE_KEYS else {}
    for s in snap.all():
        if s.kind in CODE_KEYS:
            code.setdefault(s.kind, s.code)
    return code


def run(results: Path, repo: Path, login: str, snap_id: str, lib: Any | None = None, push: bool = True) -> dict[str, Any]:
    lib = lib or load_lib()
    path = lq.bench_dir(results) / "snapshot.json"
    doc: dict[str, Any] = {"id": snap_id, "state": "running", "login": login, "started": time.time()}
    lq.write_json(path, doc)
    try:
        snap = lib.take(repo, user=login, push=push)
        doc |= {
            "state": "done",
            "code": code_of(snap),
            "records": [s.record() for s in snap.all()],
            "files": len(snap.files) + sum(len(s.files) for s in snap.submodules.values()),
            "pushed": snap.pushed,
        }
    except lib.SnapshotError as e:
        doc |= {"state": "failed", "error": str(e)}
    except Exception as e:  # noqa: BLE001: the page shows it
        doc |= {"state": "failed", "error": f"{type(e).__name__}: {e}"}
    doc["finished"] = time.time()
    lq.write_json(path, doc)
    return doc


def main(results: Path, repo: Path, login: str, snap_id: str, as_json: bool) -> int:
    doc = run(results, repo, login, snap_id)
    if as_json:
        print(json.dumps({k: v for k, v in doc.items() if k != "records"}, indent=2))
    elif doc["state"] == "done":
        print("snapshot: " + ", ".join(f"{k} {v}" for k, v in doc["code"].items()))
    else:
        print(f"snapshot failed: {doc['error']}", file=sys.stderr)
    return 0 if doc["state"] == "done" else 1


def cli(argv: list[str] | None = None) -> int:
    """``python -m launch.snapshot --user LOGIN [--id ID] [--json]``, from tools/sim_benchmark.

    The same as ``run_spec.py --snapshot`` with the default results folder, but with only the
    standard library: on Windows the page runs it with Windows' own Python and git (which has the
    checkout's line-ending settings, Git LFS and the credentials), not WSL's.
    """
    import argparse  # noqa: PLC0415

    here = Path(__file__).resolve().parents[1]
    ap = argparse.ArgumentParser(prog="python -m launch.snapshot", description=cli.__doc__.splitlines()[0])
    ap.add_argument("--user", required=True, metavar="LOGIN")
    ap.add_argument("--id", default="manual")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--results", type=Path, default=here / "results")
    a = ap.parse_args(argv)
    return main(a.results.resolve(), here.parents[1], a.user, a.id, a.json)


if __name__ == "__main__":
    sys.exit(cli())
