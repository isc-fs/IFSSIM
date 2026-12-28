"""The Benchmarks tab's backend: describe what can run, check a spec, queue it, and show
the queue and the rig.

Target *Local* writes the spec into the local queue, a folder under the benchmark
results that this container and the host share (``launch/localq.py`` in
tools/sim_benchmark). ``run_spec.py --work`` runs it on the host: a benchmark needs
the host's Docker and paths, which this container doesn't have. The worker also
writes the rig's checks (``rig.json``) there, which ``rig`` returns.

The form in the sim's menu is drawn from ``manifest``: each benchmark's settings as
``bench.yaml`` declares them, the bags and tracks there are, the missions. ``check``
runs the worker's own validation on a spec before it is queued, and ``launch`` refuses
a spec that fails it. The sim has no YAML reader, so ``presets`` hands it the preset
specs and the override files as JSON.

Target *Runner* is a runner of the benchweb (benchweb_link.py): the same spec goes to it as a
job, with the working copy snapshotted as the code unless the spec pins it. ``queue`` lists the
user's benchweb jobs next to the local ones.
"""

from __future__ import annotations

import copy
import importlib
import importlib.util
import os
import subprocess
import sys
import time
from pathlib import Path
from types import ModuleType
from typing import Any

import benchmark_control_runner as _bcr
import benchweb_link as _bw

TARGETS = ("local", "runner")
RIG_STALE_S = 180.0  # the worker refreshes rig.json every minute
PACKAGE = "ifssim_launch"


def results_root() -> Path:
    return Path(_bcr._results_root())


def _launch_module(name: str) -> ModuleType:
    """tools/sim_benchmark/launch/<name>.py. This container has tools/ (read-only) but
    not its packages, so launch/ is loaded as a package from its folder: spec.py's
    relative imports then work. The modules need only the standard library and PyYAML."""
    if PACKAGE not in sys.modules:
        pkg_dir = _bcr._tools_dir() / "sim_benchmark" / "launch"
        spec = importlib.util.spec_from_file_location(
            PACKAGE, pkg_dir / "__init__.py", submodule_search_locations=[str(pkg_dir)]
        )
        if spec is None or spec.loader is None:
            raise RuntimeError(f"no benchmark launch code at {pkg_dir}")
        pkg = importlib.util.module_from_spec(spec)
        sys.modules[PACKAGE] = pkg
        spec.loader.exec_module(pkg)
    return importlib.import_module(f"{PACKAGE}.{name}")


def localq() -> ModuleType:
    return _launch_module("localq")


# ------------------------------------------------------------------ the manifest
class SetupError(RuntimeError):
    """The manifest (bench.yaml) can't be read here."""


def manifest_file() -> Path:
    """bench.yaml: next to tools/ (compose mounts it there, read-only)."""
    env = os.environ.get("IFSSIM_BENCH_MANIFEST", "").strip()
    return Path(env) if env else _bcr._tools_dir().parent / "bench.yaml"


def tracks_dir() -> Path:
    env = os.environ.get("TRACKS_DIR", "").strip()
    return Path(env) if env else _bcr._tools_dir().parent / "Content" / "tracks"


def load_manifest() -> Any:
    """The manifest, with results and bags where this process sees them: the paths in
    bench.yaml are the host's, relative to the repository."""
    mf = _launch_module("manifest")
    path = manifest_file()
    if not path.is_file():
        raise SetupError(
            f"no bench.yaml at {path}: Mission Control's container needs it mounted "
            "(docker-compose.yml); START again to pick up the change"
        )
    try:
        m = mf.load(path.parent)
    except mf.ManifestError as e:
        raise SetupError(str(e)) from e
    res = results_root()

    def here(p: Path) -> Path:
        try:
            return res / p.relative_to(m.results)
        except ValueError:
            return p

    return m.with_paths(results=res, bag_dirs={k: here(v) for k, v in m.bag_dirs.items()})


def _mission_defaults() -> dict[str, dict]:
    """tools/sim_benchmark/missions.yaml: each mission's tracks, repeats, laps..."""
    import yaml

    path = _bcr._tools_dir() / "sim_benchmark" / "missions.yaml"
    try:
        doc = yaml.safe_load(path.read_text()) or {}
    except (OSError, yaml.YAMLError):
        return {}
    return {k: v for k, v in doc.items() if isinstance(v, dict)}


def _missions() -> list[str]:
    return list(_mission_defaults())


def _csv(v: Any) -> list[str]:
    return [x.strip() for x in str(v).split(",") if x.strip()] if v not in (None, "") else []


def plan(spec: dict[str, Any], jobs: list[Any]) -> dict[str, Any]:
    """What a checked spec will run, in runs a person counts: the mission benchmark's runs
    (each mission's tracks x its repeats, as run_mission_benchmark.mission_settings works
    them out), and one run per job of the others. ``lines``: one per mission or benchmark."""
    lines: list[str] = []
    runs = 0
    for name, b in (spec.get("benchmarks") or {}).items():
        times = int((b or {}).get("repeats") or 1)
        if name == "missions":
            settings = (b or {}).get("settings") or {}
            defaults = _mission_defaults()
            chosen = _csv(settings.get("missions"))
            names = list(defaults) if not chosen or "all" in chosen else chosen
            tracks = _csv(settings.get("tracks"))
            for mission in names:
                d = defaults.get(mission) or {}
                n_tracks = len(tracks or d.get("tracks") or [])
                reps = int(settings.get("repeats") or d.get("repeats") or 1)
                n = n_tracks * reps * times
                runs += n
                track_word = "track" if n_tracks == 1 else "tracks"
                lines.append(
                    f"{mission}: {n_tracks} {track_word} x {reps}" + (f" x {times}" if times > 1 else "")
                )
        else:
            n = sum(1 for j in jobs if j.benchmark == name)
            runs += n
            lines.append(f"{name}: {n} run{'' if n == 1 else 's'}")
    return {"runs": runs, "lines": lines}


def manifest() -> dict[str, Any]:
    """What the form offers: each benchmark with its settings (bench.yaml), the bags of
    each kind, the missions and the tracks."""
    try:
        m = load_manifest()
    except SetupError as e:
        return {"error": str(e), "benchmarks": [], "bags": {}, "missions": [], "tracks": []}
    mf = _launch_module("manifest")
    sc = _launch_module("schema")
    benches = []
    for b in m.benchmarks.values():
        benches.append(
            {
                "name": b.name,
                "title": b.title,
                "description": b.description,
                "bags": b.bags,
                "parts": list(b.parts),
                "components": sorted(b.components()),
                "settings": [
                    {
                        "name": s.name,
                        "type": s.type,
                        "help": s.help,
                        "choices": list(s.choices),
                        "default": s.default,
                    }
                    for s in b.settings.values()
                    # launch sets these (mc_url: this backend); launch/schema.py marks them
                    if s.name not in sc.BACKEND_FILLED
                ],
            }
        )
    bags: dict[str, list[dict[str, Any]]] = {}
    for kind in m.bag_dirs:
        bags[kind] = []
        for name in m.bags(kind):
            info = mf.bag_info(m.bag_path(kind, name))
            bags[kind].append(
                {"name": name, "duration_s": info.duration_s, "size_bytes": info.size_bytes, "recorded": info.recorded}
            )
    td = tracks_dir()
    tracks = sorted(p.name for p in td.glob("*.csv")) if td.is_dir() else []
    pipeline_url = m.repo_urls.get("pipeline") or ""
    return {
        "error": None,
        # the code a run can pin (spec code:): each repository's GitHub name, for the picker
        # (the pipeline on every target; IFSSIM on a runner)
        "repos": {k: {"github": _slug(v)} for k, v in m.repo_urls.items() if _slug(v)},
        "pipeline_repo": _slug(pipeline_url),
        # boards a run can add (spec boards:): firmware {board: {repo, default}}, hil, vhil
        "boards": m.boards,
        "benchmarks": benches,
        "bags": bags,
        "missions": _missions(),
        # each mission's own tracks, for the form's "Each mission's own"
        "mission_tracks": {k: list(v.get("tracks") or []) for k, v in _mission_defaults().items()},
        "tracks": tracks,
    }


# ------------------------------------------------------------------ branches and PRs
REFS_TTL_S = 120.0
_refs_cache: dict[str, tuple[float, dict[str, Any]]] = {}


def _slug(url: str) -> str:
    """owner/name from https://github.com/owner/name(.git); empty for anything else."""
    import re

    m = re.match(r"https://github\.com/([\w.-]+/[\w.-]+?)(?:\.git)?/?$", url or "")
    return m.group(1) if m else ""


def _github_get(path: str) -> Any:
    """GET api.github.com/<path>, unauthenticated: the repositories here are public, and
    a person picks rarely (60 requests an hour per address)."""
    import json
    import urllib.request

    req = urllib.request.Request(
        f"https://api.github.com/{path}",
        headers={"Accept": "application/vnd.github+json", "User-Agent": "ifssim-mission-control"},
    )
    with urllib.request.urlopen(req, timeout=8) as r:
        return json.load(r)


def known_repos() -> set[str]:
    """The repositories the picker may ask about: bench.yaml's (the pipeline, the boards'
    firmware). Nothing else, so this isn't a way to query GitHub at large."""
    try:
        m = load_manifest()
    except SetupError:
        return set()
    out = {_slug(u) for u in m.repo_urls.values()}
    out |= {b["repo"] for b in (m.boards.get("firmware") or {}).values()}
    return {r for r in out if r}


def commits(repo: str, branch: str) -> dict[str, Any]:
    """The latest commits of a branch, or of a PR ("#88"), newest first: the picker's
    second field."""
    import re
    import urllib.parse

    if repo not in known_repos():
        return {"repo": repo, "branch": branch, "error": f"{repo} isn't a repository bench.yaml names", "commits": []}
    key = f"{repo}@{branch}"
    hit = _refs_cache.get(key)
    if hit and time.time() - hit[0] < REFS_TTL_S:
        return hit[1]
    pr = re.fullmatch(r"#(\d+)", branch.strip())
    try:
        if pr:
            raw = _github_get(f"repos/{repo}/pulls/{pr.group(1)}/commits?per_page=100")[::-1][:30]
        else:
            raw = _github_get(f"repos/{repo}/commits?sha={urllib.parse.quote(branch.strip(), safe='')}&per_page=30")
    except Exception as e:  # noqa: BLE001
        return {"repo": repo, "branch": branch, "error": f"couldn't list its commits ({e})", "commits": []}
    out = {
        "repo": repo,
        "branch": branch,
        "error": None,
        "commits": [
            {
                "sha": c["sha"][:7],
                "message": (c["commit"]["message"] or "").splitlines()[0][:100],
                "date": (c["commit"]["committer"] or {}).get("date", "")[:10],
                "author": ((c.get("author") or {}).get("login") or (c["commit"]["author"] or {}).get("name") or ""),
            }
            for c in raw
        ],
    }
    _refs_cache[key] = (time.time(), out)
    return out


def refs(repo: str) -> dict[str, Any]:
    """A repository's branches and open PRs, for the version pickers (cached a while)."""
    if repo not in known_repos():
        return {"repo": repo, "error": f"{repo} isn't a repository bench.yaml names", "branches": [], "pulls": []}
    hit = _refs_cache.get(repo)
    if hit and time.time() - hit[0] < REFS_TTL_S:
        return hit[1]
    try:
        info = _github_get(f"repos/{repo}")
        branches = _github_get(f"repos/{repo}/branches?per_page=100")
        pulls = _github_get(f"repos/{repo}/pulls?state=open&per_page=50")
    except Exception as e:  # noqa: BLE001: offline, rate-limited, or private
        return {
            "repo": repo,
            "error": f"couldn't list them ({e}): type a branch, #PR or commit",
            "branches": [],
            "pulls": [],
        }
    out = {
        "repo": repo,
        "error": None,
        "default": info.get("default_branch"),
        "branches": sorted(b["name"] for b in branches),
        "pulls": [
            {"number": p["number"], "title": p["title"], "branch": p["head"]["ref"], "author": p["user"]["login"]}
            for p in pulls
        ],
    }
    _refs_cache[repo] = (time.time(), out)
    return out


# ------------------------------------------------------------------ presets and overrides
def presets_dir() -> Path:
    # bench.yaml's `presets:`
    return _bcr._tools_dir() / "sim_benchmark" / "specs"


def overrides_dir() -> Path:
    return presets_dir() / "overrides"


def _about(text: str) -> str:
    """A spec file's leading comment (launch/schema.py, which the benchweb's form reads too)."""
    return _launch_module("schema").preset_about(text)


def _spec_files(folder: Path) -> list[tuple[Path, str, Any, str | None]]:
    """(path, text, parsed, error) for each folder/*.yaml."""
    import yaml

    out = []
    for path in sorted(folder.glob("*.yaml")) if folder.is_dir() else []:
        text = path.read_text()
        try:
            doc = yaml.safe_load(text)
        except yaml.YAMLError as e:
            out.append((path, text, None, f"{path.name}: {e}"))
            continue
        if not isinstance(doc, dict):
            out.append((path, text, None, f"{path.name}: a spec is a mapping"))
            continue
        out.append((path, text, doc, None))
    return out


def presets() -> dict[str, Any]:
    """The starting points for a spec (tools/sim_benchmark/specs/*.yaml) and the parameter
    override files (specs/overrides/*.yaml), as JSON for the sim's menu, which has no
    YAML reader. Each preset with the rig parts it needs (launch/rig.py). ``checks``: what a
    launch starts from (bench.yaml's checks, as in the benchweb's schema)."""
    rig = _launch_module("rig")
    out = []
    for path, text, spec, err in _spec_files(presets_dir()):
        if err:
            out.append({"name": path.stem, "error": err})
            continue
        out.append(
            {
                "name": path.stem,
                "title": spec.get("name") or path.stem,
                "about": _about(text),
                "spec": spec,
                "needs": rig.needs(spec),
            }
        )
    overrides = []
    for path, text, doc, err in _spec_files(overrides_dir()):
        if err:
            overrides.append({"name": path.stem, "error": err})
            continue
        pipeline = doc.get("pipeline")
        if not isinstance(pipeline, dict) or not pipeline:
            overrides.append({"name": path.stem, "error": f"{path.name}: no pipeline: section"})
            continue
        overrides.append({"name": path.stem, "about": _about(text), "pipeline": pipeline})
    checks = _checks(rig)
    cards, bundles = _cards(checks)
    return {"presets": out, "checks": checks, "overrides": overrides, "cards": cards, "bundles": bundles}


# The benchweb's Launch cards (benchweb/static/cart.js: KIND_TITLE, NEW, BUNDLES), for the sim's.
_MISSIONS = [("ax", "autocross", "Autocross", "one track, 3 runs"), ("td", "trackdrive", "Trackdrive", "10 laps, 3 runs"),
             ("ac", "acceleration", "Acceleration", "3 runs"), ("sk", "skidpad", "Skidpad", "3 runs")]
_REPLAYS = [("per", "Perception", "cone detection", "sim_bag", {"only": ["perception"], "settings": {"profile": True}}),
            ("slam", "SLAM and odometry", "mapping and odometry", "sim_bag", {"only": ["slam"]}),
            ("timing", "Timing", "scan to steering, car recording", "car_timing", {})]


def _cards(checks: list[dict[str, Any]]) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    """(the test cards, the bundles of several): each a title and the spec it adds to the cart."""
    by_id = {c.get("id"): c.get("spec") for c in checks}
    planning = (((by_id.get("planning-control") or {}).get("benchmarks") or {}).get("missions") or {}).get("settings")
    first_track = (planning or {}).get("tracks")

    def mission(kind: str, name: str, runs: int, tracks: bool) -> dict[str, Any]:
        settings: dict[str, Any] = {"missions": name}
        if tracks and first_track and kind in ("ax", "td"):
            settings["tracks"] = first_track
        if runs > 1:
            settings["repeats"] = runs
        return {"benchmarks": {"missions": {"settings": settings}}}

    def replay(bench: str, body: dict[str, Any]) -> dict[str, Any]:
        return {"benchmarks": {bench: copy.deepcopy(body)}}

    # check: what decides its result on the benchweb (cart.js kindCheck)
    cards = [{"id": k, "group": "drive", "title": title, "sub": sub, "check": "planning-control",
              "spec": mission(k, name, 3, True)} for k, name, title, sub in _MISSIONS]
    cards += [{"id": k, "group": "replay", "title": title, "sub": sub,
               "check": {"per": "perception"}.get(k, k), "spec": replay(bench, body)}
              for k, title, sub, bench, body in _REPLAYS]

    def bundle(title: str, runs: int, extra: list[tuple[str, dict]]) -> dict[str, Any]:
        items = [{"title": t, "check": "planning-control", "spec": mission(k, name, runs, False)} for k, name, t, _ in _MISSIONS]
        items += [{"title": t, "check": {"per": "perception"}.get(k, k), "spec": replay(bench, body)}
                  for k, t, _, bench, body in _REPLAYS[:2]]
        items += [{"title": t, "spec": spec} | ({"check": "timing"} if t == "Timing" else {}) for t, spec in extra]
        return {"title": title, "items": items}

    timing = ("Timing", replay("car_timing", {}))
    release = [("Perception on the real car", replay("car_bag", {"settings": {"profile": True}})), timing]
    if by_id.get("release-boards"):
        release.append(("Release: virtual boards", copy.deepcopy(by_id["release-boards"])))
    return cards, [bundle("Before a merge", 1, [timing]), bundle("Before a release", 3, release)]


def _checks(rig: ModuleType) -> list[dict[str, Any]]:
    try:
        m = load_manifest()
    except SetupError:  # /api/bench/manifest says what is wrong with it
        return []
    out = []
    for name in m.checks:
        try:
            c = _launch_module("schema").check(m, name)
        except _launch_module("spec").SpecError as e:  # its preset's file
            out.append({"id": name, "title": m.checks[name].title, "error": str(e)})
            continue
        if c["spec"]:
            out.append(c | {"needs": rig.needs(c["spec"])})
    return out


def job_name(spec: dict[str, Any], code: dict[str, Any] | None = None, check: str | None = None,
             base: dict[str, Any] | None = None) -> str:
    """The name a job gets until someone types one: the benchweb's rule (tools/ifsbench/naming.py)."""
    _bw._lib()
    from ifsbench import naming  # noqa: PLC0415

    return naming.job_name(spec, code, check, base)


def launch_name(spec: dict[str, Any], code: dict[str, Any] | None = None, check: str | None = None,
                base: dict[str, Any] | None = None) -> str:
    """:func:`job_name` as a launch asks for it (benchweb/launch.py's ``name``)."""
    if check == "planning-control" and base is not None and not _as_the_check(spec, base):
        check, base = None, None  # another mission, or no tracks: named by what it drives
    return job_name(spec, code, check, base)


def _as_the_check(spec: dict[str, Any], base: dict[str, Any]) -> bool:
    """benchweb/launch.py's rule: the mission planning-control drives, on tracks it names."""
    def of(s: dict[str, Any]) -> tuple[Any, bool]:
        got = ((s.get("benchmarks") or {}).get("missions") or {}).get("settings") or {}
        return got.get("missions"), bool(got.get("tracks"))

    return "missions" not in (spec.get("benchmarks") or {}) or of(spec) == of(base)


# ------------------------------------------------------------------ checking and queueing
class LaunchError(ValueError):
    """A launch request that can't be queued (HTTP 400, or 501 for a target to come)."""

    def __init__(self, message: str, status_code: int = 400):
        super().__init__(message)
        self.status_code = status_code


def _for_this_backend(spec: dict[str, Any]) -> dict[str, Any]:
    """The spec with the mission benchmark pointed at this backend: its default is the
    web UI (:3000), which the in-sim panel doesn't need running."""
    spec = copy.deepcopy(spec)
    missions = (spec.get("benchmarks") or {}).get("missions")
    if isinstance(missions, dict):
        settings = missions.setdefault("settings", {}) or {}
        missions["settings"] = settings
        settings.setdefault("mc_url", os.environ.get("MC_SELF_URL", "http://127.0.0.1:8000"))
    return spec


def check(spec: Any) -> dict[str, Any]:
    """The worker's validation of a spec (launch/spec.py), before it is queued: every
    problem at once, or how many jobs it makes. ``needs``: the rig parts it needs."""
    rig = _launch_module("rig")
    if not isinstance(spec, dict):
        return {"ok": False, "errors": ["spec: a mapping"], "jobs": 0, "labels": [], "needs": [], "runs": 0, "lines": []}
    needs = rig.needs(spec)
    try:
        m = load_manifest()
    except SetupError as e:
        return {"ok": False, "errors": [f"can't check it: {e}"], "jobs": 0, "labels": [], "needs": needs, "runs": 0, "lines": []}
    sp = _launch_module("spec")
    try:
        s = sp.validate(_for_this_backend(spec), m)
        jobs = sp.expand(s, m)
    except sp.SpecError as e:
        return {"ok": False, "errors": str(e).splitlines(), "jobs": 0, "labels": [], "needs": needs, "runs": 0, "lines": []}
    return {
        "ok": True,
        "errors": [],
        "jobs": len(jobs),
        "labels": [j.label() for j in jobs[:8]],
        "needs": needs,
    } | plan(s, jobs)


def launch(
    spec: Any,
    target: str = "local",
    requested_by: str | None = None,
    name: str | None = None,
    runner: int | None = None,
    snapshot: str | None = None,
    keep: bool = False,
    check: str | None = None,
) -> dict[str, Any]:
    """Queue a spec. Local: the host's worker runs it (``keep``: its results go to the benchweb
    when it finishes, or when the benchweb can next be reached). Runner: a job for benchweb runner ``runner``, with the snapshot the host
    took (``snapshot``: its id) as the code the spec doesn't pin."""
    if target not in TARGETS:
        raise LaunchError(f"target: one of {', '.join(TARGETS)}")
    if not isinstance(spec, dict) or not isinstance(spec.get("benchmarks"), dict) or not spec["benchmarks"]:
        raise LaunchError("spec: a run spec with at least one benchmark")
    if target == "runner":
        if not isinstance(runner, int) or isinstance(runner, bool):
            raise LaunchError("runner: the benchweb runner's id")
        _check_spec(spec)
        try:
            return _bw.launch(spec, runner, name, snapshot, check)
        except _bw.LinkError as e:
            raise LaunchError(str(e), e.status_code) from e
    spec = _for_this_backend(spec)
    _check_spec(spec)
    lq = localq()
    jid = lq.enqueue(
        results_root(),
        spec,
        requested_by=requested_by or "mission_control",
        trigger="mission_control",
        name=name,
    )
    # only with a login: without one it would go to whoever signs in next
    login = _bw.status()["login"] if keep else ""
    if login:
        # the worker reads job.json too: one more field, which it ignores
        path = lq.queue_dir(results_root()) / jid / "job.json"
        doc = lq.read_json(path) or {}
        lq.write_json(path, doc | {"keep_in_benchweb": True, "keep_login": login})
    worker = lq.worker(results_root())
    return {
        "id": jid,
        "target": target,
        "worker_running": worker["alive"],
        # the spec runs only once a worker takes it: say how to start one
        "hint": None
        if worker["alive"]
        else "no worker is running: start one on this machine with "
        "`python3 tools/sim_benchmark/run_spec.py --work`",
    }


def _check_spec(spec: dict[str, Any]) -> None:
    try:
        m = load_manifest()
    except SetupError:
        return  # can't check it here: the worker does when it takes it
    sp = _launch_module("spec")
    try:
        sp.validate(spec, m)
    except sp.SpecError as e:
        raise LaunchError(f"the spec has problems: {'; '.join(str(e).splitlines())}") from e


def queue(limit: int = 50) -> dict[str, Any]:
    """The local worker and jobs, newest first, with the user's benchweb jobs after them (when
    signed in; ``benchweb`` says how that went). A local job that was kept has ``benchweb_job``
    and ``url``; one that asked to be (``keep_in_benchweb``) starts its upload once finished."""
    out = localq().summary(results_root(), limit)
    st = _bw.status()
    out["benchweb"] = {"signed_in": st["signed_in"], "login": st["login"], "url": st["url"], "error": None}
    kept = _bw.sync_kept(out["jobs"])
    for j in out["jobs"]:
        j["target"] = "local"
        if j["state"] in localq().FINISHED:
            f = _facts(j["id"])
            if f:
                j["answer"], j["level"] = f["verdict"], f["level"]
                j["squares"] = [r["finished"] for r in f["runs"]]
        if j["id"] in kept:
            j["benchweb_job"] = kept[j["id"]]["job"]
            j["url"] = kept[j["id"]]["url"]
        else:
            j["keep"] = _bw.keep_state(j["id"])
    if st["signed_in"]:
        try:
            remote = _bw.my_jobs(limit)
        except _bw.LinkError as e:
            out["benchweb"]["error"] = str(e)
            remote = []
        for j in remote:
            fox = _bw.foxglove_state(j["id"])
            if fox is not None:
                j["foxglove"] = fox
        out["jobs"] = sorted(out["jobs"] + remote, key=lambda j: str(j.get("created") or ""), reverse=True)
    return out


def _run_page() -> ModuleType:
    """tools/sim_benchmark/run_page.py: a local run's answer and runs, as its results page says them."""
    name = "ifssim_run_page"
    if name not in sys.modules:
        spec = importlib.util.spec_from_file_location(name, _bcr._tools_dir() / "sim_benchmark" / "run_page.py")
        if spec is None or spec.loader is None:
            raise RuntimeError("no run_page.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        sys.modules[name] = mod
    return sys.modules[name]


# a finished run doesn't change, and finding its folders walks the results
_facts_cache: dict[tuple[str, str], dict[str, Any]] = {}


def _facts(job_id: str) -> dict[str, Any] | None:
    """run_page.facts of a finished job; None if it can't be read."""
    key = (str(results_root()), job_id)
    if key not in _facts_cache:
        try:
            _facts_cache[key] = _run_page().facts(results_root(), job_id)
        except Exception:  # noqa: BLE001: a half-written or odd result must not take the queue down
            return None
    return _facts_cache[key]


def job_detail(job_id: str) -> dict[str, Any]:
    """One local job for the sim's job page: its answer and its runs, each with the folder (under
    the results folder) its recording is in. Its log is worker.log in its queue folder."""
    if "/" in job_id or "\\" in job_id or job_id.startswith("."):
        raise LaunchError(f"no queued spec {job_id}", 404)
    job = localq().job(results_root(), job_id)
    if job is None:
        raise LaunchError(f"no queued spec {job_id}", 404)
    finished = job["state"] in localq().FINISHED
    f = (_facts(job_id) if finished else None) or {"verdict": "", "level": "", "runs": [], "sub": ""}
    return {"id": job_id, "state": job["state"], "name": job.get("name") or job_id, "spec": job.get("spec"),
            "created": job.get("created"), "requested_by": job.get("requested_by"),
            "error": (job.get("status") or {}).get("error"), "answer": f["verdict"], "level": f["level"],
            "runs": f["runs"], "code": f["sub"]}


def cancel(job_id: str) -> str | None:
    if _bw.REMOTE.match(job_id):
        try:
            return _bw.cancel(job_id)
        except _bw.LinkError:
            return None
    if "/" in job_id or job_id.startswith("."):
        return None
    return localq().cancel(results_root(), job_id)


def stop_worker() -> dict[str, Any]:
    """Ask the worker to stop: it exits once no spec is running (cancel one to stop sooner)."""
    lq = localq()
    lq.request_stop(results_root())
    return {"stopping": True, "worker": lq.worker(results_root())}


def results_page(job_id: str) -> dict[str, Any]:
    """Write a finished local run's page (tools/sim_benchmark/run_page.py): ``{file}``, its name in
    the job's queue folder, which the sim opens from the host."""
    if "/" in job_id or "\\" in job_id or job_id.startswith("."):
        raise LaunchError(f"no queued spec {job_id}", 404)
    job = localq().job(results_root(), job_id)
    if job is None:
        raise LaunchError(f"no queued spec {job_id}", 404)
    if job["state"] not in ("done", "failed", "cancelled"):
        raise LaunchError(f"{job_id} hasn't finished ({job['state']})", 409)
    script = _bcr._tools_dir() / "sim_benchmark" / "run_page.py"
    try:
        r = subprocess.run([sys.executable, str(script), job_id, "--results", str(results_root())],
                           capture_output=True, text=True, timeout=300)
    except (OSError, subprocess.TimeoutExpired) as e:
        raise LaunchError(f"couldn't write the results page: {e}", 500) from e
    if r.returncode != 0:
        raise LaunchError(f"couldn't write the results page: {(r.stderr or r.stdout).strip()[-400:]}", 500)
    return {"file": "results.html"}


def rig() -> dict[str, Any]:
    """The rig's last checks with how old they are: written by the worker every minute,
    or by ``run_spec.py --rig`` (the sim's page runs it on the host). Stale (old checks)
    means the boxes can't be trusted: show them grey."""
    lq = localq()
    status = lq.read_json(lq.bench_dir(results_root()) / "rig.json")
    if status is None:
        return {"known": False, "stale": True, "reason": "this machine hasn't been checked yet"}
    age = time.time() - float(status.get("checked_at") or 0)
    stale = age > RIG_STALE_S
    return status | {
        "known": True,
        "age_s": round(age, 1),
        "stale": stale,
        "reason": f"the last check is {age / 60:.0f} min old" if stale else None,
    }
