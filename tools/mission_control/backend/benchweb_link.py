"""Mission Control's link to the benchweb: the Benchmarks page's second place to run.

The benchweb (isc-fs/IFS-DV-BENCHWEB) queues jobs for runners, PCs that run the sim and
the pipeline. The page uses it through this module, with ifsbench (tools/ifsbench, vendored):

* sign-in by GitHub's device flow, started and polled from the page; the session (an access
  and a refresh token) is a file in the results folder's ``.bench/`` on this machine,
  readable by its owner only, and goes nowhere else;
* the runners, each with its capabilities in the same shape as this machine's rig checks
  (``parts``: ready / unavailable / absent), so the component boxes grey out alike;
* launching a job, with "my working copy" as a snapshot: the host takes it
  (``run_spec.py --snapshot``: it has the checkout and the git credentials, this container
  has neither) and the backend records it in the benchweb and puts it in the job's code;
* the benchweb's jobs next to the local ones in the queue;
* uploads: a finished local run that asked for it (the sim asks unless told to keep the run on
  this PC) is bundled as a runner would and uploaded as a job of the user's own
  ``local-<login>`` runner, again and again until the benchweb can be reached;
* the team's track library, for the sim's track editor: save a local track to it, or copy
  one of its tracks into this machine's tracks folder;

* Foxglove on a running benchweb job: the backend serves ws://localhost:8767 through the
  benchweb's relay (``serve_foxglove``, the same as ``ifsbench foxglove``), one job at a time.
  The sim's own foxglove_bridge keeps 8765 (and run_onboard_replay 8766). The backend runs on
  the host network, so its 127.0.0.1 is the host's: Foxglove on this machine connects there.

Everything is a call to the benchweb with the user's own token: no other credentials here.
"""

from __future__ import annotations

import json
import logging
import os
import re
import shutil
import sys
import tarfile
import tempfile
import threading
import time
from pathlib import Path
from typing import Any

import benchmark_control_runner as _bcr
from track_jobs import _own
from track_validators import TrackNameError, protected_reason, validate_track_stem

CLIENT_NAME = "sim"
CAPS_STALE_S = 180.0  # a runner sends its capabilities every 30 s
SNAPSHOT_FRESH_S = 900.0  # a snapshot taken for a launch is used within this
KEEP_NAME = "local-{login}"
# only these code fields are the runner's to check out
CODE_KEYS = ("ifssim", "pipeline")

# Tests put an httpx transport here (httpx.MockTransport) instead of the network.
TRANSPORT: Any = None


class LinkError(RuntimeError):
    """What the page is told, with the HTTP status to answer it with."""

    def __init__(self, message: str, status_code: int = 400, offline: bool = False):
        super().__init__(message)
        self.status_code = status_code
        self.offline = offline  # no connection at all: nothing reached the benchweb


# ------------------------------------------------------------------ files
def bench_dir() -> Path:
    return Path(_bcr._results_root()) / ".bench"


def session_file() -> Path:
    return bench_dir() / "benchweb-session.json"


def config_file() -> Path:
    return bench_dir() / "benchweb.json"


def snapshot_file() -> Path:
    return bench_dir() / "snapshot.json"


def _read(path: Path) -> dict[str, Any] | None:
    try:
        doc = json.loads(path.read_text())
    except (OSError, ValueError):
        return None
    return doc if isinstance(doc, dict) else None


def _write(path: Path, doc: dict[str, Any], private: bool = False) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600 if private else 0o644)
    with os.fdopen(fd, "w") as f:
        json.dump(doc, f, indent=2)
    os.replace(tmp, path)


# ------------------------------------------------------------------ the library
def _lib() -> Any:
    """ifsbench, from tools/ (a bind mount here, the repository next to this file in a checkout)."""
    tools = str(_bcr._tools_dir())
    if tools not in sys.path:
        sys.path.append(tools)
    try:
        import ifsbench  # noqa: PLC0415
    except ImportError as e:
        raise LinkError(f"the benchweb client isn't available here: {e} (rebuild the backend's image)", 501) from e
    return ifsbench


def _bundle() -> Any:
    _lib()
    from ifsbench import bundle  # noqa: PLC0415

    return bundle


def _http(url: str) -> Any:
    import httpx  # noqa: PLC0415

    # a short connect: with no internet the queue, which asks the benchweb too, must still answer the sim
    return httpx.Client(base_url=url, timeout=httpx.Timeout(30.0, connect=3.0), follow_redirects=False,
                        transport=TRANSPORT)


def saved_url() -> str:
    doc = _read(config_file()) or {}
    return str(doc.get("url") or os.environ.get("IFSSIM_BENCHWEB_URL", "")).strip()


def _check_url(url: str) -> str:
    lib = _lib()
    try:
        return lib.client.check_url(url)
    except ValueError as e:
        raise LinkError(str(e)) from e


def _session() -> Any:
    lib = _lib()
    return lib.Session.load(session_file())


def client() -> Any:
    """A client for the signed-in benchweb; LinkError 401 when there is none."""
    lib = _lib()
    s = _session()
    if s is None:
        raise LinkError("not signed in to the benchweb", 401)
    return lib.Client(s.url, session=s, http=_http(s.url))


def _call(fn: Any, *args: Any, **kw: Any) -> Any:
    """A benchweb call, its failures as LinkErrors the page can show."""
    lib = _lib()
    import httpx  # noqa: PLC0415

    try:
        return fn(*args, **kw)
    except lib.NotSignedIn as e:
        raise LinkError(e.detail, 401) from e
    except lib.ApiError as e:
        raise LinkError(f"the benchweb says {e.status}: {e.detail}", 502 if e.status >= 500 else e.status) from e
    except httpx.HTTPError as e:
        raise LinkError(f"can't reach the benchweb: {e}", 502,
                        isinstance(e, (httpx.ConnectError, httpx.ConnectTimeout))) from e


# ------------------------------------------------------------------ sign-in
_pending: dict[str, Any] = {}
_lock = threading.Lock()


def status() -> dict[str, Any]:
    s = _session()
    out: dict[str, Any] = {
        "url": s.url if s else saved_url(),
        "signed_in": s is not None,
        "login": s.login if s else "",
        "roles": list(s.roles) if s else [],
        "signing_in": bool(_pending) and time.monotonic() < _pending.get("deadline", 0),
    }
    if out["signing_in"]:
        out["user_code"] = _pending["user_code"]
        out["verification_uri"] = _pending["verification_uri"]
    return out


def sign_in_start(url: str) -> dict[str, Any]:
    """Step one of GitHub's device flow, through the benchweb: the code to type at GitHub."""
    url = _check_url(url or saved_url())
    if not url or url == "https://":
        raise LinkError("the benchweb's address: https://...")
    http = _http(url)
    try:
        r = http.post("/auth/device", json={"client": CLIENT_NAME})
    except Exception as e:  # noqa: BLE001
        raise LinkError(f"can't reach {url}: {e}", 502) from e
    finally:
        http.close()
    if r.status_code >= 400:
        raise LinkError(f"{url} says {r.status_code}: {r.text[:200]}", 502)
    d = r.json()
    with _lock:
        _pending.clear()
        _pending.update(
            url=url,
            device_code=d["device_code"],
            user_code=d["user_code"],
            verification_uri=d["verification_uri"],
            interval=float(d.get("interval") or 5),
            deadline=time.monotonic() + float(d.get("expires_in") or 900),
            next_poll=0.0,
        )
    _write(config_file(), {"url": url})
    return {
        "url": url,
        "user_code": d["user_code"],
        "verification_uri": d["verification_uri"],
        "interval": float(d.get("interval") or 5),
        "expires_in": float(d.get("expires_in") or 900),
    }


def sign_in_poll() -> dict[str, Any]:
    """One look at whether the user approved the code: ``state`` pending | signed_in | failed | none."""
    lib = _lib()
    with _lock:
        p = dict(_pending)
    if not p:
        return {"state": "none"} | status()
    if time.monotonic() >= p["deadline"]:
        _pending.clear()
        return {"state": "failed", "error": "the code expired before it was approved: sign in again"}
    # GitHub answers slow_down, even to an approved code, to a client that asks more often than
    # its interval, and the page asks every few seconds: ask GitHub no faster than that.
    with _lock:
        now = time.monotonic()
        if now < _pending.get("next_poll", 0.0):
            return {"state": "pending"}
        _pending["next_poll"] = now + float(_pending.get("interval", 5))
    http = _http(p["url"])
    try:
        r = http.post("/auth/device/token", json={"device_code": p["device_code"], "client": CLIENT_NAME})
    except Exception as e:  # noqa: BLE001
        return {"state": "pending", "note": f"can't reach the benchweb right now: {e}"}
    finally:
        http.close()
    if r.status_code == 200:
        tok = r.json()
        user = tok.get("user") or {}
        s = lib.Session(
            p["url"], tok["access_token"], tok["refresh_token"], user.get("login", ""),
            int(user.get("id") or 0), list(user.get("roles") or []), path=session_file(),
        )
        s.save()
        with _lock:
            _pending.clear()
        return {"state": "signed_in"} | status()
    try:
        err = r.json().get("error")
    except ValueError:
        err = None
    if err == "authorization_pending":
        return {"state": "pending"}
    if err == "slow_down":
        with _lock:
            _pending["interval"] = float(_pending.get("interval", 5)) + 5
            _pending["next_poll"] = time.monotonic() + _pending["interval"]
        return {"state": "pending"}
    with _lock:
        _pending.clear()
    why = {
        "expired_token": "the code expired before it was approved: sign in again",
        "access_denied": "the sign-in was cancelled on GitHub",
    }.get(err or "")
    if why is None:
        try:
            why = str(r.json().get("detail") or r.json().get("error") or r.text[:200])
        except ValueError:
            why = r.text[:200] or f"the benchweb says {r.status_code}"
    return {"state": "failed", "error": why}


def sign_out() -> dict[str, Any]:
    s = _session()
    if s is not None:
        lib = _lib()
        c = lib.Client(s.url, session=s, http=_http(s.url))
        try:
            c.sign_out()
        except Exception:  # noqa: BLE001: the file goes either way
            pass
        finally:
            c.close()
    session_file().unlink(missing_ok=True)
    with _lock:
        _pending.clear()
    return status()


# ------------------------------------------------------------------ this PC as a runner
def install_line() -> dict[str, str]:
    """The Windows install line of the benchweb's Add a runner page, for the sim to run itself.
    Its token is good for 30 minutes and only for the agent's install."""
    c = client()
    try:
        r = _call(c.post, "/api/web/install-token", {})
    finally:
        c.close()
    return {"windows": r["windows"]}


def remove_runner(rid: int) -> dict[str, bool]:
    """Take a runner off the benchweb; one that is already gone counts as removed."""
    c = client()
    try:
        _call(c.request, "DELETE", f"/api/runners/{rid}")
    except LinkError as e:
        if e.status_code != 404:
            raise
    finally:
        c.close()
    return {"removed": True}


def runner_settings(rid: int) -> dict[str, Any]:
    """Who may use a runner, what it takes, and which of those it is ready for."""
    c = client()
    try:
        rs = _call(c.get, "/api/web/runners")
    finally:
        c.close()
    for r in rs:
        if r.get("id") == rid:
            return {"access": r.get("access"), "offers": list(r.get("offers") or []), "job_types": r.get("job_types") or {}}
    raise LinkError("the benchweb doesn't list this runner", 404)


def set_runner_settings(rid: int, access: str, job_types: list[str]) -> dict[str, Any]:
    c = client()
    try:
        _call(c.request, "PATCH", f"/api/runners/{rid}", json={"access": access, "job_types": job_types})
    finally:
        c.close()
    return {"access": access, "offers": job_types}


def runner_list() -> dict[str, Any]:
    """Every runner as the benchweb's Runners page has them, and who is asking."""
    c = client()
    try:
        return {"me": _call(c.get, "/api/me")["id"], "runners": _call(c.get, "/api/web/runners")}
    finally:
        c.close()


def edit_runner(rid: int, fields: dict[str, Any]) -> dict[str, bool]:
    """Pause or rename a runner."""
    c = client()
    try:
        _call(c.request, "PATCH", f"/api/runners/{rid}", json=fields)
    finally:
        c.close()
    return {"saved": True}


def reports_page() -> dict[str, Any]:
    """The benchweb's Reports page: each report and the latest jobs that made it."""
    c = client()
    try:
        return {"url": status()["url"].rstrip("/"), "reports": _call(c.get, "/api/web/reports")}
    finally:
        c.close()


def web_page(what: str, jobs: str = "") -> dict[str, Any]:
    """The data of one of the benchweb's smaller pages: presets, season, compare or access."""
    c = client()
    try:
        if what == "presets":
            me = _call(c.get, "/api/me")
            return {"admin": "admin" in me.get("roles", []), "presets": _call(c.get, "/api/checks")}
        path = {"season": "/api/web/season", "access": "/api/web/access", "compare": f"/api/web/compare?jobs={jobs}"}[what]
        return _call(c.get, path)
    finally:
        c.close()


def _send(method: str, path: str, body: dict[str, Any] | None = None) -> dict[str, bool]:
    c = client()
    try:
        _call(c.request, method, path, **({} if body is None else {"json": body}))
    finally:
        c.close()
    return {"done": True}


def save_preset(name: str, spec: dict[str, Any]) -> dict[str, bool]:
    return _send("POST", "/api/checks", {"name": name, "spec": spec})


def change_preset(cid: int, change: dict[str, Any]) -> dict[str, bool]:
    """Share, rename, duplicate or delete a preset."""
    if change.get("action") == "delete":
        return _send("DELETE", f"/api/checks/{cid}")
    if change.get("action") == "copy":
        for p in web_page("presets")["presets"]:
            if p["id"] == cid:
                return _send("POST", "/api/checks", {"name": f"{p['name']} (copy)"[:60], "spec": p["spec"],
                                                     "based_on": p.get("based_on")})
        raise LinkError("no such preset", 404)
    return _send("PATCH", f"/api/checks/{cid}", {k: change[k] for k in ("shared", "name") if k in change})


def change_season(change: dict[str, Any]) -> dict[str, bool]:
    return _send("PATCH", "/api/web/season",
                 {k: change[k] for k in ("runner_id", "day", "hour", "paused") if k in change})


def start_season() -> dict[str, bool]:
    return _send("POST", "/api/web/season/start", {})


def releases_page() -> dict[str, Any]:
    """The benchweb's Releases page: every release's zips, and the runners that could add one."""
    c = client()
    try:
        return _call(c.get, "/api/web/releases")
    finally:
        c.close()


def build_release(tag: str, rid: int) -> dict[str, Any]:
    """A release_build job: the runner builds the tag and publishes its OS's zip."""
    c = client()
    try:
        job = _call(c.post, "/api/jobs",
                    {"type": "release_build", "runner_id": rid, "spec": {"tag": tag}, "code": {}, "label": ""})
    finally:
        c.close()
    return {"id": job["id"]}


# ------------------------------------------------------------------ runners
def runner_view(r: dict[str, Any], now: float | None = None) -> dict[str, Any]:
    """A runner as the page draws its target: what ``/api/web/runners`` says, with ``known`` and
    ``stale`` as the rig's checks have them (a runner that is offline, or whose capabilities
    are old, can't be trusted: its boxes show grey)."""
    now = time.time() if now is None else now
    caps_at = _iso(r.get("caps_at"))
    age = None if caps_at is None else max(0.0, now - caps_at)
    known = bool(r.get("parts")) and caps_at is not None
    stale = (not r.get("online")) or age is None or age > CAPS_STALE_S
    reason = None
    if not r.get("online"):
        reason = f"{r.get('name')} is offline"
    elif not known:
        reason = f"{r.get('name')} hasn't published its checks yet"
    elif stale:
        reason = f"its last check is {age / 60:.0f} min old"
    return {
        "id": r["id"],
        "name": r["name"],
        "owner": r.get("owner"),
        "online": bool(r.get("online")),
        "paused": bool(r.get("paused")),
        "may_launch": bool(r.get("may_launch", True)),
        "access": r.get("access"),
        "offers": list(r.get("offers") or []),
        "busy": r.get("busy"),
        "queued": r.get("queued", 0),
        "known": known,
        "stale": stale,
        "age_s": None if age is None else round(age, 1),
        "reason": reason,
        "parts": r.get("parts") or {},
        "job_types": r.get("job_types") or {},
        "code": r.get("code") or {},
        "id_text": r["name"],
    }


def _iso(text: Any) -> float | None:
    if not text:
        return None
    from datetime import datetime, timezone

    try:
        d = datetime.fromisoformat(str(text).replace("Z", "+00:00"))
    except ValueError:
        return None
    return (d if d.tzinfo else d.replace(tzinfo=timezone.utc)).timestamp()


def runners() -> dict[str, Any]:
    """Every runner the benchweb lists, those that take benchmark jobs first."""
    c = client()
    try:
        rs = _call(c.get, "/api/web/runners")
    finally:
        c.close()
    # runners that take no benchmark jobs (the local-<login> ones "keep in benchweb" makes) aren't targets
    out = [runner_view(r) for r in rs if "benchmark" in (r.get("offers") or [])]
    out.sort(key=lambda r: ("benchmark" not in r["offers"], not r["online"], r["name"]))
    return {"runners": out}


# ------------------------------------------------------------------ launching
def snapshot_state() -> dict[str, Any]:
    """What ``run_spec.py --snapshot`` (on the host) last wrote."""
    return _read(snapshot_file()) or {"state": "none"}


def code_from_snapshot(snap_id: str, spec: dict[str, Any], c: Any | None = None) -> dict[str, str]:
    """The job's code from the snapshot the host took for this launch: the working copy for each
    repository the spec doesn't pin itself. Records the snapshot (and its submodules') in the
    benchweb so its pages can show what changed."""
    doc = snapshot_state()
    if doc.get("id") != snap_id or doc.get("state") != "done":
        raise LinkError("the working copy wasn't snapshotted: " + str(doc.get("error") or "try again"))
    if time.time() - float(doc.get("finished") or 0) > SNAPSHOT_FRESH_S:
        raise LinkError("that snapshot is old: queue again to take a new one")
    s = _session()
    if s is not None and doc.get("login") and s.login and doc["login"] != s.login:
        raise LinkError(f"the snapshot was taken for {doc['login']}, you are {s.login}")
    pinned = spec.get("code") if isinstance(spec.get("code"), dict) else {}
    if c is not None:
        lib = _lib()
        for rec in doc.get("records") or []:
            try:
                c.record_snapshot(rec)
            except lib.ApiError as e:
                if e.status not in (404, 405):  # an older benchweb: the ref is pushed and usable all the same
                    raise LinkError(f"the benchweb refused the snapshot: {e.detail}", 502) from e
                break
    return {k: v for k, v in (doc.get("code") or {}).items() if k in CODE_KEYS and v and not pinned.get(k)}


def own_checks() -> dict[str, Any]:
    """The presets saved on the benchweb, yours and the team's: one benchmark test (``spec``), or a
    saved cart (``items``, each its spec; vHIL suites in it are left out, the sim launches none)."""
    c = client()
    try:
        rows = _call(c.get, "/api/checks")
    finally:
        c.close()
    out = []
    for r in rows:
        spec = r.get("spec")
        if not isinstance(spec, dict):
            continue
        one = {"id": r["check"], "title": r["name"], "mine": bool(r.get("mine"))}
        if isinstance(spec.get("benchmarks"), dict):
            out.append(one | {"spec": spec})
            continue
        items = [{"spec": i["spec"], "check": i.get("check")} for i in spec.get("items") or []
                 if isinstance(i, dict) and isinstance(i.get("spec"), dict)
                 and isinstance(i["spec"].get("benchmarks"), dict)]
        if items:
            out.append(one | {"items": items})
    return {"checks": out}


def estimate(spec: dict[str, Any], runner_id: int, check: str | None = None) -> dict[str, Any]:
    """How long the job would take on the runner, from the benchweb's past runs:
    ``expected_s``, or ``at_least_s`` when part of it has no history. Queues nothing."""
    c = client()
    try:
        plan = _call(c.post, "/api/jobs/preview",
                     {"type": "benchmark", "runner_id": runner_id, "spec": spec, "code": {}, "label": "", "check": check})
    finally:
        c.close()
    out = {"expected_s": plan.get("expected_s"), "at_least_s": plan.get("at_least_s")}
    if plan.get("starts"):
        out |= {"starts": plan["starts"], "starts_later": bool(plan.get("starts_later"))}
    return out


def launch(spec: dict[str, Any], runner_id: int, name: str | None, snapshot: str | None = None,
           check: str | None = None) -> dict[str, Any]:
    """A job for the runner. ``snapshot``: the id the host's snapshot was asked with: the working
    copy stands for the code the spec doesn't pin."""
    c = client()
    try:
        runner = next((r for r in _call(c.runners) if r["id"] == runner_id), None)
        if runner is None:
            raise LinkError(f"no runner {runner_id} in the benchweb", 404)
        code = code_from_snapshot(snapshot, spec, c) if snapshot else {}
        job = _call(
            c.post, "/api/jobs",
            # no label: the benchweb names the job, with its code
            {"type": "benchmark", "runner_id": runner["id"], "spec": spec, "code": code, "label": name or spec.get("name") or ""}
            | ({"check": check} if check else {}),
        )
    finally:
        c.close()
    return {
        "id": f"bw-{job['id']}",
        "target": "runner",
        "runner": runner["name"],
        "url": job_url(job["id"]),
        "code": code,
        "worker_running": True,
        "hint": None,
    }


def job_url(jid: int, base: str | None = None) -> str:
    s = _session()
    return f"{(base or (s.url if s else saved_url())).rstrip('/')}/jobs/{jid}"


# ------------------------------------------------------------------ the queue
REMOTE = re.compile(r"^bw-(\d+)$")
JOB_STATES = {"queued": "queued", "running": "running", "done": "done", "failed": "failed", "cancelled": "cancelled"}


def remote_job(j: dict[str, Any], runners_by_id: dict[int, str], base: str) -> dict[str, Any]:
    """A benchweb job in the shape of a local queue entry (launch/localq.py's ``jobs``)."""
    state = JOB_STATES.get(j["state"], j["state"])
    return {
        "id": f"bw-{j['id']}",
        "name": j.get("label") or f"job {j['id']}",
        "state": state,
        "created": j.get("created_at"),
        "requested_by": None,
        "target": "runner",
        "runner": runners_by_id.get(j.get("runner_id"), ""),
        "cancel_requested": bool(j.get("cancel_requested")),
        "status": {"error": j.get("error") if state in ("failed", "cancelled") else None, "current": None},
        "url": job_url(j["id"], base),
        "benchweb_job": j["id"],
    }


def my_jobs(limit: int = 30) -> list[dict[str, Any]]:
    """The signed-in user's jobs on the benchweb, newest first."""
    c = client()
    try:
        s = c.session
        me = s.user_id if s and s.user_id else _call(c.me)["id"]
        names = {r["id"]: r["name"] for r in _call(c.runners)}
        jobs = _call(c.jobs, limit=200)
        base = c.url
        # when the waiting and running ones start and end, as the web's Jobs page says
        etas = {}
        if any(j.get("requested_by") == me and j["state"] in ("queued", "running") for j in jobs):
            try:
                etas = {r["id"]: r.get("eta") for r in _call(c.get, "/api/web/jobs", params={"limit": 200})}
            except Exception:  # only the times: the jobs are listed without them
                pass
    finally:
        c.close()
    mine = [j for j in jobs if j.get("requested_by") == me and j.get("type") == "benchmark"][:limit]
    return [remote_job(j, names, base) | ({"eta": etas[j["id"]]} if etas.get(j["id"]) else {}) for j in mine]


def cancel(jid: str) -> str | None:
    m = REMOTE.match(jid)
    if not m:
        return None
    c = client()
    try:
        j = _call(c.cancel, int(m.group(1)))
    finally:
        c.close()
    return "cancelled" if j.get("state") == "cancelled" else "cancelling"


# ------------------------------------------------------------------ keep in benchweb
def kept_file(results: Path, jid: str) -> Path:
    return results / ".bench" / "queue" / jid / "benchweb.json"


def build_bundle(results: Path, jid: str, job: dict[str, Any], dest: Path) -> tuple[Path, list[dict]]:
    """A runner-style results bundle of a local batch, built by the agent's own writer."""
    import bench_queue  # noqa: PLC0415  (it imports this module)

    folders = bench_queue.localq().run_folders(results, jid)
    if not folders:
        raise LinkError(f"no results of {jid} in {results / 'mission'}: nothing to keep", 404)
    jobdir = dest / "job"
    for folder in folders:
        shutil.copytree(folder, jobdir / "results" / folder.relative_to(results),
                        ignore=shutil.ignore_patterns("*.mcap", "*.db3", "*.bag"))
    # the reports a runner makes at the end of a job: the same ones the run's local page has
    try:
        bench_queue.write_tables(jid)
    except bench_queue.LaunchError as e:
        logging.getLogger("benchweb_link").warning("uploading %s without its reports: %s", jid, e)
    reports = results / ".bench" / "queue" / jid / "reports"
    if (reports / "reports.json").is_file():
        shutil.copytree(reports, jobdir / "results" / "reports")
    (jobdir / "spec.json").write_text(json.dumps(job.get("spec") or {}))
    log = results / ".bench" / "queue" / jid / "worker.log"
    if log.is_file():
        shutil.copy(log, jobdir / "job.log")
    first = next((m for f in folders if (m := _read(f / "manifest.json"))), {})
    code = {k: v for k, v in (first.get("code") or {}).items() if k in CODE_KEYS and isinstance(v, dict)}
    meta = {"id": jid, "type": "benchmark", "label": job.get("name") or jid, "requested_by": job.get("requested_by"),
            "created_at": job.get("created")}
    out, bags = _bundle().build(jobdir, meta, job.get("state") or "done", code, {"kept_from": "mission_control"})
    return out, bags


def offline_page(results: Path, jid: str, job: dict[str, Any], said: dict[str, str]) -> str:
    """The run's plots as one HTML page, drawn by the benchweb from the run's bundle, which it doesn't
    keep (``POST /api/web/offline``)."""
    c = client()
    try:
        with tempfile.TemporaryDirectory(prefix="page-", dir=str(bench_dir())) as tmp:
            bundle, _bags = build_bundle(results, jid, job, Path(tmp))
            try:
                got = _call(c.request, "POST", "/api/web/offline",
                            files={"bundle": (bundle.name, bundle.read_bytes(), "application/gzip")},
                            data={"title": str(job.get("name") or jid)[:200], **said}, timeout=PAGE_TIMEOUT)
                # a redirect or a proxy's own answer is no page: the tables' one stays
                if got.status_code != 200 or not got.text.lstrip()[:14].lower() == "<!doctype html":
                    raise LinkError(f"the benchweb sent no page (HTTP {got.status_code})", 502)
                return got.text
            except LinkError as e:
                if e.status_code == 404:
                    raise LinkError("this benchweb doesn't make them yet", 404) from e
                raise
    finally:
        c.close()


def keep(jid: str, job: dict[str, Any]) -> dict[str, Any]:
    """Upload a finished local batch's results to the benchweb as a job of the user's own
    ``local-<login>`` runner. Once: a second call says where it is."""
    with _keep_lock:  # the button and the retries must not both upload it
        out = _upload(jid, job)
    _upload_errors.pop(jid, None)
    _retry_at.pop(jid, None)
    _tries.pop(jid, None)
    _gave_up.discard(jid)
    return out


def _stored_before(c: Any, jobs: list[dict[str, Any]], results: Path, mark: dict[str, Any],
                   job: dict[str, Any], label: str, login: str) -> int | None:
    """The benchweb job an earlier upload of this run made, when its answer was lost: one of this
    user's ``local-<login>`` runner, newer than the jobs there were then, with this run's label,
    spec and end, that no other run here was uploaded as."""
    me = c.session.user_id or _call(c.me)["id"]
    runner = next((r["id"] for r in _call(c.runners) if r["name"] == KEEP_NAME.format(login=login)), None)
    taken = {(_read(p) or {}).get("job") for p in (results / ".bench" / "queue").glob("*/benchweb.json")}
    for j in jobs:
        if j["id"] <= mark["after"] or j["id"] in taken or j.get("runner_id") != runner or j.get("requested_by") != me:
            continue
        if j.get("label") != label or j.get("spec") != (job.get("spec") or {}):
            continue
        if j.get("state") in ("queued", "running"):
            raise LinkError("the benchweb is still storing an earlier upload", 503)
        # a failed job with another error is an upload the benchweb didn't store
        if j.get("state") == job.get("state") and j.get("error") in (None, "", "the local run failed"):
            return j["id"]
    return None


def _upload(jid: str, job: dict[str, Any]) -> dict[str, Any]:
    results = Path(_bcr._results_root())
    done = _read(kept_file(results, jid))
    if done and done.get("job"):
        return done
    if job.get("state") not in ("done", "failed"):
        raise LinkError(f"{jid} hasn't finished ({job.get('state')})", 409)
    sent = results / ".bench" / "queue" / jid / "upload.json"
    label = job.get("name") or jid
    c = client()
    try:
        # before bundling: is the benchweb there, and are we still signed in to it?
        _call(c.get, "/api/me")
        login = (c.session.login if c.session else "") or "me"
        jobs = _call(c.jobs, limit=200)
        mark = _read(sent)
        stored = _stored_before(c, jobs, results, mark, job, label, login) if mark else None
        if stored is None:
            if not mark:
                _write(sent, {"after": max((j["id"] for j in jobs), default=0)})
            with tempfile.TemporaryDirectory(prefix="keep-", dir=str(bench_dir())) as tmp:
                bundle, _bags = build_bundle(results, jid, job, Path(tmp))
                stored = _call(
                    c.request, "POST", "/api/imports",
                    files={"bundle": (bundle.name, bundle.read_bytes(), "application/gzip")},
                    data={"label": label, "spec": json.dumps(job.get("spec") or {}),
                          "state": "done" if job.get("state") == "done" else "failed",
                          "name": KEEP_NAME.format(login=login)},
                    timeout=UPLOAD_TIMEOUT,  # an answer given up on would upload the run again
                ).json()["job"]["id"]
        doc = {"job": stored, "url": job_url(stored, c.url), "at": time.time()}
    finally:
        c.close()
    _write(kept_file(results, jid), doc)
    sent.unlink(missing_ok=True)
    return doc


def sync_kept(jobs: list[dict[str, Any]]) -> dict[str, dict[str, Any]]:
    """For the local queue entries: what was uploaded (``{id: {job, url}}``), and start the upload of
    finished ones that asked for it (``keep_in_benchweb``), weren't uploaded yet and are due. The
    upload runs in a thread, so the page's poll doesn't wait for it; a failure is kept to show."""
    results = Path(_bcr._results_root())
    kept: dict[str, dict[str, Any]] = {}
    session: Any = False  # read once, and only when something waits
    for j in jobs:
        jid = j["id"]
        doc = _read(kept_file(results, jid))
        if doc:
            kept[jid] = doc
            continue
        if not j.get("keep_in_benchweb") or j.get("state") not in ("done", "failed"):
            continue
        if jid in _uploading or jid in _gave_up or time.monotonic() < _retry_at.get(jid, 0.0):
            continue
        if session is False:
            session = _session()
        # someone else signed in since: not theirs to upload
        if session is None or j.get("keep_login") != session.login:
            continue
        _uploading.add(jid)
        threading.Thread(target=_keep_bg, args=(jid, j), daemon=True).start()
    return kept


RETRY_S = 60.0
RETRY_MAX_S = 3600.0
MAX_TRIES = 8  # failures other than "no connection", about two hours of them
UPLOAD_TIMEOUT = 300.0
PAGE_TIMEOUT = 60.0
_keep_lock = threading.Lock()
_uploading: set[str] = set()
_upload_errors: dict[str, str] = {}
_retry_at: dict[str, float] = {}
_tries: dict[str, int] = {}
_gave_up: set[str] = set()  # refused, or too many failures: only the button tries again


def _keep_bg(jid: str, job: dict[str, Any]) -> None:
    try:
        keep(jid, job)
    except Exception as e:  # noqa: BLE001
        _upload_errors[jid] = str(e)
        status_code = getattr(e, "status_code", 0)
        if getattr(e, "offline", False):  # as long as it takes: nothing was bundled or sent
            _retry_at[jid] = time.monotonic() + RETRY_S
            return
        _tries[jid] = n = _tries.get(jid, 0) + 1
        refused = 400 <= status_code < 500 and status_code not in (401, 408, 429)
        if refused or n >= MAX_TRIES:
            _gave_up.add(jid)
        else:  # 1, 2, 4... minutes
            _retry_at[jid] = time.monotonic() + min(RETRY_S * 2 ** (n - 1), RETRY_MAX_S)
    finally:
        _uploading.discard(jid)


def retry_uploads() -> None:
    """Every run still waiting to be uploaded, whether or not a page is open."""
    import bench_queue  # noqa: PLC0415  (it imports this module)

    sync_kept(bench_queue.localq().jobs(bench_queue.results_root()))


def start_retries() -> None:
    def loop() -> None:
        while True:
            time.sleep(RETRY_S)
            try:
                retry_uploads()
            except Exception:  # noqa: BLE001: try again next time
                logging.getLogger("benchweb_link").exception("retrying uploads")

    threading.Thread(target=loop, name="benchweb-uploads", daemon=True).start()


def keep_state(jid: str) -> dict[str, Any]:
    return {"uploading": jid in _uploading, "error": _upload_errors.get(jid),
            "retry": jid in _retry_at and jid not in _gave_up}


# ------------------------------------------------------------------ the track library
# a library file -> the key the benchweb sends it under
TRACK_FILES = ((".csv", "cones"), (".track.json", "drawing"), (".env.json", "env"))
TRACK_MAX_BYTES = 256 * 1024  # the benchweb's own limit


def _track_stem(name: str, builtins: Any) -> str:
    """A track name both ends can make a file of, and not one of the repository's own."""
    try:
        validate_track_stem(name)
    except TrackNameError as e:
        raise LinkError(str(e)) from e
    reason = protected_reason(f"{name}.csv", builtins)
    if reason:
        raise LinkError(reason)
    return name


def library() -> dict[str, Any]:
    c = client()
    try:
        return {"tracks": _call(c.get, "/api/tracks")}
    finally:
        c.close()


def library_save(name: str, tracks_dir: str, builtins: Any, replace: bool = False) -> dict[str, Any]:
    """This machine's ``<name>`` files into the library. ``replace``: over the one there, which
    only its author or an admin may."""
    stem = _track_stem(name, builtins)
    body: dict[str, Any] = {"replace": replace}
    for suffix, key in TRACK_FILES:
        path = Path(tracks_dir) / f"{stem}{suffix}"
        if not path.is_file():
            continue
        if path.stat().st_size > TRACK_MAX_BYTES:
            raise LinkError(f"{path.name} is over {TRACK_MAX_BYTES // 1024} KiB")
        try:
            body[key] = path.read_text(encoding="utf-8")
        except UnicodeDecodeError as e:
            raise LinkError(f"{path.name} isn't text") from e
    if "cones" not in body:
        raise LinkError(f"no {stem}.csv here: save the track first", 404)
    c = client()
    try:
        return _call(c.request, "PUT", f"/api/tracks/{stem}", json=body).json()
    finally:
        c.close()


def library_open(name: str, tracks_dir: str, builtins: Any, overwrite: bool = False) -> dict[str, Any]:
    """A library track's files into the tracks folder, under its name. Any file of that name
    there, with other content, is left alone (409) unless ``overwrite``."""
    stem = _track_stem(name, builtins)
    c = client()
    try:
        doc = _call(c.get, f"/api/tracks/{stem}")
    finally:
        c.close()
    files: list[tuple[Path, str | None]] = []
    for suffix, key in TRACK_FILES:
        text = doc.get(key)
        if text is not None and (not isinstance(text, str) or len(text.encode()) > TRACK_MAX_BYTES):
            raise LinkError(f"the benchweb sent a {suffix} that isn't a track's", 502)
        files.append((Path(tracks_dir) / f"{stem}{suffix}", text))
    if files[0][1] is None:
        raise LinkError("the benchweb sent no cones", 502)
    if not overwrite and any(p.exists() for p, _ in files):
        if any((p.read_bytes() if p.is_file() else None) != (None if t is None else t.encode()) for p, t in files):
            raise LinkError(f"you have another {stem} here", 409)
    root = Path(tracks_dir)
    root.mkdir(parents=True, exist_ok=True)
    for path, text in (files[1], files[2], files[0]):  # the CSV last: a track listed is complete
        if text is None:
            path.unlink(missing_ok=True)  # left from the file of that name replaced
            continue
        fd, tmp = tempfile.mkstemp(dir=root, suffix=".tmp")  # its own new file: nothing to follow
        with os.fdopen(fd, "wb") as f:
            f.write(text.encode())
        os.chmod(tmp, 0o644)
        os.replace(tmp, path)
        _own(path, root)
    return {"name": stem, "author": doc.get("author"), "drawn": doc.get("drawing") is not None}


# ------------------------------------------------------------------ Foxglove on a running job
FOXGLOVE_PORT = int(os.environ.get("IFSSIM_FOXGLOVE_RELAY_PORT", "8767"))
FOXGLOVE_LINES = 20


class _Foxglove:
    """The one relay this backend serves: which job, and how it is going."""

    def __init__(self, job: str):
        self.job = job                  # the queue's id, bw-<n>
        self.state = "starting"         # starting | ready | error | ended
        self.url = ""
        self.error = ""
        self.lines: list[str] = []
        self.stop = threading.Event()
        self.thread: threading.Thread | None = None

    def say(self, line: str) -> None:
        self.lines = (self.lines + [line])[-FOXGLOVE_LINES:]

    def view(self) -> dict[str, Any]:
        return {"job": self.job, "state": self.state, "url": self.url, "error": self.error or None,
                "last": self.lines[-1] if self.lines else None}


_fox: _Foxglove | None = None
_fox_lock = threading.Lock()


def _fox_run(f: _Foxglove, c: Any, n: int) -> None:
    lib = _lib()

    def ready(url: str) -> None:
        f.url, f.state = url, "ready"

    try:
        stats = lib.serve_foxglove(c, n, port=FOXGLOVE_PORT, on_ready=ready, stop=f.stop, say=f.say)
        if f.state != "error":
            f.state = "ended"
            f.say(f"job {n} {stats.job_state or 'ended'}" if stats.job_state != "running" else "stopped")
    except lib.NotSignedIn as e:
        f.state, f.error = "error", e.detail
    except lib.FoxgloveError as e:
        f.state, f.error = "error", str(e)
    except Exception as e:  # noqa: BLE001 - the page shows it
        f.state, f.error = "error", f"{type(e).__name__}: {e}"
    finally:
        c.close()


def foxglove_start(jid: str) -> dict[str, Any]:
    """Serve ws://localhost:<FOXGLOVE_PORT> for this running benchweb job. Another job's relay stops first."""
    global _fox
    m = REMOTE.match(jid)
    if not m:
        raise LinkError("Foxglove is for jobs on a benchweb runner", 404)
    with _fox_lock:
        if _fox is not None and _fox.thread is not None and _fox.thread.is_alive():
            if _fox.job == jid:
                return _fox.view()
            _fox.stop.set()
            _fox.thread.join(timeout=10)
        c = client()
        f = _Foxglove(jid)
        f.thread = threading.Thread(target=_fox_run, args=(f, c, int(m.group(1))), name="foxglove", daemon=True)
        _fox = f
        f.thread.start()
    for _ in range(50):  # usually ready (listening) in well under a second
        if f.state != "starting":
            break
        time.sleep(0.1)
    if f.state == "error":
        raise LinkError(f"Foxglove: {f.error}", 409)
    return f.view()


def foxglove_stop() -> dict[str, Any]:
    with _fox_lock:
        f = _fox
        if f is None or f.thread is None or not f.thread.is_alive():
            return {"state": "none"}
        f.stop.set()
        f.thread.join(timeout=10)
        return f.view()


def foxglove_state(jid: str) -> dict[str, Any] | None:
    """The relay's state for a queue entry, if it is (or was last) for this job."""
    f = _fox
    return f.view() if f is not None and f.job == jid else None
