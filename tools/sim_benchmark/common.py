from __future__ import annotations

import csv
import json
import os
import shlex
import shutil
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Any


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent.parent


def pipeline_dir() -> Path:
    """The pipeline the benchmark mounts: run_spec.py's worktree of the spec's
    code.pipeline ($BENCH_PIPELINE_DIR), else this checkout's pipeline/."""
    p = os.environ.get("BENCH_PIPELINE_DIR", "").strip()
    return Path(p) if p else repo_root() / "pipeline"


def sim_benchmark_dir() -> Path:
    return repo_root() / "tools" / "sim_benchmark"


def results_dir() -> Path:
    return sim_benchmark_dir() / "results"


def default_results_root() -> str:
    """Host path by default; /results when re-exec'd in the benchmark container."""
    if os.environ.get("IFSSIM_BENCHMARK_IN_DOCKER") == "1":
        return "/results"
    return "tools/sim_benchmark/results"


# Linux's CPU pressure: microseconds some runnable task waited for a CPU (/proc/pressure/cpu,
# "some ... total="). Its growth over a run, per second of the run, says how CPU-starved the
# machine was; on the GPU box that, not the code, is what drops the sim below real time.
CPU_PRESSURE = Path("/proc/pressure/cpu")


def cpu_pressure_us() -> float | None:
    """The machine's cumulative CPU-pressure stall time in µs; None where Linux doesn't report it."""
    try:
        for line in CPU_PRESSURE.read_text().splitlines():
            if line.startswith("some "):
                return float(line.rsplit("total=", 1)[1])
    except (OSError, ValueError, IndexError):
        pass
    return None


def bag_storage_id(bag_uri: str | Path) -> str:
    meta = Path(bag_uri) / "metadata.yaml"
    if meta.is_file() and "storage_identifier: mcap" in meta.read_text():
        return "mcap"
    return "sqlite3"


def bag_topic_names(bag_uri: str | Path) -> set[str]:
    """Topic names listed in rosbag2 metadata.yaml (empty if missing)."""
    meta = Path(bag_uri) / "metadata.yaml"
    if not meta.is_file():
        return set()
    names: set[str] = set()
    for line in meta.read_text(encoding="utf-8").splitlines():
        stripped = line.strip()
        if stripped.startswith("name: /"):
            names.add(stripped.split("name:", 1)[1].strip())
    return names


# The LiDAR topic of a bag, in order of preference: the sim bridge's name until July 2026, then the
# one it shares with the car's Hesai driver since.
LIDAR_TOPICS = ("/lidar/Lidar1", "/lidar_points")


def bag_lidar_topic(bag_uri: str | Path) -> str:
    """The first of ``LIDAR_TOPICS`` the bag has (the first of all when it has none)."""
    have = bag_topic_names(bag_uri)
    return next((t for t in LIDAR_TOPICS if t in have), LIDAR_TOPICS[0])


def dv_pipeline_ros_setup_shell() -> str:
    """Shell snippet matching dv_pipeline_stack entrypoint ROS env (includes fs_msgs)."""
    return (
        "source /opt/ros/humble/setup.bash; "
        "source /dv_pipeline_stack_ws/install/setup.bash; "
        'export AMENT_PREFIX_PATH="/dv_pipeline_stack_ws/install/fs_msgs:'
        "/dv_pipeline_stack_ws/install/ifssim_bridge:"
        '/dv_pipeline_stack_ws/install/dv_msgs:${AMENT_PREFIX_PATH:-}"; '
    )


def _in_ros_env() -> bool:
    try:
        import rclpy  # noqa: F401

        return True
    except ImportError:
        return False


def resolve_benchmark_path(host: str | Path) -> Path:
    """Resolve bag/results paths from repo root or ``tools/sim_benchmark`` cwd."""
    p = Path(host)
    if p.is_absolute():
        return p.resolve()
    under_bench = (sim_benchmark_dir() / p).resolve()
    under_cwd = (Path.cwd() / p).resolve()
    if under_bench.exists():
        return under_bench
    if under_cwd.exists():
        return under_cwd
    # ``results/capture/...`` is defined relative to tools/sim_benchmark/.
    return under_bench


class DockerPaths:
    """Host paths in a benchmark's arguments -> where the container sees them.

    ``tools/sim_benchmark`` is ``/bench`` and the results dir is ``/results``.
    ``--results-root`` outside ``tools/sim_benchmark/results`` becomes the
    ``/results`` mount itself; any other path outside both (a bag in a shared
    bag folder, an overrides file) gets its folder mounted read-only under
    ``/ext``. The central machine keeps bags and results outside the checkout
    it is testing, so both must work.
    """

    def __init__(self, argv: list[str]) -> None:
        self.bench = sim_benchmark_dir().resolve()
        self.results = results_dir().resolve()
        root = _flag_value(argv, "--results-root")
        if root is not None:
            r = resolve_benchmark_path(root)
            if not _is_under(r, self.results) and not _is_under(r, self.bench):
                self.results = r
        self.extra: dict[Path, str] = {}

    def container(self, host: str) -> str:
        p = resolve_benchmark_path(host)
        for base, mount in ((self.results, "/results"), (self.bench, "/bench")):
            if _is_under(p, base):
                rel = p.relative_to(base).as_posix()
                return mount if rel == "." else f"{mount}/{rel}"
        folder = p.parent
        if folder not in self.extra:
            self.extra[folder] = f"/ext/{len(self.extra)}"
        return f"{self.extra[folder]}/{p.name}"

    def volumes(self) -> list[str]:
        out: list[str] = []
        for host, mount in self.extra.items():
            out += ["-v", f"{host}:{mount}:ro"]
        return out


def _is_under(p: Path, base: Path) -> bool:
    try:
        p.relative_to(base)
        return True
    except ValueError:
        return False


def _flag_value(argv: list[str], flag: str) -> str | None:
    for i, a in enumerate(argv):
        if a == flag and i + 1 < len(argv):
            return argv[i + 1]
        if a.startswith(flag + "="):
            return a.split("=", 1)[1]
    return None


def _translate_argv(argv: list[str], paths: DockerPaths | None = None) -> list[str]:
    paths = paths or DockerPaths(argv)
    path_flags = {"--results-root", "--output-dir", "--pipeline-overrides"}
    out: list[str] = []
    i = 0
    while i < len(argv):
        token = argv[i]
        if token in ("--local-ros", "--no-docker"):
            i += 1
            continue
        if token.startswith("--") and "=" in token:
            key, value = token.split("=", 1)
            if key in path_flags:
                out.append(f"{key}={paths.container(value)}")
            else:
                out.append(token)
            i += 1
            continue
        if token in path_flags:
            out.append(token)
            i += 1
            if i >= len(argv):
                raise RuntimeError(f"missing value for {token}")
            out.append(paths.container(argv[i]))
            i += 1
            continue
        if not out and not token.startswith("-"):
            out.append(paths.container(token))
            i += 1
            continue
        out.append(token)
        i += 1
    return out


def maybe_reexec_in_docker(
    script_name: str,
    *,
    extra_docker_args: list[str] | None = None,
    extra_env: dict[str, str] | None = None,
    prologue: str = "",
) -> None:
    """Re-run this benchmark inside dv_pipeline_stack when host lacks ROS."""
    if os.environ.get("IFSSIM_BENCHMARK_IN_DOCKER") == "1":
        return
    argv = sys.argv[1:]
    if "--local-ros" in argv or "--no-docker" in argv or "--help" in argv or "-h" in argv:
        return
    if _in_ros_env():
        return
    if shutil.which("docker") is None:
        raise RuntimeError(
            "ROS Python packages (rclpy) are not available on the host. "
            "Install/use a ROS 2 environment, or run with Docker available "
            "(default: re-execs in ifssim-dv_pipeline_stack:latest)."
        )

    bench = sim_benchmark_dir()
    paths = DockerPaths(argv)
    results = paths.results
    results.mkdir(parents=True, exist_ok=True)
    cone_detection_src = pipeline_dir() / "cone_detection"
    cone_slam_src = pipeline_dir() / "cone_slam"
    path_planning_src = pipeline_dir() / "path_planning"
    control_src = pipeline_dir() / "control"
    image = os.environ.get("IFSSIM_DV_IMAGE", "ifssim-dv_pipeline_stack:latest")
    inner_argv = _translate_argv(argv, paths)
    if not any(
        a == "--results-root" or a.startswith("--results-root=") for a in inner_argv
    ):
        inner_argv = ["--results-root", "/results", *inner_argv]
    arg_str = " ".join(shlex.quote(a) for a in inner_argv)

    pythonpath_dirs = (
        "/dev_cone_detection:/dev_cone_slam:/dev_path_planning:/dev_control"
    )
    # SLAM's benchmark runs the pipeline's own odometry filter, compiled here from its sources (about 5 s; the
    # flags are its CMakeLists'). A filter that doesn't build or load fails the benchmark: the Python copy would
    # pass for the pipeline's numbers. A pipeline without the sources uses the copy.
    build = ""
    if script_name == "run_slam_benchmark.py":
        pythonpath_dirs = "/tmp/native:" + pythonpath_dirs
        build = (
            "if [ -e /dev_odometry_filter/src/python_bindings.cpp ]; then "
            "mkdir -p /tmp/native; g++ -std=c++17 -O2 -ffast-math -shared -fPIC $(python3-config --includes) "
            "-I/usr/include/eigen3 -I/dev_odometry_filter/include /dev_odometry_filter/src/*.cpp "
            "-o /tmp/native/odometry_filter_py.so; python3 -c 'import odometry_filter_py'; fi; "
        )

    env_exports = ""
    if extra_env:
        env_exports = " ".join(
            f"export {k}={shlex.quote(v)};" for k, v in extra_env.items()
        )
    inner = (
        "set -eo pipefail; "
        "export IFSSIM_BENCHMARK_IN_DOCKER=1; "
        f"{env_exports}"
        f"{prologue}"
        f"{dv_pipeline_ros_setup_shell()}"
        f"export PYTHONPATH={pythonpath_dirs}:${{PYTHONPATH}}; "
        f"{build}"
        f"cd /bench && python3 {shlex.quote(script_name)} {arg_str}"
    )
    # Override image ENTRYPOINT (/entrypoint.sh launches the full sim stack).
    cmd = [
        "docker",
        "run",
        "--rm",
        "--entrypoint",
        "bash",
        *(extra_docker_args or []),
        "-v",
        f"{bench.resolve()}:/bench:ro",
        "-v",
        f"{cone_detection_src.resolve()}:/dev_cone_detection:ro",
        "-v",
        f"{cone_slam_src.resolve()}:/dev_cone_slam:ro",
        "-v",
        f"{path_planning_src.resolve()}:/dev_path_planning:ro",
        "-v",
        f"{control_src.resolve()}:/dev_control:ro",
        "-v",
        f"{(pipeline_dir() / 'odometry_filter').resolve()}:/dev_odometry_filter:ro",
        "-v",
        f"{results.resolve()}:/results",
    ]
    cmd += paths.volumes()  # bags / files outside the two trees above
    # The container has no .git: record the code state here and let make_run_dir pick it up.
    import run_provenance

    staged = run_provenance.stage_for_docker(results, image)
    cmd += [
        "-e",
        "IFSSIM_BENCHMARK_IN_DOCKER=1",
        "-e",
        f"{run_provenance.ENV_DIR}=/results/{staged.relative_to(results).as_posix()}",
        image,
        "-lc",
        inner,
    ]
    print("Host lacks ROS; running benchmark in Docker:")
    print(" ", " ".join(cmd[:10]), "...")
    try:
        rc = subprocess.call(cmd)
    finally:
        run_provenance.unstage(staged)
    raise SystemExit(rc)


def make_run_dir(root: str | Path, module: str, strategy: str) -> Path:
    ts = datetime.now(timezone.utc).strftime("%Y%m%d_%H%M%S")
    out = Path(root) / module / f"{strategy}_{ts}"
    out.mkdir(parents=True, exist_ok=True)
    import run_provenance

    # provenance.json (+ diffs): which code produced this run
    run_provenance.record(out)
    return out


def write_json(path: str | Path, payload: dict[str, Any]) -> None:
    Path(path).write_text(json.dumps(payload, indent=2, sort_keys=True))


def write_csv(path: str | Path, rows: list[dict[str, Any]]) -> None:
    p = Path(path)
    if not rows:
        p.write_text("")
        return
    with p.open("w", newline="") as fh:
        writer = csv.DictWriter(fh, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)


def load_csv_centerline(
    track_csv: str, rotate_ccw_90: bool = True
) -> list[tuple[float, float]]:
    path = Path(track_csv)
    if not path.is_file():
        raise FileNotFoundError(f"track csv not found: {track_csv}")

    blues: list[tuple[float, float]] = []
    yellows: list[tuple[float, float]] = []
    with path.open(newline="") as fh:
        for row in csv.reader(fh):
            if not row or len(row) < 3:
                continue
            color = row[0].strip().lower()
            x = float(row[1])
            y = float(row[2])
            if rotate_ccw_90:
                x, y = -y, x
            if color == "blue":
                blues.append((x, y))
            elif color == "yellow":
                yellows.append((x, y))

    if not blues or not yellows:
        raise ValueError("track csv requires both blue and yellow cones")

    mids: list[tuple[float, float]] = []
    for bx, by in blues:
        yx, yy = min(
            yellows,
            key=lambda y: (y[0] - bx) * (y[0] - bx) + (y[1] - by) * (y[1] - by),
        )
        mids.append(((bx + yx) * 0.5, (by + yy) * 0.5))
    return mids
