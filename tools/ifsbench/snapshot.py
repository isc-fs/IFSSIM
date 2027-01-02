"""Snapshots: a working copy, uncommitted and untracked files included, as a commit on a hidden ref.

    snap = take(Path("."), user="Alberto-cd")       # builds and pushes refs/bench/Alberto-cd/<id>
    snap.code                                       # "refs/bench/Alberto-cd/<id>@<commit>", a job's code field

How (decision B5 of the Benchweb v1 plan):

1. A temporary index, seeded from a copy of the repository's own (so unchanged files aren't
   hashed again), gets ``git add -A``: every tracked change plus the untracked files
   ``.gitignore`` doesn't exclude. ``write-tree`` and ``commit-tree -p HEAD`` turn it into a
   commit. HEAD, the branch, the real index, the stash and the working tree are never touched:
   only new objects are written.
2. A submodule with changes (or whose HEAD isn't on any remote branch) is snapshotted first in
   its own repository and pushed there; the parent's commit points at that snapshot.
3. ``git push <remote> <commit>:refs/bench/<user>/<id>``, with the user's own git credentials.
   ``<id>`` is the day and the commit's first 10 hex digits (``20261221-1a2b3c4d5e``): the day is how
   old ones are found (IFSSIM's and the pipeline's bench-snapshots.yml). A working copy with no changes pushes HEAD
   itself, so the runner can still fetch it even when it was never pushed.

The repositories are public, so whatever is pushed is too: ``take()`` refuses new files that look like
keys or passwords, and ``untracked()`` lists what a caller may want to ask about first.

Nothing here needs the benchweb: ``take()`` returns a ``Snapshot`` that the caller records
(``Client.record_snapshot``). The sim's Benchmarks page (T10) imports this module as it is.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
import time
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Callable

REF_USER = re.compile(r"[A-Za-z0-9][A-Za-z0-9-]{0,38}")
MAX_FILE_BYTES = 50 * 1024 * 1024  # GitHub refuses 100 MB, and a runner doesn't want 50
# new files with these names are refused, whatever is in them ...
SECRET_NAMES = re.compile(r"""(^|/)(
    \.env(\.(?!example$|sample$|template$|dist$)[^/]+)? | \.netrc | _netrc | \.pypirc | \.git-credentials | \.htpasswd
  | id_(rsa|dsa|ecdsa|ed25519)(_sk)? | [^/]+\.(pem|key|p12|pfx|jks|kdbx|ppk)
  | (client_secret|credentials?|secrets?|service[-_]account)[^/]*\.(json|ya?ml|toml|ini|txt|env)
)$""", re.I | re.X)
# ... and any changed file that adds (or drops) a line with one of these
SECRET_TEXT = (r"-----BEGIN [A-Z ]*PRIVATE KEY-----|gh[pousr]_[A-Za-z0-9]{36}|github_pat_[A-Za-z0-9_]{40}"
               r"|AKIA[0-9A-Z]{16}|xox[abpr]-[A-Za-z0-9-]{10}|hooks\.slack\.com/services/T|discord(app)?\.com/api/webhooks/[0-9]")
MAX_FILES = 5000  # more than this is almost always a build folder .gitignore misses


class SnapshotError(Exception):
    """The snapshot can't be taken or pushed; the message says what to do."""


@dataclass
class Snapshot:
    repo: str  # owner/name on GitHub (or the remote URL when it isn't GitHub)
    kind: str  # pipeline | ifssim | other: which code field of a job it fills
    path: str  # the working copy's top folder
    remote: str  # the remote it was pushed to
    ref: str  # refs/bench/<user>/<id>
    commit: str  # what the ref points at
    base: str  # HEAD when it was taken
    branch: str | None  # the branch checked out (None: detached)
    files: list[dict[str, str]] = field(default_factory=list)  # [{"status", "path"}] against base
    submodules: dict[str, "Snapshot"] = field(default_factory=dict)  # path -> the snapshot taken there
    pushed: bool = False
    upstream: str | None = None  # the branch's upstream, e.g. origin/dev
    ahead: int = 0  # commits on base not on that upstream (pushed along with the snapshot)

    @property
    def id(self) -> str:
        return self.ref.rsplit("/", 1)[-1]

    @property
    def code(self) -> str:
        """What a job's ``code.<kind>`` takes: the ref, pinned to its commit."""
        return f"{self.ref}@{self.commit}"

    @property
    def clean(self) -> bool:
        return self.commit == self.base

    def record(self) -> dict[str, Any]:
        """The body of ``POST /api/snapshots``."""
        return {"repo": self.repo, "kind": self.kind, "ref": self.ref, "commit": self.commit, "base": self.base,
                "branch": self.branch, "files": self.files,
                "submodules": {p: {"repo": s.repo, "ref": s.ref, "commit": s.commit}
                               for p, s in self.submodules.items()}}

    def all(self) -> list["Snapshot"]:
        """This snapshot and those taken in its submodules, deepest first (the order they're recorded)."""
        out: list[Snapshot] = []
        for s in self.submodules.values():
            out += s.all()
        return out + [self]

    def as_dict(self) -> dict[str, Any]:
        d = asdict(self)
        d["submodules"] = {p: s.as_dict() for p, s in self.submodules.items()}
        d.update(id=self.id, code=self.code, clean=self.clean)
        return d


# ---------------------------------------------------------------------------- git
def _env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = {**os.environ, "LC_ALL": "C", "GIT_TERMINAL_PROMPT": os.environ.get("GIT_TERMINAL_PROMPT", "1")}
    env.pop("GIT_INDEX_FILE", None)
    env.update(extra or {})
    return env


class Git:
    """git in one working copy. ``index``: a temporary index every command uses instead of the real one."""

    def __init__(self, top: Path, index: Path | None = None):
        self.top = top
        self.index = index

    def run(self, *args: str, check: bool = True, input: str | None = None, env: dict | None = None,
            capture: bool = True) -> subprocess.CompletedProcess:
        extra = dict(env or {})
        if self.index is not None:
            extra["GIT_INDEX_FILE"] = str(self.index)
        # fsmonitor and a split index belong to the real index; plain stat data is right for a copy
        cmd = ["git", "-c", "core.fsmonitor=false", "-c", "core.splitIndex=false", "-C", str(self.top), *args]
        try:
            r = subprocess.run(cmd, input=input, env=_env(extra), check=False, text=True, encoding="utf-8",
                               errors="replace", stdout=subprocess.PIPE if capture else None,
                               stderr=subprocess.PIPE if capture else None)
        except FileNotFoundError:
            raise SnapshotError("git isn't installed or not on PATH")
        if check and r.returncode != 0:
            raise SnapshotError(f"git {' '.join(args[:2])} in {self.top}: {_last(r)}")
        return r

    def out(self, *args: str, **kw: Any) -> str:
        return self.run(*args, **kw).stdout.strip()

    def ok(self, *args: str) -> bool:
        return self.run(*args, check=False).returncode == 0


def _last(r: subprocess.CompletedProcess) -> str:
    lines = ((r.stderr or "") + "\n" + (r.stdout or "")).strip().splitlines()
    return lines[-1][:400] if lines else f"exit {r.returncode}"


Make = Callable[..., Git]  # (top, index=None): the runner's agent passes one that reads no repository config


def toplevel(path: Path, git: Make = Git) -> Path:
    p = Path(path).resolve()
    if p.is_file():
        p = p.parent
    if not p.is_dir():
        raise SnapshotError(f"{path}: no such folder")
    r = git(p).run("rev-parse", "--show-toplevel", check=False)
    if r.returncode != 0:
        raise SnapshotError(f"{path} isn't inside a git repository")
    return Path(r.stdout.strip())


# ---------------------------------------------------------------------------- which repository
def repo_slug(url: str) -> str:
    """``owner/name`` from a remote URL (https, ssh, scp form or a path): its last two parts."""
    parts = [p for p in re.split(r"[/:\\]+", url.strip().rstrip("/")) if p]
    if len(parts) < 2:
        return url.strip()
    name = parts[-1][:-4] if parts[-1].endswith(".git") else parts[-1]
    return f"{parts[-2]}/{name}"


def kind_of(slug: str) -> str:
    """Which code field of a job a repository fills."""
    name = slug.rsplit("/", 1)[-1].lower()
    if name == "ifssim":
        return "ifssim"
    if "pipeline" in name:  # IFS09-DV-PIPELINE, and the next car's
        return "pipeline"
    return "other"


def push_remote(g: Git) -> str:
    """The remote the checked-out branch tracks; else ``origin``; else the only remote."""
    up = g.run("rev-parse", "--abbrev-ref", "--symbolic-full-name", "@{upstream}", check=False)
    remotes = g.out("remote").split()
    if up.returncode == 0 and "/" in up.stdout:
        name = up.stdout.strip().split("/", 1)[0]
        if name in remotes:
            return name
    if "origin" in remotes:
        return "origin"
    if len(remotes) == 1:
        return remotes[0]
    raise SnapshotError(f"{g.top}: no remote to push the snapshot to (no origin among {remotes or 'none'})")


# ---------------------------------------------------------------------------- the snapshot
@dataclass
class _Sub:
    path: str
    gitlink: str  # what the parent's HEAD (or its index, for one only added so far) pins


def _submodules(g: Git) -> list[_Sub]:
    """Gitlinks (mode 160000) in the parent's HEAD, and those only added to its index."""
    subs: dict[str, _Sub] = {}
    for cmd, sha in ((("ls-tree", "-r", "-z", "HEAD"), 2), (("ls-files", "-s", "-z"), 1)):
        for entry in (g.run(*cmd, check=False).stdout or "").split("\0"):
            if entry.startswith("160000 "):
                meta, _, path = entry.partition("\t")
                subs.setdefault(path, _Sub(path, meta.split()[sha]))
    return list(subs.values())


def _on_a_remote(g: Git, sha: str) -> bool:
    """Is the commit on some remote-tracking branch (so a runner can fetch it)? Local check only."""
    r = g.run("for-each-ref", "--contains", sha, "--count=1", "--format=%(refname)", "refs/remotes", check=False)
    return r.returncode == 0 and bool(r.stdout.strip())


def _dirty(g: Git, git: Make = Git) -> bool:
    """Anything to snapshot here or in a submodule (each looked at by itself, so git runs no git of its own there)."""
    if g.out("status", "--porcelain", "--ignore-submodules=dirty"):
        return True
    return any((g.top / s.path / ".git").exists() and _dirty(git(g.top / s.path), git) for s in _submodules(g))


def _changed_files(g: Git, base: str, commit: str) -> list[dict[str, str]]:
    if base == commit:
        return []
    out = g.run("diff-tree", "-r", "-z", "--no-commit-id", "--name-status", "-M", base, commit).stdout
    parts = [p for p in out.split("\0") if p != ""]
    files, i = [], 0
    while i < len(parts):
        status = parts[i]
        if status[:1] in ("R", "C"):
            files.append({"status": status[:1], "path": parts[i + 2], "from": parts[i + 1]})
            i += 3
        else:
            files.append({"status": status[:1], "path": parts[i + 1]})
            i += 2
    return files


def _secrets(g: Git, base: str, tree: str, files: list[dict[str, str]]) -> list[str]:
    """New files named like a key or password file, and changed ones whose changes hold one."""
    new = {f["path"] for f in files if f["status"] != "D"}
    found = {f["path"] for f in files if f["status"] in ("A", "R", "C") and SECRET_NAMES.search(f["path"])}
    out = g.run("diff-tree", "-r", "-z", "--no-commit-id", "--name-only", "--no-renames", "--diff-filter=AM", "-G",
                SECRET_TEXT, base, tree).stdout
    return sorted(found | (new & set(out.split("\0"))))


def untracked(path: Path | str = ".") -> dict[str, list[str]]:
    """Files git doesn't track that a snapshot of ``path`` would push, per repository (its submodules
    too): the ones their owner may not know they are publishing."""
    top = toplevel(Path(path))
    g = Git(top)
    url = g.out("remote", "get-url", push_remote(g), check=False)
    out: dict[str, list[str]] = {}
    mine = [p for p in g.run("ls-files", "-z", "--others", "--exclude-standard").stdout.split("\0") if p]
    if mine:
        out[repo_slug(url)] = mine
    for sub in _submodules(g):
        if (top / sub.path / ".git").exists():
            for slug, files in untracked(top / sub.path).items():
                out.setdefault(slug, []).extend(files)
    return out


def _too_big(g: Git, tree: str, files: list[dict[str, str]], max_bytes: int) -> list[str]:
    paths = [f["path"] for f in files if f["status"] != "D"]
    if not paths:
        return []
    batch = "".join(f"{tree}:{p}\n" for p in paths)
    out = g.run("cat-file", "--batch-check=%(objecttype) %(objectsize)", input=batch).stdout.splitlines()
    big = []
    for p, line in zip(paths, out):
        kind, _, size = line.partition(" ")
        if kind == "blob" and size.isdigit() and int(size) > max_bytes:
            big.append(f"{p} ({int(size) / 1048576:.0f} MiB)")
    return big


def _identity(g: Git, user: str) -> dict[str, str]:
    """commit-tree needs a name and email; the user's own if git has them."""
    env = {}
    if not g.out("config", "user.name", check=False):
        env.update(GIT_AUTHOR_NAME=user, GIT_COMMITTER_NAME=user)
    if not g.out("config", "user.email", check=False):
        mail = f"{user}@users.noreply.github.com"
        env.update(GIT_AUTHOR_EMAIL=mail, GIT_COMMITTER_EMAIL=mail)
    return env


def _message(branch: str | None, base: str, files: list[dict[str, str]], subs: dict[str, Snapshot]) -> str:
    lines = [f"ifsbench snapshot of {branch or 'a detached HEAD'} at {base[:10]}", "",
             f"Base: {base}", f"Branch: {branch or '(detached)'}", f"Changed: {len(files)} files"]
    for f in files[:200]:
        lines.append(f"  {f['status']} {f['path']}")
    if len(files) > 200:
        lines.append(f"  ... and {len(files) - 200} more")
    for p, s in subs.items():
        lines.append(f"Submodule {p}: {s.ref} ({s.commit[:10]})")
    return "\n".join(lines) + "\n"


Log = Callable[[str], None]


def take(path: Path | str = ".", user: str = "", push: bool = True, remote: str | None = None,
         kind: str | None = None, max_file_bytes: int = MAX_FILE_BYTES, max_files: int = MAX_FILES,
         log: Log = lambda _m: None, allow_secrets: bool = False, git: Make = Git) -> Snapshot:
    """Snapshot the working copy at ``path`` (and dirty submodules) and push it under
    ``refs/bench/<user>/``. ``push=False`` builds the commits only (a dry run)."""
    if not REF_USER.fullmatch(user or ""):
        raise SnapshotError(f"not a GitHub login for the ref: {user!r} (sign in with `ifsbench login`)")
    top = toplevel(Path(path), git)
    g = git(top)
    if g.out("rev-parse", "--is-shallow-repository", check=False) == "true":
        log(f"{top} is a shallow clone; the push may send more history than usual")
    base = g.run("rev-parse", "--verify", "--quiet", "HEAD^{commit}", check=False).stdout.strip()
    if not base:
        raise SnapshotError(f"{top} has no commit yet: commit something first")
    branch = g.run("symbolic-ref", "--quiet", "--short", "HEAD", check=False).stdout.strip() or None
    rem = remote or push_remote(g)
    url = g.out("remote", "get-url", rem, check=False)
    if not url:
        raise SnapshotError(f"{top}: no remote called {rem}")
    slug = repo_slug(url)
    kind = kind or kind_of(slug)

    # submodules first: each one with changes, or on a commit no remote has, gets its own snapshot
    subs: dict[str, Snapshot] = {}
    heads: dict[str, str] = {}  # every submodule checked out -> the commit the snapshot points at
    for sub in _submodules(g):
        sg = git(top / sub.path)
        if not (top / sub.path / ".git").exists():
            continue  # not checked out: the parent's pin stands
        head = sg.run("rev-parse", "--verify", "--quiet", "HEAD^{commit}", check=False).stdout.strip()
        if not head:
            continue
        heads[sub.path] = head
        if _dirty(sg, git) or (head != sub.gitlink and not _on_a_remote(sg, head)):
            log(f"{sub.path}: snapshotting the submodule in its own repository first")
            try:
                subs[sub.path] = take(top / sub.path, user=user, push=push, kind=None,
                                      max_file_bytes=max_file_bytes, max_files=max_files, log=log, allow_secrets=allow_secrets, git=git)
            except SnapshotError as e:
                raise SnapshotError(f"submodule {sub.path}: {e}")
            heads[sub.path] = subs[sub.path].commit

    tmp = Path(tempfile.mkdtemp(prefix="ifsbench-index-"))
    try:
        idx = tmp / "index"
        real = Path(g.out("rev-parse", "--git-path", "index"))
        real = real if real.is_absolute() else top / real
        if real.is_file():
            shutil.copy2(real, idx)  # its stat data spares re-hashing unchanged files
        else:
            git(top, idx).run("read-tree", "HEAD")
        t = git(top, idx)
        # without the submodules: `git add` would run `git status` in each, with that repository's own config
        t.run("add", "-A", "--", ".", *(f":(exclude,top,literal){p}" for p in heads))
        for p, commit in heads.items():
            t.run("update-index", "--add", "--cacheinfo", f"160000,{commit},{p}")
        tree = t.out("write-tree")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    if tree == g.out("rev-parse", "HEAD^{tree}"):
        commit, files = base, []
        log(f"{slug}: no uncommitted changes; the snapshot is HEAD ({base[:10]})")
    else:
        files = _changed_files(g, base, tree)
        if len(files) > max_files:
            raise SnapshotError(
                f"{len(files)} changed files in {top} (over {max_files}): probably a build or data folder "
                f"that .gitignore misses, e.g. {', '.join(f['path'] for f in files[:3])}. Ignore it, or raise the limit")
        big = _too_big(g, tree, files, max_file_bytes)
        if big:
            raise SnapshotError(f"files over {max_file_bytes // 1048576} MiB in {top}: {', '.join(big[:5])}. "
                                "Add them to .gitignore (or track them with Git LFS), or raise the limit")
        secret = [] if allow_secrets else _secrets(g, base, tree, files)
        if secret:
            raise SnapshotError(f"these look like keys or passwords, and everyone who can see {slug} on GitHub could read "
                                f"them: {', '.join(secret[:5])}{' ...' if len(secret) > 5 else ''}. Add them to .gitignore "
                                "or move them out of the repository (ifsbench: --allow-secrets if they are harmless)")
        msg = _message(branch, base, files, subs)
        commit = g.out("commit-tree", tree, "-p", base, input=msg, env=_identity(g, user))

    upstream = g.run("rev-parse", "--abbrev-ref", "@{upstream}", check=False).stdout.strip() or None
    ahead = 0
    if upstream:
        n = g.run("rev-list", "--count", f"{upstream}..{base}", check=False).stdout.strip()
        ahead = int(n) if n.isdigit() else 0
    snap = Snapshot(repo=slug, kind=kind, path=str(top), remote=rem, ref=f"refs/bench/{user}/{time.strftime('%Y%m%d', time.gmtime())}-{commit[:10]}",
                    commit=commit, base=base, branch=branch, files=files, submodules=subs,
                    upstream=upstream, ahead=ahead)
    if push:
        log(f"{slug}: pushing {snap.ref}")
        r = g.run("push", "--quiet", rem, f"{commit}:{snap.ref}", check=False, capture=True)
        if r.returncode != 0:
            raise SnapshotError(f"couldn't push {snap.ref} to {rem} ({url}): {_last(r)}")
        snap.pushed = True
    return snap


def delete(path: Path | str, ref: str, remote: str | None = None) -> None:
    """Delete a snapshot ref from the remote (old ones are also cleaned up, bench-snapshots.yml in each repository)."""
    if not ref.startswith("refs/bench/"):
        raise SnapshotError(f"{ref} isn't a snapshot ref")
    g = Git(toplevel(Path(path)))
    rem = remote or push_remote(g)
    r = g.run("push", "--quiet", rem, f":{ref}", check=False)
    if r.returncode != 0:
        raise SnapshotError(f"couldn't delete {ref} on {rem}: {_last(r)}")
