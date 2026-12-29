"""The Benchmarks tab's backend (bench_queue.py): queueing into the local queue the
host's worker runs, and reading the queue and the rig's checks back."""

from __future__ import annotations

import json
import time

import pytest

import bench_queue as bq

SPEC = {"name": "accel", "benchmarks": {"missions": {"settings": {"missions": "acceleration"}}}}


@pytest.fixture
def results(tmp_path, monkeypatch):
    monkeypatch.setenv("IFSSIM_BENCHMARK_RESULTS_ROOT", str(tmp_path))
    return tmp_path


def test_local_launch_queues_the_spec_and_says_when_no_worker_runs_it(results):
    out = bq.launch(SPEC, "local", requested_by="Alberto-cd")
    assert not out["worker_running"] and "--work" in out["hint"]
    (j,) = bq.queue()["jobs"]
    assert j["id"] == out["id"] and j["state"] == "queued"
    assert j["requested_by"] == "Alberto-cd" and j["trigger"] == "mission_control"
    assert j["name"] == "accel"
    # the mission benchmark is pointed at this backend, not the web UI's :3000
    assert j["spec"]["benchmarks"]["missions"]["settings"] == {
        "missions": "acceleration",
        "mc_url": "http://127.0.0.1:8000",
    }
    assert "mc_url" not in SPEC["benchmarks"]["missions"]["settings"]  # not changed in place


def test_a_spec_that_names_mission_control_keeps_it(results):
    spec = {"benchmarks": {"missions": {"settings": {"mc_url": "http://10.0.0.5:8000"}}}}
    bq.launch(spec)
    got = bq.queue()["jobs"][0]["spec"]["benchmarks"]["missions"]["settings"]
    assert got["mc_url"] == "http://10.0.0.5:8000"


def test_with_a_worker_running_there_is_no_hint(results):
    bq.localq().heartbeat(results)
    out = bq.launch(SPEC)
    assert out["worker_running"] and out["hint"] is None


def test_bad_launches_are_refused(results):
    with pytest.raises(bq.LaunchError) as e:
        bq.launch(SPEC, "runner")  # a runner target needs the benchweb runner's id
    assert e.value.status_code == 400 and "runner" in str(e.value)
    for bad in ({}, [], {"benchmarks": {}}):
        with pytest.raises(bq.LaunchError):
            bq.launch(bad)
    with pytest.raises(bq.LaunchError):
        bq.launch(SPEC, "cloud")
    assert bq.queue()["jobs"] == []


def test_cancel(results):
    jid = bq.launch(SPEC)["id"]
    assert bq.cancel(jid) == "cancelled"
    assert bq.queue()["jobs"][0]["state"] == "cancelled"
    assert bq.cancel("nope") is None
    assert bq.cancel("../../etc") is None


def test_the_rig_is_unknown_until_checked_and_stale_once_old(results):
    assert bq.rig() == bq.rig() | {"known": False, "stale": True}
    lq = bq.localq()
    path = lq.bench_dir(results) / "rig.json"
    lq.write_json(path, {"id": "bench-pc", "checked_at": time.time(), "parts": {"sim": {"status": "ready"}}})
    # fresh checks count with or without a worker (run_spec.py --rig writes them too)
    r = bq.rig()
    assert r["known"] and not r["stale"] and r["parts"]["sim"]["status"] == "ready"
    lq.write_json(path, {"id": "bench-pc", "checked_at": time.time() - 600, "parts": {}})
    assert bq.rig()["stale"] and "10 min old" in bq.rig()["reason"]


def test_presets_are_the_spec_files_as_json_with_what_they_need():
    got = {p["name"]: p for p in bq.presets()["presets"]}
    names = {p.stem for p in bq.presets_dir().glob("*.yaml")}
    assert set(got) == names and "missions-basic" in names
    basic = got["missions-basic"]
    assert basic["title"] == "missions, basic"
    assert basic["spec"]["benchmarks"]["missions"]["settings"]["missions"] == "all"
    assert basic["needs"] == ["sim", "docker", "pipeline_bench_pc"]
    # the leading comment, without the command lines after it
    assert basic["about"].startswith("The basic complete benchmark")
    assert "run_spec.py" not in basic["about"]


def test_the_checks_come_with_what_they_need():
    got = {c["id"]: c for c in bq.presets()["checks"]}
    assert {"perception", "slam", "planning-control", "before-merge", "season"} <= set(got)
    assert got["perception"]["needs"] == ["sim", "docker", "pipeline_bench_pc"]
    season = {p["name"]: p for p in bq.presets()["presets"]}["missions-extensive"]
    assert got["season"]["spec"] == season["spec"]


def test_a_check_whose_preset_isnt_yaml_says_so(tmp_path, monkeypatch):
    bad = tmp_path / "bad.yaml"
    bad.write_text("name: [\n")
    m = bq.load_manifest()
    monkeypatch.setattr(type(m), "preset", lambda self, name: bad)
    got = {c["id"]: c for c in bq.presets()["checks"]}
    assert "bad.yaml" in got["season"]["error"] and got["season"]["title"] == "Season"
    assert got["perception"]["spec"] and "error" not in got["perception"]


def test_names_follow_the_benchwebs_rule():
    cases = json.loads((bq._bcr._tools_dir() / "ifsbench" / "name_cases.json").read_text(encoding="utf-8"))
    assert cases
    for c in cases:
        assert bq.job_name(c["spec"], c["code"], c.get("check"), c.get("base")) == c["name"], c["why"]


def test_planning_and_control_changed_is_named_by_what_it_drives():
    def spec(**settings):
        return {"benchmarks": {"missions": {"settings": settings}}}

    base = spec(missions="autocross", tracks="a.csv")
    name = lambda s: bq.launch_name(s, {}, "planning-control", base)  # noqa: E731
    assert name(spec(missions="autocross", tracks="b.csv")).startswith("planning control")
    assert name(spec(missions="trackdrive", tracks="a.csv")).startswith("trackdrive")
    assert name(spec(missions="autocross")).startswith("autocross")


def test_a_preset_that_isnt_yaml_says_so(tmp_path, monkeypatch):
    (tmp_path / "good.yaml").write_text("# Fine.\nname: good\nbenchmarks: {missions: {}}\n")
    (tmp_path / "bad.yaml").write_text("name: [\n")
    monkeypatch.setattr(bq, "presets_dir", lambda: tmp_path)
    bad, good = bq.presets()["presets"]
    assert bad["name"] == "bad" and "bad.yaml" in bad["error"]
    assert good["about"] == "Fine." and good["needs"][:2] == ["sim", "docker"]


def test_the_manifest_says_what_a_custom_run_can_set(results):
    bag = results / "capture" / "trackdrive_x_20260101_000000"
    bag.mkdir(parents=True)
    (bag / "metadata.yaml").write_text("rosbag2_bagfile_information: {duration: {nanoseconds: 2000000000}}\n")
    m = bq.manifest()
    assert m["error"] is None
    benches = {b["name"]: b for b in m["benchmarks"]}
    missions = {s["name"]: s for s in benches["missions"]["settings"]}
    assert missions["repeats"]["type"] == "integer" and missions["laps"]["help"]
    assert "mc_url" not in missions  # launch points it at this backend
    assert benches["sim_bag"]["bags"] == "simulator" and "slam" in benches["sim_bag"]["parts"]
    assert "control_node" in benches["missions"]["components"]
    # the bags are where this process sees the results, not bench.yaml's host path
    assert m["bags"]["simulator"] == [
        {"name": bag.name, "duration_s": 2.0, "size_bytes": bag.joinpath("metadata.yaml").stat().st_size, "recorded": None}
    ]
    assert m["missions"] == ["acceleration", "skidpad", "autocross", "trackdrive"]
    assert m["mission_tracks"]["acceleration"] == ["acceleration.csv"]
    assert len(m["mission_tracks"]["autocross"]) >= 1
    assert "characterisation.csv" in m["tracks"]


def test_without_bench_yaml_the_manifest_says_why(results, tmp_path, monkeypatch):
    monkeypatch.setenv("IFSSIM_BENCH_MANIFEST", str(tmp_path / "nope" / "bench.yaml"))
    m = bq.manifest()
    assert "no bench.yaml" in m["error"] and m["benchmarks"] == []
    # and a launch is still queued: the worker checks it when it takes it
    assert bq.launch({"benchmarks": {"drag_race": {}}})["id"]


def test_check_runs_the_workers_validation(results):
    ok = bq.check({"benchmarks": {"missions": {"repeats": 2, "settings": {"missions": "skidpad"}}}})
    assert ok["ok"] and ok["errors"] == [] and ok["jobs"] >= 1
    assert ok["needs"] == ["sim", "docker", "pipeline_bench_pc"]
    bad = bq.check({"benchmarks": {"sim_bag": {"bags": []}, "missions": {"settings": {"laps": "two"}}}})
    assert not bad["ok"] and bad["jobs"] == 0
    assert any("sim_bag.bags" in e for e in bad["errors"])
    assert any("laps" in e for e in bad["errors"])  # every problem at once


def test_a_launch_the_worker_would_refuse_is_refused_now(results):
    with pytest.raises(bq.LaunchError) as e:
        bq.launch({"benchmarks": {"missions": {"settings": {"repeats_typo": 1}}}})
    assert e.value.status_code == 400 and "repeats_typo" in str(e.value)
    assert bq.queue()["jobs"] == []


def test_override_files_come_with_the_presets(tmp_path, monkeypatch):
    od = tmp_path / "specs" / "overrides"
    od.mkdir(parents=True)
    (od / "looser.yaml").write_text("# A looser gate.\npipeline: {cone_detection: {residual_gate_mse: 0.05}}\n")
    (od / "empty.yaml").write_text("name: nothing to override\n")
    monkeypatch.setattr(bq, "presets_dir", lambda: tmp_path / "specs")
    got = {o["name"]: o for o in bq.presets()["overrides"]}
    assert got["looser"] == {
        "name": "looser",
        "about": "A looser gate.",
        "pipeline": {"cone_detection": {"residual_gate_mse": 0.05}},
    }
    assert "no pipeline" in got["empty"]["error"]


def test_stop_worker_asks_the_worker_to_stop(results):
    bq.localq().heartbeat(results)
    out = bq.stop_worker()
    assert out["stopping"] and out["worker"]["stopping"]


def test_check_counts_the_runs_a_person_would(results):
    # skidpad and autocross from missions.yaml, 3 runs per track, the whole thing twice
    defaults = bq._mission_defaults()
    got = bq.check({"benchmarks": {"missions": {"repeats": 2, "settings": {"missions": "skidpad,autocross", "repeats": 3}}}})
    want = sum(len(defaults[m]["tracks"]) * 3 * 2 for m in ("skidpad", "autocross"))
    assert got["ok"] and got["runs"] == want
    assert got["lines"][0] == f"skidpad: {len(defaults['skidpad']['tracks'])} track{'' if len(defaults['skidpad']['tracks']) == 1 else 's'} x 3 x 2"
    # chosen tracks replace each mission's; no missions chosen is all of them
    got = bq.check({"benchmarks": {"missions": {"settings": {"tracks": "a.csv,b.csv"}}}})
    assert got["runs"] == 2 * sum(int(d.get("repeats") or 1) for d in defaults.values())


def test_the_manifest_offers_the_pipeline_repo_and_the_boards(results):
    m = bq.manifest()
    assert m["pipeline_repo"] == "isc-fs/IFS09-DV-PIPELINE"
    assert m["boards"]["firmware"]["ecu"]["repo"] == "isc-fs/IFS08-CE-ECU"
    assert m["boards"]["vhil"]["ecu-ams-udv"] == ["ecu", "ams", "udv"] and "ams" in m["boards"]["hil"]


def test_refs_lists_branches_and_prs_of_known_repos_only(results, monkeypatch):
    calls = []

    def fake(path):
        calls.append(path)
        if path.endswith("/branches?per_page=100"):
            return [{"name": "main"}, {"name": "feat/a"}]
        if "/pulls" in path:
            return [{"number": 88, "title": "Loop closure", "head": {"ref": "feat/a"}, "user": {"login": "x"}}]
        return {"default_branch": "main"}

    monkeypatch.setattr(bq, "_github_get", fake)
    monkeypatch.setattr(bq, "_refs_cache", {})
    got = bq.refs("isc-fs/IFS09-DV-PIPELINE")
    assert got["branches"] == ["feat/a", "main"] and got["default"] == "main"
    assert got["pulls"] == [{"number": 88, "title": "Loop closure", "branch": "feat/a", "author": "x"}]
    n = len(calls)
    bq.refs("isc-fs/IFS09-DV-PIPELINE")
    assert len(calls) == n  # cached
    assert "isn't a repository" in bq.refs("someone/else")["error"] and len(calls) == n


def test_refs_says_so_when_github_doesnt_answer(results, monkeypatch):
    def down(path):
        raise OSError("no network")

    monkeypatch.setattr(bq, "_github_get", down)
    monkeypatch.setattr(bq, "_refs_cache", {})
    got = bq.refs("isc-fs/IFS08-CE-AMS")
    assert "type a branch" in got["error"] and got["branches"] == []


def test_commits_of_a_branch_or_a_pr(results, monkeypatch):
    seen = []

    def fake(path):
        seen.append(path)
        c = lambda sha, msg: {"sha": sha * 40, "commit": {"message": msg, "committer": {"date": "2026-11-12T10:00:00Z"}, "author": {"name": "n"}}, "author": {"login": "x"}}
        return [c("a", "newest\nbody"), c("b", "older")] if "commits?sha=" in path else [c("c", "first"), c("d", "last")]

    monkeypatch.setattr(bq, "_github_get", fake)
    monkeypatch.setattr(bq, "_refs_cache", {})
    got = bq.commits("isc-fs/IFS09-DV-PIPELINE", "feat/a")
    assert [c["sha"] for c in got["commits"]] == ["aaaaaaa", "bbbbbbb"] and got["commits"][0]["message"] == "newest"
    assert "sha=feat%2Fa" in seen[-1]
    pr = bq.commits("isc-fs/IFS09-DV-PIPELINE", "#88")
    assert "pulls/88/commits" in seen[-1] and [c["sha"] for c in pr["commits"]] == ["ddddddd", "ccccccc"]  # newest first


def test_a_finished_local_run_gets_its_results_page(results):
    jid = bq.localq().enqueue(results, {"benchmarks": {"missions": {}}}, requested_by="t", name="x")
    with pytest.raises(bq.LaunchError) as e:
        bq.results_page(jid)
    assert e.value.status_code == 409  # not finished
    bq.localq().set_state(results, jid, state="failed", error="boom")
    got = bq.results_page(jid)
    assert got["file"] == "results.html" and "Sign in" in got["note"]
    assert "Failed: boom" in (results / ".bench" / "queue" / jid / "results.html").read_text()
    for bad in ("none", "../x", ".hidden"):
        with pytest.raises(bq.LaunchError):
            bq.results_page(bad)


def test_the_cards_are_the_benchwebs_tests_and_each_is_a_spec_that_launches(results):
    p = bq.presets()
    assert [c["title"] for c in p["cards"]] == [
        "Autocross", "Trackdrive", "Acceleration", "Skidpad", "Perception", "SLAM and odometry", "Timing"]
    assert p["cards"][0]["spec"]["benchmarks"]["missions"]["settings"]["repeats"] == 3
    assert [b["title"] for b in p["bundles"]] == ["Before a merge", "Before a release"]
    assert all(i["spec"]["benchmarks"] for b in p["bundles"] for i in b["items"])


def test_a_finished_job_has_its_answer_and_runs(results):
    jid = bq.launch(SPEC)["id"]
    bq.localq().set_state(results, jid, state="done")
    run = results / "mission" / "autocross_t" / "abc" / "seed1"
    run.mkdir(parents=True)
    (run / "spec.json").write_text(json.dumps({"batch_id": jid}))
    (run / "results.json").write_text(json.dumps({"race/finished": 1, "race/lap_time_best_s": 24.31, "race/n_doo": 1}))
    (run / "manifest.json").write_text(json.dumps({"code": {"ifssim": {"sha": "3e100af1234", "dirty": True}}}))
    (j,) = bq.queue()["jobs"]
    assert j["answer"] == "1 of 1 runs finished · best lap 24.31 s · cones down 1" and j["squares"] == [True]
    d = bq.job_detail(jid)
    assert d["code"] == "sim 3e100af (uncommitted changes)"
    assert d["runs"] == [{"scenario": "autocross_t", "seed": "1", "finished": True, "outcome": "finished",
                          "best_lap": 24.31, "cones": 1, "folder": "mission/autocross_t/abc/seed1"}]
    for bad in ("nope", "../etc", ".x"):
        with pytest.raises(bq.LaunchError):
            bq.job_detail(bad)


PARAMS_YAML = """control_node:
  ros__parameters:
    v_max: 5.0   # top speed, m/s
    laps: 3
    flag: true
    names: [a, b]
    pid:
      kp: 1.0
cone_detection_node:
  ros__parameters:
    method: dbscan
"""


@pytest.fixture
def pipeline(tmp_path_factory, monkeypatch):
    root = tmp_path_factory.mktemp("pipeline")
    (root / "bringup" / "config").mkdir(parents=True)
    (root / bq.PARAMS).write_text(PARAMS_YAML)
    monkeypatch.setattr(bq, "pipeline_dir", lambda: root)
    return root


def test_parameters_are_the_checkouts_of_the_components_a_test_runs(results, pipeline):
    got = bq.parameters(SPEC)
    assert got["why"] == "" and got["source"] == "this checkout"
    by = {c["id"]: c["params"] for c in got["components"]}
    assert list(by)[:2] == ["cone_detection", "slam_node"] and by["cone_detection"][0]["shown"] == "dbscan"
    v = {r["name"]: r for r in by["control_node"]}
    assert (v["v_max"]["shown"], v["v_max"]["type"], v["v_max"]["help"]) == ("5.0", "float", "top speed, m/s")
    assert v["pid.kp"]["value"] == 1.0 and v["names"]["shown"] == '["a", "b"]' and v["flag"]["shown"] == "true"
    only = {"benchmarks": {"sim_bag": {"only": ["perception"]}}}
    assert [c["id"] for c in bq.parameters(only)["components"]] == ["cone_detection"]


def test_without_the_pipeline_it_says_why(results, monkeypatch, tmp_path):
    monkeypatch.setattr(bq, "pipeline_dir", lambda: tmp_path / "none")
    got = bq.parameters(SPEC)
    assert "can't be read" in got["why"] and all(c["params"] == [] for c in got["components"])


def test_typed_in_values_are_queued_as_the_parameters_type(results, pipeline):
    spec = SPEC | {"pipeline": {"control_node": {"v_max": "6", "laps": "4", "flag": "false", "names": '["c"]'}},
                   "sweep": {"pipeline.control_node.pid.kp": ["1", "2.5"]}}
    jid = bq.launch(spec)["id"]
    got = bq.localq().job(results, jid)["spec"]
    assert got["pipeline"]["control_node"] == {"v_max": 6.0, "laps": 4, "flag": False, "names": ["c"]}
    assert type(got["pipeline"]["control_node"]["v_max"]) is float
    assert got["sweep"]["pipeline.control_node.pid.kp"] == [1.0, 2.5]


@pytest.mark.parametrize("change, said", [({"laps": "x"}, "laps takes a whole number"), ({"v_mx": "1"}, "v_mx isn't a Control")])
def test_a_value_that_doesnt_fit_is_refused(results, pipeline, change, said):
    spec = SPEC | {"pipeline": {"control_node": change}}
    assert said in " ".join(bq.check(spec)["errors"])
    with pytest.raises(bq.LaunchError, match=said):
        bq.launch(spec)


def test_the_cards_come_from_the_file_the_benchweb_reads(results):
    doc = json.loads(bq.cards_file().read_text())
    p = bq.presets()
    shown = [c for c in doc["cards"] if c.get("group") and c.get("type") != "vhil_suite"]
    assert [(c["id"], c["title"], c["sub"]) for c in p["cards"]] == [(c["id"], c["title"], c["sub"]) for c in shown]
    assert [b["title"] for b in p["bundles"]] == [b["title"] for b in doc["bundles"]]
    for item in [c for c in p["cards"]] + [i for b in p["bundles"] for i in b["items"]]:
        if "missions" in item["spec"]["benchmarks"]:  # a replay gets its recording in the form
            assert bq.check(item["spec"])["ok"], (item["title"], bq.check(item["spec"])["errors"])
    merge, release = p["bundles"]
    assert "repeats" not in merge["items"][0]["spec"]["benchmarks"]["missions"]["settings"]
    assert release["items"][0]["spec"]["benchmarks"]["missions"]["settings"]["repeats"] == 3


def test_check_counts_the_runs_of_every_compared_value(pipeline):
    got = bq.check({"benchmarks": {"missions": {"settings": {"missions": "skidpad", "repeats": 3}}},
                             "sweep": {"pipeline.control_node.v_max": ["6", "7"]}})
    assert got["ok"], got
    assert (got["jobs"], got["runs"], got["lines"]) == (2, 6, ["skidpad: 1 track x 3 x 2"])


def missions(name, **settings):
    return {"benchmarks": {"missions": {"settings": {"missions": name, **settings}}}}


def test_a_comparison_with_an_empty_value_is_refused(results, pipeline):
    spec = SPEC | {"sweep": {"pipeline.control_node.v_max": ["6", ""]}}
    assert bq.check(spec)["errors"] == ["v_max: a value is empty."]
    with pytest.raises(bq.LaunchError, match="a value is empty"):
        bq.launch(spec)


def test_changes_are_refused_when_the_values_cant_be_read(results, monkeypatch, tmp_path):
    monkeypatch.setattr(bq, "pipeline_dir", lambda: tmp_path / "none")
    spec = SPEC | {"pipeline": {"control_node": {"v_max": "6"}}}
    assert "can't be read" in bq.check(spec)["errors"][0]
    with pytest.raises(bq.LaunchError, match="can't be read"):
        bq.launch(spec)
    assert bq.check(SPEC)["ok"]  # nothing changed: nothing to read


def test_a_change_of_a_component_no_test_runs_is_not_sent(results, pipeline):
    spec = {"benchmarks": {"sim_bag": {"only": ["perception"]}}, "pipeline": {"control_node": {"v_max": "6"}},
            "sweep": {"pipeline.slam_node.x": ["1", "2"]}}
    got, wrong = bq.typed(spec)
    assert wrong == [] and "pipeline" not in got and "sweep" not in got
    assert spec["pipeline"]  # not changed in place


def test_more_laps_than_the_cars_tell_slam_and_get_longer(results, pipeline):
    (pipeline / bq.PARAMS).write_text(PARAMS_YAML + "slam_node:\n  ros__parameters:\n    laps_to_finish: 10\n")
    spec = missions("trackdrive", laps=22, tracks="a.csv", repeats=8)
    jid = bq.launch(spec)["id"]
    got = bq.localq().job(results, jid)["spec"]
    assert got["pipeline"]["slam_node"] == {"laps_to_finish": 22}
    assert got["benchmarks"]["missions"]["settings"]["timeout_s"] == 2860
    assert got["benchmarks"]["missions"]["timeout_s"] == 22880  # 8 runs of 2860 s are over the 4 h
    # "Launch again" gets the spec without them, and the same again when queued
    again = bq.job_detail(jid)["spec"]
    assert "pipeline" not in again and "timeout_s" not in again["benchmarks"]["missions"]
    assert "timeout_s" not in again["benchmarks"]["missions"]["settings"]
    assert bq.typed(again)[0] == got
    assert bq.typed(missions("trackdrive", laps=10))[0] == missions("trackdrive", laps=10)
