"""track_jobs: a benchmark's own copy of its track, beside (never over) the tracks folder's."""

import os

import pytest

import track_jobs as tj


def test_save_writes_a_copy_named_after_its_hash(tmp_path):
    (tmp_path / "acceleration.csv").write_text("the folder's own, edited by hand")
    rel, sha = tj.save(tmp_path, "acceleration.csv", "yellow,5.0,-1.5\n", '{"seed": 2}')
    assert sha == tj.track_sha("yellow,5.0,-1.5\n", '{"seed": 2}')
    assert rel == f".bench/acceleration-{sha[:12]}.csv"
    assert (tmp_path / rel).read_text() == "yellow,5.0,-1.5\n"
    # the sidecar sits where the sim looks for it: the CSV's own name, .env.json
    assert (tmp_path / f".bench/acceleration-{sha[:12]}.env.json").read_text() == '{"seed": 2}'
    assert (tmp_path / "acceleration.csv").read_text() == "the folder's own, edited by hand"
    assert tj.file_sha(tmp_path / rel) == sha


def test_the_same_track_is_one_file_and_another_version_another(tmp_path):
    a, _ = tj.save(tmp_path, "t.csv", "a", None)
    assert tj.save(tmp_path, "t.csv", "a", None)[0] == a
    b, _ = tj.save(tmp_path, "t.csv", "b", None)
    assert a != b and len(list((tmp_path / ".bench").glob("*.csv"))) == 2
    # with or without a sidecar is a different track
    assert tj.track_sha("a", None) != tj.track_sha("a", "{}")


def test_old_copies_are_pruned(tmp_path):
    for i in range(5):
        rel, _ = tj.save(tmp_path, "t.csv", f"v{i}", "{}")
        os.utime(tmp_path / rel, (i, i))
    tj.prune(tmp_path / ".bench", keep=2)
    left = sorted(p.read_text() for p in (tmp_path / ".bench").glob("*.csv"))
    assert left == ["v3", "v4"]
    assert len(list((tmp_path / ".bench").glob("*.env.json"))) == 2


def test_bad_tracks_are_refused(tmp_path):
    with pytest.raises(tj.TrackCopyError):
        tj.save(tmp_path, "t.csv", "  \n", None)
    with pytest.raises(tj.TrackCopyError):
        tj.save(tmp_path, "t.csv", "x" * (tj.MAX_BYTES + 1), None)


def test_file_sha_of_a_missing_track(tmp_path):
    assert tj.file_sha(tmp_path / "nope.csv") is None
