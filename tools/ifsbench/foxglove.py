"""Foxglove on a runner's live job, as if the job ran on this machine.

    ifsbench foxglove <job> [--port 8765]          then connect Foxglove to ws://localhost:8765

This opens a websocket server on this machine (127.0.0.1 only). Each connection Foxglove makes
opens a stream to the benchweb (``/api/jobs/<job>/foxglove``) with your sign-in, which the
runner's agent joins to the job's foxglove_bridge. The subprotocol Foxglove asks for is passed
along and the bridge's answer comes back, so Foxglove talks to the bridge itself.

For the sim's Benchmarks page (T10) the same thing is a function::

    from ifsbench import Client, serve_foxglove
    serve_foxglove(Client.from_session(), job=42, port=8765,
                   on_ready=lambda url: ..., stop=threading.Event())   # blocks until the job ends or stop is set

Topics in ``drop_topics`` (default ``DEFAULT_DROP``: the full ground cloud) are taken out of the
bridge's ``advertise``, so Foxglove never subscribes to them and they never leave the runner;
pass ``drop_topics=()`` for everything. It returns a ``FoxgloveStats``. Before it listens it raises ``FoxgloveError`` (the job doesn't
exist, already ended, the port is taken) and ``NotSignedIn``.
"""

from __future__ import annotations

import asyncio
import json
import threading
import time
from dataclasses import dataclass, field
from typing import Any, Callable

from .client import UA, ApiError, Client, NotSignedIn

DEFAULT_PORT = 8765
# Hidden unless asked for (--all-topics): measured on an autocross lap (T9), every topic the bridge offers
# came to 2.3 MB/s, and /lidar_points/ground alone to 1.76 MB/s (10 Hz clouds of ~180 kB, deflate
# saves 8 %). /lidar_points/above_ground (the cone candidates, 0.27 MB/s) stays.
DEFAULT_DROP = ("/lidar_points/ground",)
WATCH_S = 5.0
ENDED = ("done", "failed", "cancelled")


class FoxgloveError(Exception):
    pass


@dataclass
class FoxgloveStats:
    """What went through, over all of Foxglove's connections."""

    connections: int = 0
    refused: int = 0
    down_bytes: int = 0          # runner -> Foxglove
    up_bytes: int = 0
    frames: int = 0
    seconds: float = 0.0
    last_error: str = ""
    hidden: list[str] = field(default_factory=list)  # topics taken out of the bridge's advertise
    job_state: str = ""
    by_connection: list[dict[str, Any]] = field(default_factory=list)


def ws_url(client: Client, job: int) -> str:
    base = client.url
    base = "wss://" + base[len("https://"):] if base.startswith("https://") else "ws://" + base[len("http://"):]
    return f"{base}/api/jobs/{job}/foxglove"


def _refusal(e: Exception) -> tuple[int, str]:
    """(status, detail) of a refused handshake, from the benchweb's JSON answer if it sent one."""
    resp = getattr(e, "response", None)
    status = getattr(resp, "status_code", 0) or 0
    body = getattr(resp, "body", b"") or b""
    try:
        detail = json.loads(body).get("detail") or ""
    except (ValueError, AttributeError):
        detail = body.decode("utf-8", "replace")[:300] if isinstance(body, bytes) else ""
    if not detail:
        detail = {401: "your sign-in was refused", 403: "the benchweb refused this (role or runner access)"}.get(
            status, f"the benchweb answered {status}")
    return status, detail


def serve_foxglove(client: Client, job: int, port: int = DEFAULT_PORT, host: str = "127.0.0.1",
                   on_ready: Callable[[str], None] | None = None, stop: threading.Event | None = None,
                   say: Callable[[str], None] | None = None, wait_queued: bool = True,
                   drop_topics: tuple[str, ...] | list[str] = DEFAULT_DROP) -> FoxgloveStats:
    """Serve ws://<host>:<port> for Foxglove, relayed to ``job`` on its runner, until the job ends
    or ``stop`` is set. ``on_ready(url)`` is called once it listens. Blocks; run it in a thread
    to keep going. ``say`` gets progress lines (default: none)."""
    return asyncio.run(_serve(client, job, port, host, on_ready, stop, say or (lambda _m: None), wait_queued,
                              frozenset(drop_topics)))


async def _job_state(client: Client, job: int) -> str:
    try:
        return (await asyncio.to_thread(client.job, job))["state"]
    except NotSignedIn:
        raise
    except ApiError as e:
        if e.status == 404:
            raise FoxgloveError(f"no job {job}") from e
        raise FoxgloveError(f"job {job}: {e.detail}") from e


def hide_topics(frame: str, drop: frozenset[str], hidden: list[str]) -> str | None:
    """The bridge's ``advertise`` without the dropped topics (None if nothing is left); other frames as they are."""
    if not drop or '"advertise"' not in frame:
        return frame
    try:
        msg = json.loads(frame)
    except ValueError:
        return frame
    if not isinstance(msg, dict) or msg.get("op") != "advertise" or not isinstance(msg.get("channels"), list):
        return frame
    keep = [c for c in msg["channels"] if not (isinstance(c, dict) and c.get("topic") in drop)]
    if len(keep) == len(msg["channels"]):
        return frame
    for c in msg["channels"]:
        if isinstance(c, dict) and c.get("topic") in drop and c["topic"] not in hidden:
            hidden.append(c["topic"])
    return json.dumps({**msg, "channels": keep}) if keep else None


async def _serve(client: Client, job: int, port: int, host: str, on_ready, stop, say, wait_queued,
                 drop: frozenset[str] = frozenset()) -> FoxgloveStats:
    from websockets.asyncio.client import connect
    from websockets.asyncio.server import serve
    from websockets.exceptions import ConnectionClosed, InvalidHandshake, InvalidStatus

    if client.session is None:
        raise NotSignedIn()
    stats = FoxgloveStats()
    state = await _job_state(client, job)
    if state in ENDED:
        raise FoxgloveError(f"job {job} is {state}: Foxglove shows a job while it runs")
    if state != "running":
        if not wait_queued:
            raise FoxgloveError(f"job {job} is {state}, not running yet")
        say(f"job {job} is {state}; waiting for it to start")
        while state not in ("running", *ENDED):
            if stop is not None and stop.is_set():
                stats.job_state = state
                return stats
            await asyncio.sleep(WATCH_S)
            state = await _job_state(client, job)
        if state in ENDED:
            raise FoxgloveError(f"job {job} ended ({state}) before it ran")
    upstreams: dict[int, Any] = {}

    async def open_upstream(offered: list[str]):
        """The benchweb side for one Foxglove connection; a refreshed token if the first is refused."""
        for attempt in (0, 1):
            assert client.session is not None
            try:
                return await connect(ws_url(client, job), subprotocols=offered or None,
                                     additional_headers={"Authorization": f"Bearer {client.session.access_token}"},
                                     user_agent_header=UA, open_timeout=40, max_size=None,
                                     ping_interval=20, ping_timeout=60)
            except InvalidStatus as e:
                if e.response.status_code == 401 and attempt == 0 and await asyncio.to_thread(client._refresh):
                    continue
                raise

    async def process_request(conn, request):
        offered = [p.strip() for h in request.headers.get_all("Sec-WebSocket-Protocol") for p in h.split(",") if p.strip()]
        try:
            upstreams[id(conn)] = await open_upstream(offered)
        except InvalidStatus as e:
            status, detail = _refusal(e)
            stats.refused += 1
            stats.last_error = detail
            say(f"Foxglove connection refused: {detail}")
            return conn.respond(502 if status < 400 else status, detail + "\n")
        except (OSError, asyncio.TimeoutError, InvalidHandshake) as e:
            stats.refused += 1
            stats.last_error = f"couldn't reach {client.url}: {type(e).__name__}: {e}"
            say(f"Foxglove connection refused: {stats.last_error}")
            return conn.respond(502, stats.last_error + "\n")
        return None

    def select_subprotocol(conn, subprotocols):
        up = upstreams.get(id(conn))
        return up.subprotocol if up is not None and up.subprotocol in subprotocols else None

    async def handler(conn):
        up = upstreams.pop(id(conn), None)
        if up is None:
            return
        stats.connections += 1
        t0 = time.monotonic()
        c = {"down_bytes": 0, "up_bytes": 0, "frames": 0}
        say(f"Foxglove connected ({up.subprotocol or 'no subprotocol'})")

        async def down():
            async for m in up:
                if isinstance(m, str):
                    shown = len(stats.hidden)
                    m = hide_topics(m, drop, stats.hidden)
                    if len(stats.hidden) > shown:
                        say(f"hiding {', '.join(stats.hidden[shown:])} (--all-topics shows it)")
                    if m is None:
                        continue
                await conn.send(m)
                c["down_bytes"] += len(m)
                c["frames"] += 1
                stats.down_bytes += len(m)
                stats.frames += 1

        async def back():
            async for m in conn:
                await up.send(m)
                c["up_bytes"] += len(m)
                stats.up_bytes += len(m)

        tasks = [asyncio.create_task(down()), asyncio.create_task(back())]
        try:
            await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        finally:
            for t in tasks:
                t.cancel()
            why = ""
            if up.close_code is not None and up.close_reason:
                why = f": {up.close_reason}"
            await up.close()
            await conn.close()
            dt = time.monotonic() - t0
            c["seconds"] = round(dt, 1)
            stats.by_connection.append(c)
            say(f"Foxglove disconnected{why} after {dt:.0f} s: {c['down_bytes'] / 1e6:.1f} MB "
                f"({c['down_bytes'] / 1e6 / max(dt, 1e-3):.2f} MB/s)")
        for t in tasks:
            if t.done() and not t.cancelled() and t.exception() and not isinstance(t.exception(), ConnectionClosed):
                say(f"relay error: {t.exception()!r}")

    try:
        server = await serve(handler, host, port, process_request=process_request,
                             select_subprotocol=select_subprotocol, compression=None, max_size=None,
                             ping_interval=None, server_header=UA)
    except OSError as e:
        raise FoxgloveError(f"can't listen on {host}:{port} ({e.strerror or e}): something else uses it "
                            f"(a local sim's foxglove_bridge?); pick another with --port") from e
    t0 = time.monotonic()
    shown = "localhost" if host in ("127.0.0.1", "::1", "localhost") else host
    url = f"ws://{shown}:{port}"
    try:
        if on_ready is not None:
            on_ready(url)
        while True:
            for _ in range(int(WATCH_S / 0.25)):
                if stop is not None and stop.is_set():
                    stats.job_state = "running"
                    return stats
                await asyncio.sleep(0.25)
            try:
                state = await _job_state(client, job)
            except FoxgloveError:
                continue  # a blip on the benchweb: keep serving
            if state in ENDED:
                stats.job_state = state
                say(f"job {job} {state}")
                return stats
    finally:
        server.close()
        for up in list(upstreams.values()):
            await up.close()
        await server.wait_closed()
        stats.seconds = time.monotonic() - t0
