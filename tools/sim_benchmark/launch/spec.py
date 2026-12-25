"""Run specs: what to run, on what, with which settings and parameter overrides.

One format for every way of launching (Mission Control's Benchmarks tab, the
bench PC's workflow, ``run_spec.py`` on a laptop). Design: IFS-DV-BENCHWEB's
docs/history/2026-09-28_benchmark-launcher-design.md §3. A spec, as YAML::

    schema: 1
    name: loop-closure gate retune
    notes: after #88
    code: {ifssim: dev, pipeline: feat/88-loop-closure, image: auto}   # see parse_ref
    benchmarks:
      sim_bag:
        bags: [trackdrive_track_20260404_013721_20260617_202851]   # or: all
        only: [perception, slam]
        repeats: 1
        settings: {gt_range_m: 20.0}
    compare_to: pinned
    pipeline:
      cone_detection: {residual_gate_mse: 0.05}
    sweep:
      pipeline.cone_detection.residual_gate_mse: [0.02, 0.05, 0.1]

Several sources merge in order (later wins, mappings merge, lists are
replaced): a preset, uploaded files, then single values (the form, or
``--set``). ``expand`` turns the result into jobs: one per sweep point,
benchmark, bag and repeat. Each job has a ``spec_id``: the hash of what
changes the measurement besides the code (settings, parts, overrides), or
``default`` when it sets none of them.

``schema.py`` turns these definitions and the manifest into the JSON Schema the
benchweb's form is generated from (``run_spec.py --print-schema``).
"""

from __future__ import annotations

import copy
import hashlib
import itertools
import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import yaml

from .manifest import Manifest, ManifestError, bag_info

SCHEMA = 1
DEFAULT_ID = "default"
TOP = {
    "schema",
    "name",
    "notes",
    "code",
    "benchmarks",
    "compare_to",
    "pipeline",
    "sweep",
    "experiment",
    "boards",
    "lattepanda",
}
BOARD_MODES = ("hil", "vhil")
BOARD_KEYS = {"mode", "system", "firmware", "bench"}
# lattepanda.deploy: the runner checks code.pipeline out on the LattePanda, builds it and
# applies the pipeline: overrides there with IFS09's deploy/bench scripts (plan B8, task
# T12), instead of the panda_* commands. Accepted now; the rig refuses it until T12.
LATTEPANDA_KEYS = {"deploy"}
# scratch: tried out, never a baseline, purged after a while; official: kept (PR and merge runs).
# Not part of spec_id: the same settings run as scratch or official are the same run of the code.
EXPERIMENTS = ("scratch", "official")
DEFAULT_EXPERIMENT = "scratch"
PER_BENCHMARK = {"bags", "only", "repeats", "settings", "timeout_s"}
ALL_BAGS = "all"
CODE_IMAGE = "image"  # code.image: "auto" or an image tag, not a repository

# What code.<repo> takes, as IFS-DV-BENCHWEB's runner agent reads it (agent/ifs_runner/
# gitcache.py): a branch, a PR, a commit, or a snapshot ``ifsbench snapshot`` pushed for a
# working copy (plan decision B5); ``<any of them>@<commit>`` pins a commit on it.
HEX = re.compile(r"[0-9a-f]{7,40}")
SNAPSHOT = re.compile(r"refs/bench/[A-Za-z0-9][A-Za-z0-9-]{0,38}/[A-Za-z0-9][A-Za-z0-9._-]{0,99}")
BRANCH = re.compile(r"[A-Za-z0-9][A-Za-z0-9._/+-]{0,199}")
PR = re.compile(r"(?:#|pr/|pull/)(\d{1,7})")
REF_KINDS = ("branch", "pr", "commit", "snapshot")
REF_HELP = "a branch, #PR, commit or snapshot (refs/bench/<user>/<id>); <ref>@<commit> pins a commit"


class SpecError(ValueError):
    pass


@dataclass(frozen=True)
class CodeRef:
    kind: str  # branch | pr | commit | snapshot
    value: str  # the branch, the PR number, the commit or the snapshot ref
    pin: str | None = None  # a commit that must be on it

    @property
    def refspec(self) -> str | None:
        """What ``git fetch origin`` takes for it (None: a commit, fetched only if missing)."""
        return {
            "branch": self.value,
            "pr": f"pull/{self.value}/head",
            "snapshot": self.value,
        }.get(self.kind)

    @property
    def label(self) -> str:
        what = {"branch": f"branch {self.value}", "pr": f"PR #{self.value}",
                "commit": f"commit {self.value}", "snapshot": f"snapshot {self.value}"}[self.kind]
        return f"{what} at {self.pin}" if self.pin else what


def _branch_ok(name: str) -> bool:
    return (bool(BRANCH.fullmatch(name)) and ".." not in name and "//" not in name and "@{" not in name
            and not name.endswith((".lock", "/", ".")) and not name.startswith("refs/"))


def parse_ref(value: Any, where: str = "code") -> CodeRef:
    """One ``code.<repo>`` value: ``dev``, ``#88`` (or ``pr/88``, ``pull/88``), ``4f1c2ab``,
    ``refs/bench/alberto/k3x9``, or any of them with ``@<commit>``."""
    if not isinstance(value, str) or not value.strip():
        raise SpecError(f"{where}: {REF_HELP}")
    s = value.strip()
    base, at, pin = s.rpartition("@")
    if at and base and HEX.fullmatch(pin.lower()):
        ref = parse_ref(base, where)
        if ref.pin:
            raise SpecError(f"{where}: {s}: one @<commit> at most")
        if ref.kind == "commit":
            if not (ref.value.startswith(pin.lower()) or pin.lower().startswith(ref.value)):
                raise SpecError(f"{where}: commits {ref.value} and {pin} disagree")
            return ref
        return CodeRef(ref.kind, ref.value, pin.lower())
    if s.startswith("refs/"):
        if SNAPSHOT.fullmatch(s):
            return CodeRef("snapshot", s)
        raise SpecError(f"{where}: {s}: the only refs a spec may name are snapshots, refs/bench/<user>/<id>")
    m = PR.fullmatch(s)
    if m:
        return CodeRef("pr", m.group(1))
    if HEX.fullmatch(s.lower()):
        return CodeRef("commit", s.lower())
    if _branch_ok(s):
        return CodeRef("branch", s)
    raise SpecError(f"{where}: {s!r} is not {REF_HELP}")


# ------------------------------------------------------------------ sources
def load_file(path: Path | str) -> dict[str, Any]:
    try:
        doc = yaml.safe_load(Path(path).read_text())
    except (OSError, yaml.YAMLError) as e:
        raise SpecError(f"{path}: {e}") from e
    if doc is None:
        return {}
    if not isinstance(doc, dict):
        raise SpecError(f"{path}: a spec is a mapping")
    return doc


def merge(*docs: dict[str, Any]) -> dict[str, Any]:
    """Later docs win; mappings merge key by key, anything else is replaced."""
    out: dict[str, Any] = {}
    for d in docs:
        out = _merge(out, d)
    return out


def _merge(a: Any, b: Any) -> Any:
    if isinstance(a, dict) and isinstance(b, dict):
        out = dict(a)
        for k, v in b.items():
            out[k] = _merge(a[k], v) if k in a else copy.deepcopy(v)
        return out
    return copy.deepcopy(b)


def assignment(text: str) -> dict[str, Any]:
    """``a.b.c=value`` (value read as YAML) -> ``{"a": {"b": {"c": value}}}``."""
    if "=" not in text:
        raise SpecError(f"--set {text!r}: expected key.path=value")
    key, raw = text.split("=", 1)
    return set_path({}, key.strip(), yaml.safe_load(raw) if raw.strip() else None)


def set_path(doc: dict[str, Any], dotted: str, value: Any) -> dict[str, Any]:
    parts = [p for p in dotted.split(".") if p]
    if not parts:
        raise SpecError(f"empty key in {dotted!r}")
    node = doc
    for p in parts[:-1]:
        node = node.setdefault(p, {})
        if not isinstance(node, dict):
            raise SpecError(f"{dotted}: {p} is not a mapping")
    node[parts[-1]] = value
    return doc


# --------------------------------------------------------------- validation
def validate(spec: dict[str, Any], m: Manifest) -> dict[str, Any]:
    """The spec, checked against the manifest and normalised (``bags: all`` resolved,
    numbers as floats). Every problem is listed at once."""
    errors: list[str] = []
    s = copy.deepcopy(spec)
    s.setdefault("schema", SCHEMA)
    if s["schema"] != SCHEMA:
        errors.append(f"schema: must be {SCHEMA}")
    for k in sorted(set(s) - TOP):
        errors.append(f"{k}: unknown key (known: {', '.join(sorted(TOP))})")
    s.setdefault("experiment", DEFAULT_EXPERIMENT)
    if s["experiment"] not in EXPERIMENTS:
        errors.append(f"experiment: one of {', '.join(EXPERIMENTS)}")

    code = s.get("code") or {}
    if not isinstance(code, dict):
        errors.append("code: a mapping of repository to branch, PR or commit")
        code = {}
    for k in sorted(set(code) - set(m.repos) - {CODE_IMAGE}):
        errors.append(
            f"code.{k}: not a repository in the manifest ({', '.join(m.repos)})"
        )
    for k in sorted(set(code) & set(m.repos)):
        if code[k] is None or code[k] == "":  # unset: the checkout's own
            continue
        try:
            parse_ref(code[k], f"code.{k}")
        except SpecError as e:
            errors.append(str(e))
    if code.get(CODE_IMAGE) is not None and not isinstance(code[CODE_IMAGE], str):
        errors.append("code.image: auto, or an image tag")

    benches = s.get("benchmarks")
    if not isinstance(benches, dict) or not benches:
        errors.append(
            "benchmarks: choose at least one "
            f"({', '.join(m.benchmarks) or 'the manifest lists none'})"
        )
        benches = {}
    used_components: set[str] = set()
    for name, b in benches.items():
        where = f"benchmarks.{name}"
        bench = m.benchmarks.get(name)
        if bench is None:
            errors.append(
                f"{where}: unknown benchmark (known: {', '.join(m.benchmarks)})"
            )
            continue
        b = benches[name] = dict(b or {})
        for k in sorted(set(b) - PER_BENCHMARK):
            errors.append(
                f"{where}.{k}: unknown key (known: {', '.join(sorted(PER_BENCHMARK))})"
            )

        only = b.get("only")
        if only is not None:
            if isinstance(only, str):
                only = b["only"] = [only]
            bad = [p for p in only if p not in bench.parts]
            if bad or not only:
                errors.append(
                    f"{where}.only: {', '.join(map(str, bad)) or 'empty'} "
                    f"(parts: {', '.join(bench.parts) or 'none'})"
                )
        used_components |= bench.components(only)

        if bench.bags:
            have = m.bags(bench.bags)
            bags = b.get("bags")
            if bags == ALL_BAGS:
                bags = b["bags"] = have
            if isinstance(bags, str):
                bags = b["bags"] = [bags]
            if not bags:
                errors.append(
                    f"{where}.bags: choose bags from {m.bag_dirs[bench.bags]} "
                    f"({len(have)} there), or 'all'"
                )
            else:
                missing = [x for x in bags if x not in have]
                if missing:
                    errors.append(
                        f"{where}.bags: not in {m.bag_dirs[bench.bags]}: {', '.join(missing)}"
                    )
                for x in bags if bench.needs_topics else []:
                    if x in missing:
                        continue
                    topics = bag_info(m.bag_path(bench.bags, x)).topics
                    lack = [t for t in bench.needs_topics if topics and t not in topics]
                    if lack:
                        errors.append(f"{where}.bags: {x} has no {', '.join(lack)}")
        elif b.get("bags"):
            errors.append(f"{where}.bags: this benchmark takes no bags")

        reps = b.setdefault("repeats", 1)
        if isinstance(reps, bool) or not isinstance(reps, int) or reps < 1:
            errors.append(f"{where}.repeats: a whole number, at least 1")
        t = b.get("timeout_s")
        if t is not None and (
            isinstance(t, bool) or not isinstance(t, (int, float)) or t <= 0
        ):
            errors.append(f"{where}.timeout_s: seconds, more than 0")

        settings = b.get("settings") or {}
        if not isinstance(settings, dict):
            errors.append(f"{where}.settings: a mapping")
            settings = {}
        for k, v in list(settings.items()):
            st = bench.settings.get(k)
            if st is None:
                errors.append(
                    f"{where}.settings.{k}: unknown setting "
                    f"(known: {', '.join(bench.settings) or 'none'})"
                )
            elif v is not None:
                try:
                    settings[k] = st.check(v, f"{where}.settings.{k}")
                except ManifestError as e:
                    errors.append(str(e))
        b["settings"] = {k: v for k, v in settings.items() if v is not None}

    pipeline = s.get("pipeline") or {}
    if not isinstance(pipeline, dict):
        errors.append("pipeline: a mapping of component to parameters")
        pipeline = {}
    for comp, values in pipeline.items():
        if not isinstance(values, dict):
            errors.append(f"pipeline.{comp}: a mapping of parameter to value")
        elif comp not in used_components:
            errors.append(
                f"pipeline.{comp}: no chosen benchmark uses it "
                f"(they use: {', '.join(sorted(used_components)) or 'nothing'})"
            )
    s["pipeline"] = {k: v for k, v in pipeline.items() if v}

    boards = s.get("boards")
    if boards:
        errors += _board_errors(boards, m)

    panda = s.get("lattepanda")
    if panda is not None:
        if not isinstance(panda, dict):
            errors.append("lattepanda: a mapping (deploy)")
        else:
            for k in sorted(set(panda) - LATTEPANDA_KEYS):
                errors.append(f"lattepanda.{k}: unknown key (known: {', '.join(sorted(LATTEPANDA_KEYS))})")
            if "deploy" in panda and not isinstance(panda["deploy"], bool):
                errors.append("lattepanda.deploy: true or false")

    sweep = s.get("sweep") or {}
    if not isinstance(sweep, dict):
        errors.append("sweep: a mapping of key.path to a list of values")
        sweep = {}
    for key, values in sweep.items():
        if not isinstance(values, list) or not values:
            errors.append(f"sweep.{key}: a non-empty list of values")
        if not key.startswith(("pipeline.", "benchmarks.")):
            errors.append(f"sweep.{key}: sweeps pipeline.* or benchmarks.*.settings.*")
    s["sweep"] = sweep

    if errors:
        raise SpecError("\n".join(errors))
    return s


def _board_errors(b: Any, m: Manifest) -> list[str]:
    """``boards: {mode: hil|vhil, system: <vhil system>, firmware: {board: ref}}``; with
    real boards, ``bench`` names the HIL bench (IFS_HIL's descriptor id; default: the rig's)."""
    if not isinstance(b, dict):
        return ["boards: a mapping (mode, system, firmware)"]
    known = m.boards or {}
    errors = []
    mode = b.get("mode")
    if mode not in BOARD_MODES:
        return [f"boards.mode: one of {', '.join(BOARD_MODES)}"]
    if mode == "hil":  # nothing drives the real boards yet: the run would use the sim's fake uDV and say HIL
        errors.append("boards.mode hil: real boards (HIL) don't work yet; use vhil (virtual boards) or drop boards")
    for k in sorted(set(b) - BOARD_KEYS):
        errors.append(f"boards.{k}: unknown key (known: {', '.join(sorted(BOARD_KEYS))})")
    bench = b.get("bench")
    if bench is not None:
        if mode != "hil":
            errors.append("boards.bench: only with real boards (mode hil)")
        elif not isinstance(bench, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,63}", bench):
            errors.append("boards.bench: a HIL bench id, e.g. bench-01")
    if mode == "vhil":
        systems = known.get("vhil") or {}
        if b.get("system") not in systems:
            errors.append(f"boards.system: one of {', '.join(systems) or 'none (bench.yaml lists no vHIL systems)'}")
            allowed: list[str] = []
        else:
            allowed = systems[b["system"]]
    else:
        allowed = known.get("hil") or []
    fw = b.get("firmware") or {}
    if not isinstance(fw, dict):
        errors.append("boards.firmware: a mapping of board to branch, PR or commit")
        fw = {}
    for board in sorted(set(fw) - set(allowed)):
        errors.append(f"boards.firmware.{board}: not a board of this {'system' if mode == 'vhil' else 'bench'} ({', '.join(allowed) or 'none'})")
    return errors


# ------------------------------------------------------------------ jobs
@dataclass
class Job:
    benchmark: str
    bag: str | None
    repeat: int
    point: dict[str, Any]  # sweep values of this job ({} without a sweep)
    only: list[str] | None
    settings: dict[str, Any]
    pipeline: dict[str, dict[str, Any]]
    spec_id: str

    def label(self) -> str:
        bits = [self.benchmark, self.bag or ""]
        bits += [f"{k.rsplit('.', 1)[-1]}={v}" for k, v in self.point.items()]
        return " ".join(b for b in bits if b) + f" #{self.repeat}"

    def record(self, spec: dict[str, Any]) -> dict[str, Any]:
        """What goes into the run (spec.json): this job, and the spec it came from. Whoever
        runs it adds ``job_id``, ``batch_id``, ``trigger`` and ``requested_by``."""
        return {
            "schema": SCHEMA,
            "spec_id": self.spec_id,
            "label": self.label(),
            "name": spec.get("name"),
            "notes": spec.get("notes"),
            "experiment": spec.get("experiment", DEFAULT_EXPERIMENT),
            "benchmark": self.benchmark,
            "bag": self.bag,
            "repeat": self.repeat,
            "sweep_point": self.point,
            "only": self.only,
            "settings": self.settings,
            "pipeline": self.pipeline,
            "compare_to": spec.get("compare_to"),
            "spec": spec,
        }


def spec_id(
    benchmark: str,
    only: list[str] | None,
    settings: dict[str, Any],
    pipeline: dict[str, dict[str, Any]],
) -> str:
    if not only and not settings and not pipeline:
        return DEFAULT_ID
    basis = {
        "benchmark": benchmark,
        "only": sorted(only) if only else None,
        "settings": settings,
        "pipeline": pipeline,
    }
    blob = json.dumps(basis, sort_keys=True, separators=(",", ":"), default=str)
    return hashlib.sha1(blob.encode()).hexdigest()[:8]


def expand(spec: dict[str, Any], m: Manifest) -> list[Job]:
    """A validated spec -> its jobs, in the order they run."""
    sweep = spec.get("sweep") or {}
    keys = list(sweep)
    points = [dict(zip(keys, vals)) for vals in itertools.product(*sweep.values())]
    jobs = []
    seen: set[str] = set()
    for point in points or [{}]:
        s = copy.deepcopy(spec)
        for k, v in point.items():
            set_path(s, k, v)
        s.pop("sweep", None)
        s = validate(s, m)  # sweep values are checked like any other
        for name, b in s["benchmarks"].items():
            # a swept setting of another benchmark changes nothing here: that would run the same thing again
            own = {k: v for k, v in point.items() if not k.startswith("benchmarks.") or k.startswith(f"benchmarks.{name}.")}
            if (once := json.dumps([name, own], sort_keys=True, default=str)) in seen:
                continue
            seen.add(once)
            bench = m.benchmarks[name]
            only = b.get("only")
            comps = bench.components(only)
            pipeline = {c: v for c, v in s["pipeline"].items() if c in comps}
            sid = spec_id(name, only, b["settings"], pipeline)
            for bag in b.get("bags") or [None]:
                for r in range(1, b["repeats"] + 1):
                    jobs.append(
                        Job(name, bag, r, own, only, b["settings"], pipeline, sid)
                    )
    return jobs
