"""The job name that writes itself: what, then code, then what is unusual, joined by " · ".

    autocross · #51        perception · my copy        missions · dev · x5

One rule for the web (the benchweb names the job, ``POST /api/jobs/preview``), ``ifsbench`` and the sim's
backend. ``cli/ifsbench/naming.py`` is a copy of this file, and IFSSIM's ``tools/ifsbench`` a copy of that
one; ``cli/tests/name_cases.json`` holds the cases every copy is tested with. Never the runner or the person.

- **What**: the check's id or an own check's name; without a check, the missions (``missions``: every one)
  or the bags' parts (``bag``, ``bag perception``, ``bag quick`` on the first frames only; ``car bag`` for the
  real car's); a vHIL suite is
  ``vhil`` and the suite.
- **Code**: a PR as ``#51``, a branch by name, a commit by 7 digits, a snapshot as ``my copy``; ``sim``
  before IFSSIM's. A repository on dev isn't named unless both are: then it is ``dev``.
- **Unusual**: what differs from the check (from the defaults, without one), the common options in words
  and any other as ``changed``. Picking one bag isn't unusual.
"""

from __future__ import annotations

import json
import re
from typing import Any

MAX = 120  # characters; a job's label takes 400
RIDES_ALONG = {"schema", "name", "notes", "experiment", "compare_to", "code"}  # of a spec, not options
HEX = re.compile(r"[0-9a-f]{7,40}")
PR = re.compile(r"(?:#|pr/|pull/)(\d+)")


def code_text(v: Any) -> str:
    """A job's code entry as text: ``dev``, ``#51``, ``dev@4f1c2ab...``, ``refs/bench/<user>/<id>@...``."""
    if isinstance(v, str):
        return v
    if isinstance(v, dict):
        if v.get("pr"):
            ref = f"#{str(v['pr']).lstrip('#')}"
        else:
            ref = next((str(v[k]) for k in ("snapshot", "ref", "branch") if v.get(k)), "")
        if ref or v.get("commit"):
            return f"{ref}@{v['commit']}" if ref and v.get("commit") else ref or str(v["commit"])
    return json.dumps(v)


def _ref(v: Any) -> str:
    """How a code entry reads in a name; "" for dev and for none (IFSSIM's own)."""
    ref = code_text(v).partition("@")[0] if v else ""
    pr = PR.fullmatch(ref)
    if pr:
        return f"#{pr.group(1)}"
    if ref.startswith("refs/bench/"):
        return "my copy"
    if HEX.fullmatch(ref):
        return ref[:7]
    return "" if ref == "dev" else ref


def _code(pairs: list[tuple[str, Any]]) -> str:
    out: list[str] = []
    for prefix, v in pairs:
        ref = _ref(v)
        if ref and not (ref == "my copy" and ref in out):  # one snapshot may cover both repositories
            out.append(f"{prefix}{ref}" if ref != "my copy" else ref)
    return " · ".join(out) or "dev"


def _dict(v: Any) -> dict[str, Any]:
    return v if isinstance(v, dict) else {}


def options(spec: dict[str, Any]) -> dict[str, Any]:
    """What the spec sets, flat: ``{"missions.settings.repeats": 5}``; unset and default values left out.
    Takes any stored spec: a part of the wrong shape counts as set, or as not there."""
    out: dict[str, Any] = {}

    def walk(node: Any, path: str) -> None:
        if isinstance(node, dict):
            for k, v in node.items():
                walk(v, f"{path}.{k}" if path else str(k))
        elif not (node is None or node == "" or node == [] or (path.endswith("repeats") and node == 1)):
            out[path] = node

    walk({k: v for k, v in spec.items() if k not in RIDES_ALONG and k != "benchmarks"}, "")
    for name, b in _dict(spec.get("benchmarks")).items():
        out[name] = True  # chosen, whatever it sets
        walk(b, name)
    if out.get("missions.settings.missions") == "all":  # the same as unset
        del out["missions.settings.missions"]
    for k in ("sim_bag.bags", "sim_bag.only", "car_bag.bags", "car_timing.bags"):  # one, or a list of one
        if k in out and not (k.endswith(".bags") and out[k] == "all"):
            out[k] = [str(x) for x in (out[k] if isinstance(out[k], list) else [out[k]])]
    return out


def _missions(o: dict[str, Any]) -> str:
    return "+".join(m.strip() for m in str(o.get("missions.settings.missions") or "missions").split(","))


def _what(o: dict[str, Any]) -> tuple[str, set[str]]:
    """What runs, for a spec with no check, and the options that says already."""
    parts, said = [], {"missions", "sim_bag", "sim_bag.only", "car_bag", "car_timing", "missions.settings.missions"}
    if "missions" in o:
        parts.append(_missions(o))
    if "sim_bag" in o:
        only = o.get("sim_bag.only") or []
        bag = "bag " + only[0] if len(only) == 1 else "bag"
        if "sim_bag.settings.max_frames" in o:
            bag += " quick"
            said.add("sim_bag.settings.max_frames")
        parts.append(bag)
    if "car_bag" in o:
        bag = "car bag"
        if "car_bag.settings.max_frames" in o:
            bag += " quick"
            said.add("car_bag.settings.max_frames")
        parts.append(bag)
    if "car_timing" in o:
        parts.append("timing")
    return " + ".join(parts) or "benchmark", said


def _unusual(o: dict[str, Any], base: dict[str, Any], said: set[str]) -> list[str]:
    diff = {k for k in {*o, *base} if o.get(k) != base.get(k)} - said
    out: list[str] = []

    def word(key: str, text: Any) -> None:
        if key in diff:
            diff.discard(key)
            out.append(str(text))

    word("missions.settings.missions", _missions(o))
    tracks = [t.strip() for t in str(o.get("missions.settings.tracks") or "").split(",") if t.strip()]
    word("missions.settings.tracks", re.sub(r"\.csv$", "", tracks[0]) if len(tracks) == 1
         else f"{len(tracks)} tracks" if tracks else "own tracks")
    only = o.get("sim_bag.only") or ["perception", "slam"]
    word("sim_bag.only", "+".join(only))
    for name, what in (("sim_bag", "bags"), ("car_bag", "car bags"), ("car_timing", "car bags")):
        bags = o.get(f"{name}.bags")
        if bags == "all" or (isinstance(bags, list) and len(bags) > 1):
            word(f"{name}.bags", f"all {what}" if bags == "all" else f"{len(bags)} {what}")
        diff.discard(f"{name}.bags")
    for k in ("missions.settings.repeats", "missions.repeats", "sim_bag.repeats", "car_bag.repeats", "car_timing.repeats"):
        word(k, f"x{o.get(k, 1)}")
    word("missions.settings.laps", f"{o.get('missions.settings.laps', 'own')} laps")
    word("missions.settings.start_noise", "varied start" if o.get("missions.settings.start_noise") else "fixed start")
    for name in ("sim_bag", "car_bag"):
        frames = f"{o.get(f'{name}.settings.max_frames', 'all')} frames"
        if frames not in out:
            word(f"{name}.settings.max_frames", frames)
        diff.discard(f"{name}.settings.max_frames")
    # a whole benchmark the check doesn't run, added to it
    if "car_bag" in diff and "car_bag" in o:
        word("car_bag", "car bag")
        diff = {k for k in diff if not k.startswith("car_bag.")}
    if "missions" in diff and "missions" in o and "sim_bag" in base:
        word("missions", "with driving")
    word("missions.settings.true_cones", "true cones" if o.get("missions.settings.true_cones") else "perception's cones")
    word("sim_bag.settings.resynth_odom", "rebuilt odometry" if o.get("sim_bag.settings.resynth_odom") else "recorded odometry")
    word("missions.settings.pipeline_on", "LattePanda" if o.get("missions.settings.pipeline_on") == "latte_panda" else "bench PC")
    mode = {"hil": "HIL", "vhil": "vHIL"}.get(str(o.get("boards.mode")), "no boards")
    if any(k.startswith("boards.") for k in diff):
        out.append(mode)
    if any(k.startswith("pipeline.") for k in diff):
        out.append("changed parameters")
    if any(k.startswith("sweep.") for k in diff):
        out.append("sweep")
    if any(not k.startswith(("boards.", "pipeline.", "sweep.")) for k in diff):
        out.append("changed")
    return out


def job_name(spec: dict[str, Any], code: dict[str, Any] | None = None, check: str | None = None,
             base: dict[str, Any] | None = None) -> str:
    """The name. ``code``: the job's (it wins over the spec's own ``code:``); ``check``: a check's id or an
    own check's name, and ``base`` its spec."""
    code = {**_dict(spec.get("code")), **(code or {})}
    if spec.get("suite"):  # a vHIL suite
        args = spec.get("args") if isinstance(spec.get("args"), list) else []
        board = "".join(map(str, args[:1])) if spec["suite"] == "smoke" else spec.get("dut")
        firmware = [(f"{k} ", v) for k, v in sorted(_dict(spec.get("firmware")).items())]
        bits = [" ".join(str(x) for x in ("vhil", spec["suite"], board) if x), _code([("", code.get("vhil")), *firmware])]
    else:
        o = options(spec)
        what, said = (check.replace("-", " "), set()) if check else _what(o)
        bits = [what, _code([("", code.get("pipeline")), ("sim ", code.get("ifssim"))]),
                *_unusual(o, options(base or {}) if check else {}, said)]
    name = " · ".join(bits)
    return name if len(name) <= MAX else name[: MAX - 1] + "…"
