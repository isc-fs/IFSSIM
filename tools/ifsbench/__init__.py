"""ifsbench: benchmark your code on a benchweb runner, committed or not, without the sim.

The command line is ``ifsbench`` (cli.py). The same pieces are a library, for the sim's
Benchmarks page (T10)::

    from ifsbench import Client, take
    c = Client.from_session()                       # after `ifsbench login`
    snap = take("~/IFS09-DV-PIPELINE", user=c.session.login)
    for s in snap.all():
        c.record_snapshot(s)
    job = c.launch(spec, runner="aa25labiap07", code={"pipeline": snap.code})
"""

__version__ = "0.1.1"

from .client import ApiError, Client, NotSignedIn, Session  # noqa: E402
from .snapshot import Snapshot, SnapshotError, take  # noqa: E402

__all__ = ["ApiError", "Client", "NotSignedIn", "Session", "Snapshot", "SnapshotError", "take", "__version__"]
