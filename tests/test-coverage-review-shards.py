"""Exercise lossless journal rollover with real SQLite pointer archives."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
from coverage_evidence import MAGIC, read_bytes
from coverage_bookkeeping import Workspace
from coverage_reviews import (
    FROZEN, REVIEWS, accepted_journal, compact_frozen_journal, encoded, freeze_journal, load_journal,
    preserve_storage, receipt_path, split_journal, store_receipts,
)
from integration_review import merge_review_journal


class Shards(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(); self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.env = patch.dict(os.environ, {}, clear=False); self.env.start(); self.addCleanup(self.env.stop)
        os.environ.pop('MM_EVIDENCE_DB', None)
        (self.root/'.evidence-store.json').write_text('{"schema":1,"archives":[]}\n')
        self.path = self.root/REVIEWS; self.path.parent.mkdir(parents=True)
    def seed(self, reviews, archives=None):
        self.path.write_text(json.dumps(dict(schema=1, archives=archives or [], reviews=reviews)))
    def test_rollover_preserves_existing_shards_and_every_receipt(self):
        reviews = [dict(id=str(i), reason='x'*300) for i in range(12)]
        self.seed(reviews[:6]); split_journal(self.root, 1100)
        previous = json.loads(self.path.read_bytes())['archives']
        pinned = {v['path']: (self.root/v['path']).read_bytes() for v in previous}
        current = json.loads(self.path.read_bytes()); current['reviews'] += reviews[6:]
        self.path.write_text(json.dumps(current)); split_journal(self.root, 1800)
        final = json.loads(self.path.read_bytes())
        self.assertEqual(final['archives'][:len(previous)], previous)
        self.assertEqual(load_journal(self.root)[0]['reviews'], reviews)
        self.assertLessEqual(self.path.stat().st_size, 1800)
        for entry in final['archives']:
            target = self.root/entry['path']
            self.assertTrue(target.read_bytes().startswith(MAGIC))
            self.assertEqual(hashlib.sha256(read_bytes(target, root=self.root)).hexdigest(), entry['sha256'])
        for name, data in pinned.items(): self.assertEqual((self.root/name).read_bytes(), data)
        before = self.path.read_bytes(); split_journal(self.root, 1800)
        self.assertEqual(self.path.read_bytes(), before)
    def test_oversized_receipt_refuses_before_mutation(self):
        self.seed([dict(id='large', reason='x'*5000)])
        before = self.path.read_bytes()
        with self.assertRaisesRegex(ValueError, 'One review'): split_journal(self.root, 1000)
        self.assertEqual(self.path.read_bytes(), before)
        self.assertFalse((self.root/'working/coverage/evidence-pending.sqlite3').exists())
    def test_corrupt_old_shard_refuses_before_mutation(self):
        self.seed([dict(id=str(i), reason='x'*300) for i in range(6)])
        split_journal(self.root, 1100)
        before = self.path.read_bytes(); entry = json.loads(before)['archives'][0]
        (self.root/entry['path']).write_text('{}')
        with self.assertRaisesRegex(ValueError, 'hash mismatch'): split_journal(self.root, 1800)
        self.assertEqual(self.path.read_bytes(), before)

    def test_freeze_and_export_preserve_body_bytes_and_order(self):
        old = [{'id': 'old'}]
        self.seed(old)
        previous = self.path.read_bytes()
        freeze_journal(self.root)
        self.assertEqual((self.root/FROZEN).read_bytes(), previous)
        self.assertEqual(load_journal(self.root)[0]['reviews'], old)
        workspace = Workspace(self.root, self.root/'working/bookkeeping.sqlite3')
        self.addCleanup(workspace.close)
        pending = dict(id='new', reason='example',
                       validation=dict(status='pending', reason='example', evidence=[]))
        with workspace.locked():
            workspace.insert(pending)
            self.assertEqual(workspace.export(), ['new'])
            self.assertEqual(workspace.export(), [])
        journal, paths = load_journal(self.root)
        self.assertEqual(journal['reviews'], [*old, pending])
        entry, = journal['receipt_index']
        name = receipt_path(entry['sha256'])
        self.assertIn(name, paths)
        self.assertEqual((self.root/name).read_bytes(), encoded(pending))
        (self.root/name).write_bytes(encoded(dict(pending, reason='changed')))
        with self.assertRaisesRegex(ValueError, 'receipt hash mismatch'):
            load_journal(self.root)

    def test_cross_format_merge_preserves_order_and_reports_collisions(self):
        self.seed([{'id': 'old'}])
        base = self.path.read_bytes()
        freeze_journal(self.root)
        current = json.loads(self.path.read_bytes())
        current['receipt_index'] = store_receipts(self.root, [{'id': 'ours'}])
        previous = dict(current)
        incoming = json.loads(base)
        incoming['reviews'].append({'id': 'incoming'})
        merged, rows = merge_review_journal(self.root, [base, encoded(current), encoded(incoming)])
        self.assertEqual(rows, [{'id': 'incoming'}])
        store_receipts(self.root, rows)
        self.path.write_bytes(merged)
        journal, _ = load_journal(self.root)
        self.assertEqual([row['id'] for row in journal['reviews']], ['old', 'ours', 'incoming'])
        preserve_storage(previous, journal)
        with self.assertRaisesRegex(ValueError, 'index removed, rewritten or reordered'):
            preserve_storage(previous, dict(journal, receipt_index=journal['receipt_index'][::-1]))
        incoming['reviews'].append({'id': 'ours', 'reason': 'different'})
        with self.assertRaisesRegex(ValueError, 'Conflicting keyed addition'):
            merge_review_journal(self.root, [base, encoded(current), encoded(incoming)])

    def test_opaque_trusted_frozen_and_sqlite_pointer_compaction(self):
        old = [{'id': 'old-1', 'reason': 'historic'}, {'id': 'old-2', 'reason': 'historic-2'}]
        self.seed(old)
        freeze_journal(self.root)
        frozen_sha = json.loads(self.path.read_bytes())['frozen_sha256']
        current = json.loads(self.path.read_bytes())
        current['receipt_index'] = store_receipts(self.root, [{'id': 'active-1'}])
        self.path.write_bytes(encoded(current))
        # Opaque trusted frozen journal verifies identity without loading frozen reviews.
        opaque, paths = load_journal(self.root, trusted_frozen_sha256=frozen_sha)
        self.assertEqual([r['id'] for r in opaque['reviews']], ['active-1'])
        self.assertIn(FROZEN, paths)
        # Compacting frozen journal to a SQLite pointer preserves full lossless reads and opaque checks.
        result = compact_frozen_journal(self.root)
        self.assertFalse(result['already_compact'])
        self.assertTrue((self.root/FROZEN).read_bytes().startswith(MAGIC))
        full, _ = load_journal(self.root)
        self.assertEqual([r['id'] for r in full['reviews']], ['old-1', 'old-2', 'active-1'])
        opaque2, _ = load_journal(self.root, trusted_frozen_sha256=frozen_sha)
        self.assertEqual([r['id'] for r in opaque2['reviews']], ['active-1'])
        # Tampering with the pointer fails even in opaque mode.
        (self.root/FROZEN).write_bytes(b'corrupted')
        with self.assertRaisesRegex(ValueError, 'identity changed'):
            load_journal(self.root, trusted_frozen_sha256=frozen_sha)

    def test_accepted_journal_reads_indexed_head_in_one_batch(self):
        import subprocess
        # Non-git directory returns empty metadata safely.
        self.assertEqual(accepted_journal(self.root), {'reviews': [], 'archives': []})
        subprocess.run(['git', '-C', str(self.root), 'init', '-q'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'config', 'user.name', 'Test'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'config', 'user.email', 'test@example.com'], check=True)
        # Unborn HEAD returns empty metadata safely.
        self.assertEqual(accepted_journal(self.root), {'reviews': [], 'archives': []})
        self.seed([{'id': 'historic-1'}])
        freeze_journal(self.root)
        current = json.loads(self.path.read_bytes())
        current['receipt_index'] = store_receipts(self.root, [{'id': 'rec-1'}, {'id': 'rec-2'}])
        self.path.write_bytes(encoded(current))
        subprocess.run(['git', '-C', str(self.root), 'add', '.'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'commit', '-qm', 'indexed'], check=True)
        # Accepted metadata reads HEAD receipts without touching working-tree edits.
        self.path.write_bytes(b'broken working tree')
        accepted = accepted_journal(self.root)
        self.assertEqual([r['id'] for r in accepted['reviews']], ['rec-1', 'rec-2'])
        self.assertEqual(accepted['frozen_sha256'], current['frozen_sha256'])

    def test_directory_receipt_mode_avoids_change_reviews_churn(self):
        import subprocess
        from coverage_reviews import enable_directory_mode, storage
        subprocess.run(['git', '-C', str(self.root), 'init', '-q'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'config', 'user.name', 'Test'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'config', 'user.email', 'test@example.invalid'], check=True)
        self.seed([{'id': 'historic-1'}])
        freeze_journal(self.root)
        enable_directory_mode(self.root)
        before_bytes = self.path.read_bytes()
        # Adding content-addressed receipt files does not touch change-reviews.json.
        store_receipts(self.root, [{'id': 'dir-a'}])
        self.assertEqual(self.path.read_bytes(), before_bytes)
        subprocess.run(['git', '-C', str(self.root), 'add', '.'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'commit', '-qm', 'dir-a'], check=True)
        acc = accepted_journal(self.root)
        self.assertEqual([r['id'] for r in acc['reviews']], ['dir-a'])
        # Appending another receipt preserves storage without touching change-reviews.json.
        store_receipts(self.root, [{'id': 'dir-b'}])
        loaded, _ = load_journal(self.root, trusted_frozen_sha256=acc['frozen_sha256'])
        self.assertEqual({r['id'] for r in loaded['reviews']}, {'dir-a', 'dir-b'})
        preserve_storage(storage(acc), storage(loaded))
        # Removing an accepted directory receipt must fail preserve_storage.
        first_sha = acc['_directory_receipts'][0]
        (self.root / receipt_path(first_sha)).unlink()
        broken, _ = load_journal(self.root, trusted_frozen_sha256=acc['frozen_sha256'])
        with self.assertRaisesRegex(ValueError, 'directory review receipt'):
            preserve_storage(storage(acc), storage(broken))

    def test_opaque_trusted_receipt_index_verifies_hash_and_rejects_tampering(self):
        import subprocess
        from coverage_reviews import enable_directory_mode
        subprocess.run(['git', '-C', str(self.root), 'init', '-q'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'config', 'user.name', 'Test'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'config', 'user.email', 'test@example.invalid'], check=True)
        self.seed([{'id': 'historic-1'}])
        freeze_journal(self.root)
        current = json.loads(self.path.read_bytes())
        current['receipt_index'] = store_receipts(self.root, [{'id': 'pin-1'}, {'id': 'pin-2'}])
        self.path.write_bytes(encoded(current))
        enable_directory_mode(self.root)
        subprocess.run(['git', '-C', str(self.root), 'add', '.'], check=True)
        subprocess.run(['git', '-C', str(self.root), 'commit', '-qm', 'pinned'], check=True)
        # Opaque mode skips parsing trusted pinned receipts while preserving receipt_index and directory receipts.
        store_receipts(self.root, [{'id': 'dir-new'}])
        acc = accepted_journal(self.root, opaque_receipts=True)
        self.assertEqual(acc['reviews'], [])
        self.assertEqual([i['id'] for i in acc['receipt_index']], ['pin-1', 'pin-2'])
        loaded, paths = load_journal(
            self.root,
            trusted_frozen_sha256=acc['frozen_sha256'],
            trusted_receipt_index=acc['receipt_index'],
        )
        self.assertEqual([r['id'] for r in loaded['reviews']], ['dir-new'])
        self.assertIn(receipt_path(acc['receipt_index'][0]['sha256']), paths)
        # Duplicate ID against an opaque pinned receipt is still rejected.
        store_receipts(self.root, [{'id': 'pin-1', 'extra': 'dup'}])
        with self.assertRaisesRegex(ValueError, 'duplicate directory review receipt ID'):
            load_journal(
                self.root,
                trusted_frozen_sha256=acc['frozen_sha256'],
                trusted_receipt_index=acc['receipt_index'],
            )
        # Tampering with an opaque pinned receipt file still fails hash verification.
        for p in (self.root / 'research/runtime/coverage/review-receipts').glob('*.jsonl'):
            if p.stem not in {i['sha256'] for i in acc['receipt_index']}:
                p.unlink()
        (self.root / receipt_path(acc['receipt_index'][0]['sha256'])).write_bytes(b'corrupted\n')
        with self.assertRaisesRegex(ValueError, 'receipt hash mismatch'):
            load_journal(
                self.root,
                trusted_frozen_sha256=acc['frozen_sha256'],
                trusted_receipt_index=acc['receipt_index'],
            )


if __name__ == '__main__': unittest.main()
