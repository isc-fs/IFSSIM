"""ifsbench: benchmark your code on a benchweb runner, committed or not, without the sim.

The command line is ``ifsbench`` (cli.py). The same pieces are a library, for the sim's
Benchmarks page (T10)::

    from ifsbench import Client, take
    c = Client.from_session()                       # after `ifsbench login`
    snap = take("~/IFS09-DV-PIPELINE", user=c.session.login)
    for s in snap.all():
        c.record_snapshot(s)
    job = c.launch(spec, runner="aa25labiap07", code={"pipeline": snap.code})
    serve_foxglove(c, job["id"], port=8765, on_ready=print)    # Foxglove on it (blocks; foxglove.py)
"""

__version__ = "0.1.2"

from .client import ApiError, Client, NotSignedIn, Session  # noqa: E402
from .foxglove import DEFAULT_DROP, FoxgloveError, FoxgloveStats, serve_foxglove  # noqa: E402
from .snapshot import Snapshot, SnapshotError, take  # noqa: E402

__all__ = ["ApiError", "Client", "DEFAULT_DROP", "FoxgloveError", "FoxgloveStats", "NotSignedIn", "Session", "Snapshot", "SnapshotError",
           "serve_foxglove", "take", "__version__"]
