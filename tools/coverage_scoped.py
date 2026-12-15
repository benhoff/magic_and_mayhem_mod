"""Fresh Git deltas and affected-claim checks, without whole-tree extraction.

The dependency index records provenance, never an audit pass. Existing entries
must equal the actual base; new entries are decoded from verified report bytes.
"""

from contextlib import contextmanager
import copy
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import tempfile
from functools import lru_cache

import evidence_manifest as manifests
import path_aliases
from coverage_evidence import Reader, decode_bytes, identity, shared_cache, write_report
from coverage_gate import (
    REGISTER,
    REVIEWS,
    BASELINE,
    CONTROL_FILES,
    source_index,
    digest,
    changes,
    gap_items,
)
from coverage_reviews import FROZEN, RECEIPTS, read_journal, receipt_path, storage
from coverage_audit import audit, source_hashes, pointer

INDEX = "change_scope_index"
ROLES = ("implementation", "tests", "documents", "validation_dependencies")


def git(root, *args):
    return subprocess.check_output(
        ["git", "-C", str(root), *args], stderr=subprocess.PIPE
    )


_EXCLUDED_TOP = frozenset({"original", "working", ".git"})


@lru_cache(maxsize=65536)
def safe(name):
    if not name or name[0] in ("/", "\\"):
        raise ValueError("Unsafe Git path: " + name)
    if "\\" not in name and ".." not in name and "//" not in name:
        return name.partition("/")[0] not in _EXCLUDED_TOP
    parts = Path(name).parts
    if not parts or ".." in parts or Path(name).is_absolute():
        raise ValueError("Unsafe Git path: " + name)
    return parts[0] not in _EXCLUDED_TOP


# Cache only lexical normalization. Every view still checks and reads its own bytes.
@lru_cache(maxsize=32768)
def canonical_path(name):
    normalized = os.path.normpath(name)
    if not safe(normalized):
        raise ValueError("Unsafe evidence dependency: " + name)
    return normalized


class View:
    """Read only exact Git blobs, index blobs or current owned working bytes."""

    def __init__(self, root, revision=None, staged=False):
        self.root = Path(root).resolve()
        self.revision = revision
        self.staged = staged
        args = (
            ("ls-tree", "-rz", "--full-tree", revision)
            if revision
            else ("ls-files", "--stage", "-z")
        )
        self.entries = {}
        for entry in filter(None, git(root, *args).split(b"\0")):
            metadata, name = entry.split(b"\t", 1)
            mode, kind, oid = metadata.split()
            name = os.fsdecode(name)
            if not safe(name):
                continue
            if revision:
                sha = oid
                valid = kind == b"blob"
            else:
                sha = kind
                valid = oid == b"0"
            if not valid or mode not in (b"100644", b"100755"):
                raise ValueError("Resolve unsupported/conflicted Git entry: " + name)
            self.entries[name] = (mode, sha)
        self._skip_worktree = set()
        if not revision and not staged:
            self._skip_worktree = {
                os.fsdecode(row[2:])
                for row in git(root, "ls-files", "-tz").split(b"\0")
                if row.startswith(b"S ")
            }
            for name in filter(
                None,
                git(root, "ls-files", "--others", "--exclude-standard", "-z").split(
                    b"\0"
                ),
            ):
                name = os.fsdecode(name)
                if safe(name):
                    self.entries[name] = (b"100644", None)
            deleted = {
                os.fsdecode(n)
                for n in git(root, "ls-files", "--deleted", "-z").split(b"\0")
                if n
            } - self._skip_worktree
            for n in deleted:
                self.entries.pop(n, None)
        self.batch = subprocess.Popen(
            ["git", "-C", str(root), "cat-file", "--batch"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
        )
        self.cache = {}
        self.working_stamps = {}
        self.directories = {}
        self._checked_dirs = {""}
        self._working_paths = {}
        self._sha_cache = {}
        self._raw_sha_cache = {}
        self._oid_sha = {}
        self._oid_raw_sha = {}
        self._oid_manifests = {}
        self._aliases = None
        self.reader = Reader(self.root)

    @property
    def aliases(self):
        if self._aliases is None:
            if path_aliases.ALIASES in self.entries:
                self._aliases = path_aliases.decode(self.raw(path_aliases.ALIASES))
            else:
                self._aliases = {}
        return self._aliases

    def resolve_alias(self, name):
        name = canonical_path(name)
        if name == path_aliases.ALIASES:
            return None
        target = self.aliases.get(name)
        if target is None:
            return None
        if name in self.entries:
            raise ValueError('Physical file shadows path alias: ' + name)
        return target

    def close(self):
        self.batch.stdin.close()
        self.batch.stdout.close()
        self.batch.wait()
        self.reader.close()

    def virtual(self, name):
        if not manifests.eligible_path(name):
            return None
        directory, _, filename = name.rpartition('/')
        index = directory + '/' + manifests.NAME
        if not manifests.is_manifest(index) or index not in self.entries:
            return None
        if index not in self.directories:
            if self.revision or self.staged or index in self._skip_worktree:
                oid = self.entries[index][1]
                key = (directory, oid)
                decoded = self._oid_manifests.get(key)
                if decoded is None:
                    decoded = manifests.decode(self.raw(index), directory=directory)
                    self._oid_manifests[key] = decoded
                self.directories[index] = decoded
            else:
                self.directories[index] = manifests.decode(self.raw(index), directory=directory)
        elif not self.revision and not self.staged:
            if manifests.stamp(self.working_path(index)) != self.working_stamps[index]:
                raise ValueError('Input changed during coverage snapshot: ' + index)
        return self.directories[index].get(filename)

    def raw(self, name):
        name = canonical_path(name)
        if manifests.eligible_path(name):
            data = self.virtual(name)
            if data is not None:
                if name in self.entries:
                    raise ValueError('Physical file shadows evidence manifest: ' + name)
                return data
        if not safe(name) or name not in self.entries:
            aliased = self.resolve_alias(name)
            if aliased is not None:
                return self.raw(aliased)
            raise ValueError("Missing scoped input: " + name)
        if not self.revision and not self.staged and name not in self._skip_worktree:
            with self.working_path(name).open('rb') as source:
                stamp = self.working_stamp(source)
                data = source.read()
                if self.working_stamp(source) != stamp or self.working_stamps.setdefault(name, stamp) != stamp:
                    raise ValueError('Input changed during coverage snapshot: ' + name)
                return data
        sha = self.entries[name][1]
        if sha not in self.cache:
            self.batch.stdin.write(sha + b"\n")
            self.batch.stdin.flush()
            header = self.batch.stdout.readline().split()
            if len(header) != 3 or header[1] != b"blob":
                raise ValueError("Git blob unavailable")
            size = int(header[2])
            body = self.batch.stdout.read(size)
            if len(body) != size or self.batch.stdout.read(1) != b"\n":
                raise ValueError("Truncated Git blob")
            self.cache[sha] = body
        return self.cache[sha]

    def working_path(self, name):
        cached = self._working_paths.get(name)
        if cached is not None:
            if cached.is_symlink():
                raise ValueError("Escaping input: " + name)
            return cached
        parent = os.path.dirname(name)
        if parent not in self._checked_dirs:
            parent_path = self.root / parent
            if parent_path.is_symlink() or not parent_path.resolve().is_relative_to(self.root):
                raise ValueError("Escaping input: " + name)
            self._checked_dirs.add(parent)
        path = self.root / name
        if path.is_symlink() or not path.resolve().is_relative_to(self.root):
            raise ValueError("Escaping input: " + name)
        self._working_paths[name] = path
        return path

    @staticmethod
    def working_stamp(source):
        stat = os.fstat(source.fileno())
        return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns

    @staticmethod
    def path_stamp(path):
        stat = os.lstat(path)
        return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns

    def payload(self, name):
        data = self.raw(name)
        ref = identity(data)
        if ref:
            out = io.BytesIO()
            self.reader.resolver.copy(*ref, out)
            return out.getvalue()
        return data

    def value(self, name):
        data = json.loads(self.payload(name))
        if canonical_path(name) == REGISTER and "register_shards" in data:
            from coverage_register import assemble_register
            return assemble_register(data, self.payload)
        return data

    def sha(self, name):
        name = canonical_path(name)
        aliased = self.resolve_alias(name)
        if aliased is not None:
            return self.sha(aliased)
        if self.revision or self.staged or name in self._skip_worktree:
            entry = self.entries.get(name)
            if entry is not None:
                oid = entry[1]
                cached = self._oid_sha.get(oid)
                if cached is not None:
                    return cached
                data = self.raw(name)
                ref = identity(data)
                value = ref[0] if ref else hashlib.sha256(data).hexdigest()
                self._oid_sha[oid] = value
                return value
        else:
            cached = self._sha_cache.get(name)
            if cached is not None:
                prev_stamp, value = cached
                if self.path_stamp(self.working_path(name)) != prev_stamp:
                    raise ValueError('Input changed during coverage snapshot: ' + name)
                return value
        data = self.raw(name)
        ref = identity(data)
        value = ref[0] if ref else hashlib.sha256(data).hexdigest()
        if not self.revision and not self.staged and name not in self._skip_worktree and name in self.working_stamps:
            self._sha_cache[name] = (self.working_stamps[name], value)
        return value

    def raw_sha(self, name):
        name = canonical_path(name)
        aliased = self.resolve_alias(name)
        if aliased is not None:
            return self.raw_sha(aliased)
        if self.revision or self.staged or name in self._skip_worktree:
            entry = self.entries.get(name)
            if entry is not None:
                oid = entry[1]
                cached = self._oid_raw_sha.get(oid)
                if cached is not None:
                    return cached
                value = hashlib.sha256(self.raw(name)).hexdigest()
                self._oid_raw_sha[oid] = value
                return value
        else:
            cached = self._raw_sha_cache.get(name)
            if cached is not None:
                prev_stamp, value = cached
                if self.path_stamp(self.working_path(name)) != prev_stamp:
                    raise ValueError('Input changed during coverage snapshot: ' + name)
                return value
        value = hashlib.sha256(self.raw(name)).hexdigest()
        if not self.revision and not self.staged and name not in self._skip_worktree and name in self.working_stamps:
            self._raw_sha_cache[name] = (self.working_stamps[name], value)
        return value

    def non_pointer_sha(self, name):
        """Return pre-hashed SHA-256 only for verified non-pointer Git blobs."""
        name = canonical_path(name)
        aliased = self.resolve_alias(name)
        if aliased is not None:
            name = aliased
        if not (self.revision or self.staged or name in self._skip_worktree):
            return None
        entry = self.entries.get(name)
        if entry is None:
            return None
        oid = entry[1]
        raw_sha = self._oid_raw_sha.get(oid)
        if raw_sha is not None and self._oid_sha.get(oid) == raw_sha:
            return raw_sha
        return None

    def prefetch_oids(self, names, *, include_sha=False):
        """Batch-read uncached Git blobs through cat-file --batch to compute hashes."""
        oids = []
        seen = set()
        for raw_name in names:
            name = canonical_path(raw_name)
            if manifests.eligible_path(name):
                continue
            if not (self.revision or self.staged or name in self._skip_worktree):
                continue
            entry = self.entries.get(name)
            if entry is None:
                continue
            oid = entry[1]
            if oid is None or oid in seen:
                continue
            if oid in self._oid_raw_sha and (not include_sha or oid in self._oid_sha):
                continue
            if oid in self.cache:
                body = self.cache[oid]
                if oid not in self._oid_raw_sha:
                    self._oid_raw_sha[oid] = hashlib.sha256(body).hexdigest()
                if include_sha and oid not in self._oid_sha:
                    ref = identity(body)
                    self._oid_sha[oid] = ref[0] if ref else self._oid_raw_sha[oid]
                continue
            seen.add(oid)
            oids.append(oid)
        if not oids:
            return
        # Sort OIDs for packfile index locality.
        oids.sort()
        chunk_size = 128

        def read_into(batch, target_oids, out_raw, out_sha):
            for i in range(0, len(target_oids), chunk_size):
                chunk = target_oids[i:i + chunk_size]
                batch.stdin.write(b"".join(oid + b"\n" for oid in chunk))
                batch.stdin.flush()
                for oid in chunk:
                    header = batch.stdout.readline().split()
                    if len(header) != 3 or header[1] != b"blob":
                        raise ValueError("Git blob unavailable")
                    size = int(header[2])
                    body = batch.stdout.read(size)
                    if len(body) != size or batch.stdout.read(1) != b"\n":
                        raise ValueError("Truncated Git blob")
                    raw_digest = hashlib.sha256(body).hexdigest()
                    out_raw[oid] = raw_digest
                    if include_sha:
                        ref = identity(body)
                        out_sha[oid] = ref[0] if ref else raw_digest

        if len(oids) < 256:
            read_into(self.batch, oids, self._oid_raw_sha, self._oid_sha)
            return

        from concurrent.futures import ThreadPoolExecutor
        from verification_budget import workers as budget

        def run_worker(slice_oids):
            proc = subprocess.Popen(
                ["git", "-C", str(self.root), "cat-file", "--batch"],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
            )
            local_raw, local_sha = {}, {}
            try:
                read_into(proc, slice_oids, local_raw, local_sha)
            finally:
                for stream in (proc.stdin, proc.stdout):
                    try:
                        stream.close()
                    except OSError:
                        pass
                proc.wait()
            return local_raw, local_sha

        requested = min(4, max(1, len(oids) // 256))
        try:
            ctx = budget(self.root, requested)
            count = ctx.__enter__()
        except OSError:
            ctx = None
            count = 1
        try:
            if count <= 1:
                read_into(self.batch, oids, self._oid_raw_sha, self._oid_sha)
                return
            step = (len(oids) + count - 1) // count
            slices = [oids[i:i + step] for i in range(0, len(oids), step)]
            with ThreadPoolExecutor(max_workers=count) as pool:
                for local_raw, local_sha in pool.map(run_worker, slices):
                    self._oid_raw_sha.update(local_raw)
                    if include_sha:
                        self._oid_sha.update(local_sha)
        finally:
            if ctx is not None:
                ctx.__exit__(None, None, None)


def dependency(ev, view):
    if view.sha(ev["record"]) != ev["sha256"]:
        raise ValueError("Evidence record hash mismatch: " + ev["id"])
    record = view.value(ev["record"])
    sources = source_hashes(pointer(record, ev["sources_pointer"]))
    return dict(definition_sha256=digest(ev), paths=tuple(sorted(sources)))


def _dependency_or_unavailable(ev, view):
    from coverage_evidence import UnavailableEvidence

    if view.sha(ev["record"]) != ev["sha256"]:
        raise ValueError("Evidence record hash mismatch: " + ev["id"])
    try:
        return dependency(ev, view)
    except UnavailableEvidence:
        return dict(definition_sha256=digest(ev), paths=())


def dependencies(view, register, before=None, prior=None):
    from coverage_evidence import UnavailableEvidence

    for section in ("builds", "behaviors", "evidence", "scenarios", "recovered_ranges"):
        rows = register.get(section, [])
        ids = [v["id"] for v in rows]
        if len(ids) != len(set(ids)):
            raise ValueError("Duplicate " + section + " ID")
    for ref in register.get("register_imports", []):
        if not isinstance(ref.get("scope"), str) or not ref["scope"].strip():
            raise ValueError("Focused-register import scope missing")
    for scenario in register["scenarios"]:
        if not scenario.get("evidence") or not scenario.get("tests"):
            raise ValueError("Scenario missing evidence/tests: " + scenario["id"])
    ref = register.get(INDEX)
    if (before is not None and prior is not None and ref
            and before.get(INDEX) == ref and register["evidence"] == before["evidence"]):
        if view.sha(ref["path"]) != ref["sha256"]:
            raise ValueError("Evidence dependency index hash mismatch")
        return prior
    base_index_missing = False
    if ref:
        try:
            catalog = decode_index(view.value(ref["path"]))
        except UnavailableEvidence:
            if before is not None:
                raise
            catalog = None
            base_index_missing = True
    else:
        catalog = None
    if catalog is not None:
        if view.sha(ref["path"]) != ref["sha256"]:
            raise ValueError("Evidence dependency index hash mismatch")
        if set(catalog) != {e["id"] for e in register["evidence"]}:
            raise ValueError("Evidence dependency index membership differs")
    result = {}
    old = {e["id"]: e for e in (before or {}).get("evidence", [])}
    for ev in register["evidence"]:
        eid = ev["id"]
        row = catalog.get(eid) if catalog else None
        if row is not None and row["definition_sha256"] != digest(ev):
            raise ValueError("Stale evidence dependency entry: " + eid)
        if before is not None and old.get(eid) == ev and prior is not None:
            expected = prior[eid]
            if row is not None and row != expected:
                raise ValueError("Historical evidence dependencies rewritten: " + eid)
        elif before is None and catalog is not None:
            # The exact base's pinned provenance map is trusted metadata, not a
            # validation result. Its report identity is independently verified.
            expected = row
        elif before is None and base_index_missing:
            expected = _dependency_or_unavailable(ev, view)
        else:
            expected = dependency(ev, view)
        if row is not None and row != expected:
            raise ValueError("Evidence dependencies do not match report: " + eid)
        result[eid] = expected
    return result


def decode_index(catalog):
    if catalog.get("schema") == 1:
        # Compatibility for the uncommitted adoption prototype; do not copy
        # its repeated source-hash maps into the new dependency representation.
        return {
            eid: dict(
                definition_sha256=row["definition_sha256"],
                paths=tuple(sorted(row["sources"])),
            )
            for eid, row in catalog["evidence"].items()
        }
    if catalog.get("schema") not in (2, 3):
        raise ValueError("Unsupported dependency index schema")
    path_table = catalog.get("paths")
    if catalog["schema"] == 3 and (
        not isinstance(path_table, list) or path_table != sorted(set(path_table))
    ):
        raise ValueError("Malformed dependency path table")
    sets = {}
    len_pt = len(path_table) if catalog["schema"] == 3 else 0
    for sha, names in catalog["path_sets"].items():
        if catalog["schema"] == 3:
            if not isinstance(names, list):
                raise ValueError("Invalid dependency path identifier")
            prev = -1
            for i in names:
                if type(i) is not int or i < 0 or i >= len_pt:
                    raise ValueError("Invalid dependency path identifier")
                if i <= prev:
                    raise ValueError("Dependency path-set identity differs")
                prev = i
            names = [path_table[i] for i in names]
            if digest(names) != sha:
                raise ValueError("Dependency path-set identity differs")
        elif (
            not isinstance(names, list)
            or names != sorted(set(names))
            or digest(names) != sha
        ):
            raise ValueError("Dependency path-set identity differs")
        sets[sha] = tuple(names)
    rows = {}
    for eid, row in catalog["evidence"].items():
        if set(row) != {"definition_sha256", "path_set"}:
            raise ValueError("Malformed dependency row")
        rows[eid] = dict(
            definition_sha256=row["definition_sha256"], paths=sets[row["path_set"]]
        )
    return rows


@lru_cache(maxsize=16384)
def canonical_dependencies(names, bindings, inputs):
    if not bindings and not inputs:
        return frozenset(map(canonical_path, names))
    ignore = set(inputs)
    if bindings:
        return frozenset(canonical_path(p) for k, p in bindings if k not in ignore)
    return frozenset(canonical_path(n) for n in names if n not in ignore)


def dependency_paths(ev, row):
    return canonical_dependencies(
        row["paths"],
        tuple(sorted(ev.get("source_bindings", {}).items())),
        tuple(sorted(ev.get("recorded_inputs", []))),
    )


def bound_sources(ev, sources):
    inputs = set(ev.get("recorded_inputs", []))
    return (
        {p: sources[k] for k, p in ev["source_bindings"].items() if k not in inputs}
        if "source_bindings" in ev
        else {k: v for k, v in sources.items() if k not in inputs}
    )


def affected(before, after, oldreg, newreg, olddeps, newdeps):
    if after.revision or after.staged:
        changed = {
            n
            for n in set(before.entries) | set(after.entries)
            if before.entries.get(n) != after.entries.get(n)
        }
    else:
        changed = {
            os.fsdecode(n)
            for n in git(
                after.root,
                "diff",
                "--name-only",
                "--no-renames",
                "-z",
                before.revision,
                "--",
            ).split(b"\0")
            if n
        }
        changed.update(set(before.entries) ^ set(after.entries))
    if any(Path(n).parts[0] == "original" for n in changed):
        raise ValueError("Immutable original inputs changed")
    changed -= manifests.check_transition(before, after, changed)
    moved_aliases, reverse_aliases = path_aliases.check_transition(before, after, changed)
    changed -= moved_aliases
    changed |= reverse_aliases
    selected = set()
    evs = set()
    # An existing Markdown document is still fingerprinted in every linked
    # contract and needs exact review. Its text alone does not change the
    # execution inputs. Non-Markdown control files, mapped discovery docs,
    # other roles and evidence provenance still take precedence.
    mapped = {n for n in CONTROL_FILES if not n.endswith(".md")}
    for reg in (oldreg, newreg):
        for section in ("recovered_ranges", "dispatch_tables"):
            mapped.update(canonical_path(row["document"]) for row in reg[section])
        for row in reg["classifications"]:
            mapped.update(canonical_path(n) for n in row["documents"])
    prose = {
        name for name in changed & before.entries.keys() & after.entries.keys()
        if name.endswith(".md") and name not in mapped
        and before.entries[name][0] == after.entries[name][0] == b"100644"
        and not (not after.revision and not after.staged and (after.root / name).stat().st_mode & 0o111)
    }
    semantic = changed - prose
    oldb = {b["id"]: b for b in oldreg["behaviors"]}
    newb = {b["id"]: b for b in newreg["behaviors"]}
    selected.update(k for k in set(oldb) | set(newb) if oldb.get(k) != newb.get(k))
    olde = {e["id"]: e for e in oldreg["evidence"]}
    newe = {e["id"]: e for e in newreg["evidence"]}
    evs.update(k for k in set(olde) | set(newe) if olde.get(k) != newe.get(k))
    if changed:
        ev_pairs = (
            ((oldreg, olddeps),)
            if oldreg["evidence"] == newreg["evidence"] and olddeps is newdeps
            else ((oldreg, olddeps), (newreg, newdeps))
        )
        for reg, deps in ev_pairs:
            for e in reg["evidence"]:
                if (
                    canonical_path(e["record"]) in changed
                    or dependency_paths(e, deps[e["id"]]) & changed
                ):
                    evs.add(e["id"])
        beh_regs = (
            (oldreg,)
            if oldreg["behaviors"] == newreg["behaviors"]
            else (oldreg, newreg)
        )
        for reg in beh_regs:
            for b in reg["behaviors"]:
                if any(
                    {canonical_path(n) for n in b.get(role, [])}
                    & (semantic if role == "documents" else changed) for role in ROLES
                ):
                    selected.add(b["id"])
    # Metadata outside behavior rows can change claims too. Conservatively
    # inspect all behavior contracts for changed build/discovery/applicability.
    broad = (
        "builds",
        "classifications",
        "api_bindings",
        "dispatch_tables",
        "recovered_ranges",
        "evidence_applicability",
        "implementation_reviews",
        "implementation_review_history",
        "claim_bindings_required",
        "evidence_id_imports",
    )
    if any(oldreg.get(k) != newreg.get(k) for k in broad):
        selected.update(set(oldb) | set(newb))
    olds = {s["id"]: s for s in oldreg["scenarios"]}
    news = {s["id"]: s for s in newreg["scenarios"]}
    for sid in set(olds) | set(news):
        if olds.get(sid) != news.get(sid) or any(
            canonical_path(name) in changed for name in news[sid].get("tests", [])
        ):
            for s in (olds.get(sid), news.get(sid)):
                if s:
                    selected.update(s["behaviors"])
                    evs.update(s["evidence"])
    # Close directly affected evidence, scenarios, dispatch tables and API
    # bindings on BOTH sides. Unchanged shared evidence stays included for every
    # selected behavior's contract without cascading into unrelated behaviors.
    direct_evs = set(evs)
    while True:
        size = (len(selected), len(evs))
        for reg in (oldreg, newreg):
            for b in reg["behaviors"]:
                if b["id"] in selected or set(b["evidence"]) & direct_evs:
                    selected.add(b["id"])
                    evs.update(b["evidence"])
            for s in reg["scenarios"]:
                if set(s["behaviors"]) & selected or set(s["evidence"]) & direct_evs:
                    selected.update(s["behaviors"])
                    evs.update(s["evidence"])
            for t in reg["dispatch_tables"]:
                ids = {b for e in t["entries"] for b in e["behaviors"]}
                if ids & selected:
                    selected.update(ids)
            for a in reg["api_bindings"]:
                if set(a["behaviors"]) & selected:
                    selected.update(a["behaviors"])
            ranges = {
                ref.get("recovered_range")
                for b in reg["behaviors"]
                if b["id"] in selected
                for ref in b["original"]
            }
            ranges.update(
                t["original"].get("recovered_range")
                for t in reg["dispatch_tables"]
                if any(set(e["behaviors"]) & selected for e in t["entries"])
            )
            for recovered in reg["recovered_ranges"]:
                if recovered["id"] in ranges:
                    evs.add(recovered["evidence"])
        if size == (len(selected), len(evs)):
            break
    return changed, selected, evs


def subset(reg, bids, eids, wide=False):
    replaced = {
        "behaviors", "evidence", "scenarios", "builds", "recovered_ranges",
        "classifications", "api_bindings", "dispatch_tables", "code_index",
        "register_imports",
    }
    value = {k: copy.deepcopy(v) for k, v in reg.items() if k not in replaced}
    value["behaviors"] = [b for b in reg["behaviors"] if b["id"] in bids]
    value["evidence"] = [e for e in reg["evidence"] if e["id"] in eids]
    value["scenarios"] = [
        s
        for s in reg["scenarios"]
        if set(s["behaviors"]) & bids
    ]
    builds = {r["build"] for b in value["behaviors"] for r in b["original"]}
    builds.update(e["build"] for e in value["evidence"] if "build" in e)
    builds.update(
        a["build"] for a in reg["api_bindings"] if wide or set(a["behaviors"]) & bids
    )
    builds.update(
        t["original"]["build"]
        for t in reg["dispatch_tables"]
        if wide or any(set(e["behaviors"]) & bids for e in t["entries"])
    )
    if wide:
        builds.update(b["id"] for b in reg["builds"])
    value["builds"] = [b for b in reg["builds"] if b["id"] in builds]
    ranges = {
        ref.get("recovered_range") for b in value["behaviors"] for ref in b["original"]
    }
    ranges.update(
        t["original"].get("recovered_range")
        for t in reg["dispatch_tables"]
        if wide or any(set(e["behaviors"]) & bids for e in t["entries"])
    )
    value["recovered_ranges"] = [
        r for r in reg["recovered_ranges"] if wide or r["id"] in ranges
    ]
    value["classifications"] = [
        r for r in reg["classifications"] if r["build"] in builds
    ]
    value["api_bindings"] = [
        a for a in reg["api_bindings"] if wide or set(a["behaviors"]) & bids
    ]
    value["dispatch_tables"] = [
        t
        for t in reg["dispatch_tables"]
        if wide or any(set(e["behaviors"]) & bids for e in t["entries"])
    ]
    value.pop("code_index", None)
    value.pop("register_imports", None)
    return value


def strings(value):
    if isinstance(value, str):
        yield value
    elif isinstance(value, dict):
        for k, v in value.items():
            yield from strings(k)
            yield from strings(v)
    elif isinstance(value, list):
        for v in value:
            yield from strings(v)


def scoped_snapshot(view, reg, deps, changed, bids, eids, wide=False, trusted_archives=(),
                    historical_evidence=None, historical_builds=(), evidence_fields=None,
                    trusted_frozen_sha256=None, shared_state=None, trusted_receipt_index=()):
    from evidence_lifecycle import retired
    retired_ids = retired(view, reg)
    selected_retired = {e: retired_ids[e] for e in eids if e in retired_ids}
    selected = subset(reg, bids, eids, wide)
    unavailable_evidence, unavailable_inventories = set(), set()
    from coverage_evidence import UnavailableEvidence
    # Missing unchanged proof retains history only. Corruption, changed/new
    # definitions, original mappings and validation promotions remain strict.
    available_cache = shared_state.setdefault("available_objects", {}) if shared_state is not None else {}
    def available(name):
        raw = view.raw(name)
        ref = identity(raw)
        if ref:
            cached = available_cache.get(ref)
            if cached is not None:
                return cached
            try:
                view.reader.resolver.find(*ref)
                available_cache[ref] = True
            except UnavailableEvidence:
                available_cache[ref] = False
                return False
        return True
    view.prefetch_oids((ev['record'] for ev in selected['evidence']), include_sha=True)
    for ev in selected['evidence']:
        if view.sha(ev['record']) != ev['sha256']:
            raise ValueError('evidence record hash mismatch: ' + ev['id'])
        if ev['id'] not in selected_retired and not available(ev['record']):
            if (historical_evidence or {}).get(ev['id']) != ev:
                raise UnavailableEvidence('New or changed evidence requires its original payload: ' + ev['id'])
            unavailable_evidence.add(ev['id'])
    for build in selected['builds']:
        if view.sha(build['inventory']) != build['inventory_sha256']:
            raise ValueError('Inventory reference hash mismatch: ' + build['id'])
        if not available(build['inventory']):
            if build['id'] not in historical_builds:
                raise UnavailableEvidence('New or changed original mapping requires its inventory: ' + build['id'])
            unavailable_inventories.add(build['id'])
    roots = set(source_index.SOURCE_ROOTS)
    source_names = {n for n in view.entries
                    if (n.partition('/')[0] in roots or '/' not in n) and source_index.in_scope(n)}
    names = set(source_names)
    names.update(
        n
        for n in (*CONTROL_FILES, REGISTER, REVIEWS, BASELINE, ".evidence-store.json")
        if n in view.entries
    )
    docs = {p for b in reg["behaviors"] for p in b["documents"]}
    names.update(docs)
    names.update(changed & set(view.entries))
    for e in selected["evidence"]:
        names.add(e["record"])
        paths = dependency_paths(e, deps[e["id"]])
        names.update(paths & view.entries.keys() if e['id'] in set(selected_retired) | unavailable_evidence else paths)
    for b in selected["builds"]:
        names.add(b["inventory"])
    for b in selected["behaviors"]:
        for role in ROLES:
            names.update(b.get(role, []))
    for recovered in selected["recovered_ranges"]:
        names.add(recovered["document"])
    for r in selected["classifications"]:
        names.update(r["documents"])
    for t in selected["dispatch_tables"]:
        names.add(t["document"])
    for s in selected["scenarios"]:
        names.update(s["tests"])
    refs = []
    unavailable_applicability = []
    for ref in reg.get("evidence_applicability", []) if wide or bids else []:
        from coverage_evidence import UnavailableEvidence
        if view.sha(ref['record']) != ref['sha256']:
            raise ValueError('Applicability report reference hash mismatch')
        try:
            data = view.value(ref["record"])
        except UnavailableEvidence:
            if ref['record'] in changed:
                raise  # A newly introduced preservation claim needs its proof.
            unavailable_applicability.append(ref['id'])
            continue  # No applicability credit; stale execution stays pending.
        if wide or data["behavior"] in bids:
            refs.append(ref)
            names.add(ref["record"])
            names.update(n for n in strings(data) if n in view.entries)
    selected["evidence_applicability"] = refs
    receipt_cache = shared_state.setdefault("receipt_cache", {}) if shared_state is not None else None
    receipt_files = sorted(n for n in view.entries if n.startswith(RECEIPTS) and n.endswith(".jsonl"))
    if trusted_receipt_index:
        view.prefetch_oids(receipt_path(item["sha256"]) for item in trusted_receipt_index)
    journal, paths = read_journal(view.payload, trusted_archives=trusted_archives,
                                  raw_bytes=view.raw, trusted_frozen_sha256=trusted_frozen_sha256,
                                  trusted_receipt_index=trusted_receipt_index,
                                  receipt_cache=receipt_cache, receipt_files=receipt_files,
                                  raw_sha=view.raw_sha)
    unindexed = {n for n in changed & view.entries.keys()
                 if (n == FROZEN or n.startswith(RECEIPTS)) and n not in paths}
    if unindexed:
        raise ValueError('Unindexed change-review file: ' + min(unindexed))
    names.update(paths)
    for ref in reg.get("register_imports", []):
        names.add(ref["path"])
    raw_reg = json.loads(view.payload(REGISTER))
    for shard in raw_reg.get("register_shards", []):
        names.add(shard["path"])
    if "code_index" in reg:
        names.add(reg["code_index"]["path"])
    if INDEX in reg:
        names.add(reg[INDEX]["path"])
    names = {canonical_path(n) for n in names}
    missing = {
        n for n in names - view.entries.keys()
        if view.virtual(n) is None
        and (view.resolve_alias(n) is None or view.resolve_alias(n) not in view.entries)
    }
    if missing:
        raise ValueError("Missing scoped input: " + min(missing))

    def snapshot_file(name):
        name = canonical_path(name)
        actual = view.resolve_alias(name) or name
        if name not in names or (not view.revision and not view.staged and actual not in view._skip_worktree
                                and not view.working_path(actual).is_file() and view.virtual(name) is None):
            raise ValueError("Missing scoped input: " + name)
        return name

    with shared_cache(view.root), tempfile.TemporaryDirectory(prefix="coverage-scoped-") as temporary:
        target = Path(temporary)
        # The resolver needs the exact view's archive manifest. Source and
        # report reads go directly to the selected Git blobs or working files.
        manifest = ".evidence-store.json"
        if manifest in names:
            (target / manifest).write_bytes(view.raw(manifest))
        # Prefetch non-pointer source blobs in parallel before audit() so
        # Reader.digest() hits precomputed hashes in O(1).
        if shared_state is None or "census" not in shared_state:
            prefetch_all = set(source_names)
            prefetch_all.update(docs)
            for b in reg["behaviors"]:
                for role in ROLES:
                    prefetch_all.update(b.get(role, []))
            view.prefetch_oids(prefetch_all, include_sha=True)
        verified_objects = shared_state.setdefault("verified_objects", set()) if shared_state is not None else None
        with Reader(target, memoize=True, read_snapshot=view.raw,
                    verified_objects=verified_objects,
                    snapshot_digest=view.non_pointer_sha) as reader:
            observed = {}
            report = audit(target, selected, recorded_sources=observed, reader=reader,
                           retired_evidence=selected_retired, unavailable_evidence=unavailable_evidence,
                           unavailable_inventories=unavailable_inventories, file_lookup=snapshot_file,
                           evidence_fields=evidence_fields)
            if unavailable_applicability:
                report['findings']['unavailable_applicability'] = sorted(unavailable_applicability)
                report['warnings'].append('Historical applicability payloads unavailable; no preservation credit granted for those reviews.')
            if report["errors"]:
                raise ValueError(
                    "Affected coverage audit failed: " + "; ".join(report["errors"])
                )
            sorted_sources = sorted(source_names)
            if "code_index" not in reg:
                raise ValueError("Coverage gate requires a pinned code_index")
            ref = reg["code_index"]
            reuse_census = (
                shared_state is not None
                and "census" in shared_state
                and shared_state["code_index_ref"] == ref
                and shared_state["behaviors_raw"] == reg["behaviors"]
                and shared_state["sorted_sources"] == sorted_sources
                and shared_state.get("aliases") == view.aliases
                and not (changed & source_names)
                and all(shared_state["before_entries"].get(p) == view.entries.get(p) for p in sorted_sources)
            )
            if reuse_census:
                if reader.digest(ref["path"]) != ref["sha256"]:
                    raise ValueError("Source index hash mismatch")
                census = shared_state["census"]
            else:
                if shared_state is not None and "census_shas" in shared_state:
                    prior_shas = shared_state["census_shas"]
                    before_entries = shared_state["before_entries"]
                    need_hash = [
                        p for p in sorted_sources
                        if p in changed or p not in prior_shas or before_entries.get(p) != view.entries.get(p)
                    ]
                    view.prefetch_oids(need_hash, include_sha=True)
                    census_sha = lambda p: (
                        prior_shas[p]
                        if p not in changed and p in prior_shas and before_entries.get(p) == view.entries.get(p)
                        else view.raw_sha(p)
                    )
                else:
                    prefetch_all = set(sorted_sources)
                    prefetch_all.update(docs)
                    for b in reg["behaviors"]:
                        for role in ROLES:
                            prefetch_all.update(b.get(role, []))
                    view.prefetch_oids(prefetch_all, include_sha=True)
                    census_sha = view.raw_sha
                census = source_index.index_paths(sorted_sources, reg, census_sha, aliases=view.aliases)
                catalog = reader.json(ref["path"])
                if reader.digest(ref["path"]) != ref["sha256"]:
                    raise ValueError("Source index hash mismatch")
                indexed = {r["path"]: r for r in catalog["files"]}
                actual = {r["path"]: r for r in census["files"]}
                if indexed != actual:
                    raise ValueError("Reconcile source census drift before checking")
                for key in ("schema", "roots", "suffixes", "build_names", "build_suffixes"):
                    if catalog.get(key) != census.get(key):
                        raise ValueError("Source census scope differs: " + key)
                if shared_state is not None and "census" not in shared_state:
                    shared_state["census"] = census
                    shared_state["code_index_ref"] = ref
                    shared_state["behaviors_raw"] = reg["behaviors"]
                    shared_state["sorted_sources"] = sorted_sources
                    shared_state["census_shas"] = {r["path"]: r["sha256"] for r in census["files"]}
                    shared_state["before_entries"] = view.entries
                    shared_state["aliases"] = view.aliases
            for ref in reg.get("register_imports", []):
                if reader.digest(ref["path"]) != ref["sha256"]:
                    raise ValueError("Reconcile focused-register drift: " + ref["path"])
            sources = {
                r["path"]: dict(r, references=list(r["references"]))
                for r in census["files"]
            }
            extra_source_names = sorted(
                (docs | changed | set(CONTROL_FILES))
                & set(view.entries) - paths - {BASELINE}
            )
            view.prefetch_oids(
                (n for n in extra_source_names if n not in sources and n not in changed),
                include_sha=True,
            )
            for n in extra_source_names:
                if n not in sources:
                    sources[n] = dict(
                        path=n,
                        sha256=(reader.digest(n) if n in changed else view.sha(n)),
                        role="control" if n in CONTROL_FILES else "research",
                        references=[],
                    )
            for b in reg["behaviors"]:
                for n in b["documents"]:
                    sources[n]["references"].append(
                        dict(behavior=b["id"], role="documents")
                    )
            if changed:
                # Evidence provenance supplies impact links, not invented semantic
                # implementation mappings in the authored source census.
                linked = {e["id"]: set() for e in reg["evidence"]}
                for b in reg["behaviors"]:
                    for eid in b["evidence"]:
                        linked[eid].add(b["id"])
                for e in reg["evidence"]:
                    for n in dependency_paths(e, deps[e["id"]]) & changed:
                        if n in sources:
                            for bid in sorted(linked[e["id"]]):
                                ref = dict(behavior=bid, role="evidence_dependency")
                                if ref not in sources[n]["references"]:
                                    sources[n]["references"].append(ref)
            for n, row in sources.items():
                actual = view.resolve_alias(n) or canonical_path(n)
                mode = view.entries[actual][0].decode()
                if n in changed and not view.revision and not view.staged:
                    mode = (
                        "100755" if (view.root / actual).stat().st_mode & 0o111 else "100644"
                    )
                row["git_mode"] = mode
            builds = {b["id"]: b for b in reg["builds"]}
            evidence = {e["id"]: e for e in reg["evidence"]}
            behaviors = {}
            scenarios = {}
            for scenario in reg["scenarios"]:
                for bid in scenario["behaviors"]:
                    scenarios.setdefault(bid, []).append(scenario)
            recompute = []
            if shared_state is not None and "behaviors" in shared_state and not wide:
                prior_behaviors = shared_state["behaviors"]
                prior_scenarios = shared_state["scenarios"]
                prior_evidence = shared_state["evidence"]
                changed_eids = {
                    eid for eid in set(prior_evidence) | set(evidence)
                    if prior_evidence.get(eid) != evidence.get(eid)
                }
                for b in reg["behaviors"]:
                    bid = b["id"]
                    prev = prior_behaviors.get(bid)
                    if (
                        prev is not None
                        and bid not in bids
                        and prev["record"] == b
                        and prior_scenarios.get(bid, []) == scenarios.get(bid, [])
                        and not any(e in changed_eids for e in b["evidence"])
                        and not any(canonical_path(p) in changed for role in ROLES for p in b.get(role, []))
                    ):
                        behaviors[bid] = prev
                    else:
                        recompute.append(b)
            else:
                recompute = reg["behaviors"]
            if recompute:
                needed_paths = {p for b in recompute for role in ROLES for p in b.get(role, [])}
                view.prefetch_oids(needed_paths, include_sha=True)
                path_sha = {p: view.sha(p) for p in needed_paths}
                for b in recompute:
                    # Keep exact fingerprints even for accounting-only changes.
                    contract_paths = {p for role in ROLES for p in b.get(role, [])}
                    fingerprints = {p: path_sha[p] for p in contract_paths}
                    contract = dict(
                        behavior=b,
                        sources=fingerprints,
                        builds=[
                            builds[k] for k in sorted({r["build"] for r in b["original"]})
                        ],
                        evidence=sorted(
                            (evidence[e] for e in b["evidence"]), key=lambda e: e["id"]
                        ),
                        scenarios=sorted(
                            scenarios.get(b["id"], []),
                            key=lambda s: s["id"],
                        ),
                    )
                    behaviors[b["id"]] = dict(sha256=digest(contract), record=b)
            if shared_state is not None and "behaviors" not in shared_state:
                shared_state["behaviors"] = behaviors
                shared_state["scenarios"] = scenarios
                shared_state["evidence"] = evidence
            artifacts = {
                n: (reader.digest(n) if n in changed else view.sha(n))
                for n in names
                if n.startswith("research/")
                and n.endswith(".json")
                and n not in paths | {BASELINE}
            }
            result = dict(
                schema=1,
                scope="Fresh affected-claim accounting; unrelated evidence is not audited.",
                sources=sources,
                behaviors=behaviors,
                evidence=evidence,
                evidence_keys={
                    e["id"]: list(deps[e["id"]]["paths"]) for e in reg["evidence"]
                },
                evidence_sources={
                    e["id"]: (
                        bound_sources(e, observed[e["id"]])
                        if e["id"] in observed
                        else {}
                    )
                    for e in reg["evidence"]
                },
                evidence_id_imports=reg.get("evidence_id_imports", []),
                inventories={
                    b["inventory"]: b["inventory_sha256"] for b in reg["builds"]
                },
                research_artifacts=artifacts,
                builds={b["id"]: b["source_sha256"] for b in reg["builds"]},
                historical_reviews=journal["reviews"],
                review_storage=storage(journal),
                claim_bindings_required=reg.get("claim_bindings_required", False),
                evidence_applicability=reg.get("evidence_applicability", []),
            )
            # Preserve all original inventory identities even when their builds
            # are outside this semantic audit. Changed inventory bytes are read.
            for b in reg["builds"]:
                result["research_artifacts"][b["inventory"]] = view.sha(b["inventory"])
    report["findings"]["sources_without_behavior_links"] = [
        r["path"] for r in census["files"] if not r["references"]
    ]
    stale_cache = shared_state.setdefault("stale_gap_cache", {}) if shared_state is not None else None
    result["gaps"] = gap_items(report, stale_cache=stale_cache)
    report["checked_evidence"] = sorted(eids)
    report["checked_scope"] = dict(
        behaviors=sorted(bids),
        accounting_only_behaviors=sorted(
            b["id"] for b in reg["behaviors"] if b["id"] not in bids
            and any(canonical_path(n) in changed for n in b["documents"])
        ),
        evidence=sorted(eids),
        changed_paths=sorted(changed),
        full_corpus=False,
    )
    return result, report, journal


def _capture(root, base, staged=False, *, verified_objects=None):
    before = View(
        root,
        git(root, "rev-parse", "--verify", "--end-of-options", base + "^{commit}")
        .decode()
        .strip(),
    )
    after = View(root, staged=staged)
    if staged:
        # Both views address blobs in this repository by immutable object ID.
        after.cache = before.cache
        after._oid_sha = before._oid_sha
        after._oid_raw_sha = before._oid_raw_sha
        after._oid_manifests = before._oid_manifests
    try:
        original_changes = git(
            root,
            "diff",
            "--cached" if staged else "--no-ext-diff",
            "--name-only",
            before.revision,
            "--",
            "original/",
        ).strip()
        if original_changes:
            raise ValueError("Immutable original inputs changed")
        if BASELINE not in before.entries:
            raise ValueError("Base predates gate baseline; bootstrap is required")
        old = before.value(REGISTER)
        new = after.value(REGISTER)
        from evidence_lifecycle import POLICY, validate_policy
        if POLICY in after.entries:
            validate_policy(after.value(POLICY))
        if "tools/index-retirements.json" in before.entries or "tools/index-retirements.json" in after.entries:
            from index_retirement import check_changes
            check_changes(before, after)
        if "tools/artifact-retirements.json" in before.entries or "tools/artifact-retirements.json" in after.entries:
            from artifact_retirement import check_changes as check_artifact_changes
            check_artifact_changes(before, after)
        from evidence_lifecycle import retired, check_history
        old_retired, new_retired = retired(before, old), retired(after, new)
        check_history(old_retired, new_retired)
        # A retirement declaration is reviewed while its original payload is
        # still available. A new definition cannot acquire retired status.
        old_evidence = {e['id']: e for e in old['evidence']}
        new_evidence = {e['id']: e for e in new['evidence']}
        for eid in new_retired.keys() - old_retired.keys():
            if eid not in old_evidence or old_evidence[eid] != new_evidence.get(eid):
                raise ValueError('Retirement requires an unchanged accepted evidence definition: ' + eid)
            dependency(old_evidence[eid], before)
            row = new_retired[eid]
            from evidence_lifecycle import verify_clock
            verify_clock(root, row, after.value(POLICY))
            subprocess.run(['git', '-C', str(root), 'merge-base', '--is-ancestor',
                            row['integration_commit'], 'master'], check=True)
        olddeps = dependencies(before, old)
        newdeps = dependencies(after, new, old, olddeps)
        changed, bids, eids = affected(before, after, old, new, olddeps, newdeps)
        metadata = (
            "builds",
            "classifications",
            "api_bindings",
            "dispatch_tables",
            "recovered_ranges",
            "evidence_applicability",
            "implementation_reviews",
            "implementation_review_history",
            "claim_bindings_required",
            "evidence_id_imports",
        )
        wide = any(old.get(k) != new.get(k) for k in metadata)
        if wide:
            eids.update(e["id"] for r in (old, new) for e in r["evidence"])
        before_reviews = before.value(REVIEWS)
        trusted_archives = before_reviews.get('archives', [])
        trusted_frozen = before_reviews.get('frozen_sha256')
        trusted_receipts = before_reviews.get('receipt_index', ())
        old_builds = {b['id']: b for b in old['builds']}
        old_behaviors = {b['id']: b for b in old['behaviors']}
        historical_builds = {b['id'] for b in new['builds'] if old_builds.get(b['id']) == b}
        if wide:
            historical_builds.clear()
        for b in new['behaviors']:
            if old_behaviors.get(b['id'], {}).get('original') != b['original']:
                historical_builds.difference_update(r['build'] for r in b['original'])
        # Share parsed fields by verified payload SHA only within this capture.
        # Both audits still verify the payload and evaluate it against their own sources.
        evidence_fields = {}
        shared_state = {}
        if verified_objects is not None:
            shared_state["verified_objects"] = verified_objects
        first, _, _ = scoped_snapshot(before, old, olddeps, changed, bids, eids, wide, trusted_archives,
                                      old_evidence, historical_builds, evidence_fields, trusted_frozen,
                                      shared_state=shared_state, trusted_receipt_index=trusted_receipts)
        second, report, journal = scoped_snapshot(
            after, new, newdeps, changed, bids, eids, wide, trusted_archives,
            old_evidence, historical_builds, evidence_fields, trusted_frozen,
            shared_state=shared_state, trusted_receipt_index=trusted_receipts
        )
        report['checked_scope']['historical_review_archives'] = 'Unchanged accepted references checked; supporting shard payloads not reopened.'
        return first, second, report, journal, before.revision
    finally:
        before.close()
        after.close()


def encode_index(rows):
    path_sets = {}
    compact = {}
    for eid, row in rows.items():
        key = digest(row["paths"])
        path_sets.setdefault(key, list(row["paths"]))
        compact[eid] = dict(
            definition_sha256=row["definition_sha256"], path_set=key
        )
    paths = sorted({n for row in rows.values() for n in row["paths"]})
    ids = {n: i for i, n in enumerate(paths)}
    encoded_sets = {
        sha: [ids[n] for n in names] for sha, names in path_sets.items()
    }
    body = (
        json.dumps(
            dict(
                schema=3,
                scope="Provenance dependency paths only; original source hashes are verified in consumed reports, never cached validation.",
                evidence=compact,
                paths=paths,
                path_sets=encoded_sets,
            ),
            sort_keys=True,
            separators=(",", ":"),
        )
        + "\n"
    ).encode()
    return body


def _write_index(root, rebuild=False):
    view = View(root)
    try:
        reg = view.value(REGISTER)
        prior = (
            None
            if rebuild or INDEX not in reg
            else decode_index(view.value(reg[INDEX]["path"]))
        )
        rows = {
            e["id"]: (
                prior[e["id"]]
                if prior
                and prior.get(e["id"], {}).get("definition_sha256") == digest(e)
                else (_dependency_or_unavailable(e, view) if rebuild else dependency(e, view))
            )
            for e in reg["evidence"]
        }
        body = encode_index(rows)
        sha = hashlib.sha256(body).hexdigest()
        name = "research/runtime/coverage/evidence-dependencies-" + sha + ".json"
        if name not in view.entries:
            write_report(root, name, body)
        from coverage_register import update_register_metadata
        update_register_metadata(root, {INDEX: dict(path=name, sha256=sha)}, path=REGISTER)
        return name
    finally:
        view.close()


def capture(root, base, staged=False, *, verified_objects=None):
    from evidence_local import local_evidence

    from verification_budget import workers

    with workers(root, snapshot=True), local_evidence(root, verify_archives=False):
        return _capture(root, base, staged, verified_objects=verified_objects)


def enabled(root, staged=False):
    try:
        body = (
            git(root, "show", ":" + REGISTER)
            if staged
            else (Path(root) / REGISTER).read_bytes()
        )
        return INDEX in json.loads(body)
    except (OSError, ValueError, subprocess.CalledProcessError):
        return False


def write_index(root, rebuild=False):
    from evidence_local import local_evidence

    from verification_budget import workers

    with workers(root, snapshot=True), local_evidence(root, verify_archives=False):
        return _write_index(root, rebuild=rebuild)
