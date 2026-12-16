#!/usr/bin/env python3
"""Tests for local multi-agent ready queue, single-leader drainer, and safe worktree retirement."""
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

import integration_batch as batch
from integration_queue import integration_lock, status as admission_status
import merge_queue as mq


class MergeQueueTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='mm-merge-queue-')
        self.addCleanup(self.tmp.cleanup)
        self.main = Path(self.tmp.name) / 'main'
        self.main.mkdir()
        self.git(self.main, 'init', '-qb', 'master')
        self.git(self.main, 'config', 'user.name', 'Fixture')
        self.git(self.main, 'config', 'user.email', 'fixture@example.invalid')
        self.git(self.main, 'config', 'core.hooksPath', '/dev/null')
        (self.main / '.gitignore').write_text('working/\n')
        (self.main / 'working').mkdir()
        (self.main / 'working/.gitkeep').write_text('\n')
        (self.main / 'base.txt').write_text('baseline\n')
        (self.main / 'research/runtime/coverage').mkdir(parents=True)
        (self.main / 'research/runtime/coverage/register.json').write_text(
            json.dumps(dict(schema=1, behaviors=[dict(id='base', scope='unchanged')], evidence=[])) + '\n'
        )
        (self.main / 'research/runtime/coverage/change-reviews.json').write_text(
            json.dumps(dict(schema=1, reviews=[])) + '\n'
        )
        (self.main / 'research/runtime/coverage-ledger.md').write_text('baseline\n')
        self.git(self.main, 'add', '.')
        self.git(self.main, 'add', '-f', 'working/.gitkeep')
        self.git(self.main, 'commit', '-qm', 'base')
        self.base = self.git(self.main, 'rev-parse', 'HEAD')
        path_patch = patch.dict(
            os.environ,
            PATH=str(ROOT / 'tools') + os.pathsep + os.environ.get('PATH', ''),
        )
        path_patch.start()
        self.addCleanup(path_patch.stop)

    def git(self, root, *args, check=True):
        proc = subprocess.run(
            ['git', '-C', str(root), *args], capture_output=True, text=True
        )
        if check and proc.returncode != 0:
            raise RuntimeError(f'git {args} failed: {proc.stderr}')
        return proc.stdout.strip() if check else proc

    def make_task_worktree(self, name, files, *, base='master', commit_msg=None):
        wt = self.main / 'working/worktrees' / name
        wt.parent.mkdir(parents=True, exist_ok=True)
        self.git(self.main, 'worktree', 'add', '-qb', f'task/{name}', str(wt), base)
        for rel, content in files.items():
            p = wt / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(content)
        self.git(wt, 'add', '.')
        self.git(wt, 'commit', '-qm', commit_msg or f'feat: {name}')
        tip = self.git(wt, 'rev-parse', 'HEAD')
        return wt, tip

    def _mock_batch_finish(self, events):
        """Mock finish-work.py inside integration_batch.execute using real Git merges & locks."""
        original_run = subprocess.run

        def fake_run(command, *args, **kwargs):
            if any(str(c).endswith('/finish-work.py') for c in command):
                wt = Path(command[command.index('--root') + 1])
                events.append(('validation', admission_status(self.main)['busy']))
                # Stage any preparation report written by batch.execute and commit the merge
                self.git(wt, 'add', '-A')
                self.git(wt, 'commit', '-qm', 'checked batch candidate')
                checked = self.git(wt, 'rev-parse', 'HEAD')
                tree = self.git(wt, 'rev-parse', 'HEAD^{tree}')
                base_head = self.git(wt, 'rev-parse', 'HEAD^1')
                token = command[command.index('--result-token') + 1]
                out = f'MM_FINISH_CHECKED {token} {checked} {tree} {base_head}\n'
                return subprocess.CompletedProcess(command, 0, stdout=out)
            if '--ff-only' in command:
                events.append(('promotion', admission_status(self.main)['busy']))
            return original_run(command, *args, **kwargs)

        return fake_run

    def _run_drain_with_mock_finish(self, events, **kwargs):
        with patch.object(batch, 'write_report', return_value='a' * 64), \
             patch.object(batch, 'review_history', return_value=dict(missing_receipt_count=0)), \
             patch.object(batch.subprocess, 'run', side_effect=self._mock_batch_finish(events)):
            return mq.drain(self.main, **kwargs)

    def test_preview_is_read_only_and_creates_no_db_or_lock(self):
        res = mq.drain(self.main, execute=False)
        self.assertTrue(res['dry_run'])
        self.assertFalse(res['drain_busy'])
        self.assertEqual(res['queued'], [])
        self.assertFalse(mq.queue_db_path(self.main).exists())
        self.assertFalse(mq.drain_lock_path(self.main).exists())

    def test_enqueue_rejects_master_dirty_and_original_edits(self):
        with self.assertRaisesRegex(ValueError, 'not master'):
            mq.enqueue(self.main, reason='r', validation_reason='v')

        wt, _ = self.make_task_worktree('dirty-case', {'a.txt': 'ok\n'})
        (wt / 'a.txt').write_text('dirty\n')
        with self.assertRaisesRegex(ValueError, 'must be clean'):
            mq.enqueue(wt, reason='r', validation_reason='v')

        wt_orig, _ = self.make_task_worktree('orig-case', {'original/bad.bin': 'nope\n'})
        with self.assertRaisesRegex(ValueError, 'immutable original/'):
            mq.enqueue(wt_orig, reason='r', validation_reason='v')

    def test_single_tip_fast_forward_lands_and_retires_outside_admission(self):
        wt, tip = self.make_task_worktree('ff-task', {'ff.txt': 'fast\n'})
        tree = self.git(wt, 'rev-parse', f'{tip}^{{tree}}')
        entry = mq.enqueue(
            wt,
            reason='Add ff.txt',
            validation_reason='Unit test passed',
            retire_on_land=True,
        )
        self.assertEqual(entry['status'], 'queued')

        retire_busy_flags = []
        orig_retire = mq.retire_worktree

        def spy_retire(main, ent):
            retire_busy_flags.append(admission_status(main)['busy'])
            return orig_retire(main, ent)

        with patch.object(batch, 'verified_fast_forward', return_value=tree), \
             patch.object(mq, 'retire_worktree', side_effect=spy_retire):
            result = mq.drain(self.main, execute=True)

        self.assertEqual(result['master'], tip)
        self.assertEqual(result['batches'][0]['mode'], 'fast-forward')
        self.assertEqual(retire_busy_flags, [False])
        self.assertEqual(result['retirements'][0]['outcome'], 'retired')
        self.assertFalse(wt.exists())
        # Branch ref is preserved per storage-consolidation.md step 6
        self.assertEqual(self.git(self.main, 'rev-parse', 'refs/heads/task/ff-task'), tip)
        self.assertFalse(admission_status(self.main)['busy'])

    def test_multi_tip_batch_lands_together_and_retires_all_worktrees(self):
        wt1, tip1 = self.make_task_worktree('worker-1', {'w1.txt': 'one\n'})
        wt2, tip2 = self.make_task_worktree('worker-2', {'w2.txt': 'two\n'})
        wt3, tip3 = self.make_task_worktree('worker-3', {'w3.txt': 'three\n'})
        for idx, wt in enumerate((wt1, wt2, wt3), start=1):
            mq.enqueue(
                wt,
                reason=f'Worker {idx} change',
                validation_reason=f'Worker {idx} checked',
                index_review_reason=f'Worker {idx} links checked',
                retire_on_land=True,
            )

        events = []
        result = self._run_drain_with_mock_finish(events, execute=True)
        # Single batch validation outside admission, single promotion inside admission!
        self.assertEqual(events, [('validation', False), ('promotion', True)])
        self.assertEqual(len(result['batches']), 1)
        self.assertEqual(result['batches'][0]['mode'], 'batch')
        self.assertEqual(set(result['landed']), {tip1, tip2, tip3})
        self.assertTrue((self.main / 'w1.txt').is_file())
        self.assertTrue((self.main / 'w2.txt').is_file())
        self.assertTrue((self.main / 'w3.txt').is_file())
        # All 3 worker worktrees and ephemeral drainer retired cleanly!
        for wt in (wt1, wt2, wt3):
            self.assertFalse(wt.exists())
        self.assertFalse((self.main / 'working/worktrees' / mq.DRAINER_WORKTREE_NAME).exists())
        self.assertEqual([r['outcome'] for r in result['retirements']], ['retired', 'retired', 'retired'])

    def test_conflict_isolation_lands_clean_tips_and_holds_conflicting_worktree(self):
        wt1, tip1 = self.make_task_worktree('clean-1', {'clean1.txt': 'ok1\n'})
        wt2, tip2 = self.make_task_worktree('conflict-a', {'shared.txt': 'from-a\n'})
        wt3, tip3 = self.make_task_worktree('conflict-b', {'shared.txt': 'from-b\n'})
        for name, wt in (('c1', wt1), ('ca', wt2), ('cb', wt3)):
            mq.enqueue(
                wt,
                reason=f'Change {name}',
                validation_reason=f'Tested {name}',
                index_review_reason=f'Links {name}',
                retire_on_land=True,
            )

        events = []
        result = self._run_drain_with_mock_finish(events, execute=True)
        # clean-1 and conflict-a land cleanly; conflict-b hits real conflict and is marked needs_rebase
        self.assertIn(tip1, result['landed'])
        self.assertIn(tip2, result['landed'])
        self.assertEqual([x['tip'] for x in result['needs_rebase']], [tip3])
        self.assertFalse(wt1.exists())
        self.assertFalse(wt2.exists())
        # Conflicting worktree MUST remain intact for its owner to rebase!
        self.assertTrue(wt3.exists())
        self.assertFalse((self.main / 'working/worktrees' / mq.DRAINER_WORKTREE_NAME).exists())

        # Rebase conflict-b onto new master and re-enqueue -> supersedes needs_rebase and lands
        self.git(wt3, 'reset', '--hard', self.git(self.main, 'rev-parse', 'master'))
        (wt3 / 'shared.txt').write_text('from-a\nfrom-b\n')
        self.git(wt3, 'add', 'shared.txt')
        self.git(wt3, 'commit', '-qm', 'rebased conflict-b')
        new_tip3 = self.git(wt3, 'rev-parse', 'HEAD')
        re_entry = mq.enqueue(
            wt3,
            reason='Rebased conflict-b',
            validation_reason='Retested after rebase',
            index_review_reason='Links checked',
            retire_on_land=True,
        )
        self.assertEqual(re_entry['status'], 'queued')
        st = mq.queue_status(self.main)
        self.assertEqual(st['needs_rebase'], [])
        result2 = self._run_drain_with_mock_finish([], execute=True)
        self.assertIn(new_tip3, result2['landed'])
        self.assertFalse(wt3.exists())
        self.assertEqual((self.main / 'shared.txt').read_text(), 'from-a\nfrom-b\n')

    def test_single_leader_drain_lock_prevents_concurrent_race(self):
        wt, _ = self.make_task_worktree('concurrent', {'c.txt': 'hi\n'})
        mq.enqueue(wt, reason='r', validation_reason='v', retire_on_land=True)
        with mq.drain_lock(self.main, wait=False) as held:
            self.assertIsNotNone(held)
            self.assertTrue(mq.drain_busy(self.main))
            # Second drainer exits immediately without racing
            second = mq.drain(self.main, execute=True, wait=False)
            self.assertTrue(second['already_draining'])
        self.assertFalse(mq.drain_busy(self.main))

    def test_retirement_safety_holds_and_clean_build_and_bookkeeping(self):
        # 1. retire_on_land=False preserves worktree
        wt_keep, tip_keep = self.make_task_worktree('keep-me', {'keep.txt': '1\n'})
        mq.enqueue(wt_keep, reason='keep', validation_reason='ok', retire_on_land=False)
        self._run_drain_with_mock_finish([], execute=True)
        self.assertTrue(wt_keep.exists())

        # 2. Unknown untracked file holds retirement; --retire-only succeeds after cleanup
        wt_untracked, _ = self.make_task_worktree('untracked', {'u.txt': '1\n'})
        mq.enqueue(wt_untracked, reason='u', validation_reason='ok', retire_on_land=True)
        (wt_untracked / 'working/notes.txt').write_text('owner draft\n')
        res = self._run_drain_with_mock_finish([], execute=True)
        self.assertEqual(res['retirements'][0]['outcome'], 'held')
        self.assertTrue(any('working/notes.txt' in h for h in res['retirements'][0]['holds']))
        self.assertTrue(wt_untracked.exists())
        (wt_untracked / 'working/notes.txt').unlink()
        res2 = mq.drain(self.main, execute=True, retire_only=True)
        self.assertEqual(res2['retirements'][0]['outcome'], 'retired')
        self.assertFalse(wt_untracked.exists())

        # 3. Local evidence-pending.sqlite3 holds retirement
        wt_ev, _ = self.make_task_worktree('local-ev', {'ev.txt': '1\n'})
        mq.enqueue(wt_ev, reason='ev', validation_reason='ok', retire_on_land=True)
        (wt_ev / 'working/coverage').mkdir(parents=True, exist_ok=True)
        (wt_ev / 'working/coverage/evidence-pending.sqlite3').write_bytes(b'sqlite-data')
        res_ev = self._run_drain_with_mock_finish([], execute=True)
        self.assertEqual(res_ev['retirements'][0]['outcome'], 'held')
        self.assertTrue(any('in-window evidence' in h for h in res_ev['retirements'][0]['holds']))
        self.assertTrue(wt_ev.exists())

        # 4. Bookkeeping cache with unexported draft holds; exported draft+receipt + bookkeeping.lock + clean_build retires!
        wt_bk, _ = self.make_task_worktree(
            'bk-test',
            {
                'bk.txt': '1\n',
                'research/runtime/coverage/change-reviews.json': json.dumps(
                    dict(schema=1, reviews=[dict(id='change-exported', files=[])])
                ) + '\n',
            },
        )
        mq.enqueue(wt_bk, reason='bk', validation_reason='ok', retire_on_land=True, clean_build=True)
        (wt_bk / 'working/build/out').mkdir(parents=True, exist_ok=True)
        (wt_bk / 'working/build/out/obj.o').write_bytes(b'x' * 4096)
        bk_db = wt_bk / 'working/coverage/bookkeeping.sqlite3'
        bk_db.parent.mkdir(parents=True, exist_ok=True)
        (wt_bk / 'working/coverage/bookkeeping.lock').write_text('')
        with closing(sqlite3.connect(bk_db)) as db, db:
            db.execute('CREATE TABLE drafts (id TEXT PRIMARY KEY, context_json TEXT NOT NULL)')
            db.execute('CREATE TABLE receipts (id TEXT PRIMARY KEY)')
            db.execute("INSERT INTO drafts VALUES ('d1', '{}')")
            db.execute("INSERT INTO drafts VALUES ('change-exported', '{}')")
            db.execute("INSERT INTO receipts VALUES ('change-exported')")
        res_bk = self._run_drain_with_mock_finish([], execute=True)
        held_bk = [r for r in res_bk['retirements'] if r['worktree'] == str(wt_bk.resolve())][0]
        self.assertEqual(held_bk['outcome'], 'held')
        self.assertTrue(any('unexported draft' in h for h in held_bk['holds']))
        self.assertTrue(wt_bk.exists())

        # Clear unexported draft (leaving exported draft+receipt + bookkeeping.lock) -> retires cleanly!
        with closing(sqlite3.connect(bk_db)) as db, db:
            db.execute("DELETE FROM drafts WHERE id='d1'")
        res_bk2 = mq.drain(self.main, execute=True, retire_only=True)
        retired_bk = [r for r in res_bk2['retirements'] if r['worktree'] == str(wt_bk.resolve())][0]
        self.assertEqual(retired_bk['outcome'], 'retired')
        self.assertGreater(retired_bk['reclaimed_bytes'], 0)
        self.assertFalse(wt_bk.exists())

        # 5. Symlink inside working/build holds even with clean_build=True
        wt_sym, _ = self.make_task_worktree('sym-test', {'sym.txt': '1\n'})
        mq.enqueue(wt_sym, reason='sym', validation_reason='ok', retire_on_land=True, clean_build=True)
        (wt_sym / 'working/build').mkdir(parents=True, exist_ok=True)
        (wt_sym / 'working/build/escape').symlink_to(self.main / 'base.txt')
        res_sym = self._run_drain_with_mock_finish([], execute=True)
        held_sym = [r for r in res_sym['retirements'] if r['worktree'] == str(wt_sym.resolve())][0]
        self.assertEqual(held_sym['outcome'], 'held')
        self.assertTrue(any('symlink' in h for h in held_sym['holds']))
        self.assertTrue(wt_sym.exists())
        # Original symlink target untouched
        self.assertEqual((self.main / 'base.txt').read_text(), 'baseline\n')

        # 6. HEAD advanced after enqueue holds retirement
        wt_adv, _ = self.make_task_worktree('adv-test', {'adv.txt': '1\n'})
        mq.enqueue(wt_adv, reason='adv', validation_reason='ok', retire_on_land=True)
        (wt_adv / 'extra.txt').write_text('later work\n')
        self.git(wt_adv, 'add', 'extra.txt')
        self.git(wt_adv, 'commit', '-qm', 'extra work after enqueue')
        res_adv = self._run_drain_with_mock_finish([], execute=True)
        held_adv = [r for r in res_adv['retirements'] if r['worktree'] == str(wt_adv.resolve())][0]
        self.assertEqual(held_adv['outcome'], 'held')
        self.assertTrue(any('HEAD advanced' in h for h in held_adv['holds']))
        self.assertTrue(wt_adv.exists())

    def test_live_process_in_worktree_holds_until_exit(self):
        wt, _ = self.make_task_worktree('proc-test', {'proc.txt': '1\n'})
        mq.enqueue(wt, reason='proc', validation_reason='ok', retire_on_land=True)
        child = subprocess.Popen(
            [sys.executable, '-c', 'import sys, time; print("ready", flush=True); sys.stdin.read()'],
            cwd=wt,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
        )
        def _stop_child():
            if child.poll() is None:
                child.kill()
                child.wait(timeout=5)
            for stream in (child.stdin, child.stdout):
                if stream and not stream.closed:
                    stream.close()

        self.addCleanup(_stop_child)
        self.assertEqual(child.stdout.readline().strip(), 'ready')

        res = self._run_drain_with_mock_finish([], execute=True)
        held = [r for r in res['retirements'] if r['worktree'] == str(wt.resolve())][0]
        self.assertEqual(held['outcome'], 'held')
        self.assertTrue(any('active process' in h for h in held['holds']))
        self.assertTrue(wt.exists())

        child.stdin.close()
        child.wait(timeout=10)
        res2 = mq.drain(self.main, execute=True, retire_only=True)
        retired = [r for r in res2['retirements'] if r['worktree'] == str(wt.resolve())][0]
        self.assertEqual(retired['outcome'], 'retired')
        self.assertFalse(wt.exists())

    def test_cli_enqueue_preview_and_drain_preview_and_cancel(self):
        wt, tip = self.make_task_worktree('cli-test', {'cli.txt': 'hello\n'})
        prev = subprocess.run(
            [sys.executable, '-B', str(ROOT / 'tools/enqueue-ready.py'),
             '--root', str(wt), '--reason', 'cli reason', '--validation-reason', 'cli check',
             '--retire-on-land', '--preview'],
            capture_output=True, text=True, check=True,
        )
        data = json.loads(prev.stdout)
        self.assertFalse(data['enqueued'])
        self.assertEqual(data['tip'], tip)
        self.assertFalse(mq.queue_db_path(self.main).exists())

        enq = subprocess.run(
            [sys.executable, '-B', str(ROOT / 'tools/enqueue-ready.py'),
             '--root', str(wt), '--reason', 'cli reason', '--validation-reason', 'cli check',
             '--retire-on-land'],
            capture_output=True, text=True, check=True,
        )
        self.assertTrue(json.loads(enq.stdout)['enqueued'])

        st = subprocess.run(
            [sys.executable, '-B', str(ROOT / 'tools/drain-merge-queue.py'), '--root', str(self.main)],
            capture_output=True, text=True, check=True,
        )
        st_data = json.loads(st.stdout)
        self.assertTrue(st_data['dry_run'])
        self.assertEqual([e['tip'] for e in st_data['queued']], [tip])

        can = subprocess.run(
            [sys.executable, '-B', str(ROOT / 'tools/enqueue-ready.py'),
             '--root', str(self.main), '--tip', tip, '--cancel'],
            capture_output=True, text=True, check=True,
        )
        self.assertEqual(json.loads(can.stdout)['status'], 'cancelled')

    def test_new_arrival_during_drain_is_swept_on_next_batch(self):
        wt1, tip1 = self.make_task_worktree('wave-1', {'wave1.txt': 'w1\n'})
        wt2, tip2 = self.make_task_worktree('wave-2', {'wave2.txt': 'w2\n'})
        mq.enqueue(wt1, reason='wave 1', validation_reason='ok', index_review_reason='links', retire_on_land=True)

        arrived = {'done': False}
        second_drain = {}
        original_run = subprocess.run

        def fake_run(command, *args, **kwargs):
            if any(str(c).endswith('/finish-work.py') for c in command):
                if not arrived['done']:
                    arrived['done'] = True
                    # Worker 2 finishes and tries non-blocking drain while Worker 1 is validating
                    mq.enqueue(wt2, reason='wave 2', validation_reason='ok', index_review_reason='links', retire_on_land=True)
                    second_drain.update(mq.drain(self.main, execute=True, wait=False))
                wt = Path(command[command.index('--root') + 1])
                self.git(wt, 'add', '-A')
                self.git(wt, 'commit', '-qm', 'checked wave candidate')
                checked = self.git(wt, 'rev-parse', 'HEAD')
                tree = self.git(wt, 'rev-parse', 'HEAD^{tree}')
                base_head = self.git(wt, 'rev-parse', 'HEAD^1')
                token = command[command.index('--result-token') + 1]
                return subprocess.CompletedProcess(
                    command, 0, stdout=f'MM_FINISH_CHECKED {token} {checked} {tree} {base_head}\n'
                )
            return original_run(command, *args, **kwargs)

        with patch.object(batch, 'write_report', return_value='a' * 64), \
             patch.object(batch, 'review_history', return_value=dict(missing_receipt_count=0)), \
             patch.object(batch.subprocess, 'run', side_effect=fake_run):
            result = mq.drain(self.main, execute=True)

        self.assertTrue(second_drain.get('already_draining'))
        self.assertEqual(set(result['landed']), {tip1, tip2})
        self.assertFalse(wt1.exists())
        self.assertFalse(wt2.exists())
        self.assertTrue((self.main / 'wave1.txt').is_file())
        self.assertTrue((self.main / 'wave2.txt').is_file())

    def test_drain_and_retirement_refuse_running_inside_promotion_admission(self):
        wt, tip = self.make_task_worktree('guard-test', {'g.txt': '1\n'})
        entry = mq.enqueue(wt, reason='g', validation_reason='ok', retire_on_land=True)
        with integration_lock(self.main):
            with self.assertRaisesRegex(ValueError, 'outside promotion admission'):
                mq.drain(self.main, execute=True)
            with self.assertRaisesRegex(ValueError, 'outside promotion admission'):
                mq.retire_worktree(self.main, entry)
        self.assertTrue(wt.exists())


if __name__ == '__main__':
    unittest.main()
