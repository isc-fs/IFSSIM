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
* "keep in benchweb": a finished local run's results, bundled as a runner would, uploaded as
  a job of the user's own ``local-<login>`` runner;

The Foxglove button is off until the benchweb's relay (`ifsbench foxglove`) is released.

Everything is a call to the benchweb with the user's own token: no other credentials here.
"""

from __future__ import annotations

import json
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

    def __init__(self, message: str, status_code: int = 400):
        super().__init__(message)
        self.status_code = status_code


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

    return httpx.Client(base_url=url, timeout=30.0, follow_redirects=False, transport=TRANSPORT)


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
        raise LinkError(f"can't reach the benchweb: {e}", 502) from e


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


def launch(spec: dict[str, Any], runner_id: int, name: str | None, snapshot: str | None = None) -> dict[str, Any]:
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
            {"type": "benchmark", "runner_id": runner["id"], "spec": spec, "code": code, "label": name or spec.get("name") or ""},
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
    finally:
        c.close()
    mine = [j for j in jobs if j.get("requested_by") == me and j.get("type") == "benchmark"][:limit]
    return [remote_job(j, names, base) for j in mine]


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


def run_folders(results: Path, jid: str) -> list[Path]:
    """The run folders (mission/<scenario>/<code>/seed<k>) a local batch wrote: those whose
    spec.json says they belong to it."""
    out = []
    for seed in sorted((results / "mission").glob("*/*/seed*")):
        doc = _read(seed / "spec.json") or {}
        if doc.get("batch_id") == jid:
            out.append(seed)
    return out


def build_bundle(results: Path, jid: str, job: dict[str, Any], dest: Path) -> tuple[Path, list[dict]]:
    """A runner-style results bundle of a local batch, built by the agent's own writer."""
    folders = run_folders(results, jid)
    if not folders:
        raise LinkError(f"no results of {jid} in {results / 'mission'}: nothing to keep", 404)
    jobdir = dest / "job"
    for seed in folders:
        shutil.copytree(seed, jobdir / "results" / seed.relative_to(results), ignore=shutil.ignore_patterns("*.mcap", "*.db3"))
    (jobdir / "spec.json").write_text(json.dumps(job.get("spec") or {}))
    log = results / ".bench" / "queue" / jid / "worker.log"
    if log.is_file():
        shutil.copy(log, jobdir / "job.log")
    first = _read(folders[0] / "manifest.json") or {}
    code = {k: v for k, v in (first.get("code") or {}).items() if k in CODE_KEYS and isinstance(v, dict)}
    meta = {"id": jid, "type": "benchmark", "label": job.get("name") or jid, "requested_by": job.get("requested_by"),
            "created_at": job.get("created")}
    out, bags = _bundle().build(jobdir, meta, job.get("state") or "done", code, {"kept_from": "mission_control"})
    return out, bags


def keep(jid: str, job: dict[str, Any]) -> dict[str, Any]:
    """Upload a finished local batch's results to the benchweb as a job of the user's own
    ``local-<login>`` runner. Once: a second call says where it is."""
    results = Path(_bcr._results_root())
    done = _read(kept_file(results, jid))
    if done and done.get("job"):
        return done
    if job.get("state") not in ("done", "failed"):
        raise LinkError(f"{jid} hasn't finished ({job.get('state')})", 409)
    c = client()
    try:
        with tempfile.TemporaryDirectory(prefix="keep-", dir=str(bench_dir())) as tmp:
            bundle, _bags = build_bundle(results, jid, job, Path(tmp))
            login = (c.session.login if c.session else "") or "me"
            r = _call(
                c.request, "POST", "/api/imports",
                files={"bundle": (bundle.name, bundle.read_bytes(), "application/gzip")},
                data={"label": job.get("name") or jid, "spec": json.dumps(job.get("spec") or {}),
                      "state": "done" if job.get("state") == "done" else "failed", "name": KEEP_NAME.format(login=login)},
            ).json()
        doc = {"job": r["job"]["id"], "url": job_url(r["job"]["id"], c.url), "at": time.time()}
    finally:
        c.close()
    _write(kept_file(results, jid), doc)
    return doc


def sync_kept(jobs: list[dict[str, Any]]) -> dict[str, dict[str, Any]]:
    """For the local queue entries: what was kept (``{id: {job, url}}``), and start the upload of
    finished ones that asked for it (``keep_in_benchweb``) and weren't kept yet. The upload
    runs in a thread, so the page's poll doesn't wait for it; a failure is kept to show."""
    results = Path(_bcr._results_root())
    kept: dict[str, dict[str, Any]] = {}
    for j in jobs:
        jid = j["id"]
        doc = _read(kept_file(results, jid))
        if doc:
            kept[jid] = doc
        elif j.get("keep_in_benchweb") and j.get("state") in ("done", "failed") and jid not in _uploading and _session():
            _uploading.add(jid)
            threading.Thread(target=_keep_bg, args=(jid, j), daemon=True).start()
    return kept


_uploading: set[str] = set()
_upload_errors: dict[str, str] = {}


def _keep_bg(jid: str, job: dict[str, Any]) -> None:
    try:
        keep(jid, job)
        _upload_errors.pop(jid, None)
    except Exception as e:  # noqa: BLE001
        _upload_errors[jid] = str(e)
    finally:
        _uploading.discard(jid)


def keep_state(jid: str) -> dict[str, Any]:
    return {"uploading": jid in _uploading, "error": _upload_errors.get(jid)}
