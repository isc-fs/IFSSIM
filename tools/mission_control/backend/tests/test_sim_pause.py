"""No pause while the pipeline drives: it would latch EBS and end the run."""

import os
import sys
import tempfile

import pytest

sys.path.insert(0, os.path.dirname(__file__))
from test_ros_bridge_handshake import _stub_contract  # noqa: E402

_stub_contract()
# main reads and writes TRACKS_DIR as it loads: a scratch one, put back after
with pytest.MonkeyPatch.context() as mp:
    mp.setenv("TRACKS_DIR", tempfile.mkdtemp())
    main = pytest.importorskip("main")


@pytest.fixture
def paused(monkeypatch):
    calls = []
    monkeypatch.setattr(main.sim, "pause", lambda: calls.append(1))
    return calls


def test_pause_is_refused_while_the_pipeline_drives(monkeypatch, paused):
    monkeypatch.setattr(main, "_pipeline_driving", lambda: True)
    assert main.sim_pause().status_code == 409
    assert not paused


def test_pause_works_otherwise(monkeypatch, paused):
    monkeypatch.setattr(main, "_pipeline_driving", lambda: False)
    assert main.sim_pause() == {"ok": True, "paused": True}
    assert paused
