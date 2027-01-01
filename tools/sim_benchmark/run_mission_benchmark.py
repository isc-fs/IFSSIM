#!/usr/bin/env python3
"""Mission benchmark: the pipeline drives the missions in the simulator, scored by the referee.

For each mission, track and repeat (in that order), one run:

  1. tear down the previous run's autonomy (Mission Control ``/api/pipeline/stop``);
  2. load the track, and reset the scenario with the repeat's seed (``resetScenario <seed>``:
     the sim's sensor noise is seeded too, so a repeat is a genuine sample);
  3. optionally move the car off the start gate by a seeded random offset (``start_pose.noise``);
  4. start the mission the way the operator panel does (``/api/event/start``: arm, wait for the
     pipeline to be ready, the EKF's calibration window with the brake held, go);
  5. follow the referee (``/api/event/state``) until it says finished, the car goes to AS Emergency, or the timeout;
  6. write the run: ``<results>/mission/<mission>_<track>/<code>/seed<k>/`` with ``manifest.json``
     (code, scenario, referee state), ``results.json`` (race metrics), ``laps.csv``,
     ``events.csv``, ``telemetry.csv`` (the layout bench-view's Sim pages read) and
     ``cones.csv`` (the track's cones, in telemetry's frame).

WHERE THE PIPELINE RUNS (``--pipeline-on``):

  bench_pc     On this computer. With ``--stack own`` (the default) the benchmark starts its own
               pipeline container (``bench-dv-stack``) from THIS checkout's ``pipeline/`` and sim
               bridge (``ros2/src``): a copy of them is mounted into the image (``$IFSSIM_DV_IMAGE``,
               else the one ``docker compose`` builds) and rebuilt at start-up, so the runs use
               exactly this checkout's pipeline commit, which is what gets recorded, and a bridge
               that reads the sim's sensor frames as this checkout's plugin writes them, however
               old the image is. This is how to try the benchmark on any of our computers, without
               the latte panda.
  latte_panda  On the latte panda. The benchmark's container runs only the sim bridge here; the
               pipeline (``ros2 launch bringup sim_pipeline.launch.py``: the autonomy against a
               bridge elsewhere) runs there, started and stopped by ``--panda-start`` /
               ``--panda-stop`` (e.g. over ``ssh``), which are required because how the latte panda
               is reached isn't settled yet (docs/PLAN.md in IFS-DV-BENCHWEB). ``--panda-sha``
               prints the commit it runs, recorded with every run.

``--stack running`` uses the ``dv_pipeline_stack`` that is already running instead (quick tries):
the code is then whatever that container has, and each run says so. Only one pipeline may drive
the sim, so ``--stack own`` refuses while another stack runs, unless ``--replace-stack`` (it stops
that one for the benchmark and starts it again at the end).

PARAMETER OVERRIDES (``--pipeline-overrides FILE``, JSON ``{node: {param: value}}``; the launcher
writes it from a spec's ``pipeline:`` section): checked against this checkout's
``pipeline/bringup/config/params.yaml`` (unknown node, unknown parameter or wrong type: refused
before anything runs), merged into it, and loaded by every launch of the benchmark's own stack.
``cone_detection`` means ``cone_detection_node`` (the same settings the simulator bag benchmark
calls ``cone_detection``). Needs ``--stack own`` on the bench PC, and a pipeline commit that has
``params.yaml``; each run records what was overridden.

The sim and Mission Control must already be up: the sim on ``--sim`` (default 127.0.0.1:41451;
from WSL in its default NAT mode, where 127.0.0.1 isn't Windows, WSL's gateway, which is),
Mission Control on ``--mc-url`` (default http://127.0.0.1:3000, ``--mc-key`` if it has an API key):
the UI's address, whose ``/api`` reaches the backend on every OS (its own port 8000 is not
published on Docker Desktop for Windows). This script itself needs no ROS: it's HTTP, the sim's
line protocol and ``docker``.

Progress (mission, track, lap) goes to ``$BENCH_PROGRESS_FILE`` when the launcher's worker sets it.

    python3 tools/sim_benchmark/run_mission_benchmark.py --missions acceleration,skidpad
    python3 tools/sim_benchmark/run_mission_benchmark.py --missions trackdrive --repeats 3 \\
        --start-noise --pipeline-on latte_panda --panda-start "ssh dv@panda ./start.sh" ...
"""

from __future__ import annotations

import argparse
import copy
import csv
import hashlib
import json
import math
import os
import random
import re
import shlex
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any

import yaml

import driving_metrics
import latency_probe
import slam_drift
import timing_metrics
from common import cpu_pressure_us

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
DEFAULTS_FILE = HERE / "missions.yaml"
MISSIONS = ("acceleration", "skidpad", "autocross", "trackdrive")
POSE_KEYS = ("noise", "lateral_m", "longitudinal_m", "yaw_deg")
MISSION_KEYS = ("mc_name", "tracks", "repeats", "start_pose", "laps", "timeout_s")
DOO_PENALTY_S = 2.0  # FS rules: +2 s per cone down or out
OC_PENALTY_S = 10.0  # +10 s per off course
START_TIMEOUT_S = 330.0  # /api/event/start: prepare (Numba JIT) + EKF calibration + go
POLL_S = 1.0
# The referee starts acceleration's clock when the event is set, not when the car crosses a line
# (FSDSReferee.cpp, "Acceleration starts it when the event is set"), so its time includes arming
# and the start sequence; "race/drive_time_s" counts from the car's first motion instead. The run
# is polled this fast until the car moves and for FINE_POLL_FOR_S after, to place that moment.
SET_OFF_MPS = 0.5
FINE_POLL_S = 0.2
FINE_POLL_FOR_S = 60.0
# The car's position is read this often between those polls, for telemetry.csv's path: 1 m at 10 m/s
# (1 s polls cut the corners, and the map showed the path over cones). The sim answers it off the game thread.
SAMPLE_S = 0.1
# FS-Rules T14.9 AS state bytes on /assi/state, and the pipeline's /dv/status
# DV_EMERGENCY (mission_control.interface_contract). Mission Control reports
# both in /api/event/state as as_state / dv_status.
AS_EMERGENCY, AS_DRIVING = 1, 3
DV_EMERGENCY = 5
# the UI; see the docstring. $IFSSIM_MC_URL names the backend directly (http://127.0.0.1:8000)
# where the UI's container isn't up.
MC_URL = os.environ.get("IFSSIM_MC_URL", "http://127.0.0.1:3000")
# timeout_s counts SIM time when the sim reports it (getSimStatus "sim_time"): a slow
# sim (an editor build at 15 fps runs at 0.25x real time) must not fail a run it would
# finish. This many times timeout_s of real time still ends the run, in case the sim
# stalls and its clock stops.
WALL_BACKSTOP = 6.0
# A run's real-time factor (sim seconds per real second) below this marks its
# timing results as not holding: every frame is a fixed 1/60 s of sim time, so a
# slower sim gives the pipeline more time per sim second than it has on the car.
# The sim's HUD shows the same threshold (FFSDSRealTime::GoodFactor).
REAL_TIME_OK = 0.95
# How a run the sim crashed under is told apart from one the car failed (benchweb reads it too).
SIM_CRASHED = "sim crashed"
# Set by headless_run when it started the sim: where to ask it for a new one (headless_run/orchestrate.py).
RESTART_ENV = "IFSSIM_SIM_RESTART"
# set by the local queue: don't replace a stack that is driving the sim right now
KEEP_DRIVE_ENV = "BENCH_KEEP_DRIVE"
RESTART_TIMEOUT_S = 1500.0  # a sim's first boot, Mission Control seeing it, and keeping real time

# --speed-factor runs the pipeline's sessions in slow motion (the sim's
# setSpeedFactor, docs/sim_timing.md): 1 is real time, 0.25 gives the
# pipeline four times its real time per sim second, for comparing algorithms
# without the PC's speed in the result. real_time_ok is then judged against
# that speed.
MIN_SPEED_FACTOR = 0.05


class BenchmarkError(Exception):
    """Something the run can't recover from (sim or Mission Control not there, bad settings)."""


# ------------------------------------------------------------------ settings
def load_missions(path: Path = DEFAULTS_FILE) -> dict[str, dict]:
    return yaml.safe_load(path.read_text())


def mission_settings(
    names: list[str],
    *,
    defaults: dict[str, dict] | None = None,
    repeats: int | None = None,
    laps: int | None = None,
    timeout_s: float | None = None,
    start_noise: bool | None = None,
    tracks: list[str] | None = None,
    overrides: dict[str, dict] | None = None,
) -> dict[str, dict]:
    """Each mission's settings: the defaults, then the flags (for every mission), then per-mission
    ``overrides`` (``{"trackdrive": {"laps": 3}}``). Unknown missions or keys are refused."""
    base = defaults or load_missions()
    out = {}
    for name in names:
        if name not in base:
            raise BenchmarkError(f"unknown mission {name!r} (known: {', '.join(base)})")
        m = copy.deepcopy(base[name])
        if repeats is not None:
            m["repeats"] = repeats
        if laps is not None:
            m["laps"] = laps
        if timeout_s is not None:
            m["timeout_s"] = timeout_s
        if start_noise is not None:
            m["start_pose"]["noise"] = start_noise
        if tracks:
            m["tracks"] = list(tracks)
        for k, v in ((overrides or {}).get(name) or {}).items():
            if k not in MISSION_KEYS:
                raise BenchmarkError(
                    f"{name}: unknown setting {k!r} (known: {', '.join(MISSION_KEYS)})"
                )
            if k == "start_pose":
                bad = set(v) - set(POSE_KEYS)
                if bad:
                    raise BenchmarkError(
                        f"{name}.start_pose: unknown {', '.join(sorted(bad))}"
                    )
                m["start_pose"].update(v)
            else:
                m[k] = v
        if (
            not m["tracks"]
            or int(m["repeats"]) < 1
            or int(m["laps"]) < 1
            or float(m["timeout_s"]) <= 0
        ):
            raise BenchmarkError(
                f"{name}: needs tracks, repeats >= 1, laps >= 1 and a timeout"
            )
        out[name] = m
    return out


@dataclass
class PlannedRun:
    index: int
    mission: str
    track: str
    seed: int  # the repeat, 1-based
    settings: dict[str, Any]


def plan(missions: dict[str, dict]) -> list[PlannedRun]:
    """Every run in order: missions as given, then tracks, then repeats."""
    runs: list[PlannedRun] = []
    for name, m in missions.items():
        for track in m["tracks"]:
            for seed in range(1, int(m["repeats"]) + 1):
                runs.append(PlannedRun(len(runs), name, track, seed, m))
    return runs


# ------------------------------------------------------------------ the sim and Mission Control
SIM_PORT = 41451


def wsl_windows_host() -> str | None:
    """Windows' address from WSL (WSL's default gateway), or None when this isn't WSL."""
    try:
        if "microsoft" not in Path("/proc/sys/kernel/osrelease").read_text().lower():
            return None
        for line in Path("/proc/net/route").read_text().splitlines()[1:]:
            f = line.split()
            if len(f) > 2 and f[1] == "00000000":
                return socket.inet_ntoa(int(f[2], 16).to_bytes(4, "little"))
    except (OSError, ValueError):
        pass
    return None


def _reachable(host: str, port: int, timeout: float = 2.0) -> bool:
    try:
        socket.create_connection((host, port), timeout=timeout).close()
        return True
    except OSError:
        return False


def sim_address(given: str | None) -> tuple[str, int]:
    """``--sim`` as (host, port); without it 127.0.0.1, or Windows when run from WSL in NAT mode.

    A worker in WSL drives the sim running on Windows: in WSL's mirrored networking mode
    127.0.0.1 reaches it, in the default NAT mode only WSL's gateway does.
    """
    if given:
        host, port = given.rsplit(":", 1)
        return host, int(port)
    host = "127.0.0.1"
    windows = wsl_windows_host()
    if windows and not _reachable(host, SIM_PORT) and _reachable(windows, SIM_PORT):
        host = windows
    return host, SIM_PORT


SIM_BUILD_NOT_RECORDED = {"id": "not recorded", "plugin_sha": ""}


class Sim:
    """The sim's RPC: one command per line, one JSON (or text) answer per line."""

    def __init__(
        self, host: str = "127.0.0.1", port: int = SIM_PORT, timeout: float = 30.0
    ) -> None:
        self.host, self.port, self.timeout = host, port, timeout

    def cmd(self, line: str) -> str:
        try:
            with socket.create_connection(
                (self.host, self.port), timeout=self.timeout
            ) as s:
                s.sendall((line + "\n").encode())
                buf = b""
                while b"\n" not in buf:
                    chunk = s.recv(65536)
                    if not chunk:
                        break
                    buf += chunk
        except OSError as e:
            raise BenchmarkError(
                f"the sim at {self.host}:{self.port} isn't reachable ({e})"
            ) from None
        return buf.split(b"\n", 1)[0].decode(errors="replace")

    def json(self, line: str) -> dict:
        try:
            out = json.loads(self.cmd(line) or "{}")
        except ValueError:
            return {}
        return out if isinstance(out, dict) else {}

    def speed_factor(self) -> float | None:
        """The speed set for while the pipeline drives (1 real time), or None (an older build)."""
        try:
            f = self.json("getSimStatus").get("speed_factor")
        except BenchmarkError:
            return None
        return float(f) if isinstance(f, (int, float)) and not isinstance(f, bool) else None

    def build_info(self) -> dict[str, Any]:
        """manifest.json's code.sim_build: what the running build says it was made from
        (its build.json). An older build, or one without the file, is not recorded."""
        try:
            info = self.json("getBuildInfo")
        except BenchmarkError:
            info = {}
        commit = info.get("commit")
        if not isinstance(commit, str) or not re.fullmatch(r"[0-9a-f]{7,40}", commit):
            return dict(SIM_BUILD_NOT_RECORDED)
        dirty = info.get("dirty") if isinstance(info.get("dirty"), bool) else None  # None: not said
        return {
            "id": commit + ("+dirty" if dirty else ""),
            "plugin_sha": commit,
            "dirty": dirty,
            "built": str(info.get("built") or ""),
        }

    def set_speed_factor(self, speed: float) -> None:
        reply = self.json(f"setSpeedFactor {speed:g}")
        if not reply.get("ok"):
            raise BenchmarkError(
                f"the sim refused setSpeedFactor {speed:g} ({reply.get('error') or 'an older build?'})"
            )

    def sim_time(self) -> float | None:
        """The sim's game clock in seconds, or None (a build that doesn't report it, or no answer)."""
        try:
            t = self.json("getSimStatus").get("sim_time")
        except BenchmarkError:
            return None
        return float(t) if isinstance(t, (int, float)) and not isinstance(t, bool) else None


class MissionControl:
    def __init__(
        self,
        url: str = MC_URL,
        key: str | None = None,
        timeout: float = 30.0,
    ) -> None:
        self.url, self.key, self.timeout = url.rstrip("/"), key, timeout

    def call(
        self,
        method: str,
        path: str,
        body: dict | None = None,
        timeout: float | None = None,
    ) -> tuple[int, Any]:
        headers = {"Content-Type": "application/json"}
        if self.key:
            headers["X-API-Key"] = self.key
        req = urllib.request.Request(
            self.url + path,
            method=method,
            headers=headers,
            data=json.dumps(body).encode()
            if body is not None
            else (b"" if method == "POST" else None),
        )
        try:
            with urllib.request.urlopen(req, timeout=timeout or self.timeout) as r:
                raw = r.read()
                return r.status, json.loads(raw) if raw else None
        except urllib.error.HTTPError as e:
            try:
                return e.code, json.loads(e.read() or b"null")
            except ValueError:
                return e.code, None
        except (urllib.error.URLError, TimeoutError, OSError) as e:
            raise BenchmarkError(
                f"Mission Control at {self.url} isn't reachable ({e})"
            ) from None

    def get(self, path: str) -> Any:
        status, body = self.call("GET", path)
        return body if status == 200 else None

    def post(
        self, path: str, body: dict | None = None, timeout: float | None = None
    ) -> tuple[int, Any]:
        return self.call("POST", path, body, timeout)


# ------------------------------------------------------------------ where the pipeline runs
@dataclass
class PipelineHost:
    where: str  # bench_pc | latte_panda
    start: str | None = None
    stop: str | None = None
    sha_cmd: str | None = None
    sha: str | None = None

    def check(self) -> None:
        if self.where not in ("bench_pc", "latte_panda"):
            raise BenchmarkError(
                f"--pipeline-on: bench_pc or latte_panda, not {self.where!r}"
            )
        if self.where == "latte_panda" and not (self.start and self.stop):
            raise BenchmarkError(
                "--pipeline-on latte_panda needs --panda-start and --panda-stop: the commands that start "
                "and stop the pipeline on the latte panda (how it's reached isn't settled yet). "
                "To try the benchmark without it, use --pipeline-on bench_pc."
            )

    def _run(self, what: str, command: str) -> str:
        r = subprocess.run(
            command,
            shell=True,
            capture_output=True,
            text=True,
            check=False,
            timeout=600,
        )
        if r.returncode != 0:
            raise BenchmarkError(
                f"{what} failed ({r.returncode}): {(r.stderr or r.stdout).strip()[:300]}"
            )
        return r.stdout.strip()

    def up(self, log) -> None:
        if self.where == "latte_panda":
            log(f"starting the pipeline on the latte panda: {self.start}")
            self._run("--panda-start", self.start)
        if self.sha_cmd:
            try:
                self.sha = self._run("--panda-sha", self.sha_cmd).split()[0]
            except (BenchmarkError, IndexError):
                self.sha = None

    def down(self, log) -> None:
        if self.where == "latte_panda" and self.stop:
            log("stopping the pipeline on the latte panda")
            try:
                self._run("--panda-stop", self.stop)
            except (BenchmarkError, subprocess.TimeoutExpired) as e:
                log(f"warning: {e}")


# ------------------------------------------------------------------ the pipeline stack
CONTAINER = "bench-dv-stack"
WS = "/dv_pipeline_stack_ws"
# the sim, seen from the stack's container, as docker-compose.yml's dv_pipeline_stack sees it:
# under --network host, 127.0.0.1 is this computer only on Linux; on Docker Desktop for Windows
# it is the Linux VM's own, and this computer is host.docker.internal
SIM_HOST = "host.docker.internal"
NETWORK = ["--network", "host", "--add-host", f"{SIM_HOST}:host-gateway"]
DEFAULT_IMAGE = "ifssim-dv_pipeline_stack:latest"  # what `docker compose build` makes
STACK_READY = (
    "IFSSIM ROS stack starting"  # the entrypoint says it after the rebuild and warmup
)
STACK_UP_TIMEOUT_S = 1200.0  # rebuild (C++ too) + a cold Numba cache
# The stack's colcon build/ and install/ live in named volumes between runs, one pair per image:
# a new volume starts as a copy of the image's own build, so the first run rebuilds what the
# checkout changed and later runs only what changed since. A new image gets fresh volumes and
# the old ones are removed. Clear them by hand with
# `docker volume rm $(docker volume ls -q -f name=bench_ws_)`.
# colcon re-runs every Python package's setup.py even with nothing to rebuild (~22 s for the
# stack), so the stack also gets a hash of its sources (DV_SRC_HASH) and the entrypoint skips
# colcon when the cached build was made from the same ones.
BUILD_CACHE = "bench_ws_"
PARAMS = Path("bringup") / "config" / "params.yaml"
SLAM_NODE = Path("cone_slam") / "cone_slam" / "cone_graph_slam_node.py"  # reads DV_SLAM_GT_CONES
BRIDGE_SRC = Path("ros2") / "src"  # the sim bridge's packages, in the IFSSIM checkout
BRIDGE_PKG = "ifssim_bridge"  # the one a panda run builds: the pipeline is the panda's
COMPONENT_ALIASES = {"cone_detection": "cone_detection_node"}


def docker(*args: str, timeout: float = 120.0) -> subprocess.CompletedProcess:
    """Run ``docker`` (tests replace this)."""
    try:
        return subprocess.run(
            ["docker", *args],
            capture_output=True,
            text=True,
            check=False,
            timeout=timeout,
        )
    except (OSError, subprocess.TimeoutExpired) as e:
        raise BenchmarkError(f"docker {args[0]}: {e}") from None


def source_hash(src: Path) -> str:
    """A hash of every file under src (paths and contents), to tell the stack's entrypoint
    whether its cached build was made from these sources."""
    h = hashlib.sha256()
    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        h.update(f.relative_to(src).as_posix().encode() + b"\0")
        h.update(f.read_bytes())
    return h.hexdigest()


def build_cache(image: str) -> list[tuple[str, str]]:
    """The named volumes (and the workspace folders they hold) that keep the stack's colcon
    build between runs of this image (see BUILD_CACHE); none if the image can't be inspected.
    Removes the volumes of other images, best effort: one still in use stays."""
    r = docker("image", "inspect", "-f", "{{.Id}}", image)
    key = r.stdout.strip().removeprefix("sha256:")[:12] if r.returncode == 0 else ""
    if not key:
        return []
    mine = f"{BUILD_CACHE}{key}_"
    listed = docker("volume", "ls", "-q", "--filter", f"name={BUILD_CACHE}").stdout.split()
    for name in listed:
        if name.startswith(BUILD_CACHE) and not name.startswith(mine):
            docker("volume", "rm", name)
    return [(f"{mine}{folder}", folder) for folder in ("build", "install")]


def stack_cpu_args(env) -> list[str]:
    """Extra ``docker run`` flags for the stack from the environment (the GPU box's CI sets them).

    ``BENCH_CPU_SHARES``: the container's CPU weight (Docker's default is 1024, the same as
    every other service on the box). Raised, the pipeline keeps its CPU when other jobs
    share the machine.
    ``DV_VIZ_RELAY``: ``false`` skips viz_relay, the sim's in-game pipeline view, which
    nobody sees in a headless run and which costs about half a core.
    """
    args: list[str] = []
    shares = (env.get("BENCH_CPU_SHARES") or "").strip()
    if shares:
        if not shares.isdigit() or int(shares) < 2:
            raise BenchmarkError(f"BENCH_CPU_SHARES must be a whole number >= 2, not {shares!r}")
        args += ["--cpu-shares", shares]
    viz = (env.get("DV_VIZ_RELAY") or "").strip()
    if viz:
        args += ["-e", f"DV_VIZ_RELAY={viz}"]
    return args


def running_stacks() -> list[str]:
    """Other pipeline stack containers running now (docker compose's dv_pipeline_stack)."""
    r = docker("ps", "--format", "{{.Names}}")
    return [n for n in r.stdout.split() if "dv_pipeline_stack" in n and n != CONTAINER]


def _kind(v: Any) -> str:
    if isinstance(v, bool):
        return "true/false"
    if isinstance(v, int):
        return "an integer"
    if isinstance(v, float):
        return "a number"
    return (
        "a list"
        if isinstance(v, list)
        else "a string"
        if isinstance(v, str)
        else type(v).__name__
    )


def merged_params(
    params_file: Path, overrides: dict[str, dict]
) -> tuple[str, dict[str, Any]]:
    """``params.yaml`` with ``overrides`` applied. Returns (the file's new text, {"node.param": value}
    of what changed). Every problem is reported at once."""
    if not params_file.is_file():
        raise BenchmarkError(
            f"parameter overrides need the pipeline's {PARAMS} (added in IFS09-DV-PIPELINE #8); "
            f"this checkout's pipeline commit predates it"
        )
    doc = yaml.safe_load(params_file.read_text()) or {}
    errors, changed = [], {}
    for comp, values in overrides.items():
        node = COMPONENT_ALIASES.get(comp, comp)
        params = (doc.get(node) or {}).get("ros__parameters")
        if not isinstance(params, dict):
            errors.append(f"{comp}: not a node in {PARAMS} ({', '.join(doc)})")
            continue
        if not isinstance(values, dict):
            errors.append(f"{comp}: must be a mapping of parameter to value")
            continue
        for key, value in values.items():
            # a dotted name is a nested parameter: "ekf.q_pos" is ekf: {q_pos: ...}
            *parents, name = str(key).split(".")
            target = params
            for part in parents:
                target = target.get(part) if isinstance(target, dict) else None
            if not isinstance(target, dict) or name not in target:
                errors.append(f"{comp}.{key}: not a parameter of {node}")
                continue
            old = target[name]
            if _kind(old) == "a number" and _kind(value) == "an integer":
                value = float(
                    value
                )  # 1 for a double parameter is 1.0 (ROS refuses an int)
            if _kind(value) != _kind(old):
                errors.append(
                    f"{comp}.{key}: must be {_kind(old)} like its default {old!r}, not {value!r}"
                )
                continue
            target[name] = value
            changed[f"{node}.{key}"] = value
    if errors:
        raise BenchmarkError("pipeline overrides:\n  " + "\n  ".join(errors))
    note = "# params.yaml with the benchmark's overrides applied (run_mission_benchmark.py)\n"
    return note + yaml.safe_dump(doc, sort_keys=False), changed


@dataclass
class Stack:
    """The pipeline stack the runs drive: the benchmark's own container, or the running one."""

    mode: str  # own | running
    where: str  # bench_pc | latte_panda
    image: str
    checkout: Path
    sim_port: int = 41451
    overrides: dict[str, dict] = field(default_factory=dict)
    replace: bool = False
    changed: dict[str, Any] = field(default_factory=dict)
    true_cones: bool = False  # SLAM gets the track's real cones instead of perception's
    stopped: list[str] = field(default_factory=list)
    started: bool = False
    tmp: Path | None = None
    log_file: Path | None = None
    work_dir: Path | None = None  # where the pipeline copy goes (the results root; None: /tmp)

    def check(self) -> None:
        if self.mode not in ("own", "running"):
            raise BenchmarkError(f"--stack: own or running, not {self.mode!r}")
        if self.mode == "running" and self.where == "latte_panda":
            raise BenchmarkError(
                "--pipeline-on latte_panda needs --stack own: the running dv_pipeline_stack has its "
                "own pipeline, and two pipelines can't drive one sim"
            )
        if self.overrides and (self.mode != "own" or self.where != "bench_pc"):
            raise BenchmarkError(
                "pipeline overrides need --stack own and --pipeline-on bench_pc (they go into the "
                "benchmark's own stack; not yet to the running one or the latte panda)"
            )
        if self.overrides:  # before anything starts: a typo fails the job here
            _, self.changed = merged_params(
                pipeline_dir(self.checkout) / PARAMS, self.overrides
            )
        if self.true_cones:
            if self.mode != "own" or self.where != "bench_pc":
                raise BenchmarkError(
                    "--true-cones needs --stack own and --pipeline-on bench_pc: it starts the "
                    "benchmark's own stack with DV_SLAM_GT_CONES=1"
                )
            # a pipeline without the switch would ignore it, and the run would pass as "true cones"
            slam = pipeline_dir(self.checkout) / SLAM_NODE
            if not slam.is_file() or "DV_SLAM_GT_CONES" not in slam.read_text():
                raise BenchmarkError(f"--true-cones: this pipeline's {SLAM_NODE} doesn't read DV_SLAM_GT_CONES")
            self.changed["slam_node.debug_gt_cones"] = True  # kept in the run's record

    def up(self, log, wait_s: float = STACK_UP_TIMEOUT_S, poll_s: float = 5.0) -> None:
        if self.mode == "running":
            if not running_stacks():
                raise BenchmarkError(
                    "--stack running: no dv_pipeline_stack is running (docker compose up -d), "
                    "or leave --stack own to start one from this checkout"
                )
            return
        others = running_stacks()
        if others and not self.replace:
            raise BenchmarkError(
                f"another pipeline stack is running ({', '.join(others)}), and only one may drive the "
                "sim: stop it (docker compose stop dv_pipeline_stack), or pass --replace-stack to "
                "stop it for the benchmark and start it again after"
            )
        self.reach_sim()  # before anything is stopped or started
        for name in others:
            log(f"stopping {name} for the benchmark (started again at the end)")
            self.stopped.append(name)  # first: a cancel during the stop must start it again
            docker("stop", name, timeout=120)
        docker("rm", "-f", CONTAINER)
        run = [
            "run",
            "-d",
            "--name",
            CONTAINER,
            *NETWORK,
            # as docker-compose.yml: Fast DDS's shared-memory transport needs more than the
            # default 64 MB /dev/shm (else it falls back to UDP, much slower for the LiDAR)
            "--shm-size",
            "1g",
            "--memory",
            "8g",
            "--memory-swap",
            "8g",
            "-e",
            f"IFSSIM_HOST={SIM_HOST}",
            "-e",
            f"IFSSIM_PORT={self.sim_port}",
            "-e",
            f"ROS_DOMAIN_ID={os.environ.get('ROS_DOMAIN_ID', '0')}",
            # emulated boards (IFS-vHIL), when the run spec asks for them (launch/boards.py)
            *[a for v in ("IFSSIM_VHIL_BOARDS", "IFSSIM_VHIL_TORQUE") if v in os.environ for a in ("-e", f"{v}={os.environ[v]}")],
            "-e",
            "NUMBA_CACHE_DIR=/numba_cache",
            "-v",
            "bench_numba_cache:/numba_cache",
            "-e",
            f"FASTRTPS_DEFAULT_PROFILES_FILE={WS}/fastdds_profile.xml",
        ]
        run += stack_cpu_args(os.environ)
        for var in ("OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "OMP_NUM_THREADS"):
            run += [
                "-e",
                f"{var}={os.environ.get(var, '2')}",
            ]  # as docker-compose.yml (#247)
        if self.where == "bench_pc":
            # a copy of this checkout's pipeline: the container builds into it, never into the checkout.
            # It sits next to the results, not in /tmp: snap's Docker has a /tmp of its own and
            # mounts a host /tmp folder as an empty one, so the stack built nothing (#837).
            if self.work_dir is not None:
                self.work_dir.mkdir(parents=True, exist_ok=True)
            self.tmp = Path(
                tempfile.mkdtemp(prefix="bench-dv-stack-", dir=self.work_dir)
            )
            src = self.tmp / "pipeline"
            shutil.copytree(
                pipeline_dir(self.checkout), src, ignore=shutil.ignore_patterns(".git")
            )
            if self.overrides:
                text, changed = merged_params(src / PARAMS, self.overrides)
                self.changed.update(changed)
                (src / PARAMS).write_text(text)
                log(
                    "pipeline overrides: "
                    + ", ".join(f"{k}={v!r}" for k, v in self.changed.items())
                )
            # ... and of its sim bridge (ros2/src): the image's own is from whenever it was
            # built, and a bridge older or newer than the sim misreads its sensor stream
            # (#875 grew the frame; a 2026-11-09 image fed the pipeline a few Hz of IMU).
            bridge = self.tmp / "ros2"
            if (self.checkout / BRIDGE_SRC).is_dir():
                shutil.copytree(
                    self.checkout / BRIDGE_SRC, bridge, ignore=shutil.ignore_patterns(".git")
                )
            for pkg in sorted(
                p
                for d in (src, bridge)
                if d.is_dir()
                for p in d.iterdir()
                if (p / "package.xml").is_file()
            ):
                run += ["-v", f"{pkg}:{WS}/src/{pkg.name}"]
            cache = build_cache(self.image)
            for volume, folder in cache:
                run += ["-v", f"{volume}:{WS}/{folder}"]
            if cache:
                run += ["-e", f"DV_SRC_HASH={source_hash(self.tmp)}"]
            if self.true_cones:
                run += ["-e", "DV_SLAM_GT_CONES=1"]
            run += ["-e", "DV_REBUILD_ON_STARTUP=true", self.image]
            ready = STACK_READY
        else:  # the latte panda runs the pipeline: here only the sim bridge
            # The image's own bridge is from whenever it was built, and a bridge older or newer than
            # the sim misreads its sensor stream: a 2026-11-12 image gave /clock and /imu at 9 Hz
            # instead of 60, and the pipeline on the panda drove blind. So the bridge is built from
            # this checkout, as in the full stack, but only it: the pipeline is the panda's.
            bridge_src = self.checkout / BRIDGE_SRC / BRIDGE_PKG
            rebuild = ""
            if bridge_src.is_dir():
                if self.work_dir is not None:
                    self.work_dir.mkdir(parents=True, exist_ok=True)
                self.tmp = Path(
                    tempfile.mkdtemp(prefix="bench-dv-stack-", dir=self.work_dir)
                )
                bridge = self.tmp / "ros2" / BRIDGE_PKG
                shutil.copytree(bridge_src, bridge, ignore=shutil.ignore_patterns(".git"))
                run += ["-v", f"{bridge}:{WS}/src/{BRIDGE_PKG}"]
                for volume, folder in build_cache(self.image):
                    run += ["-v", f"{volume}:{WS}/{folder}"]
                stamp = f"{WS}/build/.dv_bridge_hash"
                digest = source_hash(bridge)
                rebuild = (
                    f"export AMENT_PREFIX_PATH={WS}/install/fs_msgs:{WS}/install/dv_msgs:$AMENT_PREFIX_PATH && "
                    f"cd {WS} && "
                    f'{{ [ "$(cat {stamp} 2>/dev/null)" = {digest} ] || '
                    f"{{ rm -f {stamp} && colcon build --symlink-install --packages-select {BRIDGE_PKG} "
                    f"&& echo {digest} > {stamp}; }}; }} && "
                )
            launch = (
                f"source /opt/ros/humble/setup.bash && source {WS}/install/setup.bash && "
                # the image's entrypoint adds these ament_cmake packages, and
                # --entrypoint bash skips it: without them ros2 launch can't
                # find ifssim_bridge
                f"export AMENT_PREFIX_PATH={WS}/install/fs_msgs:{WS}/install/ifssim_bridge:"
                f"{WS}/install/dv_msgs:$AMENT_PREFIX_PATH && "
                f"{rebuild}"
                + (
                    f"source {WS}/install/setup.bash && "
                    f"export AMENT_PREFIX_PATH={WS}/install/fs_msgs:{WS}/install/ifssim_bridge:"
                    f"{WS}/install/dv_msgs:$AMENT_PREFIX_PATH && "
                    if rebuild
                    else ""
                )
                + f'echo "{STACK_READY} (bridge only)" && '
                f"exec ros2 launch {WS}/bridge.launch.py host:={SIM_HOST} port:={self.sim_port}"
            )
            run += ["--entrypoint", "bash", self.image, "-c", launch]
            ready = STACK_READY
        # before docker run: a cancel during it may still leave a container, which down() removes
        self.started = True
        log(
            f"starting the pipeline stack ({'pipeline and sim bridge from this checkout' if self.where == 'bench_pc' else 'sim bridge from this checkout, the pipeline is on the latte panda'}, {self.image})"
        )
        r = docker(*run, timeout=600)
        if r.returncode != 0:
            raise BenchmarkError(
                f"docker run {self.image}: {(r.stderr or r.stdout).strip()[:300]}"
            )
        t0 = time.monotonic()
        while True:
            state = docker(
                "inspect", "-f", "{{.State.Running}}", CONTAINER
            ).stdout.strip()
            logs = docker("logs", CONTAINER, timeout=60)
            text = (logs.stdout or "") + (logs.stderr or "")
            if state != "true":
                tail = "\n".join(text.strip().splitlines()[-15:])
                raise BenchmarkError(
                    f"the pipeline stack stopped while starting:\n{tail}"
                )
            if ready is None or ready in text:
                break
            if time.monotonic() - t0 > wait_s:
                raise BenchmarkError(
                    f"the pipeline stack didn't come up within {wait_s:.0f} s"
                )
            time.sleep(poll_s)
        log(f"pipeline stack up ({time.monotonic() - t0:.0f} s)")

    def remove_work_copy(self, log, as_root: bool) -> None:
        """Delete the copy of the pipeline and the bridge (``self.tmp``). The stack's container
        ran as root and left root-owned files (``__pycache__``) anywhere under both ``pipeline/``
        and ``ros2/``, which the user can't delete: so everything inside goes from a container,
        as root, and the folder itself (ours) after. Best effort: it never hides the run's own
        result, and if something stays it says where and how to remove it."""
        tmp, self.tmp = self.tmp, None
        if tmp is None or not tmp.exists():
            return
        wipe = ["run", "--rm", "--entrypoint", "find", "-v", f"{tmp}:/copy", self.image,
                "/copy", "-mindepth", "1", "-delete"]
        if as_root:
            try:
                r = docker(*wipe, timeout=300)
                if r.returncode != 0:
                    log(f"warning: removing the stack's work copy as root failed: "
                        f"{(r.stderr or r.stdout).strip()[:200]}")
            except BenchmarkError as e:
                log(f"warning: removing the stack's work copy as root failed: {e}")
        shutil.rmtree(tmp, ignore_errors=True)
        if tmp.exists():
            log(f"warning: the stack's work copy {tmp} is still there (root-owned files); remove it with: "
                f"docker {' '.join(wipe)} && rmdir {tmp}")

    def reach_sim(self) -> None:
        """Whether the stack's container can reach the sim. Its entrypoint says it is up before
        the bridge connects, so an unreachable sim would otherwise only show as missions that
        never start."""
        probe = f"timeout 5 bash -c '</dev/tcp/{SIM_HOST}/{self.sim_port}'"
        r = docker(
            "run", "--rm", *NETWORK, "--entrypoint", "bash", self.image, "-c", probe
        )
        if r.returncode != 0:
            detail = (r.stderr or r.stdout).strip()[:300]
            raise BenchmarkError(
                f"the pipeline stack's container can't reach the sim at "
                f"{SIM_HOST}:{self.sim_port}: is the sim running? {detail}".strip()
            )

    def restart_stopped(self, log) -> None:
        for name in self.stopped:
            log(f"starting {name} again")
            # stop first: a cancel kills the docker CLI but not the daemon's stop, and a start
            # while the container still counts as running does nothing, then it stops
            docker("stop", name, timeout=120)
            docker("start", name)

    def down(self, log, results: Path | None = None) -> None:
        if not self.started:
            self.restart_stopped(log)  # stopped, then failed before our stack ran
            self.remove_work_copy(log, as_root=False)  # made, then failed before the container ran
            return
        if results is not None:
            logs = docker("logs", CONTAINER, timeout=60)
            try:
                results.mkdir(parents=True, exist_ok=True)
                self.log_file = (
                    results / f"stack_{datetime.now(timezone.utc):%Y%m%d_%H%M%S}.log"
                )
                self.log_file.write_text((logs.stdout or "") + (logs.stderr or ""))
            except OSError:
                pass
        docker("rm", "-f", CONTAINER)
        self.restart_stopped(log)
        self.remove_work_copy(log, as_root=True)


# ------------------------------------------------------------------ one run
# ------------------------------------------------------------------ the light recording
# Every topic the reports of a driving check need, and no point clouds: a run's folder keeps them
# as a bag (bag/), which stays on the runner (tools/ifsbench/bundle.py). The recorder subscribes,
# so the nodes that only publish to a subscriber do. A pipeline commit without one of these
# leaves it out: its metrics are "not measured".
BAG_TOPICS = (
    "/clock",
    # time per stage
    "/cone_detection/latency_ms", "/cone_detection/ground_ms",
    "/cone_detection/ransac_ms",  # ground removal, as older pipelines call it
    "/cone_detection/dbscan_ms", "/cone_detection/fit_ms", "/cone_slam/latency_ms",
    "/path_planning/latency_ms", "/control/latency_ms", "/odom_diag/latency_ms",
    # SLAM and odometry
    "/Conos_raw", "/Conos", "/slam/pose", "/cone_slam/gt_aligned", "/odom", "/odom_diag/slip_flag",
    # planning and control
    "/Path", "/ctrl/cmd_internal", "/control/v_set_mps",
    # truth from the sim
    "/testing_only/odom", "/testing_only/track",
)
ROS_IN_STACK = (
    f"source /opt/ros/humble/setup.bash && source {WS}/install/setup.bash && "
    # as the image's entrypoint: the packages with the messages of fs_msgs and dv_msgs
    f"export AMENT_PREFIX_PATH={WS}/install/fs_msgs:{WS}/install/dv_msgs:$AMENT_PREFIX_PATH"
)
BAG_IN_STACK = "/tmp/bench_bag"  # inside the stack's container, copied to the run's folder after

PROBE_IN_STACK = "/tmp/bench_probe"  # latency_probe.py and what it imports; it writes arrivals.json there


def start_recording(container: str, log) -> None:
    """``ros2 bag record`` of ``BAG_TOPICS`` in the stack's container, and next to it latency_probe.py, which
    notes when each scan and command arrives (the recording has no point clouds). Never fails the run."""
    record = (
        f"{ROS_IN_STACK} && "
        f"rm -rf {BAG_IN_STACK} && echo $$ > {BAG_IN_STACK}.pid && "
        f"exec ros2 bag record -s mcap --storage-preset-profile zstd_fast "
        f"-o {BAG_IN_STACK} {' '.join(BAG_TOPICS)}"
    )
    try:
        r = docker("exec", "-d", container, "bash", "-c", record)
        if r.returncode != 0:
            log(f"warning: the run isn't recorded: {(r.stderr or r.stdout).strip()[:200]}")
    except BenchmarkError as e:
        log(f"warning: the run isn't recorded: {e}")
    try:
        docker("exec", container, "bash", "-c", f"rm -rf {PROBE_IN_STACK} && mkdir {PROBE_IN_STACK}")
        for mod in (latency_probe, timing_metrics):
            docker("cp", mod.__file__, f"{container}:{PROBE_IN_STACK}/")
        docker("exec", "-d", container, "bash", "-c",
               f"{ROS_IN_STACK} && echo $$ > {PROBE_IN_STACK}/pid && "
               f"exec python3 {PROBE_IN_STACK}/latency_probe.py {PROBE_IN_STACK}/arrivals.json")
    except BenchmarkError as e:
        log(f"warning: the scans' arrivals aren't noted: {e}")


def add_metrics(container: str, run_dir: Path, log) -> None:
    """What the recording says about timing, SLAM, the odometry and the driving: a file of each in the run's folder and their
    numbers in ``results.json``. The recording is read in the container, which has ROS. Never fails the run."""
    for what, mod in (("timing", timing_metrics), ("SLAM and odometry error", slam_drift), ("driving", driving_metrics)):
        try:
            r = docker("exec", container, "bash", "-c",
                       f"{ROS_IN_STACK} && exec python3 -c {shlex.quote(Path(mod.__file__).read_text())} {BAG_IN_STACK}",
                       timeout=300)
            if r.returncode != 0:
                raise BenchmarkError((r.stderr or r.stdout).strip()[-300:])
            raw = json.loads(r.stdout)
            if mod is timing_metrics:
                raw["arrivals"] = read_arrivals(container, log)
            doc = mod.record(raw, f"{run_dir.parents[1].name} · {run_dir.name}")
            results = json.loads((run_dir / "results.json").read_text()) | mod.numbers(doc)
        except (BenchmarkError, OSError, ValueError, KeyError, TypeError, ZeroDivisionError) as e:
            log(f"warning: this run's {what} isn't measured: {e}")
            continue
        (run_dir / mod.FILE).write_text(json.dumps(doc, separators=(",", ":")))
        (run_dir / "results.json").write_text(json.dumps(results, indent=2))


def read_arrivals(container: str, log) -> dict:
    """What the probe heard; {} (the time from arrival is "not measured") when it wrote nothing."""
    try:
        return json.loads(docker("exec", container, "cat", f"{PROBE_IN_STACK}/arrivals.json").stdout)
    except (BenchmarkError, ValueError) as e:
        log(f"warning: the time from the scans' arrival isn't measured: {e}")
        return {}


def stop_recording(container: str, run_dir: Path | None, log) -> None:
    """Close the recording, move it to ``run_dir/bag`` and note in the manifest how many
    messages each topic had. ``run_dir`` None (the run was cut short): only close it.
    Never fails the run."""
    try:
        # SIGINT, then wait (at most 20 s) for the recorder to write its metadata and the probe its file
        docker("exec", container, "bash", "-c",
               f"q=$(cat {PROBE_IN_STACK}/pid 2>/dev/null); rm -f {PROBE_IN_STACK}/pid; [ -n \"$q\" ] && kill -INT $q; "
               f"p=$(cat {BAG_IN_STACK}.pid) && rm {BAG_IN_STACK}.pid && kill -INT $p && "
               "for i in $(seq 100); do ! kill -0 $p 2>/dev/null && ! kill -0 ${q:-$p} 2>/dev/null && exit 0; "
               "sleep 0.2; done; kill -9 $p $q")
        if run_dir is None:
            return
        bag = run_dir / "bag"
        shutil.rmtree(bag, ignore_errors=True)
        docker("cp", f"{container}:{BAG_IN_STACK}", str(bag), timeout=300)
        meta = yaml.safe_load((bag / "metadata.yaml").read_text())["rosbag2_bagfile_information"]
        counts = {t["topic_metadata"]["name"]: t["message_count"] for t in meta["topics_with_message_count"]}
        add_metrics(container, run_dir, log)
    except (BenchmarkError, OSError, ValueError, KeyError, TypeError, yaml.YAMLError) as e:
        log(f"warning: no recording of this run: {e}")
        return
    finally:  # so a later run whose recorder didn't start can't copy this one's bag
        try:
            docker("exec", container, "rm", "-rf", BAG_IN_STACK, PROBE_IN_STACK)
        except BenchmarkError as e:
            log(f"warning: {e}")
    manifest = run_dir / "manifest.json"
    doc = json.loads(manifest.read_text())
    doc["recording"] = {"topics": {t: counts.get(t, 0) for t in BAG_TOPICS}}
    manifest.write_text(json.dumps(doc, indent=2))


def yaw_of(q: dict) -> float:
    qw, qx, qy, qz = (float(q.get(k, 0.0)) for k in ("qw", "qx", "qy", "qz"))
    return math.atan2(2 * (qw * qz + qx * qy), 1 - 2 * (qy * qy + qz * qz))


def offset_pose(gate: dict, pose: dict, seed: int) -> tuple[dict, dict]:
    """The start gate moved by a seeded random offset in the car's frame. Returns (new pose, offsets)."""
    rng = random.Random(seed)
    lat = rng.uniform(-pose["lateral_m"], pose["lateral_m"])
    lon = rng.uniform(-pose["longitudinal_m"], pose["longitudinal_m"])
    dyaw = math.radians(rng.uniform(-pose["yaw_deg"], pose["yaw_deg"]))
    yaw = yaw_of(gate)
    x = float(gate["x"]) + lon * math.cos(yaw) - lat * math.sin(yaw)
    y = float(gate["y"]) + lon * math.sin(yaw) + lat * math.cos(yaw)
    ny = yaw + dyaw
    new = {
        "x": x,
        "y": y,
        "z": float(gate.get("z", 0.0)),
        "qw": math.cos(ny / 2),
        "qx": 0.0,
        "qy": 0.0,
        "qz": math.sin(ny / 2),
    }
    return new, {"lateral_m": lat, "longitudinal_m": lon, "yaw_deg": math.degrees(dyaw)}


@dataclass
class RunResult:
    run: PlannedRun
    outcome: str  # finished | emergency | timeout | error
    started: datetime
    seconds: float
    referee: dict = field(default_factory=dict)
    start_offset: dict | None = None
    error: str | None = None
    telemetry: list[dict] = field(default_factory=list)
    sim_seconds: float | None = None  # the run's length in sim time, when the sim reports it
    sim_start: float | None = None  # the sim clock when the run began (doo events are stamped on it)
    speed_factor: float | None = None  # the sim's speed while the pipeline drove, when it reports it
    emergency_at: float | None = None  # seconds into the run (sim time when reported) the car went to AS Emergency
    cpu_wait: float | None = None  # share of the run some task waited for a CPU (Linux CPU pressure)
    load1: float | None = None  # the machine's 1-minute load average at the end of the run
    set_off: float | None = None  # seconds into the run the car first moved (speed above SET_OFF_MPS)
    boards: dict | None = None  # the emulated boards' pace over the run (boards_pace), when they ran
    track_source: str | None = None  # job: this checkout's track, sent with the load; mission_control: its own file
    track_sha: str | None = None  # sha256 of the track as sent (CSV, then .env.json), when Mission Control reports it


class Progress:
    """What the queue page shows (the launcher's rig/progress.py format), when the worker asks."""

    def __init__(self, runs: list[PlannedRun]) -> None:
        self.path = os.environ.get("BENCH_PROGRESS_FILE")
        self.runs = runs

    def report(self, index: int, lap_fraction: float, detail: str) -> None:
        if not self.path or not self.runs:
            return
        state = {
            "fraction": min(
                1.0, (index + max(0.0, min(1.0, lap_fraction))) / len(self.runs)
            ),
            "detail": detail,
            "updated": datetime.now(timezone.utc).isoformat(),
        }
        try:
            p = Path(self.path)
            p.parent.mkdir(parents=True, exist_ok=True)
            tmp = p.with_name(p.name + ".tmp")
            tmp.write_text(json.dumps(state))
            os.replace(tmp, p)
        except OSError:
            pass


PROGRESS_PREFIX = "@progress "  # the benchweb's job page parses these lines: keep the format
# events: plan (one per run, all before the first), run, lap, count, end (the run's outcome)
COUNT_LINE_EVERY_S = 2.0  # a burst of cone hits makes one line, with the totals


def progress_line(log, event: str, **fields) -> None:
    log(PROGRESS_PREFIX + json.dumps({"v": 1, "event": event, **fields}, separators=(",", ":")))


class LiveLines:
    """The run as it goes, in the job's log, from the referee states the run already polls:
    one line per completed lap, one when the cones-hit or off-track counts change."""

    def __init__(self, k: int, log) -> None:
        self.k, self.log = k, log
        self.laps = 0
        self.counts = (0, 0)
        self.counted_at = -math.inf

    def update(self, ref: dict, *, last: bool = False) -> None:
        try:
            times = [float(x) for x in ref.get("lap_times") or []]
            counts = (int(ref.get("doo_counter") or 0), int(ref.get("oc_counter") or 0))
            of = int(ref.get("required_laps") or 0)
        except (AttributeError, TypeError, ValueError, ArithmeticError):
            return  # feedback only: never the reason a run breaks
        for lap, t in enumerate(times[self.laps :], self.laps + 1):
            progress_line(self.log, "lap", k=self.k, lap=lap, of=of, time_s=round(t, 3))
        self.laps = max(self.laps, len(times))
        now = time.monotonic()
        if counts != self.counts and (last or now - self.counted_at >= COUNT_LINE_EVERY_S):
            self.counts, self.counted_at = counts, now
            progress_line(self.log, "count", k=self.k, cones=counts[0], off_track=counts[1])


TRACK_MAX_BYTES = 1 << 20  # a track CSV or its .env.json; the largest in the repo is 26 kB


def track_files(name: str, checkout: Path = REPO) -> dict | None:
    """The track the run asks for, as this checkout has it: ``{"csv": ..., "env": ...}`` for
    Mission Control's load, so the sim drives the job's cones and not whatever file of that name
    sits in Mission Control's own tracks folder (on a runner, the PC's main checkout, possibly
    edited by hand). ``env`` is the ``<stem>.env.json`` beside it, or None. None when this
    checkout has no such track (one made in the track creator): Mission Control loads its own.
    Plain text, about 5 kB a track, sent to Mission Control on this machine."""
    if Path(name).name != name:
        return None
    csv = checkout / "Content" / "tracks" / name
    if not csv.is_file() or csv.stat().st_size > TRACK_MAX_BYTES:
        return None
    env = csv.with_name(csv.stem + ".env.json")
    return {
        "csv": csv.read_text(),
        "env": env.read_text() if env.is_file() and env.stat().st_size <= TRACK_MAX_BYTES else None,
    }


def sim_gone(sim: Sim, tries: int = 3) -> str:
    """Why the sim counts as gone, or "" if it answers: one lost reply is not a crash."""
    for attempt in range(tries):
        if attempt:
            time.sleep(1.0)
        try:
            if sim.cmd("getSimStatus"):
                return ""
            why = "no reply to getSimStatus"
        except BenchmarkError as e:
            why = str(e)
    return why


def restart_sim(request: Path, timeout_s: float = RESTART_TIMEOUT_S, poll_s: float = 1.0) -> str:
    """Ask whoever started the sim for a new one and wait for it. Why it isn't there, or "" if it is."""
    done = request.with_suffix(".done")
    done.unlink(missing_ok=True)
    request.touch()
    end = time.monotonic() + timeout_s
    while time.monotonic() < end:
        if done.is_file():
            why = done.read_text().strip()
            return "" if why == "ok" else why
        time.sleep(poll_s)
    return f"no new sim after {timeout_s:.0f} s"


def keep_crashed(results: Path, d: Path) -> Path:
    """Move a crashed attempt that is being retried (its bag, telemetry and all) out of the runs, to
    sim_crashes/. Its results.json is renamed, so nothing counts it as a run."""
    out = results / "sim_crashes" / d.relative_to(results / "mission")
    out = out.with_name(f"{out.name}_{datetime.now(timezone.utc):%Y%m%d_%H%M%S_%f}")
    out.parent.mkdir(parents=True, exist_ok=True)
    d.rename(out)
    (out / "results.json").rename(out / "crash_results.json")
    return out


def run_one(
    r: PlannedRun,
    sim: Sim,
    mc: MissionControl,
    progress: Progress,
    log,
    *,
    poll_s: float = POLL_S,
    checkout: Path = REPO,
) -> RunResult:
    m = r.settings
    where = f"{r.mission} · {Path(r.track).stem} · seed {r.seed}"
    live = LiveLines(r.index + 1, log)
    progress_line(
        log, "run", k=r.index + 1, n=len(progress.runs), mission=r.mission,
        track=Path(r.track).stem, seed=r.seed, laps=int(m["laps"]),
    )
    mc.post("/api/pipeline/stop")  # the previous run's autonomy, if any
    files = track_files(r.track, checkout)
    status, body = mc.post(f"/api/track/{r.track}/load", files, timeout=60)
    if status != 200:
        raise BenchmarkError(f"loading {r.track}: {status} {body}")
    # the cones the sim drove: this checkout's (sha256 of the CSV and .env.json as sent), or
    # Mission Control's own file when this checkout has none or Mission Control is older
    track_sha = body.get("sha256") if isinstance(body, dict) else None
    track_source = (body.get("source") if isinstance(body, dict) else None) or "mission_control"
    if files and track_source != "job":
        log(f"{where}: Mission Control loaded its own copy of {r.track}, not this checkout's (update its backend)")
    reset = sim.cmd(f"resetScenario {r.seed}")
    if "error" in reset.lower():
        raise BenchmarkError(f"resetScenario {r.seed}: {reset}")
    offset = None
    if m["start_pose"].get("noise"):
        gate = sim.json("getStartGatePose")
        if "x" not in gate:
            raise BenchmarkError(f"no start gate pose after loading {r.track}: {gate}")
        pose, offset = offset_pose(gate, m["start_pose"], r.seed)
        sim.cmd("simSetVehiclePose {x} {y} {z} {qw} {qx} {qy} {qz}".format(**pose))
    started = datetime.now(timezone.utc)
    t0 = time.monotonic()
    p0 = cpu_pressure_us()
    sim0 = sim.sim_time()  # None: this sim doesn't report its clock, count real time
    progress.report(r.index, 0.0, f"{where} · starting the pipeline")
    status, body = mc.post(
        "/api/event/start",
        {"mission": m["mc_name"], "num_laps": int(m["laps"])},
        timeout=START_TIMEOUT_S,
    )
    if status != 200 or (isinstance(body, dict) and body.get("ok") is False):
        mc.post("/api/pipeline/stop")
        err = (body or {}).get("error") if isinstance(body, dict) else body
        return RunResult(
            r,
            "error",
            started,
            time.monotonic() - t0,
            error=f"mission didn't start: {status} {err}",
            track_source=track_source,
            track_sha=track_sha,
        )
    log(
        f"{where}: running"
        + ("" if sim0 is not None else " (the sim doesn't report sim_time: the timeout counts real time)")
    )
    ref: dict = {}
    telemetry: list[dict] = []
    outcome = "timeout"
    emergency_at: float | None = None
    error: str | None = None
    # AS Emergency only counts once this run has been seen driving: the AS
    # state latches, so a value left over from the previous run must not end
    # this one. DV_EMERGENCY comes from the running pipeline's own heartbeat.
    seen_driving = False
    limit = float(m["timeout_s"])
    sim_now = sim0
    set_off: float | None = None

    def elapsed() -> float:
        return time.monotonic() - t0 if sim0 is None else sim_now - sim0

    def sample() -> float:
        """The car now, into telemetry; the seconds into the run it was read."""
        nonlocal set_off
        st = mc.get("/api/vehicle/state") or {}
        t = time.monotonic() - t0
        if st:
            telemetry.append(
                {
                    "t": round(t, 2),
                    "x": st.get("x"),
                    "y": st.get("y"),
                    "speed": st.get("speed"),
                    "throttle": (st.get("controls") or {}).get("throttle"),
                    "steering": (st.get("controls") or {}).get("steering"),
                }
            )
        if set_off is None and isinstance(st.get("speed"), (int, float)) and st["speed"] > SET_OFF_MPS:
            set_off = t
        return t

    while elapsed() < limit and time.monotonic() - t0 < limit * WALL_BACKSTOP:
        state = mc.get("/api/event/state") or {}
        # a dead sim leaves a reply without the referee's data, or with it zeroed: keep the last
        if "laps" in state and (state["laps"] or not ref.get("laps")):
            ref = state
        t = sample()
        laps, need = (
            int(ref.get("laps") or 0),
            max(1, int(ref.get("required_laps") or m["laps"])),
        )
        progress.report(
            r.index, laps / need, f"{where} · lap {min(laps + 1, need)}/{need}"
        )
        live.update(ref)
        if ref.get("finished"):
            outcome = "finished"
            break
        as_state, dv_status = state.get("as_state"), state.get("dv_status")
        seen_driving = seen_driving or as_state == AS_DRIVING
        if dv_status == DV_EMERGENCY or (seen_driving and as_state == AS_EMERGENCY):
            # EBS fired: the car stays stopped, so waiting out timeout_s
            # (2400 s for trackdrive) only burns the bench's time.
            if gone := sim_gone(sim):  # a crashed sim puts the car in AS Emergency too
                outcome, error = "error", f"{SIM_CRASHED}: {gone}"
                log(f"{where}: {error}")
                break
            outcome = "emergency"
            emergency_at = round(elapsed(), 2)
            log(
                f"{where}: AS Emergency {emergency_at:.1f} s in "
                f"(/assi/state {as_state}, /dv/status {dv_status}), ending the run"
            )
            break
        fine = set_off is None or t - set_off < FINE_POLL_FOR_S
        wake = time.monotonic() + (min(poll_s, FINE_POLL_S) if fine else poll_s)
        while (left := wake - time.monotonic()) > SAMPLE_S:
            time.sleep(SAMPLE_S)
            sample()
        time.sleep(max(0.0, left))
        t_sim = None if sim0 is None else sim.sim_time()  # no answer: the clock holds
        # also with no clock to miss: an older build, or one that died just before it was first read
        if t_sim is None and (gone := sim_gone(sim)):
            outcome, error = "error", f"{SIM_CRASHED}: {gone}"
            log(f"{where}: {error}")
            break
        sim_now = t_sim or sim_now
    seconds = time.monotonic() - t0
    p1 = cpu_pressure_us()
    live.update(ref, last=True)  # counts still held back by the throttle
    mc.post("/api/pipeline/stop")
    return RunResult(
        r,
        outcome,
        started,
        seconds,
        ref,
        offset,
        error=error,
        telemetry=telemetry,
        sim_seconds=None if sim0 is None else sim_now - sim0,
        sim_start=sim0,
        emergency_at=emergency_at,
        cpu_wait=None if p0 is None or p1 is None or seconds <= 0 else min(1.0, (p1 - p0) / 1e6 / seconds),
        load1=os.getloadavg()[0] if hasattr(os, "getloadavg") else None,
        set_off=set_off,
        boards=boards_pace(started, datetime.now(timezone.utc)),
        track_source=track_source,
        track_sha=track_sha,
    )


# ------------------------------------------------------------------ the emulated boards' pace
BOARDS_CONTAINER = "ifssim-vhil-boards"  # launch/boards.py CONTAINER
BOARDS_MAX_LAG_S = 2.0  # a run whose boards fell further behind the wall clock than this was not real time
BOARDS_MIN_RTF = 0.97


def boards_pace(start: datetime, end: datetime, run=subprocess.run) -> dict | None:
    """How the emulated boards (IFS-vHIL, tools/vhil_boards/server.py) kept up with the wall clock
    between ``start`` and ``end``: their real-time factor over the window, the furthest they were
    behind the wall clock in it, and whether that counts as real time. None when no boards ran
    (``IFSSIM_VHIL_BOARDS`` unset) or their log has too few lines in the window."""
    if not os.environ.get("IFSSIM_VHIL_BOARDS"):
        return None
    pad = timedelta(seconds=3)
    try:
        r = run(
            ["docker", "logs", "--since", (start - pad).isoformat(), "--until", (end + pad).isoformat(), BOARDS_CONTAINER],
            capture_output=True, text=True, timeout=30,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    rows = []
    for line in ((r.stdout or "") + (r.stderr or "")).splitlines():
        if line.startswith("{"):
            try:
                d = json.loads(line)
            except ValueError:
                continue
            if "wall" in d and start.timestamp() - 3 <= d["wall"] <= end.timestamp() + 3:
                rows.append(d)
    return boards_pace_of(rows)


def boards_pace_of(rows: list[dict]) -> dict | None:
    """The pace over the longest stretch of the log where the emulation's clock only went forward:
    the server restarts the emulated car when the operator goes OFF (the end of a run, which a
    window's padding can include), and its clock starts again from zero there."""
    rows = sorted(rows, key=lambda d: d["wall"])
    stretches: list[list[dict]] = [[]]
    for d in rows:
        if stretches[-1] and d["t"] < stretches[-1][-1]["t"]:
            stretches.append([])
        stretches[-1].append(d)
    rows = max(stretches, key=lambda st: st[-1]["wall"] - st[0]["wall"])
    if len(rows) < 2 or rows[-1]["wall"] <= rows[0]["wall"]:
        return None
    rtf = (rows[-1]["t"] - rows[0]["t"]) / (rows[-1]["wall"] - rows[0]["wall"])
    lag = max(float(d.get("lag_s", 0.0)) for d in rows)
    return {"rtf": round(rtf, 3), "max_lag_s": round(lag, 2), "real_time_ok": rtf >= BOARDS_MIN_RTF and lag <= BOARDS_MAX_LAG_S}


# ------------------------------------------------------------------ writing a run
CONE_COLOURS = {0: "yellow", 1: "blue", 2: "orange_large", 3: "orange_small"}


def doo_rows(res: RunResult) -> list[dict]:
    """The referee's per-cone hits as events.csv rows: kind=doo, t in sim
    seconds since the run began, detail as compact key=value pairs (x, y the
    cone's original place in cones.csv's frame; car_* the car at the hit)."""
    rows = []
    for e in res.referee.get("doo_events") or []:
        if not isinstance(e, dict):
            continue
        try:
            t = float(e.get("t") or 0.0) - (res.sim_start or 0.0)
            kv = [
                ("cone", e.get("cone")),
                ("name", str(e.get("name", "")).replace(" ", "_")),
                ("color", CONE_COLOURS.get(e.get("color"), e.get("color"))),
                ("x", e.get("x")),
                ("y", e.get("y")),
                ("disp_m", e.get("displacement")),
                ("tilt_deg", e.get("tilt_deg")),
                ("why", e.get("reason")),
                ("car_x", e.get("car_x")),
                ("car_y", e.get("car_y")),
                ("car_speed", e.get("car_speed")),
            ]
        except (TypeError, ValueError):
            continue
        rows.append(
            {
                "kind": "doo",
                "t": round(t, 2),
                "detail": " ".join(f"{k}={v}" for k, v in kv if v is not None),
            }
        )
    return rows


def race_metrics(res: RunResult) -> dict[str, float]:
    ref = res.referee
    laps = [float(x) for x in ref.get("lap_times") or []]
    doo, oc = int(ref.get("doo_counter") or 0), int(ref.get("oc_counter") or 0)
    out = {
        "race/finished": 1 if res.outcome == "finished" else 0,
        "race/n_laps": len(laps),
        "race/n_doo": doo,
        "race/n_off_track": oc,
        "race/penalty_s": doo * DOO_PENALTY_S + oc * OC_PENALTY_S,
        "race/run_time_s": res.seconds,
        "race/emergency": 1 if res.outcome == "emergency" else 0,
    }
    if res.emergency_at is not None:
        out["race/emergency_at_s"] = res.emergency_at
    if res.sim_seconds is not None:
        out["race/run_sim_time_s"] = res.sim_seconds
        if res.seconds > 0:
            factor = res.sim_seconds / res.seconds
            target = res.speed_factor or 1.0
            out["race/real_time_factor"] = round(factor, 3)
            out["race/real_time_ok"] = 1 if factor >= REAL_TIME_OK * target else 0
    if res.speed_factor is not None:
        out["race/speed_factor"] = res.speed_factor
    if res.boards is not None:
        # the emulated boards' own pace: a run they could not keep up with is not a real-time run of the car
        out["box/boards_rtf"] = res.boards["rtf"]
        out["box/boards_max_lag_s"] = res.boards["max_lag_s"]
        out["race/boards_real_time_ok"] = 1 if res.boards["real_time_ok"] else 0
    if res.set_off is not None:
        # from the car's first motion to the finish: what the drive took, whatever the start
        # sequence before it (arming, the EKF's calibration, an ECU's ready-to-drive delay)
        out["race/set_off_s"] = round(res.set_off, 2)
        out["race/drive_time_s"] = round(res.seconds - res.set_off, 2)
    if res.cpu_wait is not None:
        out["box/cpu_wait"] = round(res.cpu_wait, 3)
    if res.load1 is not None:
        out["box/load1"] = round(res.load1, 2)
    if laps:
        out |= {
            "race/lap_time_best_s": min(laps),
            "race/lap_time_mean_s": sum(laps) / len(laps),
            "race/total_time_s": sum(laps),
        }
        if len(laps) > 1:
            mean = sum(laps) / len(laps)
            out["race/lap_time_std_s"] = math.sqrt(
                sum((x - mean) ** 2 for x in laps) / (len(laps) - 1)
            )
    speeds = [
        s["speed"] for s in res.telemetry if isinstance(s.get("speed"), (int, float))
    ]
    if speeds:
        out |= {
            "control/speed_mean_mps": sum(speeds) / len(speeds),
            "control/speed_max_mps": max(speeds),
        }
    return out


def _write_csv(path: Path, rows: list[dict], cols: list[str]) -> None:
    with path.open("w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)


def pipeline_dir(checkout: Path) -> Path:
    """The pipeline this run uses: run_spec.py's worktree of the spec's code.pipeline
    ($BENCH_PIPELINE_DIR), else the checkout's pipeline/ submodule."""
    p = os.environ.get("BENCH_PIPELINE_DIR", "").strip()
    return Path(p) if p else checkout / "pipeline"


def code_state(
    host: PipelineHost, stack: Stack | None = None, repo: Path = REPO
) -> dict[str, Any]:
    def git(*args: str) -> str | None:
        r = subprocess.run(
            ["git", "-C", str(repo), *args], capture_output=True, text=True, check=False
        )
        return r.stdout.strip() if r.returncode == 0 else None

    pdir = pipeline_dir(repo)
    chosen = pdir != repo / "pipeline"  # the spec's code.pipeline (run_spec.py's worktree)
    sub = git("-C", str(pdir), "rev-parse", "--short", "HEAD") if pdir.exists() else None
    own = stack is not None and stack.mode == "own" and host.where == "bench_pc"
    if host.where == "latte_panda":
        pipe_sha = host.sha[:7] if host.sha else "unknown"
        source = (
            "the latte panda (--panda-sha)" if host.sha else "unknown (no --panda-sha)"
        )
    elif own:
        pipe_sha, source = (
            sub or "unknown",
            "the spec's code.pipeline, run in the benchmark's own stack"
            if chosen
            else "this checkout, run in the benchmark's own stack",
        )
    else:
        pipe_sha = sub or "unknown"
        source = "this checkout's pipeline submodule; the running stack may differ (--stack running)"
    return {
        "ifssim": {
            "sha": (git("rev-parse", "--short", "HEAD") or "unknown"),
            "branch": git("rev-parse", "--abbrev-ref", "HEAD") or "",
            # a track copied in from the team library is data, not a change to the code
            "dirty": any(not line.startswith("?? Content/tracks/")
                         for line in (git("--no-optional-locks", "status", "--porcelain") or "").splitlines()),
        },
        "pipeline": {
            "sha": pipe_sha,
            "branch": "",
            "dirty": bool(git("-C", str(pdir), "status", "--porcelain"))
            if own
            else False,
            # where it ran, and how sure the sha is (see the module docstring)
            "ran_on": host.where,
            "sha_source": source,
        },
        "sim_build": dict(SIM_BUILD_NOT_RECORDED),  # run() asks the sim
    }


def point_label(point: dict[str, Any]) -> str:
    """A sweep point as part of a run's scenario name: ``motion_model=imu``. "" without one. The
    benchweb names bag runs the same way (benchweb/runs.py point_label)."""
    words = []
    for key, value in point.items():
        if key in ("benchmarks.missions.settings.missions", "benchmarks.missions.settings.tracks"):
            continue  # already in the scenario's name
        v = "+".join(map(str, value)) if isinstance(value, list) else str(value)
        words.append(f"{key.rsplit('.', 1)[-1]}={re.sub(r'[^A-Za-z0-9.+-]+', '-', v)}")
    label = ",".join(words)
    return label if len(label) <= 80 else f"{label[:71]}-{hashlib.sha1(label.encode()).hexdigest()[:8]}"


def _code_folder(scenario: Path, sha: str, job: dict) -> str:
    """The folder of this code under the scenario's: the commit, or ``<commit>-<batch>`` when
    another queued job's runs are already there, so it doesn't overwrite their results."""
    batch = str(job.get("batch_id") or "")
    for spec in (scenario / sha).glob("seed*/spec.json"):
        try:
            other = json.loads(spec.read_text()).get("batch_id")
        except (OSError, ValueError):
            continue
        if batch and other and other != batch:
            return f"{sha}-{batch.rsplit('_', 1)[-1]}"
    return sha


def write_run(
    results: Path,
    res: RunResult,
    code: dict[str, Any],
    params: dict[str, Any] | None = None,
) -> Path:
    r, m = res.run, res.run.settings
    track = Path(r.track).stem
    scenario = f"{r.mission}_{track}" + (
        "_noisy" if m["start_pose"].get("noise") else ""
    )
    spec = os.environ.get("BENCH_SPEC")
    job = json.loads(Path(spec).read_text()) if spec and Path(spec).is_file() else {}
    # each sweep point is its own scenario; a repeat of the whole benchmark is the same one, in its own folder
    if label := point_label(job.get("sweep_point") or {}):
        scenario += f"@{label}"
    repeat = int(job.get("repeat") or 1)
    folder = scenario + (f"@rep{repeat}" if repeat > 1 else "")
    d = results / "mission" / folder / _code_folder(results / "mission" / folder, code["pipeline"]["sha"], job) / f"seed{r.seed}"
    d.mkdir(parents=True, exist_ok=True)
    ref = res.referee
    manifest = {
        "mock": False,
        "job_type": "sim_e2e",
        "started_at": res.started.isoformat(),
        "tags": ["mission", f"pipeline_on:{code['pipeline']['ran_on']}", res.outcome],
        "seed": r.seed,
        "repeat": repeat,
        "scenario": {
            "name": scenario,
            "event": r.mission,
            "laps": int(m["laps"]),
            "noise": {"start_pose": m["start_pose"], "start_offset": res.start_offset},
            "track": {
                "name": track,
                "csv": r.track,
                "source": res.track_source,
                "sha256": res.track_sha,
                "length_m": None,
                "n_cones": int(ref.get("cones") or 0),
            },
        },
        "code": code,
        "params": dict(
            params or {}
        ),  # the pipeline overrides in effect, "node.param": value
        "referee": {
            "Laps": ref.get("lap_times") or [],
            "DooCounter": int(ref.get("doo_counter") or 0),
            "OffTrackCounter": int(ref.get("oc_counter") or 0),
            "bFinished": bool(ref.get("finished")),
            "RequiredLaps": int(ref.get("required_laps") or m["laps"]),
            "EventType": ref.get("event") or r.mission,
        },
        "outcome": res.outcome,
        "emergency_at_s": res.emergency_at,
        "error": res.error,
        "settings": m,
    }
    (d / "manifest.json").write_text(json.dumps(manifest, indent=2, default=str))
    (d / "results.json").write_text(json.dumps(race_metrics(res), indent=2))
    laps = ref.get("lap_times") or []
    _write_csv(
        d / "laps.csv",
        [{"lap": i + 1, "time_s": t} for i, t in enumerate(laps)],
        ["lap", "time_s"],
    )
    events = (
        [
            {
                "kind": "dnf",
                "t": round(res.seconds, 1),
                "detail": res.error
                or (
                    f"emergency at {res.emergency_at:.1f} s"
                    if res.emergency_at is not None
                    else res.outcome
                ),
            }
        ]
        if res.outcome != "finished"
        else []
    )
    events += doo_rows(res)
    _write_csv(d / "events.csv", events, ["kind", "t", "detail"])
    _write_csv(
        d / "telemetry.csv",
        res.telemetry,
        ["t", "x", "y", "speed", "throttle", "steering"],
    )
    # The track's cones as the referee placed them: the same frame (ENU metres) as
    # telemetry.csv's x, y, so the two plot together with no transform.
    _write_csv(
        d / "cones.csv",
        [
            {"x": c.get("x"), "y": c.get("y"), "color": c.get("color")}
            for c in ref.get("cone_positions") or []
            if isinstance(c, dict)
        ],
        ["x", "y", "color"],
    )
    if spec and Path(spec).is_file():
        (d / "spec.json").write_text(Path(spec).read_text())
    return d


# ------------------------------------------------------------------ main
def run(
    args: argparse.Namespace,
    sim: Sim | None = None,
    mc: MissionControl | None = None,
    log=print,
) -> int:
    names = [x.strip() for x in (args.missions or "all").split(",") if x.strip()]
    if names == ["all"]:
        names = list(MISSIONS)
    overrides = (
        json.loads(Path(args.mission_overrides).read_text())
        if args.mission_overrides
        else None
    )
    missions = mission_settings(
        names,
        repeats=args.repeats,
        laps=args.laps,
        timeout_s=args.timeout_s,
        start_noise=True if args.start_noise else None,
        tracks=[x.strip() for x in args.tracks.split(",")] if args.tracks else None,
        overrides=overrides,
    )
    host = PipelineHost(
        args.pipeline_on, args.panda_start, args.panda_stop, args.panda_sha
    )
    host.check()
    pipeline_overrides = (
        json.loads(Path(args.pipeline_overrides).read_text() or "{}")
        if args.pipeline_overrides
        else {}
    )
    sim_host, sim_port = sim_address(args.sim)
    stack = Stack(
        args.stack,
        args.pipeline_on,
        args.image or os.environ.get("IFSSIM_DV_IMAGE") or DEFAULT_IMAGE,
        Path(getattr(args, "checkout", None) or REPO),
        sim_port,
        pipeline_overrides,
        args.replace_stack,
        work_dir=Path(args.results_root).resolve(),
        true_cones=getattr(args, "true_cones", False),
    )
    stack.check()
    sim = sim or Sim(sim_host, sim_port)
    mc = mc or MissionControl(args.mc_url, args.mc_key or os.environ.get("MC_API_KEY"))
    status = mc.get("/api/sim/status") or {}
    if not status.get("connected"):
        raise BenchmarkError(
            f"Mission Control at {mc.url} reports the sim isn't connected: start the sim first"
        )
    if (
        os.environ.get(KEEP_DRIVE_ENV) and stack.replace and stack.mode == "own"
        and status.get("pipeline_driving") and running_stacks()
    ):
        raise BenchmarkError(
            "the pipeline is driving the sim, so its stack isn't stopped: end that drive first"
        )
    runs = plan(missions)
    log(f"{len(runs)} run(s); pipeline on {host.where}")
    for r in runs:  # every run there will be, so the job's page lists them from the start
        progress_line(
            log, "plan", k=r.index + 1, n=len(runs), mission=r.mission,
            track=Path(r.track).stem, seed=r.seed, laps=int(r.settings["laps"]),
        )
    speed_was = sim.speed_factor()
    speed_req = getattr(args, "speed_factor", None)
    if speed_req is not None:
        if not MIN_SPEED_FACTOR <= speed_req <= 1.0:
            raise BenchmarkError(f"--speed-factor must be in [{MIN_SPEED_FACTOR}, 1], not {speed_req}")
        sim.set_speed_factor(speed_req)
        log("real time" if speed_req >= 1.0 else f"slow motion: the sim runs at {speed_req:g}x real time")
    speed = speed_req if speed_req is not None else speed_was
    progress = Progress(runs)
    results = Path(args.results_root)
    code = code_state(host, stack, stack.checkout)
    worst = 0
    try:
        stack.up(log)
        host.up(log)
        if host.where == "latte_panda":
            code = code_state(
                host, stack, stack.checkout
            )  # now with the latte panda's commit
        # the stack's container, to record in (--stack running: the one that was running)
        recorder = None
        if not args.no_record:
            recorder = CONTAINER if stack.mode == "own" else next(iter(running_stacks()), None)
        restart = os.environ.get(RESTART_ENV)
        if restart:  # says there is someone here who will ask: the sim's owner then waits for it
            Path(restart).with_suffix(".armed").touch()
        for r in runs:
            for attempt in (1, 2):
                d = None
                if recorder:
                    start_recording(recorder, log)
                try:
                    try:
                        res = run_one(r, sim, mc, progress, log, poll_s=args.poll_s, checkout=stack.checkout)
                    except BenchmarkError as e:
                        res = RunResult(
                            r, "error", datetime.now(timezone.utc), 0.0, error=str(e)
                        )
                    # it may have died anywhere: loading the track, starting the mission
                    crashed = (res.error or "").startswith(SIM_CRASHED)
                    if res.outcome == "error" and not crashed and (gone := sim_gone(sim)):
                        res.error, crashed = f"{SIM_CRASHED}: {gone} ({res.error})", True
                    res.speed_factor = speed
                    if not crashed:  # a sim that just died can't say; keep what it said before
                        code["sim_build"] = sim.build_info()
                    d = write_run(results, res, code, stack.changed)
                finally:  # cancelled or broken too: the running stack outlives the benchmark
                    if recorder:
                        stop_recording(recorder, d, log)
                laps = res.referee.get("lap_times") or []
                log(
                    f"{r.mission} · {Path(r.track).stem} · seed {r.seed}: {res.outcome}"
                    + (f", laps {', '.join(f'{x:.1f}' for x in laps)}" if laps else "")
                    + (f" ({res.error})" if res.error else "")
                    + f" -> {d}"
                )
                last = r.index + 1 == len(runs)
                if not (crashed and restart) or (attempt == 2 and last):  # no run left to need a sim
                    break
                log("restarting the sim")
                why = restart_sim(Path(restart))
                if why:
                    progress_line(log, "end", k=r.index + 1, outcome=res.outcome)
                    raise BenchmarkError(f"the sim crashed and couldn't be restarted ({why}): "
                                         f"{len(runs) - r.index - 1} run(s) not run")
                if speed_req is not None:
                    sim.set_speed_factor(speed_req)
                if attempt == 2:  # crashed twice: it stays as it is, and the next run gets a new sim
                    break
                log(f"retrying the run; the crashed attempt is in {keep_crashed(results, d)}")
            progress_line(log, "end", k=r.index + 1, outcome=res.outcome)
            worst = max(worst, 0 if res.outcome == "finished" else 1)
    finally:
        if speed_req is not None and speed_req != (speed_was or 1.0):
            try:
                sim.set_speed_factor(speed_was or 1.0)   # as it was before the benchmark
            except BenchmarkError as e:
                log(f"warning: {e}")
        host.down(log)
        stack.down(log, results / "mission")
    return worst


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument(
        "--missions",
        default="all",
        help="comma separated: acceleration, skidpad, autocross, trackdrive; or all",
    )
    ap.add_argument(
        "--tracks", help="these tracks instead of each mission's (comma separated CSVs)"
    )
    ap.add_argument("--repeats", type=int, help="runs per track (repeat i uses seed i)")
    ap.add_argument("--laps", type=int, help="laps, for every mission")
    ap.add_argument("--timeout-s", type=float, help="per run, for every mission")
    ap.add_argument(
        "--start-noise",
        action="store_true",
        help="start each repeat from a seeded random offset",
    )
    ap.add_argument(
        "--mission-overrides", help='JSON file: {"trackdrive": {"laps": 3}, ...}'
    )
    ap.add_argument(
        "--pipeline-on",
        default="bench_pc",
        choices=("bench_pc", "latte_panda"),
        help="where the pipeline runs",
    )
    ap.add_argument(
        "--panda-start", help="command that starts the pipeline on the latte panda"
    )
    ap.add_argument("--panda-stop", help="command that stops it")
    ap.add_argument(
        "--panda-sha", help="command that prints the pipeline commit on the latte panda"
    )
    ap.add_argument(
        "--sim",
        help="the sim's RPC host:port (default 127.0.0.1:41451; from WSL in NAT mode, Windows)",
    )
    ap.add_argument(
        "--speed-factor",
        type=float,
        help="run the sessions in slow motion: 0.5, 0.25, 0.1 (default: the sim's own, real time). "
        "For comparing algorithms without the PC's speed in the result",
    )
    ap.add_argument(
        "--mc-url",
        default=MC_URL,
        help="Mission Control: its UI's address, whose /api reaches the backend",
    )
    ap.add_argument("--mc-key", help="Mission Control's API key (default $MC_API_KEY)")
    ap.add_argument(
        "--results-root",
        default=str(HERE / "results"),
        help="where runs go (<root>/mission/...)",
    )
    ap.add_argument("--poll-s", type=float, default=POLL_S, help=argparse.SUPPRESS)
    ap.add_argument(
        "--pipeline-overrides",
        help="JSON file {node: {param: value}}, merged into params.yaml (see PARAMETER OVERRIDES)",
    )
    ap.add_argument(
        "--true-cones",
        action="store_true",
        help="SLAM gets the track's real cones instead of perception's (DV_SLAM_GT_CONES=1)",
    )
    ap.add_argument(
        "--stack",
        default="own",
        choices=("own", "running"),
        help="own: start a pipeline stack from this checkout (default); running: use the running one",
    )
    ap.add_argument(
        "--replace-stack",
        action="store_true",
        help="stop a running dv_pipeline_stack for the benchmark, and start it again after",
    )
    ap.add_argument(
        "--no-record",
        action="store_true",
        help="don't record the run's topics (bag/ in the run's folder)",
    )
    ap.add_argument(
        "--image",
        help=f"the stack's image (default $IFSSIM_DV_IMAGE or {DEFAULT_IMAGE})",
    )
    args = ap.parse_args(argv)
    # A cancelled job (the benchweb runner, a CI cancel) is SIGTERM to this process's group. Python
    # ends on it at once, without running ``finally``: the stack's container stayed up, the
    # latte panda's pipeline kept running, and the stack that --replace-stack had stopped was
    # never started again. Turn it into an interrupt, so run()'s cleanup does run; and take no
    # second one while it does.
    def on_term(signum, frame):  # noqa: ARG001
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        raise KeyboardInterrupt

    try:
        signal.signal(signal.SIGTERM, on_term)
    except ValueError:  # not the main thread (a test)
        pass
    try:
        return run(args)
    except BenchmarkError as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("interrupted: stopped what this run started", file=sys.stderr)
        return 130


if __name__ == "__main__":
    raise SystemExit(main())
