"""run_page.py: a local run's results in one HTML file that loads nothing from the web."""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HERE))

import run_page  # noqa: E402
from launch import localq as lq  # noqa: E402
from reports import format as rf  # noqa: E402
from test_reports import record  # noqa: E402


def write(path: Path, doc) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(doc if isinstance(doc, str) else json.dumps(doc))


def queued(results: Path, state: str = "done", **st) -> str:
    jid = lq.enqueue(results, {"benchmarks": {"missions": {}}}, requested_by="t", name="my <run>")
    lq.set_state(results, jid, state=state, **st)
    return jid


def seed(results: Path, jid: str, n: int, finished: int, lap: float) -> Path:
    d = results / "mission" / "skidpad_skidpad" / "abc1234" / f"seed{n}"
    write(d / "spec.json", {"batch_id": jid})
    write(d / "results.json", {"race/finished": finished, "race/lap_time_best_s": lap, "race/n_doo": 2})
    write(d / "manifest.json", {"outcome": "finished" if finished else "dnf", "scenario": {"event": "skidpad"},
                                "code": {"pipeline": {"sha": "6d7228e00", "dirty": True}}})
    write(d / "laps.csv", f"lap,time_s\n1,{lap}\n")
    write(d / "cones.csv", "x,y,color\n1,2,0\n")
    write(d / "telemetry.csv", "t,x,y\n0,0,0\n1,1,1\n")
    return d


def data(page: Path) -> dict:
    return json.loads(re.search(r"const D = (\{.*?\}), dark", page.read_text(), re.S).group(1))


def test_mission_run(tmp_path):
    jid = queued(tmp_path)
    seed(tmp_path, jid, 1, 1, 12.5)
    seed(tmp_path, jid, 2, 0, 13.0)
    seed(tmp_path, "another", 3, 1, 1.0)  # another batch's run of the same scenario
    page = run_page.write(tmp_path, jid, HERE.parents[1])
    run = data(page)["run"]
    assert run["verdict"] == "1 of 2 runs finished · best lap 12.5 s · cones down 4"
    assert run["level"] == "bad" and "pipeline 6d7228e (uncommitted changes)" in run["sub"]
    (group,) = run["groups"]
    assert [r[0] for r in group["rows"]] == ["seed 1", "seed 2"] and group["maps"][0]["path"] == [[0, 0], [1, 1]]
    text = page.read_text()
    assert "my \\u003crun>" in text and "default-src 'none'" in text
    assert not re.search(r"<(script|link|img)[^>]+(src|href)=[\"']?https?:", text)


def test_bag_run(tmp_path):
    jid = queued(tmp_path)
    session = tmp_path / "sim_bag" / "lap_1"
    write(session / "spec.json", {"batch_id": jid})
    write(session / "session.json", {"benchmarks": {"perception": {"status": "finished"}, "slam": {"status": "failed"}}})
    write(session / "perception" / "base" / "results.json",
          {"module": "perception", "bag": "/x/lap", "mean_cones_per_frame": 9, "gt_metrics": {"recall": 0.875}})
    write(session / "perception" / "base" / "spec.json", {"batch_id": jid})  # inside the session: not a second run
    assert lq.run_folders(tmp_path, jid) == [session]
    run = data(run_page.write(tmp_path, jid, HERE.parents[1]))["run"]
    assert run["verdict"] == "slam failed · perception finished"
    (group,) = run["groups"]
    assert group["rows"][0][:3] == ["lap", 9, 87.5]


def test_no_results(tmp_path):
    jid = queued(tmp_path, "failed", error="the sim didn't start\nmore")
    run = data(run_page.write(tmp_path, jid, HERE.parents[1]))["run"]
    assert run["verdict"] == "Failed: the sim didn't start" and run["groups"] == []
    with pytest.raises(KeyError):
        run_page.write(tmp_path, "none", HERE.parents[1])


def container(tmp_path: Path) -> Path:
    """Mission Control's container: tools/ at /ifssim_tools and bench.yaml beside it, no repository."""
    root = tmp_path / "container"
    shutil.copytree(HERE, root / "ifssim_tools" / "sim_benchmark",
                    ignore=shutil.ignore_patterns("results", "tests", "__pycache__"))
    shutil.copy(HERE.parents[1] / "bench.yaml", root / "bench.yaml")
    return root


def test_reports_in_the_containers_layout(tmp_path):
    root, results = container(tmp_path), tmp_path / "results"
    jid = queued(results)
    session = results / "sim_bag" / "lap_1"
    write(session / "spec.json", {"batch_id": jid})
    write(session / "perception" / "base" / "perception_sanity.json", record())

    def page() -> dict:
        script = root / "ifssim_tools" / "sim_benchmark" / "run_page.py"
        subprocess.run([sys.executable, str(script), jid, "--results", str(results)], check=True, timeout=60)
        return data(results / ".bench" / "queue" / jid / "results.html")

    got = page()
    assert got["run"]["failed"] == [] and [r["doc"]["id"] for r in got["reports"]] == ["perception-sanity"]


def test_a_failed_report_is_made_again(tmp_path):
    jid = queued(tmp_path)
    run = tmp_path / "sim_bag" / "lap_1"
    write(run / "spec.json", {"batch_id": jid})
    write(run / "perception_sanity.json", "not json yet")
    assert data(run_page.write(tmp_path, jid, HERE.parents[1]))["run"]["failed"]
    write(run / "perception_sanity.json", record())
    got = data(run_page.write(tmp_path, jid, HERE.parents[1]))
    assert got["run"]["failed"] == [] and got["reports"]


@pytest.mark.parametrize("installed", ["window.Plotly={}", None])
def test_chart_library(tmp_path, monkeypatch, installed):
    """Written into the page when there is one; from the web (with its hash) when there is not."""
    monkeypatch.setattr(rf, "installed_plotly", lambda: installed)
    r = rf.Report(tmp_path / "r", "x", "A finding")
    r.section("s", figure=r.chart("c", [], {"images": [{"source": "https://x/y.png"}]}))
    r.write()
    text = rf.local_page(tmp_path, [tmp_path / "r"]).read_text()
    assert "https://x/y.png" not in text
    assert (f"<script>{installed}</script>" in text) if installed else (rf.PLOTLY_SRI in text)


def test_the_path_is_thinned_by_distance():
    # 10 m sampled every 0.1 m, then standing still: a point each 0.5 m, and the end
    got = run_page._thin([[i / 10, 0.0] for i in range(101)] + [[10.0, 0.0]] * 50)
    assert got[0] == [0.0, 0.0] and got[-1] == [10.0, 0.0] and len(got) <= 23
    assert max(b[0] - a[0] for a, b in zip(got, got[1:])) <= 0.61
    long = run_page._thin([[float(i), 0.0] for i in range(20000)])
    assert len(long) == run_page.MAX_PATH_POINTS + 1 and long[-1] == [19999.0, 0.0]
