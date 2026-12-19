"""A benchmark's own copy of a track, for ``POST /api/track/{name}/load`` with a body.

A benchmark (tools/sim_benchmark/run_mission_benchmark.py) sends the track it means to drive,
the CSV and its ``.env.json``, as its own checkout has them. Loading the file of that name from
this backend's tracks folder instead would drive whatever is there: on a runner that folder is
the PC's main checkout, where a track may be edited by hand (a benchweb job on dev once drove
a locally shifted acceleration.csv and hit its cones).

The copy goes to ``<tracks>/.bench/<stem>-<sha12>.csv`` (and ``.env.json`` beside it, which is
where the sim looks for it), named after the sha256 of what was sent, so the same track is
written once and two jobs' versions never share a file. The tracks folder's own files are not
read or changed. The newest ``KEEP`` copies are kept. Files take the owner of the tracks folder
(this backend runs as root in its container; the folder is a bind mount of a user's checkout).
"""

from __future__ import annotations

import hashlib
import os
from pathlib import Path

DIR = ".bench"
KEEP = 50
MAX_BYTES = 1 << 20  # a CSV or a .env.json; the repository's largest is 26 kB


class TrackCopyError(ValueError):
    pass


def track_sha(csv: str | bytes, env: str | bytes | None) -> str:
    """sha256 of a track as sent: its CSV, a NUL, then its .env.json (empty when it has none)."""
    b = lambda x: x.encode() if isinstance(x, str) else (x or b"")  # noqa: E731
    return hashlib.sha256(b(csv) + b"\0" + b(env)).hexdigest()


def file_sha(csv_path: str | Path) -> str | None:
    """track_sha of a track on disk (its .env.json beside it, if any); None when it's missing."""
    p = Path(csv_path)
    if not p.is_file():
        return None
    env = p.with_name(p.stem + ".env.json")
    return track_sha(p.read_bytes(), env.read_bytes() if env.is_file() else None)


def _own(path: Path, like: Path) -> None:
    try:
        st = like.stat()
        if (path.stat().st_uid, path.stat().st_gid) != (st.st_uid, st.st_gid):
            os.chown(path, st.st_uid, st.st_gid)
    except OSError:
        pass  # not root, or a filesystem without owners: the file stays as written


def _write(path: Path, text: str, like: Path) -> None:
    if path.exists():
        return
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(text)
    os.replace(tmp, path)
    _own(path, like)


def save(tracks_dir: str | Path, name: str, csv: str, env: str | None) -> tuple[str, str]:
    """Write the copy (once) and return (its path relative to tracks_dir, its sha256)."""
    if len(csv.encode()) > MAX_BYTES or (env is not None and len(env.encode()) > MAX_BYTES):
        raise TrackCopyError(f"a track file is over {MAX_BYTES // 1024} kB")
    if not csv.strip():
        raise TrackCopyError("the track's CSV is empty")
    root = Path(tracks_dir)
    sha = track_sha(csv, env)
    d = root / DIR
    if not d.is_dir():
        d.mkdir(parents=True, exist_ok=True)
        _own(d, root)
    stem = f"{Path(name).stem}-{sha[:12]}"
    csv_path = d / f"{stem}.csv"
    if env is not None:
        _write(d / f"{stem}.env.json", env, root)  # before the CSV: a CSV found means both are there
    _write(csv_path, csv, root)
    os.utime(csv_path)  # newest first when pruning
    prune(d)
    return f"{DIR}/{csv_path.name}", sha


def prune(d: Path, keep: int = KEEP) -> None:
    """Remove all but the newest ``keep`` copies (CSV and .env.json)."""
    csvs = sorted(d.glob("*.csv"), key=lambda p: p.stat().st_mtime, reverse=True)
    for p in csvs[keep:]:
        for f in (p, p.with_name(p.stem + ".env.json")):
            try:
                f.unlink()
            except OSError:
                pass
