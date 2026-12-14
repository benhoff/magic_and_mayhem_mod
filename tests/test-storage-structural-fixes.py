#!/usr/bin/env python3
"""Focused tests for structural storage fixes: CoW prune, artifact retirement, provenance/orphan GC, sync-clocks, task-retention manifests, and reflink helpers."""
from contextlib import closing
from datetime import datetime, timedelta, timezone
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

import artifact_retirement as ar
import btrfs_storage as bs
from coverage_evidence import Store, clean, pending_path, write_report
from coverage_scoped import capture
import evidence_lifecycle as lifecycle
from retention_review import review as lifecycle_review
import task_retention as tr

spec = importlib.util.spec_from_file_location('lifecycle_scoped_struct', ROOT / 'tests/test-scoped-coverage.py')
fixtures = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixtures)


class StorageStructuralFixes(unittest.TestCase):
    def setUp(self):
        self.f = fixtures.Scoped()
        self.f.setUp()
        self.addCleanup(self.f.doCleanups)
        self.root = self.f.root
        self.f.f.json(lifecycle.POLICY, dict(schema=1, review_days=14,
            maximum_evidence_bytes=1024**2, finish_backups=False))
        self.f.f.write('.gitignore', '/working/\n')
        self.f.f.json('.evidence-store.json', dict(schema=1, archives=[]))
        body = (self.root / 'research/record.json').read_bytes()
        write_report(self.root, 'research/runtime/proof.json', body)
        self.f.f.register['evidence'][0]['record'] = 'research/runtime/proof.json'
        self.f.update()
        from coverage_scoped import write_index
        write_index(self.root)
        self.f.f.register = json.loads((self.root / 'research/runtime/coverage/register.json').read_bytes())
        self.f.git('add', '.')
        self.f.git('commit', '-qm', 'base fixture')
        self.base_commit = self.f.git('rev-parse', 'HEAD')
        self.start = datetime(2026, 1, 1, tzinfo=timezone.utc)
        with patch.object(lifecycle, 'now', return_value=self.start):
            lifecycle.integrated(self.root, [self.base_commit])

    def test_provenance_recorded_without_changing_pending_store_schema(self):
        data = b'supporting capture payload bytes'
        sha = write_report(self.root, 'research/runtime/cap01.bin', data)
        source = pending_path(self.root)
        with closing(Store(source, readonly=True)) as store:
            tables = {r[0] for r in store.db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            self.assertEqual(tables, {'objects', 'chunks', 'versions', 'metadata'})
        prov = ar.read_provenance(source)
        self.assertIn(sha, prov)
        self.assertEqual(prov[sha][1], 'write_report')
        self.assertEqual(prov[sha][2], 'research/runtime/cap01.bin')

        # Also test clean() filter provenance recording
        raw = b'uncommitted draft binary from git clean'
        out = io.BytesIO()
        clean(self.root, 'research/runtime/draft.bin', io.BytesIO(raw), out)
        draft_sha = hashlib.sha256(raw).hexdigest()
        prov2 = ar.read_provenance(source)
        self.assertIn(draft_sha, prov2)
        self.assertEqual(prov2[draft_sha][1], 'git_clean')

    def test_supporting_artifact_retirement_and_prune(self):
        data = b'raw supporting capture data for expiry' * 10
        sha = write_report(self.root, 'research/runtime/support-cap.bin', data)
        self.f.git('add', 'research/runtime/support-cap.bin')
        self.f.git('commit', '-qm', 'add supporting capture')
        commit = self.f.git('rev-parse', 'HEAD')
        lifecycle.acceptance(
            self.root, commit, self.f.git('rev-parse', 'HEAD^{tree}'), self.base_commit,
            [], 'fixture', [dict(path='research/runtime/support-cap.bin', sha256=sha, size=len(data))],
        )
        with patch.object(lifecycle, 'now', return_value=self.start):
            lifecycle.integrated(self.root, [commit])

        later = self.start + timedelta(days=15)
        with patch.object(ar, 'now', return_value=later), patch('retention_review.now', return_value=later):
            plan = ar.prepare(self.root, 'test-owner', 'elapsed support capture', 'all consumers discharged', export=True)
            self.assertEqual(plan['selected'], 1)
            self.f.update()
            capture(self.root, 'HEAD')
            self.f.git('add', ar.JOURNAL, 'research')
            capture(self.root, 'HEAD', staged=True)
            self.f.git('commit', '-qm', 'declare supporting artifact retirement')

            # Review classifies it as artifact_retirement_declared
            rev = lifecycle_review(self.root, limit=5)
            self.assertEqual(rev['evidence']['objects'].get('artifact_retirement_declared'), 1)

            # Preview does not mutate; execute prunes and preserves register proof
            source = pending_path(self.root)
            before_bytes = source.read_bytes()
            prev = ar.prune(self.root, plan['batch'], execute=False)
            self.assertEqual(prev[0]['selected'], 1)
            self.assertFalse(prev[0]['deletion_performed'])
            self.assertEqual(source.read_bytes(), before_bytes)

            done = ar.prune(self.root, plan['batch'], execute=True)
            self.assertTrue(done[0]['deletion_performed'], done)
            self.assertEqual(done[0]['retired'], [sha])
            with closing(Store(source, readonly=True)) as store:
                self.assertFalse(store.has(sha))
                self.assertTrue(store.has(self.f.f.register['evidence'][0]['sha256']))
                store.verify()

            # Deleting journal violates append-only gate check
            (self.root / ar.JOURNAL).unlink()
            with self.assertRaisesRegex(ValueError, 'append-only'):
                capture(self.root, 'HEAD')

    def test_orphan_gc_respects_reachability_and_provenance_age(self):
        source = pending_path(self.root)
        # 1) Insert an aged orphan (with provenance)
        aged_data = b'aged orphaned draft payload'
        aged_time = self.start
        with patch.object(ar, 'now', return_value=aged_time):
            out = io.BytesIO()
            clean(self.root, 'research/runtime/old-draft.bin', io.BytesIO(aged_data), out)
        aged_sha = hashlib.sha256(aged_data).hexdigest()

        # 2) Insert a recent orphan (within min_age_days=7)
        recent_data = b'recent uncommitted draft payload'
        recent_time = self.start + timedelta(days=10)
        with patch.object(ar, 'now', return_value=recent_time):
            out = io.BytesIO()
            clean(self.root, 'research/runtime/new-draft.bin', io.BytesIO(recent_data), out)
        recent_sha = hashlib.sha256(recent_data).hexdigest()

        # 3) Insert a legacy pre-provenance orphan directly via Store.put
        legacy_data = b'legacy pre-provenance orphan'
        with closing(Store(source)) as store, store.db:
            legacy_sha = store.put(io.BytesIO(legacy_data), len(legacy_data))

        # 4) Insert an orphan referenced on an unmerged branch (MUST be held!)
        self.f.git('checkout', '-qb', 'feature-unmerged')
        branch_data = b'unmerged branch capture payload'
        branch_sha = write_report(self.root, 'research/runtime/branch-only.bin', branch_data)
        self.f.git('add', 'research/runtime/branch-only.bin')
        self.f.git('commit', '-qm', 'unmerged branch artifact')
        self.f.git('checkout', '-q', 'master')

        # Run GC at day 12 with min_age_days=7 (without include_untracked_age)
        check_time = self.start + timedelta(days=12)
        with patch.object(ar, 'now', return_value=check_time):
            preview = ar.gc_orphans(self.root, source, consumer_review='idle store verified',
                                    min_age_days=7, include_untracked_age=False, execute=False)
            self.assertEqual(preview['selected'], 1)
            self.assertEqual(preview['held_recent'], 1)
            self.assertEqual(preview['held_untracked_age'], 1)

            res = ar.gc_orphans(self.root, source, consumer_review='idle store verified',
                                min_age_days=7, include_untracked_age=False, execute=True)
            self.assertTrue(res['deletion_performed'])
            self.assertEqual(res['retired'], [aged_sha])
            with closing(Store(source, readonly=True)) as store:
                self.assertFalse(store.has(aged_sha))
                self.assertTrue(store.has(recent_sha))
                self.assertTrue(store.has(legacy_sha))
                self.assertTrue(store.has(branch_sha))
                self.assertTrue(store.has(self.f.f.register['evidence'][0]['sha256']))

            # Now with include_untracked_age=True, legacy orphan is pruned while recent & branch-only survive
            res2 = ar.gc_orphans(self.root, source, consumer_review='legacy orphans discharged',
                                 min_age_days=7, include_untracked_age=True, execute=True)
            self.assertEqual(res2['retired'], [legacy_sha])
            with closing(Store(source, readonly=True)) as store:
                self.assertFalse(store.has(legacy_sha))
                self.assertTrue(store.has(recent_sha))
                self.assertTrue(store.has(branch_sha))

    def test_sync_clocks_finds_and_records_unclocked_master_commits(self):
        # Create a second commit on master with acceptance but no integration clock
        (self.root / 'README.md').write_text('updated\n')
        self.f.git('add', 'README.md')
        self.f.git('commit', '-qm', 'unclocked master commit')
        c2 = self.f.git('rev-parse', 'HEAD')
        lifecycle.acceptance(self.root, c2, self.f.git('rev-parse', 'HEAD^{tree}'), self.base_commit,
                             [], 'prose', [])
        # Also record an unmerged acceptance (must NOT be clocked!)
        lifecycle.acceptance(self.root, '1' * 40, 'tree', c2, [], 'unmerged', [])

        preview = lifecycle.sync_clocks(self.root, execute=False)
        self.assertEqual(preview['unclocked_on_master'], [c2])
        self.assertFalse(preview['executed'])

        now_ts = self.start + timedelta(days=5)
        with patch.object(lifecycle, 'now', return_value=now_ts):
            done = lifecycle.sync_clocks(self.root, execute=True)
        self.assertTrue(done['executed'])
        self.assertEqual(list(done['recorded'].keys()), [c2])
        self.assertEqual(done['recorded'][c2], now_ts.isoformat())
        self.assertEqual(lifecycle.sync_clocks(self.root, execute=False)['unclocked_on_master'], [])

    def test_task_retention_manifest_and_review(self):
        base = self.root / 'working/task-retention'
        # 1) Manifested elapsed dir
        d1 = base / 'old-task'
        tr.write_manifest(d1, task='old-task', owner='owner1', purpose='old capture', commit=self.base_commit)
        (d1 / 'data.bin').write_bytes(b'x' * 8192)
        # 2) Manifested held dir
        d2 = base / 'held-task'
        hold_date = (self.start + timedelta(days=30)).isoformat()
        tr.write_manifest(d2, task='held-task', owner='owner2', purpose='regression witness',
                          commit=self.base_commit, hold_until=hold_date, budget_mib=50)
        (d2 / 'witness.bin').write_bytes(b'y' * 4096)
        # 3) Unmanifested old dir
        d3 = base / 'legacy-task'
        d3.mkdir(parents=True)
        f3 = d3 / 'legacy.bin'
        f3.write_bytes(b'z' * 16384)
        old_epoch = self.start.timestamp()
        os.utime(f3, (old_epoch, old_epoch))
        os.utime(d3, (old_epoch, old_epoch))

        later = self.start + timedelta(days=15)
        with patch('retention_review.now', return_value=later), patch.object(tr, 'now', return_value=later):
            rev = lifecycle_review(self.root, limit=10)
        tret = rev['task_retention']
        self.assertEqual(tret['entries'], 3)
        self.assertEqual(tret['counts'].get('elapsed'), 1)
        self.assertEqual(tret['counts'].get('held'), 1)
        self.assertEqual(tret['counts'].get('unmanifested_elapsed'), 1)
        names = {item['name'] for item in tret['largest_elapsed']}
        self.assertEqual(names, {'old-task', 'legacy-task'})

    def test_btrfs_storage_reflink_helpers(self):
        with tempfile.TemporaryDirectory(dir=self.root / 'working') as tmp:
            t = Path(tmp)
            src = t / 'src.bin'
            dst = t / 'dst.bin'
            payload = b'0123456789abcdef' * 4096
            src.write_bytes(payload)
            bs.reflink_copy(src, dst)
            self.assertEqual(dst.read_bytes(), payload)

            tree_src = t / 'tree_src'
            (tree_src / 'sub').mkdir(parents=True)
            (tree_src / 'sub/a.bin').write_bytes(payload)
            tree_dst = t / 'tree_dst'
            bs.reflink_copytree(tree_src, tree_dst)
            self.assertEqual((tree_dst / 'sub/a.bin').read_bytes(), payload)

            res = bs.enable_zstd_compression(tree_dst)
            self.assertIsInstance(res, bool)


if __name__ == '__main__':
    unittest.main()
