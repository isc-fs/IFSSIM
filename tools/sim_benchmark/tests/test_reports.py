"""Reports: the format, run_reports.py, and the perception sanity report on a tiny recorded scan."""

from __future__ import annotations

import io
import json
import sys
import tarfile
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import run_reports as rr  # noqa: E402
from launch import manifest as mf  # noqa: E402
from launch import schema as sc  # noqa: E402
from reports import format as rf  # noqa: E402
from reports import perception_sanity as ps  # noqa: E402

REPO = Path(__file__).resolve().parents[3]
SMALL = {"a": 5.0, "b": 1.0, "c": 5.16, "d": 0.43, "rmse_mm": 9.0}
BIG = {"a": 5.1, "b": 1.1, "c": 6.45, "d": 0.65, "rmse_mm": 40.0}


def record(**changes) -> dict:
    """A tiny perception_sanity.json, as perception_sanity.py writes it."""
    return {
        "version": 1,
        "scan": {"index": 0, "t_s": 1.0, "n_input": 47, "n_ground": 40, "ground_stride": 20, "n_clustered": 4,
                 "n_flat_dropped": 1, "n_vetoed": 1, "n_guard_dropped": 0, "n_clusters": 2, "n_fitted": 1,
                 "n_accepted": 1, "sensor_height_m": 1.07},
        "points": {
            "x": [1.0, 2.0, 5.0, 5.02, 5.04, 8.0, 3.0, 3.1],
            "y": [0.0, 1.0, 1.0, 1.01, 1.0, -2.0, 0.5, 0.6],
            "z": [0.0, 0.01, 0.2, 0.1, 0.02, 0.9, 1.0, 0.05],
            "role": ["ground", "ground", "above", "above", "above", "above", "veto", "flat"],
            "cluster": [-1, -1, 0, 0, 0, 1, -1, -1],
            "fit_used": [False, False, True, True, False, False, False, False],
        },
        "clusters": [
            {"label": 0, "n_points": 3, "fate": "accepted (small, RMSE 9 mm)", "accepted": True, "fitted": True,
             "range_m": 5.1, "height_m": 0.1, "path": "both templates", "chosen": "small", **SMALL,
             "templates": {"small": SMALL, "big": BIG}},
            {"label": 1, "n_points": 1, "fate": "dropped: 1 pts < min 3", "accepted": False, "fitted": False},
        ],
        **changes,
    }


def run_folder(root: Path, rec: dict | None = None, bag: str = "/bench/results/capture/accel_1") -> Path:
    d = root / "sim_bag" / "accel_1_20261221" / "perception" / "base_20261221"
    d.mkdir(parents=True)
    (d / "perception_sanity.json").write_text(json.dumps(rec or record()))
    (d / "results.json").write_text(json.dumps({"module": "perception", "bag": bag}))
    return d


def figure(out: Path, name: str) -> dict:
    return json.loads((out / "figures" / f"{name}.json").read_text(encoding="utf-8"))


# ---------------------------------------------------------------------------- the sanity report
def test_sanity_report_says_what_the_record_says(tmp_path):
    ps.build(run_folder(tmp_path), tmp_path / "out")
    doc = rf.check(tmp_path / "out")
    assert doc["title"] == "1 of 2 clusters became cones" and doc["subject"] == "accel_1 · scan 0"
    assert {m["label"]: m["value"] for m in doc["metrics"]} == {
        "Points in the scan": 47, "Ground points": 40, "Points clustered": 4, "Cone fits": 1, "Cones accepted": 1,
        "Sensor height": 1.07}
    ground, clusters, fit = doc["sections"]
    assert "1 by the flat-cell filter, 1 by the tall-column veto" in ground["text"] and "1 in 20" in ground["text"]
    assert clusters["table"]["rows"] == [[0, 3, 5.1, 0.1, "accepted (small, RMSE 9 mm)"],
                                         [1, 1, None, None, "dropped: 1 pts < min 3"]]
    assert fit["title"] == "Accepted cones fit within 9 mm RMSE"


def test_ground_chart_draws_every_role_and_counts_all_the_ground(tmp_path):
    ps.build(run_folder(tmp_path), tmp_path / "out")
    g = figure(tmp_path / "out", "ground")
    assert [t["name"] for t in g["data"]] == [
        "ground (RANSAC inliers) (40)", "sent to clustering (4)", "removed: flat-cell filter (1)",
        "removed: tall-column veto (1)"]
    assert sum(len(t["x"]) for t in g["data"]) == 8  # no point of the record is left out


def test_the_report_names_the_ground_method_the_run_used(tmp_path):
    run = run_folder(tmp_path)
    rec = json.loads((run / ps.INPUT).read_text())
    rec["scan"]["ground_method"] = "mrf"
    (run / ps.INPUT).write_text(json.dumps(rec))
    doc = json.loads(ps.build(run, tmp_path / "out").read_text())
    assert next(m["note"] for m in doc["metrics"] if m["label"] == "Ground points") == "removed by mrf"
    assert figure(tmp_path / "out", "ground")["data"][0]["name"] == "ground (mrf) (40)"


def test_cluster_chart_has_each_fate_and_marks_accepted_cones(tmp_path):
    ps.build(run_folder(tmp_path), tmp_path / "out")
    c = figure(tmp_path / "out", "clusters")
    assert c["data"][0]["hovertext"] == "cluster 0<br>3 points<br>accepted (small, RMSE 9 mm)"
    assert c["data"][1]["hovertext"].endswith("dropped: 1 pts < min 3")
    assert c["data"][2]["name"].startswith("accepted cones (1)") and (c["data"][2]["x"], c["data"][2]["y"]) == ([5.0], [1.0])


def test_fit_chart_draws_both_templates_of_fitted_clusters_only(tmp_path):
    ps.build(run_folder(tmp_path), tmp_path / "out")
    f = figure(tmp_path / "out", "fit")
    (menu,) = f["layout"]["updatemenus"]
    assert [b["label"] for b in menu["buttons"]] == ["cluster 0 · 5.1 m ✓"]
    small, big = [t for t in f["data"] if t["type"] == "surface"]
    assert small["name"].endswith("RMSE 9 mm ← pipeline") and "pipeline" not in big["name"]
    # the cone: radius d/c on the ground, a point at height d, on the fitted axis
    assert small["x"][0][0] == pytest.approx(5.0 + 0.43 / 5.16, abs=1e-4) and small["z"][-1][0] == 0.43
    assert small["x"][-1] == [5.0] * 36
    # the profile: the points the fit used, against each fit's own axis, and its line z = d - c r
    pts = [t for t in f["data"] if t["name"] == "points vs big axis"][0]
    assert pts["x"] == [pytest.approx(0.1414, abs=1e-4), pytest.approx(0.1204, abs=1e-4)] and pts["y"] == [0.2, 0.1]
    line = [t for t in f["data"] if t["name"].startswith("small: z")][0]
    assert line["y"][0] == 0.43 and line["y"][1] == pytest.approx(0.43 - 5.16 * line["x"][1])


def test_a_collinear_fit_draws_the_pipelines_own_cone(tmp_path):
    rec = record()
    rec["clusters"][0]["path"] = "collinear"
    data, _, _ = ps.cone_fit(rec)
    names = [t["name"] for t in data if t["type"] == "surface"]
    assert len(names) == 3 and names[2].startswith("pipeline") and [n.endswith("← pipeline") for n in names] == [False, False, True]


def test_an_empty_scan_and_one_without_fits_still_report(tmp_path):
    empty = record(points={k: [] for k in ("x", "y", "z", "role", "cluster", "fit_used")}, clusters=[],
                   scan={"index": 3, "n_input": 0})
    ps.build(run_folder(tmp_path / "a", empty), tmp_path / "a/out")
    assert rf.check(tmp_path / "a/out")["sections"][0]["title"] == "The scan is empty"
    rec = record()
    rec["clusters"] = rec["clusters"][1:]
    ps.build(run_folder(tmp_path / "b", rec), tmp_path / "b/out")
    assert rf.check(tmp_path / "b/out")["sections"][-1]["title"] == "No cluster reached the cone fit"


def test_an_unknown_record_version_is_refused(tmp_path, capsys):
    d = run_folder(tmp_path, record(version=99))
    assert ps.main([str(d), "--out", str(tmp_path / "out")]) == 1
    assert "format version 99" in capsys.readouterr().err


# ---------------------------------------------------------------------------- run_reports.py
def test_run_reports_on_a_results_folder(tmp_path):
    run_folder(tmp_path)
    assert rr.main([str(tmp_path)]) == 0
    out = tmp_path / "reports"
    (made,) = json.loads((out / "reports.json").read_text())["reports"]
    assert made["id"] == "perception-sanity" and made["error"] is None
    assert made["run"] == "sim_bag/accel_1_20261221/perception/base_20261221"
    assert rf.check(out / made["path"])["id"] == "perception-sanity"
    page = (out / "index.html").read_text(encoding="utf-8")
    assert "1 of 2 clusters became cones" in page and "__" not in page.split("<script>")[0]
    assert rr.main([str(tmp_path)]) == 0  # again: its own reports are not taken for runs
    assert len(json.loads((out / "reports.json").read_text())["reports"]) == 1


def test_run_reports_on_a_benchweb_bundle_and_two_runs_side_by_side(tmp_path):
    run_folder(tmp_path / "job")
    b = tmp_path / "bundle.tar.gz"
    with tarfile.open(b, "w:gz") as t:
        t.add(tmp_path / "job", "results")
        for bad in ("results/../../evil.json", "/results/evil.json", "job.json"):
            info = tarfile.TarInfo(bad)
            info.size = 2
            t.addfile(info, io.BytesIO(b"{}"))
    out = tmp_path / "out"
    assert rr.main([str(b), str(tmp_path / "job"), "--out", str(out)]) == 0
    made = json.loads((out / "reports.json").read_text())["reports"]
    assert [m["run"].split("/")[0] for m in made] == ["bundle", "job"] and not any(m["error"] for m in made)
    assert not list(tmp_path.rglob("evil.json"))


def test_a_broken_report_is_named_and_the_rest_still_made(tmp_path, capsys):
    run_folder(tmp_path / "a")
    run_folder(tmp_path / "b", record(version=99))
    assert rr.main([str(tmp_path)]) == 1
    made = json.loads((tmp_path / "reports/reports.json").read_text())["reports"]
    assert [bool(m["error"]) for m in made] == [False, True] and "version 99" in made[1]["error"]
    assert "FAILED" in capsys.readouterr().out


def test_no_run_with_the_input_is_not_an_error(tmp_path):
    assert rr.main([str(tmp_path)]) == 0
    assert not (tmp_path / "reports").exists()


def test_one_report_over_all_the_runs(tmp_path):
    script = tmp_path / "count.py"
    script.write_text("import sys, json, pathlib\nout = pathlib.Path(sys.argv[-1])\n"
                      "(out / 'report.json').write_text(json.dumps({'format': 1, 'id': 'count', "
                      "'title': f'{len(sys.argv) - 3} runs', 'metrics': [], 'sections': []}))\n")
    run_folder(tmp_path / "r/a"), run_folder(tmp_path / "r/b")
    d = mf.ReportDef("count", "Count", str(script), "perception_sanity.json", ("sim_bag",), runs="all")
    m = mf.load(REPO)
    m.reports.clear()
    m.reports["count"] = d
    (made,) = rr.run(m, [("r", tmp_path / "r")], tmp_path / "out")
    assert made["error"] is None and rf.check(tmp_path / "out/count/all")["title"] == "2 runs"


# ---------------------------------------------------------------------------- the format and the manifest
@pytest.mark.parametrize("change, says", [
    ({"format": 2}, "format must be 1"), ({"title": ""}, "title is missing"), ({"sections": "x"}, "must be a list"),
    ({"metrics": [{"label": "x"}]}, "a label and a value"),
    ({"sections": [{"title": "t", "figure": "../../x.json"}]}, "not a figure's file name"),
    ({"sections": [{"title": "t", "figure": "gone.svg"}]}, "is missing"),
    ({"sections": [{"title": "t", "table": {"columns": ["a"], "rows": [[1, 2]]}}]}, "don't fit"),
])
def test_check_refuses_a_bad_report(tmp_path, change, says):
    (tmp_path / "report.json").write_text(json.dumps(
        {"format": 1, "id": "x", "title": "t", "metrics": [], "sections": [], **change}))
    with pytest.raises(rf.ReportError, match=says):
        rf.check(tmp_path)


def test_a_chart_with_nan_is_refused(tmp_path):
    with pytest.raises(ValueError):
        rf.Report(tmp_path, "x", "t").chart("c", [{"y": [float("nan")]}], {})


def test_the_manifest_lists_the_reports_and_the_schema_carries_them():
    m = mf.load(REPO)
    r = m.reports["perception-sanity"]
    assert (REPO / r.script).is_file() and r.input == ps.INPUT and r.name == ps.ID
    (x,) = [x for x in sc.build(m)["x-reports"] if x["id"] == "perception-sanity"]
    assert x["benchmarks"] == ["sim_bag", "car_bag"] and x["title"] and x["about"]


@pytest.mark.parametrize("bad, says", [
    ({"Bad Name": {}}, "lower case"), ({"x": {"title": "t"}}, "script, input, benchmarks is required"),
    ({"x": {"title": "t", "script": "s", "input": "i", "benchmarks": ["nope"]}}, "no benchmark called nope"),
])
def test_the_manifest_refuses_a_bad_report(bad, says):
    with pytest.raises(mf.ManifestError, match=says):
        mf._reports(bad, {"sim_bag": None}, Path("bench.yaml"))
