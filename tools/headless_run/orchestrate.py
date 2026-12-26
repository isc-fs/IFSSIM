"""One headless run, and a loop of them.

A run is: start the sim offscreen, make sure Mission Control's backend sees
it, run the mission benchmark (tools/sim_benchmark/run_mission_benchmark.py,
which loads tracks, starts missions, follows the referee and scores), watch
the sim the whole time, stop it. The benchmark owns everything about the
missions; this owns the processes around it, which is what an unattended
machine needs: nobody is there to restart a sim that crashed.

Every run writes ``<results>/headless/<stamp>/run.json`` and appends one line
to ``<results>/headless/index.jsonl``. The benchmark's own results for the run
go in that same folder (``<stamp>/mission/...``): the benchmark names its
folders by mission, track, commit and seed, so two runs sharing a results root
would overwrite each other, and a loop repeats exactly those.
"""

from __future__ import annotations

import json
import os
import signal
import subprocess
import sys
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Callable, Dict, List, Optional

from .simproc import RPC_PORT, SimCommand, SimError, SimProcess, rpc

TOOLS = Path(__file__).resolve().parent.parent
REPO = TOOLS.parent
BENCHMARK = TOOLS / "sim_benchmark" / "run_mission_benchmark.py"

# What the benchmark's exit code means (see its main()).
BENCH_OUTCOMES = {0: "finished", 1: "not_finished", 2: "benchmark_error"}
# Outcomes that say the machine, not the pipeline, failed. A loop gives up
# after a few of these in a row instead of failing all night.
INFRA_FAILURES = {"sim_failed_to_start", "sim_crashed", "backend_unreachable", "benchmark_error",
                  "run_timeout"}


@dataclass
class RunConfig:
    sim_command: Optional[SimCommand]          # None: attach to a running sim
    results_root: Path
    benchmark_args: List[str] = field(default_factory=list)
    mc_url: str = "http://127.0.0.1:8000"
    mc_key: str = ""
    mc_up: bool = False
    compose_dir: Path = REPO
    host: str = "127.0.0.1"
    port: int = RPC_PORT
    sim_ready_timeout_s: float = 900.0         # first boot compiles shaders
    mc_timeout_s: float = 180.0
    max_run_s: float = 0.0                     # 0: no cap beyond the benchmark's own timeouts
    # No mission starts until the sim keeps real time. For ~30 s after boot UE compiles its PSO
    # cache on every core and the sim runs at 0.7-0.9x; a car driven then starts to oscillate and
    # leaves the track (the same happens to a slowed-down sim at any age). Until 2026-11 the
    # stack's ~36 s colcon rebuild hid this. Waits until sim_time advanced at >= settle_rtf of the
    # wall clock over settle_window_s, at most settle_s (then goes ahead, noted in the record).
    settle_s: float = 120.0                    # 0: don't wait
    settle_rtf: float = 0.98
    settle_window_s: float = 5.0
    benchmark_cmd: List[str] = field(default_factory=lambda: [sys.executable, str(BENCHMARK)])
    poll_s: float = 2.0
    # The car characterisation (tools/characterise): scripted manoeuvres over RPC, no pipeline,
    # checked against settings.json. Runs once, after the settle and before the benchmark, in the
    # same sim session. Its result never changes the run's outcome (sim_report.py judges it);
    # only a sim that dies under it does. None: not run.
    characterise_cmd: Optional[List[str]] = None
    characterise_timeout_s: float = 900.0     # ~90 s of sim time, stepped: a few minutes


def _now() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _stamp() -> str:
    return datetime.now(timezone.utc).strftime("%Y%m%d_%H%M%S")


def _get_json(url: str, key: str = "", timeout: float = 3.0) -> Optional[dict]:
    req = urllib.request.Request(url, headers={"X-API-Key": key} if key else {})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.loads(r.read().decode())
    except (urllib.error.URLError, OSError, ValueError):
        return None


def bring_up_backend(cfg: RunConfig, log) -> None:
    """``docker compose up -d mission_control_backend``.

    On Linux the backend runs with host networking, so it reaches the sim on
    127.0.0.1; compose's default (host.docker.internal) is for Docker Desktop.
    """
    env = dict(os.environ)
    if sys.platform.startswith("linux"):
        env.setdefault("IFSSIM_HOST", "127.0.0.1")
    cmd = ["docker", "compose", "up", "-d", "mission_control_backend"]
    log(f"$ {' '.join(cmd)}  (in {cfg.compose_dir})")
    subprocess.run(cmd, cwd=cfg.compose_dir, env=env, check=True)


def raise_sim_cpu_weight(env=os.environ, run=subprocess.run) -> Optional[str]:
    """``docker update --cpu-shares`` on the sim's container, when the environment asks.

    ``IFSSIM_SIM_CPU_SHARES`` is the weight (Docker's default is 1024, the same as every other
    service on the box); ``IFSSIM_SIM_CONTAINER`` names the container (the GPU box's wrapper
    starts ``ifssim-sim``). The GPU box's CI sets it so the sim keeps its CPU while other
    jobs share the machine. Returns what happened, for the run record; None when not asked.
    """
    shares = (env.get("IFSSIM_SIM_CPU_SHARES") or "").strip()
    if not shares:
        return None
    name = (env.get("IFSSIM_SIM_CONTAINER") or "ifssim-sim").strip()
    if not shares.isdigit() or int(shares) < 2:
        return f"not applied: IFSSIM_SIM_CPU_SHARES must be a whole number >= 2, not {shares!r}"
    try:
        r = run(["docker", "update", "--cpu-shares", shares, name], capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired) as e:
        return f"not applied: {e}"
    if r.returncode != 0:
        return f"not applied: {(r.stderr or r.stdout).strip()[:200]}"
    return f"{name} cpu-shares {shares}"


def wait_backend_sees_sim(cfg: RunConfig, should_stop: Callable[[], bool]) -> float:
    t0 = time.monotonic()
    while time.monotonic() - t0 < cfg.mc_timeout_s:
        if should_stop():
            raise KeyboardInterrupt
        st = _get_json(f"{cfg.mc_url}/api/sim/status", cfg.mc_key)
        if st and st.get("connected"):
            return time.monotonic() - t0
        time.sleep(2.0)
    raise SimError(f"Mission Control at {cfg.mc_url} didn't see the sim within {cfg.mc_timeout_s:.0f} s "
                   "(is the backend up? --mc-up starts it)")


def wait_real_time(cfg: RunConfig, should_stop: Callable[[], bool]) -> Dict:
    """Waits until the sim's clock keeps up with the wall clock (see RunConfig.settle_s).
    Returns settle_s (the wait), settle_rtf (the last rate measured) and settle_timeout."""
    t0 = time.monotonic()
    samples: List = []  # (wall, sim_time)
    rtf = 0.0
    while True:
        if should_stop():
            raise KeyboardInterrupt
        now = time.monotonic()
        try:
            st = json.loads(rpc(cfg.host, "getSimStatus", port=cfg.port) or "{}")
            samples.append((now, float(st["sim_time"])))
        except (OSError, ValueError, KeyError, TypeError):
            pass
        old = [s for s in samples if samples[-1][0] - s[0] >= cfg.settle_window_s]
        if old:
            (w0, s0), (w1, s1) = old[-1], samples[-1]
            rtf = (s1 - s0) / (w1 - w0)
            if s1 > 1.0 and rtf >= cfg.settle_rtf:
                return {"settle_s": round(now - t0, 1), "settle_rtf": round(rtf, 3)}
        if now - t0 >= cfg.settle_s:
            return {"settle_s": round(now - t0, 1), "settle_rtf": round(rtf, 3),
                    "settle_timeout": True}
        time.sleep(min(cfg.poll_s, 0.5))


def _manifests_since(root: Path, since: float) -> set:
    """Benchmark runs written since ``since`` (epoch s). By time, not by name:
    a repeat of the same mission, track, commit and seed rewrites the same folder."""
    mission = root / "mission"
    if not mission.is_dir():
        return set()
    return {p for p in mission.rglob("manifest.json") if p.stat().st_mtime >= since}


def _terminate(proc: subprocess.Popen, grace_s: float = 30.0) -> None:
    if proc.poll() is not None:
        return
    try:
        if sys.platform == "win32":
            proc.terminate()
        else:
            os.killpg(proc.pid, signal.SIGTERM)
        proc.wait(timeout=grace_s)
    except (subprocess.TimeoutExpired, ProcessLookupError):
        try:
            if sys.platform == "win32":
                proc.kill()
            else:
                os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait(timeout=10)


def bring_up(cfg: RunConfig, sim: SimProcess, rec: Dict, label: str, log,
             should_stop: Callable[[], bool]) -> Optional[str]:
    """Start the sim, Mission Control (``mc_up``) and wait until the sim keeps real time,
    noting each step in ``rec``. Returns the failed run's outcome, or None when all is up."""
    log(f"[{label or 'run'}] starting the sim" + (" (attach)" if sim.attached else ""))
    try:
        sim.start()
        rec["sim_ready_s"] = round(sim.wait_ready(cfg.sim_ready_timeout_s, should_stop=should_stop), 1)
    except SimError as e:
        rec["error"] = str(e)
        return "sim_failed_to_start"
    try:
        rec["sim_status"] = json.loads(rpc(cfg.host, "getSimStatus", port=cfg.port) or "{}")
    except (OSError, ValueError):
        pass
    log(f"[{label or 'run'}] sim ready in {rec.get('sim_ready_s', 0)} s")
    if not sim.attached:
        weight = raise_sim_cpu_weight()
        if weight:
            rec["sim_cpu_weight"] = weight
            log(f"[{label or 'run'}] sim CPU weight: {weight}")
    try:
        if cfg.mc_up:
            bring_up_backend(cfg, log)
        rec["backend_ready_s"] = round(wait_backend_sees_sim(cfg, should_stop), 1)
    except (SimError, subprocess.CalledProcessError, FileNotFoundError) as e:
        rec["error"] = str(e)
        return "backend_unreachable"
    if not sim.attached and cfg.settle_s > 0:
        log(f"[{label or 'run'}] waiting for the sim to keep real time")
        rec.update(wait_real_time(cfg, should_stop))
        log(f"[{label or 'run'}] sim at {rec['settle_rtf']:.2f}x real time after "
            f"{rec['settle_s']:.0f} s" + (" (gave up waiting)" if rec.get("settle_timeout") else ""))
    return None


# How long a sim that died may stay dead before the command is stopped, when the command has said it will
# ask for a new one: longer than the benchmark can be waiting on a mission's start (330 s).
RESTART_GRACE_S = 400.0


class SimRestart:
    """Start the sim again when the command asks (run_mission_benchmark.py, after a crash). The command
    finds ``IFSSIM_SIM_RESTART=<run_dir>/sim_restart``, creates ``.armed`` beside it to say it will ask,
    then the file itself; the answer is in ``.done``. Not for a sim we didn't start."""

    def __init__(self, cfg: RunConfig, sim: SimProcess, run_dir: Path, rec: Dict, log,
                 should_stop: Callable[[], bool]):
        self.cfg, self.sim, self.rec, self.log, self.should_stop = cfg, sim, rec, log, should_stop
        self.request = run_dir.resolve() / "sim_restart"
        self.env = {} if sim.attached else {"IFSSIM_SIM_RESTART": str(self.request)}
        self.dead_since: Optional[float] = None

    def busy(self) -> bool:
        """Serve a request. True while the sim is not to be judged: just restarted, or being waited for."""
        if self.sim.attached:
            return False
        if self.request.exists():
            self._restart()
            return True
        if self.sim.alive() or not self.request.with_suffix(".armed").exists():
            return False
        if self.dead_since is None:
            self.dead_since = time.monotonic()
        return time.monotonic() - self.dead_since < RESTART_GRACE_S

    def _restart(self) -> None:
        n = self.rec["sim_restarts"] = self.rec.get("sim_restarts", 0) + 1
        self.log(f"[restart {n}] the command asked for a new sim")
        self.sim.stop()
        self.sim.proc = None
        if self.sim.log_path and self.sim.log_path.exists():  # the crash's log: the new sim would write over it
            self.sim.log_path.replace(self.sim.log_path.with_suffix(f".crash{n}.log"))
        step: Dict = {}
        failed = bring_up(self.cfg, self.sim, step, f"restart {n}", self.log, self.should_stop)
        why = f"{failed}: {step.get('error', '')}" if failed else "ok"
        if failed:
            self.rec["sim_restart_failed"] = why
        self.request.unlink(missing_ok=True)
        tmp = self.request.with_suffix(".tmp")
        tmp.write_text(why)
        tmp.replace(self.request.with_suffix(".done"))
        self.dead_since = None


def run_command(cfg: RunConfig, argv: List[str], log=print,
                should_stop: Callable[[], bool] = lambda: False) -> int:
    """``exec``: any command around a fresh sim (and Mission Control), e.g. a run spec
    (tools/sim_benchmark/run_spec.py). The command finds the sim and the backend through
    ``IFSSIM_SIM_ADDR`` and ``IFSSIM_MC_URL``. Returns the command's exit code; 3 when the
    machine failed (sim or backend never up, sim crashed), 130 interrupted."""
    root = Path(cfg.results_root)
    run_dir = root / "headless" / (_stamp() + "_exec")
    run_dir.mkdir(parents=True, exist_ok=True)
    sim = SimProcess(cfg.sim_command, log_path=run_dir / "sim.log", host=cfg.host, port=cfg.port)
    rec: Dict = {"started": _now(), "label": "exec", "run_dir": str(run_dir),
                 "sim": "attach" if sim.attached else cfg.sim_command.argv, "command": argv,
                 "outcome": None}
    proc: Optional[subprocess.Popen] = None
    t_start = time.monotonic()
    code = 3
    try:
        failed = bring_up(cfg, sim, rec, "exec", log, should_stop)
        if failed:
            rec["outcome"] = failed
            return code
        restart = SimRestart(cfg, sim, run_dir, rec, log, should_stop)
        env = {**os.environ, "IFSSIM_SIM_ADDR": f"{cfg.host}:{cfg.port}", "IFSSIM_MC_URL": cfg.mc_url,
               **restart.env}
        log(f"[exec] $ {' '.join(argv)}")
        proc = subprocess.Popen(argv, cwd=str(REPO), env=env, stdin=subprocess.DEVNULL,
                                start_new_session=(sys.platform != "win32"))
        while proc.poll() is None:
            time.sleep(cfg.poll_s)
            if should_stop():
                _terminate(proc)
                rec["outcome"], code = "interrupted", 130
                return code
            if not restart.busy() and not sim.alive():
                _terminate(proc)
                rec["outcome"], rec["error"] = "sim_crashed", "the sim exited mid-run; see sim.log"
                return code
            if cfg.max_run_s and time.monotonic() - t_start > cfg.max_run_s:
                _terminate(proc)
                rec["outcome"] = "run_timeout"
                return code
        rec["command_exit"] = proc.returncode
        if "sim_restart_failed" in rec:
            rec["outcome"], rec["error"] = "sim_crashed", rec["sim_restart_failed"]
            return code
        code = proc.returncode
        rec["outcome"] = "finished" if code == 0 else "command_failed"
        return code
    except KeyboardInterrupt:
        if proc is not None:
            _terminate(proc)
        rec["outcome"], code = "interrupted", 130
        return code
    finally:
        sim.stop()
        rec["ended"] = _now()
        rec["duration_s"] = round(time.monotonic() - t_start, 1)
        (run_dir / "run.json").write_text(json.dumps(rec, indent=2) + "\n")
        log(f"[exec] {rec['outcome']} in {rec['duration_s']} s -> {run_dir}")


def run_once(cfg: RunConfig, label: str = "", log=print,
             should_stop: Callable[[], bool] = lambda: False) -> Dict:
    """One run. Never raises for a failed run: the outcome is in the record."""
    root = Path(cfg.results_root)
    run_dir = root / "headless" / (_stamp() + (f"_{label}" if label else ""))
    run_dir.mkdir(parents=True, exist_ok=True)
    sim = SimProcess(cfg.sim_command, log_path=run_dir / "sim.log", host=cfg.host,
                     port=cfg.port)
    rec: Dict = {
        "started": _now(),
        "label": label,
        "run_dir": str(run_dir),
        "sim": "attach" if sim.attached else cfg.sim_command.argv,
        "benchmark_args": cfg.benchmark_args,
        "outcome": None,
    }
    since = time.time() - 1.0
    bench: Optional[subprocess.Popen] = None
    t_start = time.monotonic()
    try:
        # Cheap preflight before a slow sim boot: does the benchmark even start
        # with this Python (its imports, e.g. PyYAML)?
        pre = subprocess.run(cfg.benchmark_cmd + ["--help"], capture_output=True, text=True,
                             timeout=60, cwd=str(REPO))
        if pre.returncode != 0:
            tail = (pre.stderr or pre.stdout).strip().splitlines()[-1:] or [""]
            rec["outcome"] = "benchmark_error"
            rec["error"] = f"the benchmark doesn't start with {cfg.benchmark_cmd[0]}: {tail[0]}"
            return rec
        failed = bring_up(cfg, sim, rec, label, log, should_stop)
        if failed:
            rec["outcome"] = failed
            return rec

        if cfg.characterise_cmd:
            log(f"[{label or 'run'}] car characterisation")
            rec["characterisation"] = run_characterisation(cfg, run_dir, sim, should_stop)
            log(f"[{label or 'run'}] car characterisation: {rec['characterisation'].get('status')}")
            if rec["characterisation"].get("status") == "interrupted":
                rec["outcome"] = "interrupted"
                return rec
            if not sim.alive():
                rec["outcome"], rec["error"] = "sim_crashed", "the sim exited during the car characterisation"
                return rec

        argv = cfg.benchmark_cmd + [
            "--sim", f"{cfg.host}:{cfg.port}", "--mc-url", cfg.mc_url,
            "--results-root", str(run_dir),
        ] + (["--mc-key", cfg.mc_key] if cfg.mc_key else []) + cfg.benchmark_args
        rec["benchmark_cmd"] = argv
        log(f"[{label or 'run'}] benchmark: {' '.join(argv[1:])}")
        restart = SimRestart(cfg, sim, run_dir, rec, log, should_stop)
        with open(run_dir / "benchmark.log", "wb") as blog:
            bench = subprocess.Popen(argv, stdout=blog, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                                     cwd=str(REPO), env={**os.environ, **restart.env},
                                     start_new_session=(sys.platform != "win32"))
            while bench.poll() is None:
                time.sleep(cfg.poll_s)
                if should_stop():
                    _terminate(bench)
                    rec["outcome"] = "interrupted"
                    return rec
                if not restart.busy() and not sim.alive():
                    _terminate(bench)
                    rec["outcome"] = "sim_crashed"
                    rec["error"] = "the sim exited mid-run; see sim.log"
                    return rec
                if cfg.max_run_s and time.monotonic() - t_start > cfg.max_run_s:
                    _terminate(bench)
                    rec["outcome"] = "run_timeout"
                    return rec
        rec["benchmark_exit"] = bench.returncode
        if "sim_restart_failed" in rec:
            rec["outcome"], rec["error"] = "sim_crashed", rec["sim_restart_failed"]
            return rec
        rec["outcome"] = BENCH_OUTCOMES.get(bench.returncode, "benchmark_error")
        # 1 means "a mission didn't finish", but it is also what a Python
        # traceback exits with. No mission run written = the benchmark itself
        # failed (a missing module, a bad flag), not the pipeline.
        if rec["outcome"] == "not_finished" and not _manifests_since(run_dir, since):
            rec["outcome"] = "benchmark_error"
            rec["error"] = "the benchmark exited 1 without running a mission; see benchmark.log"
        return rec
    except KeyboardInterrupt:
        if bench is not None:
            _terminate(bench)
        rec["outcome"] = "interrupted"
        return rec
    finally:
        sim.stop()
        rec["mission_runs"] = sorted(str(p.parent) for p in _manifests_since(run_dir, since))
        rec["ended"] = _now()
        rec["duration_s"] = round(time.monotonic() - t_start, 1)
        (run_dir / "run.json").write_text(json.dumps(rec, indent=2) + "\n")
        with open(root / "headless" / "index.jsonl", "a") as idx:
            idx.write(json.dumps({k: rec.get(k) for k in
                                  ("started", "ended", "label", "outcome", "duration_s", "run_dir",
                                   "mission_runs")}) + "\n")
        log(f"[{label or 'run'}] {rec['outcome']} in {rec['duration_s']} s -> {run_dir}")


def run_characterisation(cfg: RunConfig, run_dir: Path, sim: SimProcess,
                         should_stop: Callable[[], bool]) -> Dict:
    """tools/characterise against the running sim. Writes <run_dir>/characterisation/ and
    characterisation.log; returns a summary for run.json. Never raises."""
    out = run_dir / "characterisation"
    argv = list(cfg.characterise_cmd or []) + ["--sim", f"{cfg.host}:{cfg.port}", "--out", str(out)]
    if sim.log_path:
        argv += ["--sim-log", str(sim.log_path)]
    rec: Dict = {"cmd": argv, "dir": out.name}
    t0 = time.monotonic()
    try:
        with open(run_dir / "characterisation.log", "wb") as clog:
            proc = subprocess.Popen(argv, stdout=clog, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                                    cwd=str(TOOLS), start_new_session=(sys.platform != "win32"))
            while proc.poll() is None:
                time.sleep(min(cfg.poll_s, 0.5))
                if should_stop():
                    _terminate(proc)
                    rec["status"] = "interrupted"
                    return rec
                if not sim.alive() or time.monotonic() - t0 > cfg.characterise_timeout_s:
                    _terminate(proc)
                    rec["status"] = "timeout" if sim.alive() else "sim_crashed"
                    return rec
        rec["exit"] = proc.returncode
        try:
            rec["status"] = json.loads((out / "result.json").read_text()).get("status", "error")
        except (OSError, ValueError):
            rec["status"] = "error"
            rec["error"] = "no result.json; see characterisation.log"
    except OSError as e:
        rec["status"], rec["error"] = "error", str(e)
    finally:
        rec["duration_s"] = round(time.monotonic() - t0, 1)
        # It steps the sim paused; one killed mid-step must not leave it paused for the missions.
        try:
            rpc(cfg.host, "simResume", port=cfg.port)
        except OSError:
            pass
    return rec


def exit_code(outcome: str) -> int:
    return {"finished": 0, "not_finished": 1, "interrupted": 130}.get(outcome, 3)


def run_loop(cfg: RunConfig, cycles: int = 0, pause_s: float = 10.0, max_infra_failures: int = 3,
             log=print, should_stop: Callable[[], bool] = lambda: False) -> List[Dict]:
    """Run again and again: ``cycles`` times (0: until stopped), a fresh sim each time.

    Stops early after ``max_infra_failures`` machine failures in a row (sim
    won't start, crashes, backend down): those don't fix themselves overnight.
    """
    records: List[Dict] = []
    streak = 0
    i = 0
    while not should_stop() and (cycles == 0 or i < cycles):
        i += 1
        rec = run_once(cfg, label=f"cycle{i:04d}", log=log, should_stop=should_stop)
        records.append(rec)
        if rec["outcome"] == "interrupted":
            break
        streak = streak + 1 if rec["outcome"] in INFRA_FAILURES else 0
        if max_infra_failures and streak >= max_infra_failures:
            log(f"stopping: {streak} machine failures in a row (last: {rec['outcome']}: "
                f"{rec.get('error', '')})")
            break
        if cycles == 0 or i < cycles:
            t = time.monotonic()
            while time.monotonic() - t < pause_s and not should_stop():
                time.sleep(0.5)
    return records
