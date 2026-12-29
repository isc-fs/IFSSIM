"""The Benchmarks page's link to the benchweb (benchweb_link.py), against a fake benchweb:
an httpx MockTransport that answers as IFS-DV-BENCHWEB's API does."""

from __future__ import annotations

import io
import json
import re
import os
import stat
import tarfile
import time
from datetime import datetime, timedelta, timezone

import httpx
import pytest

import bench_queue as bq
import benchweb_link as bw

SPEC = {"name": "accel", "benchmarks": {"missions": {"settings": {"missions": "acceleration"}}}}
URL = "http://127.0.0.1:8060"


def iso(ago_s: float = 0.0) -> str:
    return (datetime.now(timezone.utc) - timedelta(seconds=ago_s)).isoformat()


class FakeBenchweb:
    """Just enough of the benchweb: device flow, runners, jobs, snapshots, imports, bags."""

    def __init__(self):
        self.calls: list[tuple[str, str]] = []
        self.pending = True       # the device code isn't approved yet
        self.runners = [
            {"id": 1, "name": "aa25labiap07", "owner": "Alberto-cd", "owner_id": 7, "online": True, "paused": False,
             "may_launch": True, "offers": ["benchmark"], "busy": None, "queued": 0, "caps_at": iso(10),
             "parts": {"sim": {"status": "ready", "reason": ""}, "docker": {"status": "ready", "reason": ""},
                       "pipeline_bench_pc": {"status": "ready", "reason": ""},
                       "latte_panda": {"status": "absent", "reason": "no LattePanda on this rig"}},
             "job_types": {"benchmark": {"status": "ready", "reason": ""}}, "code": {}},
            {"id": 2, "name": "desk", "owner": "x", "owner_id": 8, "online": False, "paused": False,
             "may_launch": True, "offers": ["benchmark"], "busy": None, "queued": 0, "caps_at": iso(5000), "parts": {},
             "job_types": {}, "code": {}},
        ]
        self.jobs: list[dict] = []
        self.snapshots: list[dict] = []
        self.tracks: dict[str, dict] = {}
        self.imports: list[dict] = []
        self.bags = {"bags": [{"name": "mission/a/seed1/bag", "kind": "dir", "bytes": 10}], "runner_online": True}
        self.bag_tar = b""
        self.page = "<!doctype html>plots"
        self.pages: list[bytes] = []
        self.lose_answer = False  # an import is stored but its answer never arrives

    def __call__(self, req: httpx.Request) -> httpx.Response:
        path = req.url.path
        self.calls.append((req.method, path))
        body = json.loads(req.content) if req.headers.get("content-type", "").startswith("application/json") and req.content else None
        if path == "/auth/device":
            return httpx.Response(200, json={"device_code": "dc", "user_code": "ABCD-1234",
                                             "verification_uri": "https://github.com/login/device",
                                             "expires_in": 900, "interval": 5})
        if path == "/auth/device/token":
            if self.pending:
                return httpx.Response(400, json={"error": "authorization_pending"})
            return httpx.Response(200, json={"access_token": "AT", "refresh_token": "RT",
                                             "user": {"id": 7, "login": "Alberto-cd", "roles": ["member"]}})
        if path == "/auth/logout":
            return httpx.Response(204)
        if req.headers.get("authorization") != "Bearer AT":
            return httpx.Response(401, json={"detail": "sign in first"})
        if path == "/api/web/runners":
            return httpx.Response(200, json=self.runners)
        if path == "/api/runners":
            return httpx.Response(200, json=[{"id": r["id"], "name": r["name"]} for r in self.runners])
        if path == "/api/me":
            return httpx.Response(200, json={"id": 7, "login": "Alberto-cd"})
        if path == "/api/snapshots" and req.method == "POST":
            self.snapshots.append(body)
            return httpx.Response(201, json={"id": len(self.snapshots)})
        if path == "/api/jobs" and req.method == "POST":
            job = {"id": 40 + len(self.jobs), "type": body["type"], "label": body["label"], "spec": body["spec"],
                   "code": body["code"], "state": "queued", "runner_id": body["runner_id"], "requested_by": 7,
                   "created_at": iso(), "cancel_requested": False, "error": None}
            self.jobs.append(job)
            return httpx.Response(201, json=job)
        if path == "/api/checks":
            return httpx.Response(200, json=[
                {"check": "own-1", "name": "my laps", "mine": True, "spec": SPEC},
                {"check": "own-2", "name": "a cart", "mine": False, "spec": {"items": [{"type": "benchmark", "spec": SPEC, "check": "perception"},
                                                                          {"type": "vhil_suite", "spec": {"suite": "smoke"}}]}}])
        if path == "/api/jobs/preview":
            self.previews = [body]
            return httpx.Response(200, json={"expected_s": 90.0, "at_least_s": None, "name": "x"})
        if path == "/api/jobs":
            return httpx.Response(200, json=self.jobs + [
                {"id": 3, "type": "benchmark", "label": "someone else's", "state": "done", "runner_id": 1,
                 "requested_by": 99, "created_at": iso(), "cancel_requested": False, "error": None}])
        if path.endswith("/cancel"):
            job = next((j for j in self.jobs if path == f"/api/jobs/{j['id']}/cancel"), None)
            if job is None:
                return httpx.Response(404, json={"detail": "no such job"})
            job["state"] = "cancelled"
            return httpx.Response(200, json=job)
        if path == "/api/tracks":
            return httpx.Response(200, json=[{"name": n, "author": "ana"} for n in self.tracks])
        if path.startswith("/api/tracks/"):
            name = path.rsplit("/", 1)[1]
            if req.method == "PUT":
                if name in self.tracks and not body["replace"]:
                    return httpx.Response(409, json={"detail": f"{name} is in the library already"})
                self.tracks[name] = body
                return httpx.Response(200, json={"name": name})
            return httpx.Response(200, json={"author": "ana", "drawing": None, "env": None, **self.tracks[name]})
        if path == "/api/web/offline":
            self.pages.append(req.content)
            if not self.page:
                return httpx.Response(404, json={"detail": "Not Found"})
            return httpx.Response(200, text=self.page)
        if path == "/api/imports":
            self.imports.append({"headers": dict(req.headers), "size": len(req.content)})
            if self.lose_answer:
                form = dict(re.findall(rb'name="(label|spec|state)"\r\n\r\n(.*?)\r\n', req.content))
                if not any(r["name"] == "local-Alberto-cd" for r in self.runners):
                    self.runners.append({"id": 9, "name": "local-Alberto-cd"})
                self.jobs.append({"id": 77, "type": "benchmark", "label": form[b"label"].decode(),
                                  "spec": json.loads(form[b"spec"]), "state": form[b"state"].decode(),
                                  "runner_id": 9, "requested_by": 7, "created_at": iso(), "error": None})
                raise httpx.ReadTimeout("no answer", request=req)
            return httpx.Response(201, json={"job": {"id": 77}, "result": {"id": 5}})
        return httpx.Response(404, json={"detail": f"no {path}"})


@pytest.fixture
def web(tmp_path, monkeypatch):
    monkeypatch.setenv("IFSSIM_BENCHMARK_RESULTS_ROOT", str(tmp_path))
    fake = FakeBenchweb()
    monkeypatch.setattr(bw, "TRANSPORT", httpx.MockTransport(fake))
    bw._pending.clear()
    return fake


@pytest.fixture
def signed_in(web, tmp_path):
    web.pending = False
    bw.sign_in_start(URL)
    assert bw.sign_in_poll()["state"] == "signed_in"
    return web


def test_not_signed_in_runners_and_jobs_are_refused(web):
    assert bw.status()["signed_in"] is False
    with pytest.raises(bw.LinkError) as e:
        bw.runners()
    assert e.value.status_code == 401


def test_sign_in_by_device_flow_keeps_the_token_in_an_owner_only_file(web, tmp_path):
    d = bw.sign_in_start(URL)
    assert d["user_code"] == "ABCD-1234" and d["url"] == URL
    assert bw.status()["signing_in"] and bw.status()["user_code"] == "ABCD-1234"
    assert bw.sign_in_poll() == {"state": "pending"}
    web.pending = False
    bw._pending["next_poll"] = 0.0  # the interval has passed
    out = bw.sign_in_poll()
    assert out["state"] == "signed_in" and out["login"] == "Alberto-cd" and out["signed_in"]
    f = tmp_path / ".bench" / "benchweb-session.json"
    if os.name != "nt":  # Windows has no owner-only file modes
        assert stat.S_IMODE(f.stat().st_mode) == 0o600
    doc = json.loads(f.read_text())
    assert doc["access_token"] == "AT" and doc["url"] == URL
    # the page only ever sees who, never the token
    assert "AT" not in json.dumps(bw.status())
    # the address is remembered for the next sign-in
    assert bw.saved_url() == URL
    assert not bw.status()["signing_in"]


def test_the_page_polling_faster_than_the_interval_does_not_reach_github(web):
    """GitHub answers slow_down to a client asking too often, even once the code is approved."""
    bw.sign_in_start(URL)
    for _ in range(5):  # the page asks every few seconds
        assert bw.sign_in_poll() == {"state": "pending"}
    assert [c for c in web.calls if c[1] == "/auth/device/token"].__len__() == 1
    web.pending = False
    assert bw.sign_in_poll() == {"state": "pending"}  # still inside the interval
    bw._pending["next_poll"] = 0.0
    assert bw.sign_in_poll()["state"] == "signed_in"


def test_plain_http_to_another_machine_is_refused(web):
    with pytest.raises(bw.LinkError, match="plain http"):
        bw.sign_in_start("http://benchweb.example.org")


def test_a_denied_or_expired_code_says_so(web):
    bw.sign_in_start(URL)
    web.__class__.__call__  # noqa: B018 (the fake answers every poll the same way)
    transport = httpx.MockTransport(lambda r: httpx.Response(400, json={"error": "access_denied"}))
    bw.TRANSPORT = transport
    out = bw.sign_in_poll()
    assert out["state"] == "failed" and "cancelled" in out["error"]
    assert bw.sign_in_poll()["state"] == "none"


def test_sign_out_forgets_the_session(signed_in, tmp_path):
    out = bw.sign_out()
    assert not out["signed_in"] and not (tmp_path / ".bench" / "benchweb-session.json").exists()
    assert ("POST", "/auth/logout") in signed_in.calls


def test_runners_come_with_their_capabilities_as_rig_parts(signed_in):
    rs = {r["name"]: r for r in bw.runners()["runners"]}
    lab = rs["aa25labiap07"]
    assert lab["known"] and not lab["stale"] and lab["parts"]["latte_panda"]["status"] == "absent"
    assert lab["parts"]["sim"]["status"] == "ready" and lab["may_launch"]
    # the box colours the page draws are the rig's: an offline runner is not trusted
    desk = rs["desk"]
    assert desk["stale"] and not desk["known"] and "offline" in desk["reason"]
    assert [r["name"] for r in bw.runners()["runners"]] == ["aa25labiap07", "desk"]
    # the runner "keep in benchweb" makes takes no jobs: it's not a target
    signed_in.runners.append({"id": 3, "name": "local-Alberto-cd", "online": False, "offers": [], "parts": {}})
    assert "local-Alberto-cd" not in [r["name"] for r in bw.runners()["runners"]]


def test_old_capabilities_are_stale_even_when_online():
    r = {"id": 1, "name": "x", "online": True, "parts": {"sim": {"status": "ready"}}, "caps_at": iso(600)}
    v = bw.runner_view(r)
    assert v["known"] and v["stale"] and "min old" in v["reason"]


def snapshot_doc(login="Alberto-cd", finished=None, state="done"):
    return {"id": "snap1", "state": state, "login": login, "finished": time.time() if finished is None else finished,
            "code": {"ifssim": "refs/bench/Alberto-cd/aaaaaaaaaa@" + "a" * 40,
                     "pipeline": "refs/bench/Alberto-cd/bbbbbbbbbb@" + "b" * 40},
            "records": [{"repo": "isc-fs/IFSSIM", "kind": "ifssim", "ref": "refs/bench/Alberto-cd/aaaaaaaaaa"}]}


def write_snapshot(tmp_path, **kw):
    (tmp_path / ".bench").mkdir(exist_ok=True)
    (tmp_path / ".bench" / "snapshot.json").write_text(json.dumps(snapshot_doc(**kw)))


def test_a_runner_launch_sends_the_working_copy_as_the_jobs_code(signed_in, tmp_path):
    write_snapshot(tmp_path)
    out = bq.launch(SPEC, "runner", name="accel", runner=1, snapshot="snap1")
    assert out["id"] == "bw-40" and out["url"] == f"{URL}/jobs/40" and out["runner"] == "aa25labiap07"
    job = signed_in.jobs[0]
    assert job["type"] == "benchmark" and job["runner_id"] == 1 and job["label"] == "accel"
    assert job["code"]["ifssim"].startswith("refs/bench/Alberto-cd/") and job["code"]["pipeline"].endswith("b" * 40)
    assert job["spec"] == SPEC  # as the page made it: no local mc_url added
    assert signed_in.snapshots and signed_in.snapshots[0]["repo"] == "isc-fs/IFSSIM"


def test_what_the_spec_pins_is_not_replaced_by_the_working_copy(signed_in, tmp_path):
    write_snapshot(tmp_path)
    spec = SPEC | {"code": {"pipeline": "#88"}}
    bq.launch(spec, "runner", runner=1, snapshot="snap1")
    assert list(signed_in.jobs[0]["code"]) == ["ifssim"]


def test_without_a_snapshot_the_runner_uses_its_defaults(signed_in):
    bq.launch(SPEC, "runner", runner=1)
    assert signed_in.jobs[0]["code"] == {}


@pytest.mark.parametrize("doc, why", [
    (None, "wasn't snapshotted"),
    ({"state": "failed", "error": "git push said no"}, "git push said no"),
    ({"finished": 1.0}, "old"),
    ({"login": "somebody-else"}, "somebody-else"),
])
def test_a_missing_failed_old_or_foreign_snapshot_stops_the_launch(signed_in, tmp_path, doc, why):
    if doc is not None:
        write_snapshot(tmp_path, **{k: v for k, v in doc.items() if k in ("login", "finished", "state")})
        if "error" in doc:
            f = tmp_path / ".bench" / "snapshot.json"
            f.write_text(json.dumps(snapshot_doc(state="failed") | {"error": doc["error"]}))
    with pytest.raises(bq.LaunchError, match=why):
        bq.launch(SPEC, "runner", runner=1, snapshot="snap1")
    assert signed_in.jobs == []


def test_the_snapshot_must_be_the_one_asked_for(signed_in, tmp_path):
    write_snapshot(tmp_path)
    with pytest.raises(bq.LaunchError, match="wasn't snapshotted"):
        bq.launch(SPEC, "runner", runner=1, snapshot="another")


def test_bad_runner_launches_are_refused(signed_in):
    with pytest.raises(bq.LaunchError, match="runner"):
        bq.launch(SPEC, "runner")
    with pytest.raises(bq.LaunchError) as e:
        bq.launch(SPEC, "runner", runner=9)
    assert e.value.status_code == 404


def test_saved_presets_of_one_test_an_estimate_and_the_check(signed_in):
    got = bw.own_checks()["checks"]
    assert [c["id"] for c in got][0] == "own-1" and "spec" in got[0]
    assert got[1]["items"] == [{"spec": SPEC, "check": "perception"}]  # a saved cart: its tests, no vHIL suite
    assert bw.estimate(SPEC, 1, "perception") == {"expected_s": 90.0, "at_least_s": None}
    assert signed_in.previews[0]["check"] == "perception" and signed_in.jobs == []  # nothing queued
    bq.launch(SPEC, "runner", runner=1, check="perception")
    assert signed_in.jobs[0]["label"] == "accel"


def test_the_queue_has_the_local_and_the_benchweb_jobs_together(signed_in, tmp_path):
    local = bq.launch(SPEC, "local", requested_by="me")["id"]
    bq.launch(SPEC, "runner", runner=1)
    q = bq.queue()
    ids = [j["id"] for j in q["jobs"]]
    assert set(ids) == {local, "bw-40"}  # not someone else's job
    remote = next(j for j in q["jobs"] if j["id"] == "bw-40")
    assert remote["state"] == "queued" and remote["target"] == "runner" and remote["runner"] == "aa25labiap07"
    assert remote["url"] == f"{URL}/jobs/40"
    assert q["benchweb"] == {"signed_in": True, "login": "Alberto-cd", "url": URL, "error": None}
    assert next(j for j in q["jobs"] if j["id"] == local)["target"] == "local"


def test_an_uploaded_local_run_is_listed_once(signed_in, tmp_path):
    local = bq.launch(SPEC, "local", requested_by="me")["id"]
    bq.launch(SPEC, "runner", runner=1)  # bw-40, taken here as the local run's upload
    bw.kept_file(tmp_path, local).write_text(json.dumps({"job": 40, "url": f"{URL}/jobs/40"}))
    assert [j["id"] for j in bq.queue()["jobs"]] == [local]


def test_the_queue_without_a_sign_in_is_the_local_one(web):
    bq.launch(SPEC, "local")
    q = bq.queue()
    assert len(q["jobs"]) == 1 and q["benchweb"]["signed_in"] is False


def test_a_benchweb_that_cant_be_reached_leaves_the_local_queue_working(signed_in):
    bq.launch(SPEC, "local")
    bw.TRANSPORT = httpx.MockTransport(lambda r: (_ for _ in ()).throw(httpx.ConnectError("down")))
    q = bq.queue()
    assert len(q["jobs"]) == 1 and "can't reach the benchweb" in q["benchweb"]["error"]


def test_cancelling_a_benchweb_job(signed_in):
    bq.launch(SPEC, "runner", runner=1)
    assert bq.cancel("bw-40") == "cancelled"
    assert signed_in.jobs[0]["state"] == "cancelled"
    assert bq.cancel("bw-999") is None


# ------------------------------------------------------------------ keep in benchweb
def finished_local_run(tmp_path, jid="20261215_100000_000000_abcd"):
    seed = tmp_path / "mission" / "acceleration_acceleration" / "8fad22c" / "seed1"
    seed.mkdir(parents=True)
    (seed / "results.json").write_text(json.dumps({"outcome": "finished", "lap_time_s": 11.8}))
    (seed / "manifest.json").write_text(json.dumps({"code": {"ifssim": {"sha": "8fad22c", "branch": "dev", "dirty": False}}}))
    (seed / "spec.json").write_text(json.dumps({"batch_id": jid, "benchmark": "missions"}))
    (seed / "laps.csv").write_text("lap,time\n1,11.8\n")
    other = tmp_path / "mission" / "skidpad_skidpad" / "8fad22c" / "seed1"
    other.mkdir(parents=True)
    (other / "results.json").write_text("{}")
    (other / "spec.json").write_text(json.dumps({"batch_id": "another"}))
    return jid


def test_keeping_a_local_run_uploads_its_runs_as_a_bundle(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local", requested_by="me", keep=True)["id"]
    run = finished_local_run(tmp_path, jid)
    bq.localq().set_state(tmp_path, jid, state="done")
    job = bq.localq().job(tmp_path, jid)
    assert job["keep_in_benchweb"] is True
    assert [p.parent.parent.name for p in bq.localq().run_folders(tmp_path, run)] == ["acceleration_acceleration"]
    out = bw.keep(jid, job)
    assert out["job"] == 77 and out["url"] == f"{URL}/jobs/77"
    assert len(signed_in.imports) == 1
    # a second call says where it is and uploads nothing
    assert bw.keep(jid, job)["job"] == 77 and len(signed_in.imports) == 1


def test_the_bundle_is_the_runners_own_layout(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local")["id"]
    finished_local_run(tmp_path, jid)
    out, _bags = bw.build_bundle(tmp_path, jid, bq.localq().job(tmp_path, jid), tmp_path / "x")
    with tarfile.open(out) as t:
        names = set(t.getnames())
        results = json.load(t.extractfile("results.json"))
    assert {"results.json", "job.json", "spec.json", "summary.md"} <= names
    assert "results/mission/acceleration_acceleration/8fad22c/seed1/laps.csv" in names
    assert not any("skidpad" in n for n in names)  # only this batch's runs
    assert results["totals"]["runs"] == 1


def test_keeping_needs_a_finished_run_with_results(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local")["id"]
    with pytest.raises(bw.LinkError, match="hasn't finished"):
        bw.keep(jid, bq.localq().job(tmp_path, jid))
    bq.localq().set_state(tmp_path, jid, state="done")
    with pytest.raises(bw.LinkError, match="nothing to keep"):
        bw.keep(jid, bq.localq().job(tmp_path, jid))


def test_a_run_that_asked_to_be_kept_uploads_itself_once_finished(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local", keep=True)["id"]
    finished_local_run(tmp_path, jid)
    q = bq.queue()
    assert "benchweb_job" not in q["jobs"][0]  # still queued: nothing yet
    bq.localq().set_state(tmp_path, jid, state="done")
    bq.queue()
    for _ in range(100):
        if not bw._uploading:
            break
        time.sleep(0.05)
    q = bq.queue()
    assert q["jobs"][0]["benchweb_job"] == 77 and q["jobs"][0]["url"] == f"{URL}/jobs/77"
    assert len(signed_in.imports) == 1


def test_a_run_that_did_not_ask_is_not_uploaded(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local")["id"]
    finished_local_run(tmp_path, jid)
    bq.localq().set_state(tmp_path, jid, state="done")
    bq.queue()
    assert signed_in.imports == []


def bag_run(tmp_path, jid):
    session = tmp_path / "sim_bag" / "lap_1"
    run = session / "perception" / "base"
    run.mkdir(parents=True)
    (session / "spec.json").write_text(json.dumps({"batch_id": jid}))
    (session / "session.json").write_text(json.dumps({"benchmarks": {"perception": {"status": "finished"}}}))
    (run / "results.json").write_text(json.dumps({"module": "perception", "mean_cones_per_frame": 9}))
    (session / "copy.mcap").write_bytes(b"x")


def test_a_local_bag_benchmark_uploads(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local")["id"]
    bag_run(tmp_path, jid)
    bq.localq().set_state(tmp_path, jid, state="done")
    out, _bags = bw.build_bundle(tmp_path, jid, bq.localq().job(tmp_path, jid), tmp_path / "x")
    with tarfile.open(out) as t:
        names = set(t.getnames())
    assert "results/sim_bag/lap_1/perception/base/results.json" in names and "results/reports/reports.json" in names
    assert not any(n.endswith(".mcap") for n in names)
    assert bw.keep(jid, bq.localq().job(tmp_path, jid))["job"] == 77


def wait_for_uploads():
    for _ in range(100):
        if not bw._uploading:
            return
        time.sleep(0.05)


def test_an_upload_that_could_not_reach_the_benchweb_is_tried_again(signed_in, tmp_path, monkeypatch):
    jid = bq.launch(SPEC, "local", keep=True)["id"]
    finished_local_run(tmp_path, jid)
    bq.localq().set_state(tmp_path, jid, state="done")
    calls = []

    def offline(j, job):
        calls.append(j)
        raise bw.LinkError("can't reach the benchweb", 502)

    real = bw._upload
    monkeypatch.setattr(bw, "_upload", offline)
    bw.retry_uploads()
    wait_for_uploads()
    bw.retry_uploads()  # not due yet
    wait_for_uploads()
    assert calls == [jid] and bw.keep_state(jid)["retry"]
    monkeypatch.setattr(bw, "_upload", real)
    bw._retry_at[jid] = 0.0  # a minute later
    bw.retry_uploads()
    wait_for_uploads()
    assert len(signed_in.imports) == 1 and bw.keep_state(jid) == {"uploading": False, "error": None, "retry": False}


def test_an_upload_that_was_refused_is_not_repeated(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local", keep=True)["id"]  # it finishes with no results
    bq.localq().set_state(tmp_path, jid, state="failed")
    bw.retry_uploads()
    wait_for_uploads()
    assert "nothing to keep" in bw.keep_state(jid)["error"] and not bw.keep_state(jid)["retry"]
    finished_local_run(tmp_path, jid)
    bw.retry_uploads()
    wait_for_uploads()
    assert signed_in.imports == []


def test_another_persons_run_is_not_uploaded(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local", keep=True)["id"]
    finished_local_run(tmp_path, jid)
    path = bq.localq().queue_dir(tmp_path) / jid / "job.json"
    bq.localq().write_json(path, json.loads(path.read_text()) | {"keep_login": "someone-else"})
    bq.localq().set_state(tmp_path, jid, state="done")
    bw.retry_uploads()
    wait_for_uploads()
    assert signed_in.imports == []


def waiting_run(tmp_path):
    jid = bq.launch(SPEC, "local", keep=True)["id"]
    finished_local_run(tmp_path, jid)
    bq.localq().set_state(tmp_path, jid, state="done")
    return jid


def test_a_stored_upload_whose_answer_was_lost_is_not_sent_again(signed_in, tmp_path):
    jid = waiting_run(tmp_path)
    signed_in.lose_answer = True
    bw.retry_uploads()
    wait_for_uploads()
    assert bw.keep_state(jid)["retry"] and len(signed_in.imports) == 1
    bw._retry_at[jid] = 0.0
    bw.retry_uploads()
    wait_for_uploads()
    assert bq.queue()["jobs"][0]["benchweb_job"] == 77 and len(signed_in.imports) == 1
    assert not (bq.localq().queue_dir(tmp_path) / jid / "upload.json").exists()


def test_failures_back_off_and_stop_but_no_connection_does_not(signed_in, tmp_path, monkeypatch):
    jid = waiting_run(tmp_path)

    def fail(offline):
        def upload(j, job):
            raise bw.LinkError("no", 502, offline)

        monkeypatch.setattr(bw, "_upload", upload)
        bw._retry_at[jid] = 0.0
        bw.retry_uploads()
        wait_for_uploads()

    waits = []
    for _ in range(bw.MAX_TRIES + 2):
        fail(offline=True)
    assert bw.keep_state(jid)["retry"]
    for _ in range(bw.MAX_TRIES):
        fail(offline=False)
        waits.append(bw._retry_at[jid] - time.monotonic())
    assert 100 < waits[1] <= 120 and 200 < waits[2] <= 240 and not bw.keep_state(jid)["retry"]


def test_a_run_queued_while_signed_out_is_never_marked(web, tmp_path):
    jid = bq.launch(SPEC, "local", keep=True)["id"]
    assert "keep_in_benchweb" not in bq.localq().job(tmp_path, jid)


# ------------------------------------------------------------------ Foxglove on a running job
class FakeServe:
    """Stands in for ifsbench's serve_foxglove (tested end to end in IFS-DV-BENCHWEB): listens
    at once, then blocks until stopped, or fails before listening like a job that ended."""

    def __init__(self, fail=None):
        self.fail, self.calls = fail, []

    def __call__(self, client, job, port, on_ready, stop, say):
        self.calls.append((job, port))
        lib = bw._lib()
        if self.fail:
            raise lib.FoxgloveError(self.fail)
        on_ready(f"ws://localhost:{port}")
        say("Foxglove connected (foxglove.sdk.v1)")
        stop.wait(10)
        return lib.FoxgloveStats(job_state="running")


@pytest.fixture
def fox(signed_in, monkeypatch):
    serve = FakeServe()
    monkeypatch.setattr(bw._lib(), "serve_foxglove", serve)
    yield serve
    bw.foxglove_stop()
    bw._fox = None


def test_foxglove_serves_the_job_on_8767_and_the_queue_shows_it(fox):
    bq.launch(SPEC, "runner", runner=1)
    v = bw.foxglove_start("bw-40")
    assert v["state"] == "ready" and v["url"] == "ws://localhost:8767" and fox.calls == [(40, 8767)]
    assert bw.foxglove_start("bw-40")["state"] == "ready" and len(fox.calls) == 1  # the same job: as it is
    remote = next(j for j in bq.queue()["jobs"] if j["id"] == "bw-40")
    assert remote["foxglove"]["url"] == "ws://localhost:8767"
    assert remote["foxglove"]["last"] == "Foxglove connected (foxglove.sdk.v1)"
    assert bw.foxglove_stop()["state"] == "ended"
    assert bw.foxglove_stop() == {"state": "none"}


def test_foxglove_on_another_job_stops_the_first(fox):
    bw.foxglove_start("bw-40")
    first = bw._fox
    bw.foxglove_start("bw-41")
    assert first.stop.is_set() and not first.thread.is_alive()
    assert bw.foxglove_state("bw-41")["state"] == "ready" and bw.foxglove_state("bw-40") is None


def test_foxglove_refusals(signed_in, monkeypatch):
    monkeypatch.setattr(bw._lib(), "serve_foxglove", FakeServe(fail="job 40 is done: Foxglove shows a job while it runs"))
    with pytest.raises(bw.LinkError) as e:
        bw.foxglove_start("bw-40")
    assert e.value.status_code == 409 and "while it runs" in str(e.value)
    assert bw.foxglove_state("bw-40")["state"] == "error"
    with pytest.raises(bw.LinkError) as e:
        bw.foxglove_start("20261215_100000_000000_abcd")  # a local job
    assert e.value.status_code == 404
    bw._fox = None


def test_foxglove_needs_a_sign_in(web):
    with pytest.raises(bw.LinkError) as e:
        bw.foxglove_start("bw-40")
    assert e.value.status_code == 401


# ------------------------------------------------------------------ the track library
BUILTINS = {"skidpad.csv": "skidpad"}


def test_a_track_saved_to_the_library_is_opened_on_another_machine(signed_in, tmp_path):
    here, there = tmp_path / "here", tmp_path / "there"
    here.mkdir()
    (here / "mine.csv").write_text("blue,0,2\n")
    (here / "mine.track.json").write_text("{}")
    bw.library_save("mine", str(here), BUILTINS)
    with pytest.raises(bw.LinkError) as e:
        bw.library_save("mine", str(here), BUILTINS)
    assert e.value.status_code == 409
    assert [t["name"] for t in bw.library()["tracks"]] == ["mine"]

    assert bw.library_open("mine", str(there), BUILTINS)["drawn"]
    assert sorted(p.name for p in there.iterdir()) == ["mine.csv", "mine.track.json"]
    bw.library_open("mine", str(there), BUILTINS)  # the same content: nothing to ask

    (there / "mine.csv").write_text("blue,9,9\n")
    (there / "mine.env.json").write_text("{}")
    with pytest.raises(bw.LinkError) as e:
        bw.library_open("mine", str(there), BUILTINS)
    assert e.value.status_code == 409 and (there / "mine.csv").read_text() == "blue,9,9\n"
    bw.library_open("mine", str(there), BUILTINS, overwrite=True)
    assert (there / "mine.csv").read_text() == "blue,0,2\n" and not (there / "mine.env.json").exists()


@pytest.mark.parametrize("lone", ["mine.track.json", "mine.env.json"])
def test_a_lone_local_drawing_or_surroundings_is_asked_about_too(signed_in, tmp_path, lone):
    signed_in.tracks["mine"] = {"cones": "blue,0,0\n"}
    (tmp_path / lone).write_text("{}")
    with pytest.raises(bw.LinkError) as e:
        bw.library_open("mine", str(tmp_path), BUILTINS)
    assert e.value.status_code == 409 and (tmp_path / lone).read_text() == "{}"
    assert not (tmp_path / "mine.csv").exists()


@pytest.mark.parametrize("name", ["skidpad", "stress_x", "..", "../x", "a b", ".x"])
def test_the_library_never_writes_a_protected_or_unsafe_name(signed_in, tmp_path, name):
    signed_in.tracks[name] = {"cones": "blue,0,0\n"}
    with pytest.raises(bw.LinkError):
        bw.library_open(name, str(tmp_path / "t"), BUILTINS, overwrite=True)
    assert not (tmp_path / "t").exists()


def test_signed_in_a_runs_page_has_the_benchwebs_plots_and_the_tables_beside_it(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local")["id"]
    finished_local_run(tmp_path, jid)
    bq.localq().set_state(tmp_path, jid, state="done")
    assert bq.results_page(jid) == {"file": "results.html", "note": ""}
    qdir = tmp_path / ".bench" / "queue" / jid
    assert (qdir / "results.html").read_text() == signed_in.page
    assert "<table" in (qdir / "tables.html").read_text() or "const D = " in (qdir / "tables.html").read_text()
    (sent,) = signed_in.pages
    assert b'name="more"\r\n\r\ntables.html' in sent and b'name="bundle"' in sent
    assert signed_in.imports == []  # nothing is kept


def test_a_benchweb_that_cant_draw_the_page_leaves_the_tables_page(signed_in, tmp_path):
    jid = bq.launch(SPEC, "local")["id"]
    finished_local_run(tmp_path, jid)
    bq.localq().set_state(tmp_path, jid, state="done")
    signed_in.page = ""  # an older benchweb: 404
    got = bq.results_page(jid)
    assert "doesn't make them yet" in got["note"]
    assert "const D = " in (tmp_path / ".bench" / "queue" / jid / "results.html").read_text()
    assert not (tmp_path / ".bench" / "queue" / jid / "tables.html").exists()


@pytest.mark.parametrize("status, body", [(302, ""), (200, "<html>a proxy's page</html>"), (200, "")])
def test_an_answer_that_is_no_page_leaves_the_tables_page(signed_in, tmp_path, monkeypatch, status, body):
    jid = bq.launch(SPEC, "local")["id"]
    finished_local_run(tmp_path, jid)
    bq.localq().set_state(tmp_path, jid, state="done")
    real = bw._call

    def call(fn, *args, **kw):
        if args[:2] == ("POST", "/api/web/offline"):
            return httpx.Response(status, text=body)
        return real(fn, *args, **kw)

    monkeypatch.setattr(bw, "_call", call)
    got = bq.results_page(jid)
    assert "sent no page" in got["note"]
    qdir = tmp_path / ".bench" / "queue" / jid
    assert "<table" in (qdir / "results.html").read_text() or "const D = " in (qdir / "results.html").read_text()
    assert not (qdir / "tables.html").exists()
