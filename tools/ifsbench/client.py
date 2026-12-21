"""The benchweb's API for people: device-flow sign-in, runners, jobs, logs, snapshots.

    from ifsbench import Client
    c = Client.from_session()                        # ~/.config/ifsbench/session.json, after `ifsbench login`
    job = c.launch(spec, runner="aa25labiap07", code={"pipeline": snap.code})

The access token lasts an hour; on a 401 the client trades its refresh token for a new pair
and saves it (``Session.save``), so a signed-in machine stays signed in for 30 days of use.
The sim's page (T10) can keep its session elsewhere: ``Client(url, session=Session(..., path=its_file))``.
"""

from __future__ import annotations

import json
import os
import time
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Callable, Iterator

import httpx

from . import __version__

UA = f"ifsbench/{__version__}"


def config_dir() -> Path:
    return Path(os.environ.get("IFSBENCH_CONFIG") or "~/.config/ifsbench").expanduser()


def session_path() -> Path:
    return config_dir() / "session.json"


class ApiError(Exception):
    def __init__(self, status: int, detail: str):
        super().__init__(f"{status}: {detail}")
        self.status = status
        self.detail = detail


class NotSignedIn(ApiError):
    def __init__(self, detail: str = "not signed in: run `ifsbench login <benchweb url>`"):
        super().__init__(401, detail)


def _detail(r: httpx.Response) -> str:
    try:
        d = r.json()
    except ValueError:
        return r.text[:300] or r.reason_phrase
    if isinstance(d, dict):
        det = d.get("detail") or d.get("error") or d
        if isinstance(det, list):  # FastAPI's validation errors
            det = "; ".join(f"{'.'.join(str(x) for x in e.get('loc', [])[1:])}: {e.get('msg')}" for e in det)
        return str(det)
    return str(d)


def check_url(url: str) -> str:
    """https, or plain http only to this machine (tokens would travel in clear)."""
    url = url.strip().rstrip("/")
    if not url.startswith(("http://", "https://")):
        url = "https://" + url
    if url.startswith("http://") and not url.startswith(("http://127.0.0.1", "http://localhost", "http://[::1]")):
        raise ValueError("refusing plain http to anything but this machine: your token would travel in clear")
    return url


@dataclass
class Session:
    url: str
    access_token: str = field(repr=False)
    refresh_token: str = field(repr=False)
    login: str = ""
    user_id: int = 0
    roles: list[str] = field(default_factory=list)
    path: Path | None = field(default=None, repr=False, compare=False)

    @classmethod
    def load(cls, path: Path | None = None) -> "Session | None":
        p = path or session_path()
        try:
            doc = json.loads(p.read_text())
        except (OSError, ValueError):
            return None
        known = {k: v for k, v in doc.items() if k in cls.__dataclass_fields__ and k != "path"}
        try:
            return cls(**known, path=p)
        except TypeError:
            return None

    def save(self) -> Path:
        p = self.path or session_path()
        p.parent.mkdir(parents=True, exist_ok=True)
        try:
            os.chmod(p.parent, 0o700)
        except OSError:
            pass
        doc = asdict(self)
        doc.pop("path")
        tmp = p.with_name(p.name + ".tmp")
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "w") as f:
            json.dump(doc, f, indent=2)
        os.replace(tmp, p)
        self.path = p
        return p

    def forget(self) -> None:
        p = self.path or session_path()
        p.unlink(missing_ok=True)


class Client:
    """``http``: an httpx.Client to use instead of making one (tests pass a FastAPI TestClient)."""

    def __init__(self, url: str, session: Session | None = None, http: httpx.Client | None = None,
                 timeout: float = 30.0):
        self.url = url.rstrip("/")
        self.session = session
        self.http = http or httpx.Client(base_url=self.url, timeout=timeout, follow_redirects=False)
        self.http.headers["User-Agent"] = UA

    @classmethod
    def from_session(cls, path: Path | None = None, url: str | None = None, **kw: Any) -> "Client":
        s = Session.load(path)
        if s is None:
            raise NotSignedIn()
        if url and check_url(url) != s.url:
            raise NotSignedIn(f"signed in to {s.url}, not {url}: run `ifsbench login {url}`")
        return cls(s.url, session=s, **kw)

    def close(self) -> None:
        self.http.close()

    def __enter__(self) -> "Client":
        return self

    def __exit__(self, *_a: Any) -> None:
        self.close()

    # ------------------------------------------------------------ sign-in
    def device_sign_in(self, show: Callable[[dict], None], client: str = "cli",
                       sleep: Callable[[float], None] | None = None, save: bool = True) -> Session:
        """GitHub's device flow through the benchweb. ``show`` gets ``verification_uri`` and
        ``user_code`` to put in front of the user; returns (and saves) the new session."""
        r = self.http.post("/auth/device", json={"client": client})
        if r.status_code >= 400:
            raise ApiError(r.status_code, _detail(r))
        d = r.json()
        show(d)
        sleep = sleep or time.sleep
        interval = float(d.get("interval") or 5)
        deadline = time.monotonic() + float(d.get("expires_in") or 900)
        while time.monotonic() < deadline:
            sleep(interval)
            r = self.http.post("/auth/device/token", json={"device_code": d["device_code"], "client": client})
            if r.status_code == 200:
                tok = r.json()
                user = tok.get("user") or {}
                s = Session(self.url, tok["access_token"], tok["refresh_token"], user.get("login", ""),
                            int(user.get("id") or 0), list(user.get("roles") or []),
                            path=self.session.path if self.session else None)
                self.session = s
                if save:
                    s.save()
                return s
            try:
                err = r.json().get("error")
            except ValueError:
                err = None
            if err == "authorization_pending":
                continue
            if err == "slow_down":
                interval += 5
                continue
            if err == "expired_token":
                raise ApiError(408, "the code expired before it was approved; run `ifsbench login` again")
            if err == "access_denied":
                raise ApiError(403, "the sign-in was cancelled on GitHub")
            if err == "not_a_member":
                raise ApiError(403, _detail(r))
            raise ApiError(r.status_code, _detail(r))
        raise ApiError(408, "the code expired; run `ifsbench login` again")

    def sign_out(self, everywhere: bool = False) -> bool:
        """End the session on the benchweb and forget it here. ``everywhere``: every sign-in of yours.
        False: the benchweb couldn't be told (offline), so the session lives there until it expires."""
        if self.session is None:
            return True
        try:
            # request() renews an expired access token first: signing out needs a working one
            self.request("POST", "/auth/logout", params={"everywhere": True} if everywhere else None)
            told = True
        except NotSignedIn:  # already ended there
            told = not everywhere
        except (httpx.HTTPError, ApiError):
            told = False
        self.session.forget()
        self.session = None
        return told

    def _refresh(self) -> bool:
        s = self.session
        if s is None or not s.refresh_token:
            return False
        r = self.http.post("/auth/refresh", json={"refresh_token": s.refresh_token})
        if r.status_code != 200:
            return False
        tok = r.json()
        s.access_token, s.refresh_token = tok["access_token"], tok["refresh_token"]
        s.save()
        return True

    # ------------------------------------------------------------ requests
    def request(self, method: str, path: str, **kw: Any) -> httpx.Response:
        if self.session is None:
            raise NotSignedIn()
        extra = kw.pop("headers", {})
        r = self.http.request(method, path, headers={**extra, "Authorization": f"Bearer {self.session.access_token}"}, **kw)
        if r.status_code == 401 and self._refresh():
            r = self.http.request(method, path, headers={**extra, "Authorization": f"Bearer {self.session.access_token}"},
                                  **kw)
        if r.status_code == 401:
            raise NotSignedIn("your benchweb sign-in expired: run `ifsbench login` again")
        if r.status_code >= 400:
            raise ApiError(r.status_code, _detail(r))
        return r

    def get(self, path: str, **kw: Any) -> Any:
        return self.request("GET", path, **kw).json()

    def post(self, path: str, body: Any = None, **kw: Any) -> Any:
        r = self.request("POST", path, json=body, **kw)
        return r.json() if r.content else None

    # ------------------------------------------------------------ the API
    def me(self) -> dict:
        return self.get("/api/me")

    def runners(self) -> list[dict]:
        return self.get("/api/runners")

    def runner(self, name_or_id: str | int) -> dict:
        """A runner by name (or id)."""
        rs = self.runners()
        for r in rs:
            if str(r["id"]) == str(name_or_id) or r["name"] == name_or_id:
                return r
        names = ", ".join(r["name"] for r in rs) or "none"
        raise ApiError(404, f"no runner called {name_or_id} (runners: {names})")

    def launch(self, spec: dict, runner: str | int, code: dict | None = None, label: str = "",
               type: str = "benchmark") -> dict:
        r = self.runner(runner)
        return self.post("/api/jobs", {"type": type, "runner_id": r["id"], "spec": spec, "code": code or {},
                                       "label": label})

    def job(self, jid: int) -> dict:
        return self.get(f"/api/jobs/{jid}")

    def jobs(self, runner_id: int | None = None, state: str | None = None, limit: int = 100) -> list[dict]:
        params: dict[str, Any] = {"limit": limit}
        if runner_id is not None:
            params["runner_id"] = runner_id
        if state:
            params["state"] = state
        return self.get("/api/jobs", params=params)

    def cancel(self, jid: int) -> dict:
        return self.post(f"/api/jobs/{jid}/cancel")

    def log(self, jid: int, offset: int = 0) -> tuple[str, int]:
        """The job's log from ``offset`` (bytes); returns (text, next offset)."""
        r = self.request("GET", f"/api/jobs/{jid}/log", params={"offset": offset})
        return r.content.decode("utf-8", "replace"), int(r.headers.get("X-Log-Next") or offset + len(r.content))

    def follow(self, jid: int, poll: float = 2.0, sleep: Callable[[float], None] | None = None) -> Iterator[str | dict]:
        """Log text as it comes, then the finished job (a dict) last."""
        sleep = sleep or time.sleep
        offset = 0
        while True:
            text, offset = self.log(jid, offset)
            if text:
                yield text
            j = self.job(jid)
            if j["state"] in ("done", "failed", "cancelled"):
                text, offset = self.log(jid, offset)
                if text:
                    yield text
                yield j
                return
            sleep(poll)

    def record_snapshot(self, snap: Any) -> dict:
        """``POST /api/snapshots`` for a ``Snapshot`` (or its ``record()`` dict)."""
        return self.post("/api/snapshots", snap.record() if hasattr(snap, "record") else snap)

    def snapshots(self, mine: bool = True, repo: str | None = None, limit: int = 50) -> list[dict]:
        params: dict[str, Any] = {"mine": mine, "limit": limit}
        if repo:
            params["repo"] = repo
        return self.get("/api/snapshots", params=params)

    def launch_url(self, code: dict[str, str]) -> str:
        """The launch form with this code picked (T7 builds the form on this URL)."""
        from urllib.parse import urlencode
        return f"{self.url}/launch?{urlencode({k: v for k, v in code.items() if v})}"
