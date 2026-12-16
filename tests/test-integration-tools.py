#!/usr/bin/env python3
"""Integration admission, conservative conflict union, history and fresh reads."""
from contextlib import closing
import hashlib
import io
import json
import os
from pathlib import Path
import runpy
import sqlite3
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from coverage_evidence import MAGIC, Reader, Resolver, Store
from integration_queue import integration_lock, finish_lock, lock_path, status
from integration_review import reconcile, review_history, merge_json


class Repository(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='mm-integration-')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.git('init', '-qb', 'master')
        self.git('config', 'user.name', 'Fixture')
        self.git('config', 'user.email', 'fixture@example.invalid')
        self.git('config', 'core.hooksPath', '/dev/null')
        (self.root/'.gitignore').write_text('working/\n')
        (self.root/'.evidence-store.json').write_text('{"schema":1,"archives":[]}\n')
        self.database = self.root/'working/coverage/evidence-pending.sqlite3'
        Store(self.database).close()
        environment = patch.dict(os.environ, MM_EVIDENCE_DB=str(self.database), MM_EVIDENCE_EXTRA_DB='[]',
                                  MM_EVIDENCE_CACHE=str(self.root/'working/evidence-cache'))
        environment.start();self.addCleanup(environment.stop)
        self.register = 'research/runtime/coverage/register.json'
        self.journal = 'research/runtime/coverage/change-reviews.json'
        self.ledger = 'research/runtime/coverage-ledger.md'
        self.write(self.register, dict(schema=1,behaviors=[dict(id='base',scope='unchanged')],evidence=[],code_index=dict(path='base',sha256='a'*64)))
        self.write(self.journal, dict(schema=1,reviews=[]))
        self.write(self.ledger, 'baseline\n')
        self.git('add', '.');self.git('commit', '-qm', 'base')

    def git(self, *args, check=True):
        value = subprocess.run(['git', '-C', str(self.root), *args], capture_output=True)
        if check and value.returncode:
            raise RuntimeError(value.stderr.decode())
        return value.stdout if check else value

    def write(self, name, data):
        path = self.root/name;path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(data if isinstance(data, str) else json.dumps(data)+'\n')

    def conflicts(self):
        self.git('switch', '-qc', 'feature')
        for branch in ('feature', 'master'):
            if branch == 'master': self.git('switch', '-q', 'master')
            self.write(self.register, dict(schema=1,behaviors=[dict(id='base',scope='unchanged'),dict(id=branch,scope='retained')],evidence=[],code_index=dict(path=branch,sha256='b'*64)))
            self.write(self.journal, dict(schema=1,reviews=[dict(id=branch,files=[])]))
            self.write(self.ledger, 'baseline\n'+branch+' tail\n')
            self.git('add', '.');self.git('commit', '-qm', branch)
        self.assertEqual(self.git('merge', '--no-ff', '--no-commit', 'feature', check=False).returncode, 1)

    def test_sparse_task_checkout_keeps_links_and_exact_index(self):
        from coverage_evidence import pointer, write_report
        from coverage_gate import digest
        create = runpy.run_path(str(ROOT/'tools/add-task-worktree.py'))['create']
        base = 'research/runtime/test-results-1/'
        for path in ['unused.bin', 'sub/unused.bin', 'registered.bin', 'sub/source.bin']:
            self.write(base+path, pointer('a'*64, 9).decode())
        self.write(base+'raw[1].bin', 'raw input')
        self.write('tests/fixtures/bulk.bin', 'fixture')
        ev = dict(id='sample', record=base+'registered.bin')
        catalog = dict(schema=1, evidence={'sample': dict(definition_sha256=digest(ev),
                       sources={base+'sub/source.bin': 'c'*64})})
        path = 'research/runtime/coverage/deps.json'
        sha = write_report(self.root, path, json.dumps(catalog).encode())
        self.write(self.register, dict(behaviors=[], scenarios=[], evidence=[ev], change_scope_index=dict(path=path, sha256=sha)))
        self.git('add', '.')
        self.git('commit', '-qm', 'inputs')
        preview = create(self.root, 'small', 'master', False)
        target = Path(preview['path'])
        self.assertFalse(target.exists())
        self.assertEqual(preview['omitted'], 2)
        self.assertTrue(create(self.root, 'small', 'master', True)['created'])
        self.assertEqual(self.git('-C', str(target), 'write-tree'), self.git('rev-parse', 'master^{tree}'))
        for p in ['registered.bin', 'sub/source.bin', 'raw[1].bin']:
            self.assertTrue((target/base/p).is_file())
        self.assertTrue((target/'tests/fixtures/bulk.bin').is_file())
        self.assertFalse((target/base/'unused.bin').exists())
        self.assertFalse((target/base/'sub/unused.bin').exists())
        self.assertTrue((self.root/base/'unused.bin').is_file())
        with self.assertRaises(ValueError):
            create(self.root, 'small', 'master', True)
        self.git('-C', str(target), 'sparse-checkout', 'disable')
        self.assertEqual((target/base/'unused.bin').read_bytes(), pointer('a'*64, 9))

    def test_sparse_task_refuses_untrusted_layout_and_low_space_before_creation(self):
        create = runpy.run_path(str(ROOT/'tools/add-task-worktree.py'))['create']
        with self.assertRaisesRegex(ValueError, 'single task name'):
            create(self.root, '../other', 'master', True)
        with self.assertRaisesRegex(ValueError, 'dependency index'):
            create(self.root, 'small', 'master', True)
        self.write('working/storage-policy-local.json', dict(minimum_free_gib=10))
        with patch.dict(create.__globals__, layout=lambda *_, **__: ([], set(), 1 << 80)):
            with self.assertRaisesRegex(ValueError, 'floor'):
                create(self.root, 'small', 'master', True)
        self.assertFalse((self.root/'working/worktrees/small').exists())

    def test_sparse_task_checkout_omits_drawing_gz_fixtures_by_default(self):
        from coverage_evidence import write_report
        create = runpy.run_path(str(ROOT/'tools/add-task-worktree.py'))['create']
        self.write('tests/fixtures/drawing-sample/frame.gz', 'gz-payload')
        self.write('tests/fixtures/drawing-sample/nested/sub.gz', 'gz-nested')
        self.write('tests/fixtures/drawing-sample/session.json', '{"ok":true}')
        self.write('tests/fixtures/small.json', '{"small":true}')
        catalog = dict(schema=1, evidence={})
        path = 'research/runtime/coverage/deps.json'
        sha = write_report(self.root, path, json.dumps(catalog).encode())
        self.write(self.register, dict(behaviors=[], scenarios=[], evidence=[], change_scope_index=dict(path=path, sha256=sha)))
        self.git('add', '.')
        self.git('commit', '-qm', 'drawing fixtures')
        preview = create(self.root, 'omit-gz', 'master', False)
        self.assertEqual(preview['omitted'], 2)
        self.assertFalse(preview['include_drawing_fixtures'])
        created = create(self.root, 'omit-gz', 'master', True)
        target = Path(created['path'])
        self.assertFalse((target/'tests/fixtures/drawing-sample/frame.gz').exists())
        self.assertFalse((target/'tests/fixtures/drawing-sample/nested/sub.gz').exists())
        self.assertTrue((target/'tests/fixtures/drawing-sample/session.json').is_file())
        self.assertTrue((target/'tests/fixtures/small.json').is_file())
        full = create(self.root, 'with-gz', 'master', True, include_drawing_fixtures=True)
        full_target = Path(full['path'])
        self.assertEqual(full['omitted'], 0)
        self.assertTrue((full_target/'tests/fixtures/drawing-sample/frame.gz').is_file())
        self.assertTrue((full_target/'tests/fixtures/drawing-sample/nested/sub.gz').is_file())

    def test_queue_status_is_dry_and_reentrant_child_inherits_lease(self):
        self.assertFalse(status(self.root)['busy'])
        self.assertFalse(lock_path(self.root).exists())
        code = "import sys;sys.path.insert(0,sys.argv[1]);from integration_queue import integration_lock;\nwith integration_lock(sys.argv[2]):print('admitted')"
        with integration_lock(self.root) as lease:
            self.assertTrue(status(self.root)['busy'])
            result = lease.run([sys.executable, '-B', '-c', code, str(ROOT/'tools'), str(self.root)],
                               capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), 'admitted')
        self.assertFalse(status(self.root)['busy'])

    def test_another_integrator_waits_and_then_acquires(self):
        code = "import sys;sys.path.insert(0,sys.argv[1]);from integration_queue import integration_lock;print('waiting',flush=True);\nwith integration_lock(sys.argv[2]):print('acquired',flush=True)"
        with integration_lock(self.root):
            # Deliberately do not pass the lease: this is an independent integrator.
            env = dict(os.environ);env.pop('MM_INTEGRATION_LOCK_FD', None)
            child = subprocess.Popen([sys.executable, '-B', '-c', code, str(ROOT/'tools'), str(self.root)],
                                     env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.addCleanup(lambda: child.kill() if child.poll() is None else None)
            self.assertEqual(child.stdout.readline().strip(), 'waiting')
            self.assertIsNone(child.poll())
            self.assertTrue(status(self.root)['busy'])
        out, err = child.communicate(timeout=10)
        self.assertEqual(child.returncode, 0, err)
        self.assertEqual(out.strip(), 'acquired')

    def test_stale_master_refuses_before_running_and_releases(self):
        old = self.git('rev-parse', 'HEAD').decode().strip()
        self.write('new.txt', 'new head');self.git('add', '.');self.git('commit', '-qm', 'new')
        with self.assertRaisesRegex(ValueError, 'Master changed'):
            with integration_lock(self.root, expected_master=old):
                self.fail('stale admission entered')
        self.assertFalse(status(self.root)['busy'])

    def test_bad_inherited_descriptor_is_refused(self):
        with patch.dict(os.environ, MM_INTEGRATION_LOCK_FD='not-a-descriptor'):
            with self.assertRaisesRegex(ValueError, 'not inherited'):
                with integration_lock(self.root):pass

    def test_master_finish_locks_but_feature_finish_is_independent(self):
        with finish_lock(self.root):
            self.assertTrue(status(self.root)['busy'])
        self.git('switch','-qc','feature')
        with finish_lock(self.root) as lease:
            self.assertIsNone(lease)
            self.assertFalse(status(self.root)['busy'])

    def test_metadata_dry_then_union_preserves_both_tails_and_receipt_bodies(self):
        self.conflicts()
        before = {name:(self.root/name).read_bytes() for name in (self.register,self.journal,self.ledger)}
        preview = reconcile(self.root)
        self.assertTrue(preview['dry_run'])
        self.assertEqual(before, {name:(self.root/name).read_bytes() for name in before})
        value = reconcile(self.root, execute=True, reason='Reviewed both disjoint additions and append-only tails',
                          report='research/runtime/integration-test/resolution.json')
        self.assertTrue(value['needs_census_refresh'])
        self.assertFalse(self.git('diff', '--name-only', '--diff-filter=U'))
        register = json.loads((self.root/self.register).read_text())
        self.assertEqual([b['id'] for b in register['behaviors']], ['base','master','feature'])
        self.assertEqual(register['code_index']['path'], 'master')
        self.assertEqual(json.loads((self.root/self.journal).read_text())['reviews'],
                         [dict(id='master',files=[]),dict(id='feature',files=[])])
        self.assertIn('master tail', (self.root/self.ledger).read_text())
        self.assertIn('feature tail', (self.root/self.ledger).read_text())
        self.assertTrue((self.root/'research/runtime/integration-test/resolution.json').read_bytes().startswith(MAGIC))

    def test_disjoint_provenance_indexes_union_only_verified_rows(self):
        from coverage_scoped import INDEX, decode_index, encode_index
        from coverage_evidence import read_bytes, write_report
        from coverage_gate import digest
        from integration_review import merge_register
        def register(ids, path):
            evidence = [dict(id=eid) for eid in ids]
            rows = {ev['id']: dict(definition_sha256=digest(ev), paths=(path,)) for ev in evidence}
            body = encode_index(rows)
            sha = hashlib.sha256(body).hexdigest()
            name = 'research/runtime/coverage/dep-' + sha + '.json'
            write_report(self.root, name, body)
            return dict(evidence=evidence, **{INDEX: dict(path=name, sha256=sha)})
        base, left, right = [register(ids, 'tests/check.py') for ids in ('a', 'ab', 'ac')]
        bad = register('ac', 'other.py')
        with self.assertRaisesRegex(ValueError, 'Conflicting dependency'):
            merge_register(self.root, list(map(json.dumps, [base, left, bad])))
        for branch, reg in [('master', base), ('feature', right), ('master', left)]:
            if reg is right:
                self.git('switch', '-qc', branch)
            elif reg is left:
                self.git('switch', '-q', branch)
            self.write(self.register, reg)
            self.git('add', '.')
            self.git('commit', '-qm', 'provenance')
        self.git('merge', '--no-ff', '--no-commit', 'feature', check=False)
        name = reconcile(self.root)['dependency_index']
        self.assertFalse((self.root/name).exists())
        reconcile(self.root, execute=True, reason='Reviewed independent evidence additions',
                  report='research/runtime/integration-test/dependency.json')
        body = read_bytes(self.root/name, root=self.root)
        self.assertEqual(set(decode_index(json.loads(body))), set('abc'))
        self.assertEqual(self.git('show', ':' + name), (self.root/name).read_bytes())

    def test_same_record_semantic_changes_are_not_synthesized(self):
        b = [dict(id='same',scope='base',confidence='old')]
        o = [dict(id='same',scope='ours',confidence='old')]
        t = [dict(id='same',scope='base',confidence='theirs')]
        with self.assertRaisesRegex(ValueError, 'Both parents'):
            merge_json(b, o, t)
        with self.assertRaises(ValueError):
            merge_json([dict(id='keep')], [], [dict(id='keep'),dict(id='new')])

    def test_invalid_report_path_cannot_modify_conflict_inputs(self):
        self.conflicts()
        before = (self.root/self.register).read_bytes()
        with self.assertRaises(ValueError):
            reconcile(self.root, execute=True, reason='reviewed', report='working/export.json')
        self.assertEqual(before, (self.root/self.register).read_bytes())

    def test_unknown_conflict_is_held(self):
        self.write('code.py','base\n');self.git('add','.');self.git('commit','-qm','code base')
        self.git('switch','-qc','feature');self.write('code.py','feature\n');self.git('add','.');self.git('commit','-qm','feature')
        self.git('switch','-q','master');self.write('code.py','master\n');self.git('add','.');self.git('commit','-qm','master')
        self.git('merge','--no-ff','--no-commit','feature',check=False)
        before=(self.root/'code.py').read_bytes()
        with self.assertRaisesRegex(ValueError,'Nonmetadata'):
            reconcile(self.root, execute=True, reason='reviewed',report='research/runtime/integration-test/no.json')
        self.assertEqual(before,(self.root/'code.py').read_bytes())

    def test_history_preview_then_exact_retrospective_record(self):
        base = self.git('rev-parse','HEAD').decode().strip()
        self.write('code.py','changed\n');self.git('add','.');self.git('commit','-qm','changed')
        tip = self.git('rev-parse','HEAD').decode().strip()
        before=(self.root/self.journal).read_bytes()
        value=review_history(self.root,base,[tip])
        self.assertEqual(value['missing_receipt_count'],1)
        self.assertEqual(before,(self.root/self.journal).read_bytes())
        value=review_history(self.root,base,[tip],record=True,reason='Reviewed exact committed source bytes',
            database=Path('working/coverage/history.sqlite3'),report='research/runtime/integration-test/history.json',
            behaviors=['base'])
        self.assertEqual(len(value['exported_receipts']),1)
        self.assertEqual(review_history(self.root,base,[tip])['missing_receipt_count'],0)
        (self.root/self.journal).write_bytes(before)
        other = review_history(self.root, base, [tip], record=True, reason='Independent gap review',
            database=Path('working/coverage/other.sqlite3'), report='research/runtime/integration-test/other.json',
            behaviors=['base'])
        self.assertNotEqual(value['exported_receipts'], other['exported_receipts'])

    def test_unreceipted_pointer_requires_payload_before_history_record(self):
        base=self.git('rev-parse','HEAD').decode().strip()
        name='research/runtime/history-test/missing.json'
        self.write(name,(MAGIC+b'a'*64+b' 12\n').decode())
        self.git('add','.');self.git('commit','-qm','unavailable pointer')
        tip=self.git('rev-parse','HEAD').decode().strip()
        self.assertEqual(review_history(self.root,base,[tip])['missing_receipt_count'],1)
        before=(self.root/self.journal).read_bytes()
        with self.assertRaisesRegex(ValueError,'Evidence unavailable'):
            review_history(self.root,base,[tip],record=True,reason='reviewed pointer custody',behaviors=['base'],
                database=Path('working/coverage/history.sqlite3'),report='research/runtime/history-test/report.json')
        self.assertEqual(before,(self.root/self.journal).read_bytes())

    def test_cached_pointer_blob_cannot_escape_report_path_policy(self):
        base=self.git('rev-parse','HEAD').decode().strip()
        payload=(MAGIC+b'a'*64+b' 12\n').decode()
        self.write('research/runtime/history-test/missing.json',payload)
        self.write('z-code.py',payload)
        self.git('add','.');self.git('commit','-qm','same pointer outside policy')
        with self.assertRaisesRegex(ValueError,'outside report storage policy'):
            review_history(self.root,base,[self.git('rev-parse','HEAD').decode().strip()])

    def test_history_accepts_verified_directory_mode_receipt_additions(self):
        from coverage_reviews import RECEIPTS, enable_directory_mode, encoded, freeze_journal, sha256
        freeze_journal(self.root)
        enable_directory_mode(self.root)
        self.git('add', '.'); self.git('commit', '-qm', 'enable directory receipts')
        base = self.git('rev-parse', 'HEAD').decode().strip()
        self.write('code.py', 'updated\n')
        after_sha = sha256(b'updated\n')
        rec = dict(id='change-dir-1', reason='ok', validation_status='not_required',
                   validation_reason='ok',
                   files=[dict(path='code.py', before_sha256=None, after_sha256=after_sha)])
        raw = encoded(rec)
        rec_sha = sha256(raw)
        rec_rel = RECEIPTS + rec_sha + '.jsonl'
        (self.root / rec_rel).parent.mkdir(parents=True, exist_ok=True)
        (self.root / rec_rel).write_bytes(raw)
        self.git('add', '.'); self.git('commit', '-qm', 'directory receipt commit')
        tip = self.git('rev-parse', 'HEAD').decode().strip()
        result = review_history(self.root, base, [tip])
        self.assertEqual(result['missing_receipt_count'], 0)


class Reads(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix='mm-reader-epoch-');self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name)
        (self.root/'.evidence-store.json').write_text('{"schema":1,"archives":[]}')
        self.db=self.root/'working/coverage/evidence-pending.sqlite3'
        env=patch.dict(os.environ,MM_EVIDENCE_DB=str(self.db),MM_EVIDENCE_EXTRA_DB='[]',MM_EVIDENCE_CACHE=str(self.root/'working/cache'))
        env.start();self.addCleanup(env.stop)
        self.body=b'{"original":true,"value":"retained"}'
        store=Store(self.db)
        with store.db:self.sha=store.put(io.BytesIO(self.body),len(self.body))
        store.close()
        self.path=self.root/'research/runtime/reader.json';self.path.parent.mkdir(parents=True)
        self.path.write_bytes(MAGIC+self.sha.encode()+b' '+str(len(self.body)).encode()+b'\n')

    def test_audit_epoch_shares_verified_digest_and_bytes_but_not_mutable_json(self):
        with Reader(self.root,memoize=True) as reader:
            with patch.object(reader.resolver,'copy',wraps=reader.resolver.copy) as copies:
                self.assertEqual(reader.digest(self.path),self.sha)
                value=reader.json(self.path);value['value']='changed by caller'
                self.assertEqual(reader.json(self.path)['value'],'retained')
                self.assertEqual(reader.digest(self.path),self.sha)
                self.assertEqual(copies.call_count,1)

    def test_default_reader_still_verifies_each_read(self):
        with Reader(self.root) as reader:
            with patch.object(reader.resolver,'copy',wraps=reader.resolver.copy) as copies:
                reader.digest(self.path);reader.json(self.path)
                self.assertEqual(copies.call_count,2)

    def test_new_epoch_detects_corrupt_payload_after_previous_success(self):
        with Reader(self.root,memoize=True) as reader:reader.json(self.path)
        with closing(sqlite3.connect(self.db)) as db, db:
            for name, in db.execute("SELECT name FROM sqlite_master WHERE type='trigger' AND tbl_name='chunks'").fetchall():
                db.execute('DROP TRIGGER "'+name+'"')
            db.execute('UPDATE chunks SET payload=? WHERE sha256=?',(b'bad',self.sha))
        with Reader(self.root,memoize=True) as reader,self.assertRaises((ValueError,zlib.error)):
            reader.digest(self.path)

    def test_file_change_invalidates_even_when_mtime_is_restored(self):
        p=self.root/'plain.txt';p.write_bytes(b'first');old=p.stat()
        with Reader(self.root,memoize=True) as reader:
            before=reader.digest(p)
            p.write_bytes(b'other');os.utime(p,ns=(old.st_atime_ns,old.st_mtime_ns))
            self.assertNotEqual(reader.digest(p),before)
            self.assertEqual(reader.read_bytes(p),b'other')

    def test_body_cache_is_bounded_and_close_discards_observations(self):
        reader=Reader(self.root,memoize=True,cache_bytes=64)
        for n in range(5):
            p=self.root/str(n);p.write_bytes(bytes([n])*40);reader.digest(p)
        self.assertLessEqual(reader._body_bytes,64)
        self.assertEqual(len(reader._bodies),1)
        reader.close()
        self.assertFalse(reader._fingerprints)
        self.assertFalse(reader._bodies)

    def report(self, name, body):
        store=Store(self.db)
        try:
            with store.db:sha=store.put(io.BytesIO(body),len(body))
        finally:store.close()
        path=self.path.with_name(name)
        path.write_bytes(MAGIC+sha.encode()+b' '+str(len(body)).encode()+b'\n')
        return path,sha

    def test_prefetch_deduplicates_aliases_without_buffering_payloads(self):
        alias=self.path.with_name('alias.json');alias.write_bytes(self.path.read_bytes())
        calls=[];original=Resolver.copy
        def observed(resolver,sha,size,out):
            calls.append((sha,threading.get_ident()));return original(resolver,sha,size,out)
        with Reader(self.root,memoize=True) as reader,patch.object(Resolver,'copy',observed):
            reader.prefetch_digests([self.path,alias])
            self.assertEqual(reader.digest(self.path),self.sha)
            self.assertEqual(reader.digest(alias),self.sha)
            self.assertEqual(len(calls),1)
            self.assertNotEqual(calls[0][1],threading.get_ident())
            self.assertEqual(reader._body_bytes,0)
            self.assertEqual(reader.json(alias)['value'],'retained')
            self.assertEqual(len(calls),2)  # Body consumers still read verified bytes.

    def test_prefetch_workers_overlap_and_close_owned_connections(self):
        second,sha=self.report('second.json',b'an independent payload')
        barrier=threading.Barrier(2);threads=set();original=Resolver.copy
        def observed(resolver,*args):
            threads.add(threading.get_ident());barrier.wait(timeout=10)
            return original(resolver,*args)
        with Reader(self.root,memoize=True) as reader,patch.object(Resolver,'copy',observed):
            reader.prefetch_digests([self.path,second],workers=2)
            self.assertEqual(reader.digest(second),sha)
        self.assertEqual(len(threads),2)

    def test_prefetch_rejects_corruption_missing_payload_and_wrong_size(self):
        with closing(sqlite3.connect(self.db)) as db,db:
            for name, in db.execute("SELECT name FROM sqlite_master WHERE type='trigger' AND tbl_name='chunks'").fetchall():
                db.execute('DROP TRIGGER "'+name+'"')
            db.execute('UPDATE chunks SET payload=? WHERE sha256=?',(b'bad',self.sha))
        with Reader(self.root,memoize=True) as reader,self.assertRaises((ValueError,zlib.error)):
            reader.prefetch_digests([self.path])
        for sha,size in [('f'*64,len(self.body)),(self.sha,len(self.body)+1)]:
            self.path.write_bytes(MAGIC+sha.encode()+b' '+str(size).encode()+b'\n')
            with Reader(self.root,memoize=True) as reader,self.assertRaises(ValueError):
                reader.prefetch_digests([self.path])

    def test_prefetch_does_not_accept_pointer_changed_during_worker_read(self):
        original=Resolver.copy
        def changed(resolver,*args):
            result=original(resolver,*args)
            self.path.write_bytes(b'changed pointer')
            return result
        with Reader(self.root,memoize=True) as reader,patch.object(Resolver,'copy',changed):
            with self.assertRaisesRegex(ValueError,'Input changed'):
                reader.prefetch_digests([self.path])
            self.assertNotIn(self.path,reader._fingerprints)

    def test_prefetch_refuses_escaping_and_unauthorized_pointer_paths(self):
        outside=self.root.parent/(self.root.name+'-outside.json')
        outside.write_bytes(self.path.read_bytes());self.addCleanup(outside.unlink)
        escape=self.path.with_name('escape.json');escape.symlink_to(outside)
        forbidden=self.root/'code.py';forbidden.write_bytes(self.path.read_bytes())
        for target in (escape,forbidden):
            with Reader(self.root,memoize=True) as reader,self.assertRaises(ValueError):
                reader.prefetch_digests([target])

    def test_prefetch_verifies_again_in_each_epoch_and_detects_later_edits(self):
        copies=[];original=Resolver.copy
        def observed(resolver,sha,*args):
            copies.append(sha);return original(resolver,sha,*args)
        with patch.object(Resolver,'copy',observed):
            for _ in range(2):
                with Reader(self.root,memoize=True) as reader:
                    reader.prefetch_digests([self.path]);reader.digest(self.path)
        self.assertEqual(copies,[self.sha,self.sha])
        with Reader(self.root,memoize=True) as reader:
            reader.prefetch_digests([self.path])
            self.path.write_bytes(b'edited after prefetch')
            self.assertEqual(reader.digest(self.path),hashlib.sha256(self.path.read_bytes()).hexdigest())

    def test_prefetch_bounds_parallelism_and_preserves_default_reader_semantics(self):
        with Reader(self.root,memoize=True) as reader:
            for invalid in (0,5,True,1.5):
                with self.assertRaises(ValueError):reader.prefetch_digests([self.path],workers=invalid)
        with Reader(self.root) as reader,patch.object(Resolver,'copy',side_effect=AssertionError('Unexpected prefetch')):
            reader.prefetch_digests([self.path]);self.assertFalse(reader._fingerprints)


if __name__=='__main__':unittest.main()
