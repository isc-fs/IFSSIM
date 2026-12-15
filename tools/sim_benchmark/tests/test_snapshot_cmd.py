"""run_spec.py --snapshot: a working copy with changes, as the page's host step takes it."""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

import pytest

TOOLS = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOOLS / "sim_benchmark"))

from launch import snapshot as snap  # noqa: E402


def git(cwd: Path, *args: str) -> str:
    env = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
           "PATH": "/usr/bin:/bin", "HOME": str(cwd)}
    return subprocess.run(["git", *args], cwd=cwd, env=env, check=True, capture_output=True, text=True).stdout.strip()


@pytest.fixture
def repo(tmp_path):
    remote = tmp_path / "remote.git"
    work = tmp_path / "IFSSIM"
    git(tmp_path, "init", "-q", "--bare", str(remote))
    git(tmp_path, "init", "-q", "-b", "dev", str(work))
    (work / "a.txt").write_text("one\n")
    git(work, "add", "a.txt")
    git(work, "commit", "-q", "-m", "first")
    git(work, "remote", "add", "origin", "https://github.com/isc-fs/IFSSIM.git")
    git(work, "config", "remote.origin.pushurl", str(remote))
    (work / "a.txt").write_text("two\n")          # changed, not committed
    (work / "new.txt").write_text("untracked\n")  # untracked
    return work, remote


def test_the_working_copy_goes_to_a_hidden_ref_and_the_result_is_written_for_the_backend(repo, tmp_path):
    work, remote = repo
    results = tmp_path / "results"
    doc = snap.run(results, work, "Alberto-cd", "id1")
    assert doc["state"] == "done" and doc["files"] == 2
    ref, sha = doc["code"]["ifssim"].split("@")
    assert ref.startswith("refs/bench/Alberto-cd/")
    # the remote has the commit, with the uncommitted and untracked files in it
    assert git(remote, "rev-parse", ref) == sha
    assert git(remote, "show", f"{sha}:a.txt") == "two" and git(remote, "show", f"{sha}:new.txt") == "untracked"
    # HEAD, the branch and the working tree are as they were
    assert git(work, "status", "--porcelain").count("\n") == 1  # a.txt modified, new.txt untracked
    on_disk = json.loads((results / ".bench" / "snapshot.json").read_text())
    assert on_disk["id"] == "id1" and on_disk["login"] == "Alberto-cd" and on_disk["records"][0]["repo"] == "isc-fs/IFSSIM"


def test_a_failure_is_written_for_the_page_to_show(repo, tmp_path):
    work, _ = repo
    doc = snap.run(tmp_path / "results", work, "not a login!", "id2")
    assert doc["state"] == "failed" and "GitHub login" in doc["error"]
    assert json.loads((tmp_path / "results" / ".bench" / "snapshot.json").read_text())["state"] == "failed"


def test_the_standard_library_entry_takes_the_same_snapshot(repo, tmp_path, monkeypatch):
    """``python -m launch.snapshot``, what the page runs on Windows (no PyYAML there)."""
    work, remote = repo
    seen = {}
    monkeypatch.setattr(snap, "main", lambda results, root, login, sid, as_json: seen.update(
        results=results, root=root, login=login, id=sid, json=as_json) or 0)
    assert snap.cli(["--user", "Alberto-cd", "--id", "abc", "--json", "--results", str(tmp_path / "r")]) == 0
    assert seen == {"results": (tmp_path / "r").resolve(), "root": TOOLS.parent, "login": "Alberto-cd",
                    "id": "abc", "json": True}
