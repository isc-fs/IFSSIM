"""The mission benchmark against a fake Mission Control and a fake sim (nothing real runs)."""

from __future__ import annotations

import json
import math
import shutil
import socketserver
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import common  # noqa: E402
import run_mission_benchmark as rmb  # noqa: E402


class FakeWorld:
    """What the fake Mission Control and sim share: the referee, and what was asked of them."""

    def __init__(
        self,
        laps_per_poll=1,
        start_fails=False,
        never_finishes=False,
        sim_step=None,
        assi=None,
        dies_after=None,
        build=None,
    ):
        self.driving = False  # the pipeline has the car, before the benchmark
        self.build = build  # the sim's build.json; None: a build that can't say
        # referee polls after which the sim is dead: it stops answering, and Mission Control's
        # state keeps only what comes from the ROS side
        self.dies_after = dies_after
        self.polls = 0
        self.dead = False
        # (as_state, dv_status) reported on each referee poll while running, the last
        # one repeating; None: Mission Control reports neither (no ROS bridge)
        self.assi = assi
        self.assi_polls = 0
        self.calls: list[str] = []
        # sim seconds each getSimStatus advances the sim clock by; None: no sim_time (an old build)
        self.sim_step = sim_step
        self.sim_t = 100.0
        self.laps = 0
        self.required = 1
        self.running = False
        self.laps_per_poll = laps_per_poll
        self.start_fails = start_fails
        self.never_finishes = never_finishes

    def referee(self):
        if self.running and self.dies_after is not None:
            self.polls += 1
            if self.polls > self.dies_after:
                self.dead = True
                return {"laps": 0, "as_state": 1, "dv_status": 5, "bag_state": "none"}
        if self.running and not self.never_finishes:
            self.laps = min(self.required, self.laps + self.laps_per_poll)
        done = self.running and self.laps >= self.required and not self.never_finishes
        extra = {}
        if self.assi and self.running:
            as_state, dv_status = self.assi[min(self.assi_polls, len(self.assi) - 1)]
            self.assi_polls += 1
            extra = {"as_state": as_state, "dv_status": dv_status}
        return extra | {
            "laps": self.laps,
            "required_laps": self.required,
            "finished": done,
            "lap_times": [30.0 + i for i in range(self.laps)],
            "doo_counter": 1,
            "oc_counter": 0,
            "cones": 120,
            "event": "trackdrive",
        }


def serve_mc(world: FakeWorld) -> str:
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def _send(self, code, body):
            raw = json.dumps(body).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self):
            world.calls.append(f"GET {self.path}")
            if self.path == "/api/sim/status":
                return self._send(200, {"connected": True, "pipeline_driving": world.driving})
            if self.path == "/api/event/state":
                return self._send(200, world.referee())
            if self.path == "/api/vehicle/state":
                return self._send(
                    200,
                    {
                        "x": 1.0,
                        "y": 2.0,
                        "speed": 3.5,
                        "controls": {"throttle": 0.2, "steering": 0.0},
                    },
                )
            return self._send(404, {})

        def do_POST(self):
            n = int(self.headers.get("Content-Length") or 0)
            body = json.loads(self.rfile.read(n) or b"{}") if n else {}
            world.calls.append(
                f"POST {self.path} {json.dumps(body, sort_keys=True) if body else ''}".strip()
            )
            if self.path == "/api/event/start":
                if world.start_fails:
                    return self._send(
                        502, {"ok": False, "error": "did not reach DV_READY"}
                    )
                world.running, world.laps, world.required = True, 0, body["num_laps"]
                return self._send(200, {"ok": True})
            if self.path == "/api/pipeline/stop":
                world.running = False
            if self.path.endswith("/load") and body.get("csv"):
                return self._send(200, {"ok": True, "source": "job", "sha256": "f" * 64})
            return self._send(200, {"ok": True})

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{srv.server_address[1]}"


def serve_sim(world: FakeWorld) -> tuple[str, int]:
    class H(socketserver.StreamRequestHandler):
        def handle(self):
            line = self.rfile.readline().decode().strip()
            world.calls.append(f"SIM {line}")
            if world.dead:
                return
            if line == "getBuildInfo":
                out = world.build or {"error": "unknown method"}
            elif line == "getStartGatePose":
                out = {
                    "x": 10.0,
                    "y": 0.0,
                    "z": 0.1,
                    "qw": 1.0,
                    "qx": 0.0,
                    "qy": 0.0,
                    "qz": 0.0,
                }
            elif line == "getSimStatus" and world.sim_step is not None:
                world.sim_t += world.sim_step
                out = {"map": "customMap", "fps": 15.0, "sim_time": world.sim_t}
            else:
                out = {"ok": True}
            self.wfile.write((json.dumps(out) + "\n").encode())

    srv = socketserver.ThreadingTCPServer(("127.0.0.1", 0), H)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return "127.0.0.1", srv.server_address[1]


def _args(tmp_path, **kw):
    a = dict(
        missions="trackdrive",
        tracks="t1.csv",
        repeats=None,
        laps=2,
        timeout_s=5.0,
        start_noise=False,
        mission_overrides=None,
        pipeline_on="bench_pc",
        panda_start=None,
        panda_stop=None,
        panda_sha=None,
        sim="x:1",
        mc_url="",
        mc_key=None,
        results_root=str(tmp_path / "results"),
        poll_s=0.01,
        pipeline_overrides=None,
        stack="own",
        replace_stack=False,
        no_record=False,
        image=None,
        checkout=str(_checkout(tmp_path)),
    )
    a.update(kw)
    return type("A", (), a)()


PARAMS_YAML = """\
cone_detection_node:
  ros__parameters:
    score_threshold: 0.5
    max_range_m: 20.0
    use_tracker: true
slam_node:
  ros__parameters:
    n_particles: 100
    ekf:
      q_pos: 0.01
"""


def _checkout(tmp_path, params=True, bridge=True):
    """An IFSSIM checkout with a small pipeline (two packages and a file that isn't one)
    and, with ``bridge``, the sim bridge's package under ros2/src."""
    root = tmp_path / "checkout"
    for pkg in ("bringup", "slam"):
        (root / "pipeline" / pkg).mkdir(parents=True, exist_ok=True)
        (root / "pipeline" / pkg / "package.xml").write_text("<package/>")
    (root / "pipeline" / "README.md").write_text("not a package")
    if bridge:
        (root / "ros2" / "src" / "ifssim_bridge" / "src").mkdir(parents=True, exist_ok=True)
        (root / "ros2" / "src" / "ifssim_bridge" / "package.xml").write_text("<package/>")
        (root / "ros2" / "src" / "ifssim_bridge" / "src" / "wrapper.cpp").write_text("// v1")
    if params:
        (root / "pipeline" / "bringup" / "config").mkdir(exist_ok=True)
        (root / "pipeline" / "bringup" / "config" / "params.yaml").write_text(
            PARAMS_YAML
        )
    return root


def _mount(spec: str) -> tuple[str, str]:
    """A ``-v host:container`` spec as (host, container). The container side is a
    POSIX path, so the last ':' splits them: a Windows host path has its own, after
    the drive letter."""
    host, container = spec.rsplit(":", 1)
    return host, container


class FakeDocker:
    """Stands in for ``docker``: records each call; the stack comes up at once."""

    def __init__(self, others=(), dies=False):
        self.calls: list[list[str]] = []
        self.others = list(others)  # other dv_pipeline_stack containers running
        self.dies = dies
        self.sim_reachable = True  # what the stack's probe of the sim finds
        self.params_seen = (
            None  # the params.yaml mounted into the stack, read when it starts
        )
        self.image_id = ""  # what `docker image inspect` reports ("" = it fails)
        self.volumes: list[str] = []  # named volumes that exist
        self.wipe_fails = False  # the container that deletes the root-owned files fails ...
        self.wipe_raises = False  # ... or docker itself can't run it

    def __call__(self, *args, timeout=120.0):
        self.calls.append(list(args))
        out, code, err = "", 0, ""
        if args[:4] == ("run", "--rm", "--entrypoint", "find"):  # the work copy's wipe, as root
            if self.wipe_raises:
                raise rmb.BenchmarkError("docker run: timed out")
            if self.wipe_fails:
                code, err = 1, "docker: no such image"
        elif args[0] == "cp" and ":" in args[1]:  # the recording, copied out of the stack
            bag = Path(args[2])
            bag.mkdir(parents=True)
            (bag / "metadata.yaml").write_text(
                "rosbag2_bagfile_information:\n  topics_with_message_count:\n"
                "  - {topic_metadata: {name: /odom}, message_count: 7}\n")
        elif args[0] == "ps":
            out = "\n".join(["mission_control", *self.others])
        elif args[0] == "stop":
            if args[1] in self.others:
                self.others.remove(args[1])
        elif args[0] == "run" and "--rm" not in args:
            for i, a in enumerate(args):
                if a == "-v" and args[i + 1].endswith(
                    ":/dv_pipeline_stack_ws/src/bringup"
                ):
                    f = Path(_mount(args[i + 1])[0]) / "config" / "params.yaml"
                    self.params_seen = f.read_text() if f.exists() else None
        elif args[:2] == ("image", "inspect"):
            out, code = (self.image_id, 0) if self.image_id else ("", 1)
        elif args[:2] == ("volume", "ls"):
            out = "\n".join(self.volumes)
        elif args[:2] == ("volume", "rm"):
            self.volumes.remove(args[2])
        elif args[0] == "inspect":
            out = "false" if self.dies else "true"
        elif args[0] == "logs":
            out = (
                "colcon build ...\ncolcon failed"
                if self.dies
                else "IFSSIM ROS stack starting"
            )
        elif args[0] == "run" and "/dev/tcp/" in args[-1]:
            code = 0 if self.sim_reachable else 1
        return subprocess.CompletedProcess(["docker", *args], code, out, err)

    def run_args(self):
        [r] = [c for c in self.calls if c[0] == "run" and "--rm" not in c]
        return r


@pytest.fixture(autouse=True)
def docker(monkeypatch):
    fake = FakeDocker()
    monkeypatch.setattr(rmb, "docker", fake)
    monkeypatch.delenv("IFSSIM_DV_IMAGE", raising=False)
    return fake


@pytest.fixture
def world():
    return FakeWorld()


def _run(tmp_path, world, **kw):
    host, port = serve_sim(world)
    url = serve_mc(world)
    logs = []
    rc = rmb.run(
        _args(tmp_path, **kw),
        rmb.Sim(host, port),
        rmb.MissionControl(url),
        log=logs.append,
    )
    return rc, logs


def test_a_run_on_the_bench_pc_writes_what_the_sim_pages_read(
    tmp_path, world, monkeypatch
):
    monkeypatch.setenv("BENCH_PROGRESS_FILE", str(tmp_path / "progress.json"))
    rc, logs = _run(tmp_path, world)
    assert rc == 0
    live = [json.loads(x.removeprefix("@progress ")) for x in logs if x.startswith("@progress ")]
    runs = [e for e in live if e["event"] == "run"]
    assert runs[0] == {
        "v": 1, "event": "run", "k": 1, "n": len(runs),
        "mission": "trackdrive", "track": "t1", "seed": 1, "laps": 2,
    }
    # every run is listed before the first one starts, and each says how it ended
    assert live[: len(runs)] == [e | {"event": "plan"} for e in runs]
    assert [(e["k"], e["outcome"]) for e in live if e["event"] == "end"] == [(e["k"], "finished") for e in runs]
    assert [e["time_s"] for e in live if e["event"] == "lap" and e["k"] == 1] == [30.0, 31.0]
    assert {"v": 1, "event": "count", "k": 1, "cones": 1, "off_track": 0} in live
    # the order the operator panel uses: stop, load, reset with the seed, start, follow, stop
    order = [
        c.split(" ", 2)[1] if c.startswith(("GET", "POST")) else c for c in world.calls
    ]
    assert (
        order.index("/api/track/t1.csv/load")
        < order.index("SIM resetScenario 1")
        < order.index("/api/event/start")
    )
    assert (
        'POST /api/event/start {"mission": "trackdrive", "num_laps": 2}' in world.calls
    )
    [d] = (tmp_path / "results" / "mission").glob("*/*/seed1")
    man = json.loads((d / "manifest.json").read_text())
    res = json.loads((d / "results.json").read_text())
    assert man["job_type"] == "sim_e2e" and man["mock"] is False
    assert man["referee"]["bFinished"] and man["referee"]["Laps"] == [30.0, 31.0]
    assert man["code"]["pipeline"]["ran_on"] == "bench_pc"
    assert man["code"]["sim_build"] == {"id": "not recorded", "plugin_sha": ""}
    assert "own stack" in man["code"]["pipeline"]["sha_source"]
    assert (
        res["race/finished"] == 1
        and res["race/n_laps"] == 2
        and res["race/penalty_s"] == 2.0
    )
    assert (d / "telemetry.csv").read_text().startswith("t,x,y,speed")
    p = json.loads((tmp_path / "progress.json").read_text())
    assert "trackdrive · t1" in p["detail"] and 0 < p["fraction"] <= 1


def test_a_mission_that_doesnt_start_or_finish_is_recorded_as_such(tmp_path):
    w = FakeWorld(start_fails=True)
    rc, logs = _run(tmp_path, w)
    assert rc == 1 and any("error (mission didn't start: 502" in x for x in logs)
    assert '@progress {"v":1,"event":"end","k":1,"outcome":"error"}' in logs
    w2 = FakeWorld(never_finishes=True)
    rc, logs = _run(tmp_path / "b", w2, timeout_s=0.1)
    assert rc == 1 and any(": timeout" in x for x in logs)
    [d] = (tmp_path / "b" / "results" / "mission").glob("*/*/seed1")
    assert json.loads((d / "results.json").read_text())["race/finished"] == 0


def test_repeats_use_their_seed_and_start_noise_moves_the_car(tmp_path, world):
    _run(tmp_path, world, repeats=2, start_noise=True)
    assert [c for c in world.calls if c.startswith("SIM resetScenario")] == [
        "SIM resetScenario 1",
        "SIM resetScenario 2",
    ]
    poses = [c for c in world.calls if c.startswith("SIM simSetVehiclePose")]
    assert len(poses) == 2 and poses[0] != poses[1]
    new, off = rmb.offset_pose(
        {"x": 10, "y": 0, "z": 0, "qw": 1, "qx": 0, "qy": 0, "qz": 0},
        {"lateral_m": 0.3, "longitudinal_m": 0.3, "yaw_deg": 5},
        seed=1,
    )
    assert abs(off["lateral_m"]) <= 0.3 and abs(off["yaw_deg"]) <= 5
    assert math.isclose(
        math.degrees(2 * math.atan2(new["qz"], new["qw"])), off["yaw_deg"], abs_tol=1e-6
    )
    assert (
        rmb.offset_pose(
            {"x": 0, "y": 0, "qw": 1},
            {"lateral_m": 0.3, "longitudinal_m": 0.3, "yaw_deg": 5},
            1,
        )[1]
        == off
    )


def test_the_latte_panda_needs_its_commands_and_runs_them(tmp_path, world, docker):
    with pytest.raises(rmb.BenchmarkError, match="--panda-start and --panda-stop"):
        _run(tmp_path, world, pipeline_on="latte_panda")
    marker = tmp_path / "panda.log"
    rc, _ = _run(
        tmp_path,
        world,
        pipeline_on="latte_panda",
        panda_start=f"echo started >> {marker}",
        panda_stop=f"echo stopped >> {marker}",
        panda_sha="echo abc1234def",
    )
    assert rc == 0 and marker.read_text().split() == ["started", "stopped"]
    # here only the bridge: the latte panda runs the pipeline
    run = " ".join(docker.run_args())
    assert "--entrypoint bash" in run and "bridge.launch.py" in run
    # the entrypoint is skipped, so the launch adds what it would to the path
    assert "/dv_pipeline_stack_ws/install/ifssim_bridge:" in run
    assert "host:=host.docker.internal" in run
    assert "DV_REBUILD_ON_STARTUP" not in run and "/src/slam" not in run
    # but the bridge is built from this checkout, not the image's (an old one misreads the sim's
    # sensor stream: a few Hz of /clock and /imu, and the pipeline on the panda drives blind)
    assert "/dv_pipeline_stack_ws/src/ifssim_bridge" in run
    assert "colcon build --symlink-install --packages-select ifssim_bridge" in run
    assert run.index("colcon build") < run.index("exec ros2 launch")
    assert "IFSSIM ROS stack starting (bridge only)" in run  # what the wait for the container looks for
    assert not list(tmp_path.glob("**/bench-dv-stack-*"))  # the work copy is gone after the run
    [d] = (tmp_path / "results" / "mission").glob("*/*/seed1")
    code = json.loads((d / "manifest.json").read_text())["code"]["pipeline"]
    assert (
        code["ran_on"] == "latte_panda"
        and code["sha"] == "abc1234"
        and "latte panda" in code["sha_source"]
    )


def test_settings_merge_and_refuse_typos():
    m = rmb.mission_settings(
        ["acceleration", "trackdrive"],
        repeats=3,
        overrides={"trackdrive": {"laps": 3, "start_pose": {"noise": True}}},
    )
    assert m["acceleration"]["repeats"] == 3 and m["trackdrive"]["laps"] == 3
    assert (
        m["trackdrive"]["start_pose"]["noise"]
        and m["trackdrive"]["start_pose"]["yaw_deg"] == 5
    )
    assert [(r.mission, r.seed) for r in rmb.plan(m)][:4] == [
        ("acceleration", 1),
        ("acceleration", 2),
        ("acceleration", 3),
        ("trackdrive", 1),
    ]
    with pytest.raises(rmb.BenchmarkError, match="unknown mission"):
        rmb.mission_settings(["drag"])
    with pytest.raises(rmb.BenchmarkError, match="unknown setting 'lapz'"):
        rmb.mission_settings(["skidpad"], overrides={"skidpad": {"lapz": 2}})


def test_the_defaults_file_covers_every_mission():
    d = rmb.load_missions()
    assert set(d) == set(rmb.MISSIONS)
    for m in d.values():
        assert set(m) == set(rmb.MISSION_KEYS) and set(m["start_pose"]) == set(
            rmb.POSE_KEYS
        )
        assert (rmb.REPO / "Content" / "tracks").is_dir() is False or all(
            (rmb.REPO / "Content" / "tracks" / t).is_file() for t in m["tracks"]
        )


# ------------------------------------------------------------------ the stack, overrides
def test_the_own_stack_runs_this_checkouts_pipeline(
    tmp_path, world, docker, monkeypatch
):
    monkeypatch.setenv("IFSSIM_DV_IMAGE", "ifssim-dv:abc1234")
    rc, _ = _run(tmp_path, world)
    assert rc == 0
    run = docker.run_args()
    assert "ifssim-dv:abc1234" in run and "DV_REBUILD_ON_STARTUP=true" in run
    # the sim as compose's stack reaches it: on Docker Desktop, 127.0.0.1 is the VM
    assert "IFSSIM_HOST=host.docker.internal" in run
    assert run[run.index("--add-host") + 1] == "host.docker.internal:host-gateway"
    assert (
        run[run.index("--shm-size") + 1] == "1g"
    )  # Fast DDS shared memory, as compose
    mounts = [run[i + 1] for i, a in enumerate(run) if a == "-v"]
    targets = sorted(_mount(m)[1] for m in mounts if "/src/" in m)
    # the pipeline's packages and the sim bridge's: the image's own bridge may be older
    # than the sim's sensor frame
    assert targets == [
        "/dv_pipeline_stack_ws/src/bringup",
        "/dv_pipeline_stack_ws/src/ifssim_bridge",
        "/dv_pipeline_stack_ws/src/slam",
    ]
    hosts = [Path(_mount(m)[0]) for m in mounts if "/src/" in m]
    assert all(h.is_absolute() for h in hosts)
    assert sorted(h.parent.name for h in hosts) == ["pipeline", "pipeline", "ros2"]
    # a copy is mounted, never the checkout itself (the container builds into it)
    assert not any(str(tmp_path / "checkout") in m for m in mounts)
    # ... and the copy sits under the results root, never in /tmp, which snap's Docker
    # mounts as an empty folder
    assert all(h.is_relative_to((tmp_path / "results").resolve()) for h in hosts)
    assert ["rm", "-f", rmb.CONTAINER] in docker.calls
    # root-owned files anywhere in the copy (pipeline/ and ros2/ both) are removed from a
    # container, as root: everything inside the copy's folder, not just one subfolder
    copy = hosts[-1].parent.parent
    assert docker.calls[-1] == [
        "run", "--rm", "--entrypoint", "find", "-v", f"{copy}:/copy", "ifssim-dv:abc1234",
        "/copy", "-mindepth", "1", "-delete",
    ]
    assert list((tmp_path / "results" / "mission").glob("stack_*.log"))
    assert not hosts[-1].exists()  # the copy is cleaned up


def test_the_stacks_build_is_kept_between_runs_of_one_image(tmp_path, world, docker):
    docker.image_id = "sha256:0123456789abcdef"
    docker.volumes = [
        "bench_ws_0123456789ab_build",  # this image's: kept
        "bench_ws_fedcba987654_build",  # an older image's: removed
        "bench_numba_cache",  # not ours
    ]
    rc, _ = _run(tmp_path, world)
    assert rc == 0
    run = docker.run_args()
    mounts = [run[i + 1] for i, a in enumerate(run) if a == "-v"]
    assert "bench_ws_0123456789ab_build:/dv_pipeline_stack_ws/build" in mounts
    assert "bench_ws_0123456789ab_install:/dv_pipeline_stack_ws/install" in mounts
    assert docker.volumes == ["bench_ws_0123456789ab_build", "bench_numba_cache"]
    assert any(a.startswith("DV_SRC_HASH=") for a in run)  # so unchanged sources skip colcon


def test_a_change_to_the_bridge_alone_changes_the_stacks_source_hash(
    tmp_path, world, docker
):
    """The entrypoint skips colcon when DV_SRC_HASH matches the cached build: a bridge
    change must not be skipped."""
    docker.image_id = "sha256:0123456789abcdef"
    checkout = _checkout(tmp_path / "c")

    def src_hash():
        rc, _ = _run(tmp_path, world, checkout=str(checkout))
        assert rc == 0
        last = [c for c in docker.calls if c[0] == "run" and "--rm" not in c][-1]
        return next(a for a in last if a.startswith("DV_SRC_HASH="))

    first = src_hash()
    assert src_hash() == first  # same sources, same hash: colcon is skipped
    (checkout / "ros2" / "src" / "ifssim_bridge" / "src" / "wrapper.cpp").write_text(
        "// v2: a bigger sensor frame"
    )
    assert src_hash() != first


def test_a_checkout_without_the_bridge_still_runs_its_pipeline(
    tmp_path, world, docker
):
    checkout = _checkout(tmp_path / "c", bridge=False)
    rc, _ = _run(tmp_path, world, checkout=str(checkout))
    assert rc == 0
    run = docker.run_args()
    mounts = [run[i + 1] for i, a in enumerate(run) if a == "-v"]
    assert sorted(_mount(m)[1] for m in mounts if "/src/" in m) == [
        "/dv_pipeline_stack_ws/src/bringup",
        "/dv_pipeline_stack_ws/src/slam",
    ]


def test_the_source_hash_follows_paths_and_contents(tmp_path):
    src = tmp_path / "src"
    (src / "pkg").mkdir(parents=True)
    (src / "pkg" / "a.py").write_text("x = 1\n")
    first = rmb.source_hash(src)
    assert rmb.source_hash(src) == first
    (src / "pkg" / "a.py").write_text("x = 2\n")
    assert rmb.source_hash(src) != first
    (src / "pkg" / "a.py").write_text("x = 1\n")
    (src / "pkg" / "a.py").rename(src / "pkg" / "b.py")
    assert rmb.source_hash(src) != first


def test_an_image_that_cant_be_inspected_builds_without_the_cache(tmp_path, world, docker):
    rc, _ = _run(tmp_path, world)
    assert rc == 0
    run = docker.run_args()
    assert not any(a.startswith(("bench_ws_", "DV_SRC_HASH=")) for a in run)


def test_overrides_are_merged_into_params_yaml_and_recorded(tmp_path, world, docker):
    f = tmp_path / "overrides.json"
    f.write_text(
        json.dumps(
            {
                "cone_detection": {"score_threshold": 0.7, "max_range_m": 25},
                "slam_node": {"ekf.q_pos": 0.02},
            }
        )
    )
    rc, _ = _run(tmp_path, world, pipeline_overrides=str(f))
    assert rc == 0
    seen = rmb.yaml.safe_load(docker.params_seen)
    assert seen["cone_detection_node"]["ros__parameters"]["score_threshold"] == 0.7
    assert seen["cone_detection_node"]["ros__parameters"]["max_range_m"] == 25.0
    assert isinstance(
        seen["cone_detection_node"]["ros__parameters"]["max_range_m"], float
    )
    assert seen["slam_node"]["ros__parameters"] == {
        "n_particles": 100,
        "ekf": {"q_pos": 0.02},
    }
    [d] = (tmp_path / "results" / "mission").glob("*/*/seed1")
    assert json.loads((d / "manifest.json").read_text())["params"] == {
        "cone_detection_node.score_threshold": 0.7,
        "cone_detection_node.max_range_m": 25.0,
        "slam_node.ekf.q_pos": 0.02,
    }
    # the checkout itself is untouched
    assert (
        tmp_path / "checkout" / "pipeline" / "bringup" / "config" / "params.yaml"
    ).read_text() == PARAMS_YAML


def test_true_cones_starts_the_stack_with_the_pipelines_switch(tmp_path, world, docker):
    checkout = _checkout(tmp_path / "c")
    with pytest.raises(rmb.BenchmarkError, match="doesn't read DV_SLAM_GT_CONES"):
        _run(tmp_path, world, checkout=str(checkout), true_cones=True)
    assert not any(c[0] == "run" for c in docker.calls)
    node = checkout / "pipeline" / rmb.SLAM_NODE
    node.parent.mkdir(parents=True)
    node.write_text('self.declare_parameter("debug_gt_cones", _env_truthy("DV_SLAM_GT_CONES"))')
    rc, _ = _run(tmp_path, world, checkout=str(checkout), true_cones=True)
    assert rc == 0
    run = [c for c in docker.calls if c[0] == "run" and "--rm" not in c][-1]
    assert run[run.index("DV_SLAM_GT_CONES=1") - 1] == "-e"
    [d] = (tmp_path / "results" / "mission").glob("*/*/seed1")
    assert json.loads((d / "manifest.json").read_text())["params"] == {"slam_node.debug_gt_cones": True}


def test_without_true_cones_the_switch_is_not_passed(tmp_path, world, docker):
    rc, _ = _run(tmp_path, world)
    assert rc == 0 and "DV_SLAM_GT_CONES=1" not in docker.run_args()


@pytest.mark.parametrize("kw", [{"pipeline_on": "latte_panda", "panda_start": "true", "panda_stop": "true"}, {"stack": "running"}])
def test_true_cones_needs_the_benchmarks_own_stack_on_this_pc(tmp_path, world, docker, kw):
    with pytest.raises(rmb.BenchmarkError, match="--true-cones needs --stack own"):
        _run(tmp_path, world, true_cones=True, **kw)
    assert not any(c[0] in ("run", "stop") for c in docker.calls)


def test_bad_overrides_fail_before_anything_runs(tmp_path, world, docker):
    f = tmp_path / "overrides.json"
    f.write_text(
        json.dumps(
            {
                "cone_detection": {
                    "score_treshold": 0.7,
                    "use_tracker": 1,
                    "max_range_m": "far",
                },
                "planner_node": {"x": 1},
                "slam_node": {"n_particles": 2.5},
            }
        )
    )
    with pytest.raises(rmb.BenchmarkError) as e:
        _run(tmp_path, world, pipeline_overrides=str(f))
    msg = str(e.value)
    for bit in (
        "score_treshold: not a parameter",
        "use_tracker: must be true/false",
        "max_range_m: must be a number",
        "planner_node: not a node",
        "n_particles: must be an integer",
    ):
        assert bit in msg
    assert docker.calls == [] and world.calls == []
    g = tmp_path / "ok.json"
    g.write_text(json.dumps({"slam_node": {"n_particles": 50}}))
    with pytest.raises(rmb.BenchmarkError, match="predates it"):
        rmb.merged_params(
            _checkout(tmp_path / "old", params=False) / "pipeline" / rmb.PARAMS,
            {"slam_node": {}},
        )
    with pytest.raises(
        rmb.BenchmarkError, match="need --stack own and --pipeline-on bench_pc"
    ):
        _run(tmp_path, world, pipeline_overrides=str(g), stack="running")


def test_another_stack_is_refused_or_replaced_and_started_again(
    tmp_path, world, docker
):
    docker.others = ["ifssim-dv_pipeline_stack-1"]
    with pytest.raises(rmb.BenchmarkError, match="--replace-stack"):
        _run(tmp_path, world)
    assert not any(c[0] in ("run", "stop") for c in docker.calls)
    docker.calls.clear()
    rc, _ = _run(tmp_path / "b", world, replace_stack=True)
    assert rc == 0
    kinds = [
        c[:2]
        for c in docker.calls
        if c[0] in ("stop", "run", "start") and "--rm" not in c
    ]
    assert kinds[0] == ["stop", "ifssim-dv_pipeline_stack-1"] and kinds[1][0] == "run"
    assert kinds[-1] == ["start", "ifssim-dv_pipeline_stack-1"]


@pytest.mark.parametrize("during", ["stop", "run"])  # stopping the sim's stack, starting ours
def test_a_cancel_starts_the_replaced_stack_again(tmp_path, world, monkeypatch, during):
    name = "ifssim-dv_pipeline_stack-1"
    fake = FakeDocker()
    fake.others = [name]
    running, stopping, cancelled = {name}, set(), []

    def daemon(*args, **kw):
        r = fake(*args, **kw)
        if args[0] == during and "--rm" not in args and not cancelled:
            cancelled.append(True)
            if during == "stop":
                stopping.add(name)  # the CLI is killed; the daemon goes on stopping it
            raise KeyboardInterrupt
        if args[0] == "stop":  # returns once it has stopped
            running.discard(args[1])
            stopping.discard(args[1])
        elif args[0] == "start" and args[1] not in stopping:  # a no-op while it still runs
            running.add(args[1])
        return r

    monkeypatch.setattr(rmb, "docker", daemon)
    with pytest.raises(KeyboardInterrupt):
        _run(tmp_path, world, replace_stack=True)
    running -= stopping  # the daemon's stop ends
    assert running == {name}
    if during == "run":  # ours is removed too, not left beside the restarted one
        after = fake.calls[[c[0] == "run" and "--rm" not in c for c in fake.calls].index(True) :]
        assert ["rm", "-f", rmb.CONTAINER] in after


def test_a_queued_benchmark_leaves_a_driving_stack_alone(tmp_path, world, docker, monkeypatch):
    docker.others = ["ifssim-dv_pipeline_stack-1"]
    monkeypatch.setenv(rmb.KEEP_DRIVE_ENV, "1")
    world.driving = True
    with pytest.raises(rmb.BenchmarkError, match="driving the sim"):
        _run(tmp_path, world, replace_stack=True)
    assert not any(c[0] in ("stop", "run") for c in docker.calls)


def test_a_sim_the_stack_cant_reach_stops_it_before_anything_changes(
    tmp_path, world, docker
):
    docker.others = ["ifssim-dv_pipeline_stack-1"]
    docker.sim_reachable = False
    with pytest.raises(
        rmb.BenchmarkError, match="can't reach the sim at host.docker.internal:1"
    ):
        _run(tmp_path, world, replace_stack=True)
    [probe] = [c for c in docker.calls if c[0] == "run"]
    assert probe[probe.index("--add-host") + 1] == "host.docker.internal:host-gateway"
    assert "/dev/tcp/host.docker.internal/1" in probe[-1]
    assert not any(c[0] in ("stop", "rm", "start") for c in docker.calls)
    assert docker.others == ["ifssim-dv_pipeline_stack-1"]


def test_a_stack_that_dies_while_starting_shows_its_log(tmp_path, world, monkeypatch):
    fake = FakeDocker(dies=True)
    monkeypatch.setattr(rmb, "docker", fake)
    with pytest.raises(
        rmb.BenchmarkError, match="stopped while starting:\ncolcon build"
    ):
        _run(tmp_path, world)
    assert ["rm", "-f", rmb.CONTAINER] in fake.calls
    assert not any(c.startswith("POST /api/event/start") for c in world.calls)


def test_the_running_stack(tmp_path, world, docker):
    with pytest.raises(rmb.BenchmarkError, match="no dv_pipeline_stack is running"):
        _run(tmp_path, world, stack="running")
    docker.others = ["ifssim-dv_pipeline_stack-1"]
    rc, _ = _run(tmp_path / "b", world, stack="running")
    assert rc == 0 and not any(c[0] in ("run", "stop", "rm") for c in docker.calls)
    [d] = (tmp_path / "b" / "results" / "mission").glob("*/*/seed1")
    assert (
        "may differ"
        in json.loads((d / "manifest.json").read_text())["code"]["pipeline"][
            "sha_source"
        ]
    )
    with pytest.raises(rmb.BenchmarkError, match="latte_panda needs --stack own"):
        _run(
            tmp_path,
            world,
            stack="running",
            pipeline_on="latte_panda",
            panda_start="true",
            panda_stop="true",
        )


def _result(root):
    [d] = (root / "results" / "mission").glob("*/*/seed1")
    return json.loads((d / "results.json").read_text())


def test_the_timeout_counts_sim_time_not_real_time(tmp_path):
    # a fast sim clock (1 s per poll) reaches a 5 s timeout long before 5 s of real time
    fast = FakeWorld(never_finishes=True, sim_step=1.0)
    rc, logs = _run(tmp_path / "fast", fast, timeout_s=5.0)
    res = _result(tmp_path / "fast")
    assert rc == 1 and any(": timeout" in x for x in logs)
    assert res["race/run_sim_time_s"] >= 5.0 and res["race/run_time_s"] < 2.0
    assert not any("counts real time" in x for x in logs)
    # sim seconds per real second: far above 1 here, so the timing results hold
    assert res["race/real_time_factor"] > 2.0 and res["race/real_time_ok"] == 1


def test_a_stalled_sim_clock_still_ends_on_the_real_time_backstop(tmp_path):
    frozen = FakeWorld(never_finishes=True, sim_step=0.0)
    rc, _ = _run(tmp_path, frozen, timeout_s=0.1)
    res = _result(tmp_path)
    assert rc == 1 and res["race/run_sim_time_s"] == 0.0
    assert res["race/real_time_factor"] == 0.0 and res["race/real_time_ok"] == 0
    # past the 0.1 s timeout in real time (the sim clock never moved), stopped by the backstop
    assert 0.1 < res["race/run_time_s"] < 0.1 * rmb.WALL_BACKSTOP + 1.0


def test_slow_motion_is_set_for_the_runs_and_put_back(tmp_path):
    # 1 sim s per poll: far faster than real time, so it passes at any target
    w = FakeWorld(never_finishes=True, sim_step=1.0)
    rc, logs = _run(tmp_path, w, timeout_s=3.0, speed_factor=0.25)
    res = _result(tmp_path)
    sets = [c for c in w.calls if c.startswith("SIM setSpeedFactor")]
    assert sets == ["SIM setSpeedFactor 0.25", "SIM setSpeedFactor 1"]
    assert any("slow motion" in x for x in logs)
    assert res["race/speed_factor"] == 0.25 and res["race/real_time_ok"] == 1


def test_a_bad_speed_factor_stops_before_any_run(tmp_path):
    w = FakeWorld()
    with pytest.raises(rmb.BenchmarkError, match="speed-factor"):
        _run(tmp_path, w, speed_factor=2.0)
    assert not any(c.startswith("SIM setSpeedFactor") for c in w.calls)


def test_a_sim_without_sim_time_falls_back_to_real_time(tmp_path):
    w = FakeWorld(never_finishes=True)  # answers getSimStatus without sim_time
    rc, logs = _run(tmp_path, w, timeout_s=0.1)
    res = _result(tmp_path)
    assert rc == 1 and any("counts real time" in x for x in logs)
    assert "race/run_sim_time_s" not in res and res["race/run_time_s"] < 1.0
    assert "race/real_time_factor" not in res   # no sim clock, no factor


def test_an_as_emergency_ends_the_run_at_once_and_says_so(tmp_path):
    # driving (AS 3, DV 3) for two polls, then the pipeline raises EBS (AS 1, DV 5)
    w = FakeWorld(never_finishes=True, sim_step=1.0, assi=[(3, 3), (3, 3), (1, 5)])
    rc, logs = _run(tmp_path, w, timeout_s=2400.0)
    res = _result(tmp_path)
    assert rc == 1 and any(": emergency" in x for x in logs)
    assert any("AS Emergency" in x and "ending the run" in x for x in logs)
    assert res["race/emergency"] == 1 and res["race/finished"] == 0
    # a few sim seconds in, nowhere near the 2400 s timeout
    assert 0.0 < res["race/emergency_at_s"] < 10.0 and res["race/run_sim_time_s"] < 10.0
    [d] = (tmp_path / "results" / "mission").glob("*/*/seed1")
    man = json.loads((d / "manifest.json").read_text())
    assert man["outcome"] == "emergency" and man["emergency_at_s"] == res["race/emergency_at_s"]
    assert "emergency at" in (d / "events.csv").read_text()


def test_an_as_emergency_left_from_the_last_run_does_not_end_this_one(tmp_path):
    # AS Emergency latched from before, never seen driving, pipeline not in emergency: runs to the timeout
    w = FakeWorld(never_finishes=True, sim_step=1.0, assi=[(1, 3)])
    rc, logs = _run(tmp_path, w, timeout_s=5.0)
    res = _result(tmp_path)
    assert rc == 1 and any(": timeout" in x for x in logs)
    assert res["race/emergency"] == 0 and "race/emergency_at_s" not in res


def test_a_finish_beats_the_emergency_brake_that_follows_it(tmp_path):
    w = FakeWorld(sim_step=1.0, assi=[(3, 3), (1, 5)])
    rc, logs = _run(tmp_path, w, timeout_s=60.0)
    assert rc == 0 and _result(tmp_path)["race/finished"] == 1


def test_a_sim_crash_is_an_error_and_keeps_the_referees_laps(tmp_path):
    w = FakeWorld(sim_step=1.0, dies_after=2)
    rc, logs = _run(tmp_path, w, laps=10, timeout_s=2400.0)
    res = _result(tmp_path)
    assert rc == 1 and any("sim crashed" in x for x in logs)
    assert res["race/emergency"] == 0 and "race/emergency_at_s" not in res
    [d] = (tmp_path / "results" / "mission").glob("*/*/seed1")
    man = json.loads((d / "manifest.json").read_text())
    assert man["outcome"] == "error" and man["error"].startswith("sim crashed")
    assert man["referee"]["Laps"] == [30.0, 31.0]
    assert len((d / "laps.csv").read_text().splitlines()) == 3


def test_one_lost_reply_is_not_a_sim_crash(monkeypatch):
    monkeypatch.setattr(rmb.time, "sleep", lambda s: None)
    replies = iter(["", '{"ok": true}'])
    sim = rmb.Sim()
    monkeypatch.setattr(sim, "cmd", lambda line: next(replies))
    assert rmb.sim_gone(sim) == ""
    monkeypatch.setattr(sim, "cmd", lambda line: "")
    assert rmb.sim_gone(sim) == "no reply to getSimStatus"


def _crashing_run(tmp_path, monkeypatch, restarts, **kw):
    """Two runs under headless_run. The sim dies in the first; ``restarts``: for each restart asked for,
    why it failed ("" is a new sim, True one that dies again)."""
    w = FakeWorld(sim_step=1.0, dies_after=2)
    asked = []

    def restart(request):
        asked.append(request)
        assert request.with_suffix(".armed").exists()
        how = restarts[len(asked) - 1]
        if isinstance(how, BaseException):
            raise how
        w.dead, w.polls, w.running = False, 0, False
        w.dies_after = 2 if how is True else None
        return "" if how is True else how

    monkeypatch.setenv(rmb.RESTART_ENV, str(tmp_path / "sim_restart"))
    monkeypatch.setattr(rmb, "restart_sim", restart)
    monkeypatch.setattr(rmb, "sim_gone", lambda sim: "no reply" if w.dead else "")
    return w, asked, lambda: _run(tmp_path, w, repeats=2, laps=10, timeout_s=2400.0, **kw)


def _outcomes(tmp_path):
    docs = [json.loads(p.read_text()) for p in sorted((tmp_path / "results" / "mission").rglob("manifest.json"))]
    return [(d["seed"], d["outcome"]) for d in docs]


def _crash_records(tmp_path):
    return [{k: json.loads((p.parent / f).read_text()) for k, f in (("manifest", "manifest.json"), ("results", "crash_results.json"))}
            for p in (tmp_path / "results" / "sim_crashes").rglob("crash_results.json")]


def test_a_crashed_run_is_retried_on_a_new_sim_and_the_rest_follow(tmp_path, monkeypatch):
    _, asked, go = _crashing_run(tmp_path, monkeypatch, [""])
    rc, logs = go()
    assert rc == 0 and len(asked) == 1
    assert _outcomes(tmp_path) == [(1, "finished"), (2, "finished")]
    [crash] = _crash_records(tmp_path)
    assert crash["manifest"]["error"].startswith(rmb.SIM_CRASHED) and crash["manifest"]["referee"]["Laps"]
    assert not list((tmp_path / "results" / "sim_crashes").rglob("results.json"))  # not a run
    [kept] = (tmp_path / "results" / "sim_crashes").rglob("manifest.json")
    assert (kept.parent / "telemetry.csv").is_file() and (kept.parent / "cones.csv").is_file()


def test_a_retry_that_crashes_too_stays_a_sim_crash_and_the_next_run_goes_on(tmp_path, monkeypatch):
    _, asked, go = _crashing_run(tmp_path, monkeypatch, [True, ""])
    rc, _ = go()
    assert rc == 1 and len(asked) == 2  # one retry only; the second restart is for the next run
    assert _outcomes(tmp_path) == [(1, "error"), (2, "finished")]
    assert len(_crash_records(tmp_path)) == 1 and _result(tmp_path)["race/emergency"] == 0


def test_a_sim_that_cannot_be_restarted_ends_the_benchmark_with_the_crash_recorded(tmp_path, monkeypatch):
    _, _, go = _crashing_run(tmp_path, monkeypatch, ["sim_failed_to_start: boom"])
    with pytest.raises(rmb.BenchmarkError, match="couldn't be restarted .*boom.*1 run"):
        go()
    assert _outcomes(tmp_path) == [(1, "error")] and not _crash_records(tmp_path)


def test_a_cancel_during_the_restart_keeps_the_crashed_run_and_cleans_up(tmp_path, monkeypatch, docker):
    _, _, go = _crashing_run(tmp_path, monkeypatch, [KeyboardInterrupt()])
    with pytest.raises(KeyboardInterrupt):
        go()
    assert _outcomes(tmp_path) == [(1, "error")]
    assert docker.calls.count(["rm", "-f", rmb.CONTAINER]) == 2  # before the stack's start, and at the end


def test_a_sim_that_dies_before_its_clock_is_first_read_is_noticed(tmp_path, monkeypatch):
    w = FakeWorld(never_finishes=True)  # no sim_time, as when the sim is gone at the first reading
    monkeypatch.setattr(rmb, "sim_gone", lambda sim: "no reply")
    rc, logs = _run(tmp_path, w, timeout_s=2400.0)
    assert rc == 1 and any(f"{rmb.SIM_CRASHED}: no reply" in x for x in logs)
    assert _outcomes(tmp_path) == [(1, "error")]


def test_restart_sim_waits_for_the_answer(tmp_path):
    request = tmp_path / "sim_restart"
    done = request.with_suffix(".done")
    done.write_text("ok")  # a stale answer is not this request's
    assert rmb.restart_sim(request, timeout_s=0.05, poll_s=0.01).startswith("no new sim")
    for answer, why in (("ok", ""), ("backend_unreachable: x", "backend_unreachable: x")):
        t = threading.Timer(0.1, done.write_text, [answer])
        t.start()
        assert rmb.restart_sim(request, timeout_s=5.0, poll_s=0.01) == why
        t.join()


# ------------------------------------------------------------------ where the sim is
def test_a_given_sim_address_is_used_as_is(monkeypatch):
    monkeypatch.setattr(rmb, "wsl_windows_host", lambda: pytest.fail("no lookup"))
    assert rmb.sim_address("10.0.0.5:4000") == ("10.0.0.5", 4000)


def test_outside_wsl_the_sim_is_on_this_machine(monkeypatch):
    monkeypatch.setattr(rmb, "wsl_windows_host", lambda: None)
    assert rmb.sim_address(None) == ("127.0.0.1", 41451)


def test_from_wsl_in_nat_mode_the_sim_is_on_windows(monkeypatch):
    monkeypatch.setattr(rmb, "wsl_windows_host", lambda: "172.18.240.1")
    monkeypatch.setattr(rmb, "_reachable", lambda host, port: host == "172.18.240.1")
    assert rmb.sim_address(None) == ("172.18.240.1", 41451)


def test_from_wsl_in_mirrored_mode_the_sim_stays_on_localhost(monkeypatch):
    monkeypatch.setattr(rmb, "wsl_windows_host", lambda: "172.18.240.1")
    monkeypatch.setattr(rmb, "_reachable", lambda host, port: True)
    assert rmb.sim_address(None) == ("127.0.0.1", 41451)


def test_with_the_sim_down_the_error_names_localhost(monkeypatch):
    monkeypatch.setattr(rmb, "wsl_windows_host", lambda: "172.18.240.1")
    monkeypatch.setattr(rmb, "_reachable", lambda host, port: False)
    assert rmb.sim_address(None) == ("127.0.0.1", 41451)


def test_windows_host_is_read_from_wsls_default_route(monkeypatch, tmp_path):
    files = {
        "/proc/sys/kernel/osrelease": "5.15.167.4-microsoft-standard-WSL2\n",
        "/proc/net/route": "Iface\tDestination\tGateway\tFlags\n"
        "eth0\t0000F0AC\t00000000\t0001\n"
        "eth0\t00000000\t01F012AC\t0003\n",
    }
    real = rmb.Path.read_text
    monkeypatch.setattr(
        rmb.Path,
        "read_text",
        lambda self, *a, **k: files[self.as_posix()] if self.as_posix() in files else real(self, *a, **k),
    )
    assert rmb.wsl_windows_host() == "172.18.240.1"
    files["/proc/sys/kernel/osrelease"] = "6.8.0-generic\n"
    assert rmb.wsl_windows_host() is None


def test_the_stack_takes_its_cpu_weight_and_viz_switch_from_the_environment(
    tmp_path, world, docker, monkeypatch
):
    assert rmb.stack_cpu_args({}) == []  # a laptop run changes nothing
    monkeypatch.setenv("BENCH_CPU_SHARES", "8192")
    monkeypatch.setenv("DV_VIZ_RELAY", "false")
    rc, _ = _run(tmp_path, world)
    assert rc == 0
    run = docker.run_args()
    assert run[run.index("--cpu-shares") + 1] == "8192"
    assert "DV_VIZ_RELAY=false" in run
    with pytest.raises(rmb.BenchmarkError):
        rmb.stack_cpu_args({"BENCH_CPU_SHARES": "lots"})


def test_a_run_records_how_cpu_starved_the_machine_was(tmp_path, monkeypatch):
    # /proc/pressure/cpu's "some" total grows by 0.25 s per second of the run
    clock = {"t": 100.0}
    real = rmb.time.monotonic
    monkeypatch.setattr(rmb, "cpu_pressure_us", lambda: (real() - clock["t"]) * 0.25e6)
    rc, _ = _run(tmp_path, FakeWorld(never_finishes=True, sim_step=1.0), timeout_s=3.0)
    res = _result(tmp_path)
    assert rc == 1
    assert res["box/cpu_wait"] == pytest.approx(0.25, abs=0.02)
    assert "box/load1" in res


def test_cpu_pressure_is_read_from_the_some_line(tmp_path, monkeypatch):
    p = tmp_path / "cpu"
    p.write_text("some avg10=20.79 avg60=21.74 avg300=13.63 total=14420655869\n"
                 "full avg10=0.00 avg60=0.00 avg300=0.00 total=0\n")
    monkeypatch.setattr(common, "CPU_PRESSURE", p)
    assert rmb.cpu_pressure_us() == 14420655869.0
    monkeypatch.setattr(common, "CPU_PRESSURE", tmp_path / "missing")
    assert rmb.cpu_pressure_us() is None  # not Linux, or an old kernel: nothing recorded


# ------------------------------------------------------------------ the stack's work copy is always cleaned up
def _copies(tmp_path):
    return list((tmp_path / "results").glob("bench-dv-stack-*"))


def test_a_failing_wipe_never_hides_the_runs_result(tmp_path, world, docker):
    docker.wipe_fails = True
    rc, logs = _run(tmp_path, world)
    assert rc == 0  # the run's own result
    assert any("removing the stack's work copy as root failed: docker: no such image" in m for m in logs)
    assert _copies(tmp_path) == []  # what we own is removed anyway


def test_docker_failing_to_run_the_wipe_is_a_warning_too(tmp_path, world, docker):
    docker.wipe_raises = True
    rc, logs = _run(tmp_path, world)
    assert rc == 0
    assert any("removing the stack's work copy as root failed: docker run: timed out" in m for m in logs)


def test_what_stays_is_named_with_the_command_that_removes_it(tmp_path, world, docker, monkeypatch):
    monkeypatch.setattr(rmb.shutil, "rmtree", lambda *a, **k: None)  # as if root-owned files stayed
    rc, logs = _run(tmp_path, world)
    assert rc == 0
    [left] = _copies(tmp_path)
    [warning] = [m for m in logs if "is still there" in m]
    assert str(left) in warning and "docker run --rm --entrypoint find" in warning


def test_a_copy_made_before_the_container_ran_is_removed_without_root(tmp_path, docker):
    work = tmp_path / "bench-dv-stack-abc"
    (work / "pipeline").mkdir(parents=True)
    (work / "pipeline" / "x.py").write_text("")
    stack = rmb.Stack("own", "bench_pc", "img", tmp_path)
    stack.tmp = work
    stack.down(lambda m: None)  # never started: a failure before `docker run`
    assert not work.exists() and stack.tmp is None
    assert not any(c[:4] == ["run", "--rm", "--entrypoint", "find"] for c in docker.calls)


def test_a_sigterm_runs_the_cleanup_and_exits_130(monkeypatch):
    """A cancelled job is SIGTERM to the process group: the stack and the panda's pipeline must
    still be stopped (run()'s ``finally``), not left running with the stack they replaced stopped."""
    import os
    import signal

    cleaned = []

    def fake_run(args):
        try:
            os.kill(os.getpid(), signal.SIGTERM)  # the cancel arrives mid-run
            time.sleep(5)
            raise AssertionError("the SIGTERM did not interrupt the run")
        finally:
            os.kill(os.getpid(), signal.SIGTERM)  # a second one must not cut the cleanup short
            cleaned.append("down")

    monkeypatch.setattr(rmb, "run", fake_run)
    old = signal.getsignal(signal.SIGTERM)
    try:
        assert rmb.main(["--missions", "acceleration"]) == 130
    finally:
        signal.signal(signal.SIGTERM, old)
    assert cleaned == ["down"]


def test_the_run_sends_its_own_checkouts_track_and_records_it(tmp_path, world):
    # Mission Control's tracks folder is someone's checkout, maybe edited by hand: the run sends
    # the track as its own checkout has it, and the manifest says which one the sim drove
    tracks = _checkout(tmp_path) / "Content" / "tracks"
    tracks.mkdir(parents=True)
    (tracks / "t1.csv").write_text("blue,1.0,2.0,0,0,0,0\n")
    (tracks / "t1.env.json").write_text('{"seed": 1}')
    rc, _ = _run(tmp_path, world)
    assert rc == 0
    [load] = [c for c in world.calls if c.startswith("POST /api/track/t1.csv/load")]
    assert json.loads(load.split(" ", 2)[2]) == {"csv": "blue,1.0,2.0,0,0,0,0\n", "env": '{"seed": 1}'}
    [d] = (tmp_path / "results" / "mission").glob("*/*/seed1")
    track = json.loads((d / "manifest.json").read_text())["scenario"]["track"]
    assert track["source"] == "job" and track["sha256"] == "f" * 64


def test_a_track_the_checkout_lacks_is_mission_controls_own(tmp_path, world):
    rc, logs = _run(tmp_path, world)
    assert rc == 0
    assert "POST /api/track/t1.csv/load" in world.calls  # no body: Mission Control loads its file
    [d] = (tmp_path / "results" / "mission").glob("*/*/seed1")
    track = json.loads((d / "manifest.json").read_text())["scenario"]["track"]
    assert track["source"] == "mission_control" and track["sha256"] is None
    assert not any("its own copy" in str(x) for x in logs)


def test_track_files(tmp_path):
    tracks = tmp_path / "Content" / "tracks"
    tracks.mkdir(parents=True)
    (tracks / "a.csv").write_text("x")
    assert rmb.track_files("a.csv", tmp_path) == {"csv": "x", "env": None}
    assert rmb.track_files("b.csv", tmp_path) is None
    assert rmb.track_files("../a.csv", tmp_path) is None


def test_each_run_is_recorded_without_point_clouds_and_counted(tmp_path, world, docker):
    _run(tmp_path, world)
    [man] = (tmp_path / "results").glob("mission/*/*/seed*/manifest.json")
    topics = json.loads(man.read_text())["recording"]["topics"]
    assert topics["/odom"] == 7 and topics["/Path"] == 0 and set(topics) == set(rmb.BAG_TOPICS)
    assert not [t for t in rmb.BAG_TOPICS if "lidar" in t]
    [rec, probe] = [c for c in docker.calls if c[:2] == ["exec", "-d"]]
    assert "latency_probe.py" in probe[-1]
    assert rec[2] == rmb.CONTAINER and "ros2 bag record -s mcap " in rec[-1] and " -a" not in rec[-1]


def test_no_record_leaves_the_stack_alone(tmp_path, world, docker):
    _run(tmp_path, world, no_record=True)
    assert not [c for c in docker.calls if c[0] in ("exec", "cp")]


def _kills(docker):
    return [c for c in docker.calls if c[0] == "exec" and "kill -INT" in c[-1]]


def test_a_cancelled_run_stops_the_recorder_in_the_running_stack(tmp_path, world, docker, monkeypatch):
    docker.others = ["ifssim-dv_pipeline_stack-1"]
    monkeypatch.setattr(rmb, "run_one", lambda *a, **k: (_ for _ in ()).throw(KeyboardInterrupt))
    with pytest.raises(KeyboardInterrupt):
        _run(tmp_path, world, stack="running")
    [kill] = _kills(docker)
    assert kill[1] == "ifssim-dv_pipeline_stack-1"
    assert not [c for c in docker.calls if c[0] == "cp" and ":" in c[1]]  # no bag copied out


def test_the_recordings_timing_joins_the_results(tmp_path, world, docker, monkeypatch):
    def timed(*args, timeout=120.0):
        r = docker(*args, timeout=timeout)
        if "timing.json" in args[-1]:  # the reader, passed as text
            r.stdout = json.dumps({"clock": [], "speed": [], "stamps": {}, "ms": {"/cone_slam/latency_ms": [[1, 4.0], [2, 6.0]]}})
        return r

    monkeypatch.setattr(rmb, "docker", timed)
    _run(tmp_path, world)
    res = _result(tmp_path)
    assert res["latency/slam_mean_ms"] == 5 and "race/finished" in res
    assert "latency/e2e_p99_ms" not in res  # not measured isn't 0
    [doc] = (tmp_path / "results").glob("mission/*/*/seed*/timing.json")
    assert json.loads(doc.read_text())["subject"].endswith("seed1")


def test_a_recording_that_cant_be_read_only_warns(tmp_path, world):
    _, logs = _run(tmp_path, world)
    assert any("timing isn't measured" in line for line in logs)
    assert not [k for k in _result(tmp_path) if k.startswith("latency/")]


def test_a_truncated_recording_only_warns(tmp_path, world, docker, monkeypatch):
    def cp(*args, timeout=120.0):
        if args[0] != "cp" or ":" not in args[1]:
            return docker(*args, timeout=timeout)
        Path(args[2]).mkdir(parents=True)
        (Path(args[2]) / "metadata.yaml").write_text("rosbag2_bagfile_information: {topics: [")
        return subprocess.CompletedProcess(args, 0, "", "")

    monkeypatch.setattr(rmb, "docker", cp)
    _, logs = _run(tmp_path, world)
    assert any("no recording of this run" in line for line in logs)
    [man] = (tmp_path / "results").glob("mission/*/*/seed*/manifest.json")
    assert "recording" not in json.loads(man.read_text())


def test_the_recording_leaves_the_stack_once_copied(tmp_path, world, docker):
    _run(tmp_path, world)
    after = docker.calls[[c[0] == "cp" and ":" in c[1] for c in docker.calls].index(True) + 4]  # timing, SLAM's error and the driving are read in between
    assert after == ["exec", rmb.CONTAINER, "rm", "-rf", rmb.BAG_IN_STACK, rmb.PROBE_IN_STACK]


def test_what_the_recording_says_is_added_to_the_run(tmp_path, world, docker, monkeypatch):
    raw = {"clock": [], "speed": [], "ms": {"/cone_slam/latency_ms": [[1, 5.0]]}, "stamps": {},
           "truth": [[0, 0, 0, 0, 1.0], [rmb.timing_metrics.NS, 1, 0, 0, 1.0]], "odom": [], "track": [], "map": [],
           "slam": [[0, 0, 0, 0, 0], [rmb.timing_metrics.NS, 1, 0.5, 0, 0]], "scans": [], "paths": [], "steer": [], "target": [[0, 3.0]]}

    def read(*args, timeout=120.0):
        out = docker(*args, timeout=timeout)
        return subprocess.CompletedProcess(args, 0, json.dumps(raw), "") if "python3 -c" in args[-1] else out

    monkeypatch.setattr(rmb, "docker", read)
    _run(tmp_path, world)
    got = _result(tmp_path)
    assert got["latency/slam_p99_ms"] == 5.0 and got["slam/pos_err_max@driving_m"] == 0.5 and got["control/speed_err_mean_mps"] == 2
    assert not [k for k in got if k.startswith("odom/")]  # not recorded: missing, not zero
    [f] = (tmp_path / "results").glob("mission/*/*/seed*/map_drift.json")
    assert json.loads(f.read_text())["subject"].endswith("· seed1")


def test_live_lines_laps_and_throttled_counts(monkeypatch):
    out, now = [], [100.0]
    monkeypatch.setattr(rmb.time, "monotonic", lambda: now[0])
    live = rmb.LiveLines(2, out.append)
    ref = {"required_laps": 10, "lap_times": [], "doo_counter": 0, "oc_counter": 0}
    live.update(ref)
    assert out == []
    live.update(ref | {"lap_times": [41.23456], "doo_counter": 1})
    for doo in (2, 3, 4):  # a burst inside the throttle window
        live.update(ref | {"lap_times": [41.23456], "doo_counter": doo})
    live.update(ref | {"lap_times": [41.23456], "doo_counter": 4, "oc_counter": 1}, last=True)
    live.update({"lap_times": ["junk"]})  # a bad state is skipped, never raised
    live.update({"doo_counter": float("inf")})
    events = [json.loads(x.removeprefix("@progress ")) for x in out]
    assert events == [
        {"v": 1, "event": "lap", "k": 2, "lap": 1, "of": 10, "time_s": 41.235},
        {"v": 1, "event": "count", "k": 2, "cones": 1, "off_track": 0},
        {"v": 1, "event": "count", "k": 2, "cones": 4, "off_track": 1},
    ]


def test_every_sweep_point_and_repeat_keeps_its_own_results(tmp_path, world, monkeypatch):
    def job(value, repeat):
        spec = tmp_path / "spec.json"
        spec.write_text(json.dumps({"sweep_point": {"pipeline.slam_node.motion_model": value}, "repeat": repeat}))
        monkeypatch.setenv("BENCH_SPEC", str(spec))
        _run(tmp_path, world)

    for value in ("imu", "odom"):
        for repeat in (1, 2):
            job(value, repeat)
    runs = sorted((tmp_path / "results" / "mission").glob("*/*/seed1/manifest.json"))
    got = [(p.parents[2].name, json.loads(p.read_text())["scenario"]["name"], json.loads(p.read_text())["repeat"]) for p in runs]
    base = got[0][1].split("@")[0]
    assert got == [
        (f"{base}@motion_model=imu", f"{base}@motion_model=imu", 1),
        (f"{base}@motion_model=imu@rep2", f"{base}@motion_model=imu", 2),
        (f"{base}@motion_model=odom", f"{base}@motion_model=odom", 1),
        (f"{base}@motion_model=odom@rep2", f"{base}@motion_model=odom", 2),
    ]


def test_the_probe_notes_arrivals_and_stops_with_the_recorder(tmp_path, world, docker, monkeypatch):
    stamp = 100_000_000
    heard = {"stamps": {"/lidar_points": [[1_000_000, stamp, 0]], "/ctrl/cmd_internal": [[31_000_000, stamp, 0]]}}

    def timed(*args, timeout=120.0):
        r = docker(*args, timeout=timeout)
        if "timing.json" in args[-1]:
            r.stdout = json.dumps({"clock": [], "speed": [], "ms": {}, "stamps": {"/Conos_raw": [[2, stamp, 3]]}})
        elif args[-1].endswith("arrivals.json") and args[2] == "cat":
            r.stdout = json.dumps(heard)
        return r

    monkeypatch.setattr(rmb, "docker", timed)
    _run(tmp_path, world)
    [doc] = (tmp_path / "results").glob("mission/*/*/seed*/timing.json")
    assert json.loads(doc.read_text())["scans"]["rows"][0][-1] == 30
    assert any(c[0] == "exec" and "latency_probe.py /tmp" in c[-1] for c in docker.calls)
    assert all("kill -INT $q" in k[-1] for k in _kills(docker))


@pytest.mark.parametrize(
    "reply, sha, id_",
    [
        ({"commit": "0123456789ab", "dirty": False}, "0123456789ab", "0123456789ab"),
        ({"commit": "0123456789ab", "dirty": True}, "0123456789ab", "0123456789ab+dirty"),
        ({"error": "unknown method"}, "", "not recorded"),
        ({"error": "no build.json"}, "", "not recorded"),
        ({"commit": "unknown"}, "", "not recorded"),
        ({"commit": "0123456789ab"}, "0123456789ab", "0123456789ab"),
    ],
)
def test_sim_build_comes_from_the_running_build(reply, sha, id_):
    sim = rmb.Sim(*serve_sim(FakeWorld(build=reply)))
    got = sim.build_info()
    assert (got["plugin_sha"], got["id"]) == (sha, id_)


def test_build_info_script(tmp_path):
    """tools/build_info.sh, in a throwaway repo: clean, then dirty."""
    (tmp_path / "tools").mkdir()
    shutil.copy(Path(rmb.__file__).parents[1] / "build_info.sh", tmp_path / "tools")

    def git(*a):
        return subprocess.run(
            ["git", "-C", str(tmp_path), "-c", "user.name=t", "-c", "user.email=t@t", *a],
            check=True, capture_output=True, text=True,
        ).stdout.strip()

    def info():
        r = subprocess.run(["bash", str(tmp_path / "tools" / "build_info.sh")],
                           check=True, capture_output=True, text=True)
        return json.loads(r.stdout)

    git("init", "-q")
    git("add", ".")
    git("commit", "-qm", "c")
    got = info()
    assert got["commit"] == git("rev-parse", "--short=12", "HEAD") and got["dirty"] is False
    (tmp_path / "Source").mkdir()
    (tmp_path / "Source" / "new.cpp").write_text("x")
    assert info()["dirty"] is True


def test_another_jobs_runs_of_the_same_commit_are_not_overwritten(tmp_path):
    seed = tmp_path / "abc1234" / "seed1"
    seed.mkdir(parents=True)
    assert rmb._code_folder(tmp_path, "abc1234", {"batch_id": "20260101_000000_1_aaaa"}) == "abc1234"  # no spec there
    (seed / "spec.json").write_text('{"batch_id": "20260101_000000_1_aaaa"}')
    assert rmb._code_folder(tmp_path, "abc1234", {"batch_id": "20260101_000000_1_aaaa"}) == "abc1234"
    assert rmb._code_folder(tmp_path, "abc1234", {"batch_id": "20260102_000000_2_bbbb"}) == "abc1234-bbbb"
    assert rmb._code_folder(tmp_path, "abc1234", {}) == "abc1234"  # a run by hand


def test_the_position_is_read_between_the_referee_polls(tmp_path, monkeypatch):
    monkeypatch.setattr(rmb, "SAMPLE_S", 0.01)
    monkeypatch.setattr(rmb, "FINE_POLL_S", 0.1)
    world = FakeWorld(never_finishes=True)
    _run(tmp_path, world, timeout_s=0.5, poll_s=0.1)
    reads = [c.split(" ")[1] for c in world.calls if c.startswith("GET /api/")]
    assert reads.count("/api/vehicle/state") > 2 * reads.count("/api/event/state")
