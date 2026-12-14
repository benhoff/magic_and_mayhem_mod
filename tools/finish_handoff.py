"""Invocation-bound inherited-FD handoff between finish-work.py and pre-commit.

Never persists a pass cache on disk or across invocations. The live finish
process writes an exact JSON attestation to an unlinked anonymous temporary
file (st_nlink == 0) and passes that descriptor only to its child git commit
via pass_fds. The pre-commit hook accepts the handoff only when:
  1. MM_PRECOMMIT_STRICT is not "1",
  2. the inherited FD is an unlinked regular file containing the matching nonce
     and resolved repository root,
  3. current HEAD matches the attested base commit,
  4. current staged tree (git write-tree) matches the attested checked_tree,
  5. staged change-reviews.json SHA-256 matches reviews_sha256, and
  6. no staged changes touch immutable original/.
Any mismatch or missing FD falls through to the full staged coverage gate.
"""
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import stat
import subprocess
import tempfile

from coverage_evidence import identity
from coverage_gate import BASELINE, REVIEWS
from coverage_reviews import FROZEN, RECEIPTS, encoded, receipt_path

FD_ENV = "MM_FINISH_CHECKED_FD"
NONCE_ENV = "MM_FINISH_CHECKED_NONCE"
STRICT_ENV = "MM_PRECOMMIT_STRICT"
MAX_TOKEN_BYTES = 65536
_NONCE_RE = re.compile(r"^[0-9a-f]{32}$")
_HEX40_RE = re.compile(r"^[0-9a-f]{40}$")
_HEX64_RE = re.compile(r"^[0-9a-f]{64}$")


def _git(root, *args):
    return subprocess.check_output(
        ["git", "-C", str(root), *args], stderr=subprocess.PIPE
    )


def _cat_blobs(root, oids):
    """Read a small set of Git blobs by OID in a single cat-file --batch call."""
    unique = sorted(set(oids))
    if not unique:
        return {}
    proc = subprocess.Popen(
        ["git", "-C", str(root), "cat-file", "--batch"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    blobs = {}
    try:
        proc.stdin.write(b"".join(oid.encode() + b"\n" for oid in unique))
        proc.stdin.flush()
        for oid in unique:
            header = proc.stdout.readline().split()
            if len(header) != 3 or header[1] != b"blob":
                return None
            size = int(header[2])
            body = proc.stdout.read(size)
            if len(body) != size or proc.stdout.read(1) != b"\n":
                return None
            blobs[oid] = body
    finally:
        for stream in (proc.stdin, proc.stdout, proc.stderr):
            try:
                stream.close()
            except OSError:
                pass
        proc.wait()
    return blobs


def _parse_raw_diff(raw):
    """Parse `git diff --cached --raw --no-renames -z <base>` output."""
    tokens = raw.split(b"\0")
    entries = []
    i = 0
    while i < len(tokens):
        meta = tokens[i]
        if not meta:
            i += 1
            continue
        if not meta.startswith(b":") or i + 1 >= len(tokens):
            return None
        parts = meta[1:].decode().split()
        if len(parts) != 5:
            return None
        old_mode, new_mode, old_oid, new_oid, status = parts
        path = os.fsdecode(tokens[i + 1])
        entries.append((old_mode, new_mode, old_oid, new_oid, status, path))
        i += 2
    return entries


def verify_staged_matches_finish(root, head, before, after, exported_reviews):
    """Verify the staged index equals `after` plus only the exported receipts.

    Returns the staged REVIEWS SHA-256 on an exact match, or None to fall back
    to a full staged pre-commit check.
    """
    root = Path(root).resolve()
    # Always run the full staged check for merge commits (MERGE_HEAD present).
    if (
        subprocess.run(
            ["git", "-C", str(root), "rev-parse", "--verify", "-q", "MERGE_HEAD"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        ).returncode
        == 0
    ):
        return None
    try:
        raw_diff = _git(root, "diff", "--cached", "--raw", "--no-renames", "-z", head)
        staged_reviews = _git(root, "show", ":" + REVIEWS)
    except subprocess.CalledProcessError:
        return None
    entries = _parse_raw_diff(raw_diff)
    if entries is None:
        return None

    # Expected exported receipt files (for indexed journals) and active REVIEWS.
    expected_receipts = {}
    for review in exported_reviews:
        body = encoded(review)
        sha = hashlib.sha256(body).hexdigest()
        expected_receipts[receipt_path(sha)] = (sha, body)

    reviews_file = root / REVIEWS
    if not reviews_file.is_file() or reviews_file.read_bytes() != staged_reviews:
        return None
    reviews_sha = hashlib.sha256(staged_reviews).hexdigest()

    oids_to_read = []
    other_changes = {}
    review_changes = {}
    for old_mode, new_mode, old_oid, new_oid, status, path in entries:
        norm = os.path.normpath(path)
        if (
            norm == "original"
            or norm.startswith("original/")
            or norm == BASELINE
            or norm == FROZEN
        ):
            return None
        if status not in ("A", "M", "D", "T"):
            return None
        if status != "D" and new_mode not in ("100644", "100755"):
            return None
        if path == REVIEWS or path in expected_receipts:
            review_changes[path] = (new_mode, new_oid, status)
        elif path.startswith(RECEIPTS):
            # Unexpected receipt modification/deletion requires full check.
            return None
        else:
            other_changes[path] = (new_mode, new_oid, status)
        if status != "D":
            oids_to_read.append(new_oid)

    blobs = _cat_blobs(root, oids_to_read)
    if blobs is None:
        return None

    # Verify exported review files in index match what workspace.export() wrote.
    for path, (new_mode, new_oid, status) in review_changes.items():
        if status == "D" or new_mode != "100644":
            return None
        body = blobs[new_oid]
        if path == REVIEWS:
            if body != staged_reviews:
                return None
        else:
            _, expected_body = expected_receipts[path]
            if body != expected_body:
                return None

    # Verify every staged non-review change matches the checked `after` snapshot.
    after_sources = after.get("sources", {})
    after_artifacts = after.get("research_artifacts", {})
    for path, (new_mode, new_oid, status) in other_changes.items():
        if status == "D":
            if path in after_sources or path in after_artifacts:
                return None
            continue
        body = blobs[new_oid]
        ref = identity(body)
        staged_sha = ref[0] if ref else hashlib.sha256(body).hexdigest()
        src_row = after_sources.get(path)
        if src_row is None or src_row.get("sha256") != staged_sha:
            return None
        if "git_mode" in src_row and src_row["git_mode"] != new_mode:
            return None
        if path in after_artifacts and after_artifacts[path] != staged_sha:
            return None

    # Reverse completeness check: nothing changed in `after` was silently dropped
    # or reverted before staging.
    before_sources = before.get("sources", {})
    for path in set(before_sources) | set(after_sources):
        old_row = before_sources.get(path)
        new_row = after_sources.get(path)
        if old_row == new_row:
            continue
        sha_or_mode_changed = (
            old_row is None
            or new_row is None
            or old_row.get("sha256") != new_row.get("sha256")
            or old_row.get("git_mode") != new_row.get("git_mode")
        )
        if sha_or_mode_changed and path not in other_changes:
            return None

    return reviews_sha


@contextmanager
def open_handoff(root, base, checked_tree, reviews_sha256):
    """Yield (fd, env_updates) backed by an unlinked anonymous temporary file."""
    nonce = secrets.token_hex(16)
    payload = json.dumps(
        {
            "schema": 1,
            "nonce": nonce,
            "root": str(Path(root).resolve()),
            "base": base,
            "checked_tree": checked_tree,
            "reviews_sha256": reviews_sha256,
        },
        sort_keys=True,
        separators=(",", ":"),
    ).encode("utf-8")
    with tempfile.TemporaryFile() as handle:
        handle.write(payload)
        handle.flush()
        fd = handle.fileno()
        yield fd, {FD_ENV: str(fd), NONCE_ENV: nonce}


def verify_handoff(root, env=None):
    """Validate an active inherited-FD finish handoff in the pre-commit hook.

    Returns the verified attestation dict, or None if unavailable/invalid.
    """
    environ = os.environ if env is None else env
    if environ.get(STRICT_ENV) == "1":
        return None
    raw_fd = environ.get(FD_ENV)
    nonce = environ.get(NONCE_ENV)
    if not raw_fd or not nonce or not _NONCE_RE.fullmatch(nonce):
        return None
    try:
        fd = int(raw_fd)
        if fd < 3:
            return None
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 0:
            return None
        if not (0 < info.st_size <= MAX_TOKEN_BYTES):
            return None
        data = os.pread(fd, info.st_size, 0)
        token = json.loads(data.decode("utf-8"))
    except (OSError, ValueError, UnicodeDecodeError):
        return None
    if (
        not isinstance(token, dict)
        or token.get("schema") != 1
        or token.get("nonce") != nonce
        or token.get("root") != str(Path(root).resolve())
        or not isinstance(token.get("base"), str)
        or not _HEX40_RE.fullmatch(token["base"])
        or not isinstance(token.get("checked_tree"), str)
        or not _HEX40_RE.fullmatch(token["checked_tree"])
        or not isinstance(token.get("reviews_sha256"), str)
        or not _HEX64_RE.fullmatch(token["reviews_sha256"])
    ):
        return None
    try:
        head = _git(root, "rev-parse", "--verify", "HEAD^{commit}").decode().strip()
        if head != token["base"]:
            return None
        tree = _git(root, "write-tree").decode().strip()
        if tree != token["checked_tree"]:
            return None
        original = _git(root, "diff", "--cached", "--name-only", head, "--", "original/").strip()
        if original:
            return None
        staged_reviews = _git(root, "show", ":" + REVIEWS)
        if hashlib.sha256(staged_reviews).hexdigest() != token["reviews_sha256"]:
            return None
    except subprocess.CalledProcessError:
        return None
    return token
