"""Lossless representation changes and independent Git and SQLite checks."""
from contextlib import closing
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import evidence_manifest as m
from coverage_evidence import (CONFIG, Reader, evidence_digest, pointer,
                               read_bytes, write_report, verify_push)
from coverage_scoped import View


class ManifestTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        env = patch.dict(os.environ, {'MM_EVIDENCE_DB': str(self.root/'working/coverage/evidence-pending.sqlite3')})
        env.start()
        self.addCleanup(env.stop)
        (self.root/CONFIG).write_text('{"schema":1,"archives":[]}')
        self.path = self.root/'research/runtime/sample-results-01/raw.bin'
        self.index = self.path.with_name(m.NAME)
        self.name = self.path.relative_to(self.root).as_posix()
        self.manifest = self.index.relative_to(self.root).as_posix()
        self.body = b'\0bytes\n'
        self.sha = write_report(self.root, self.path, self.body)
        self.ref = self.path.read_bytes()
        self.data = m.encode({'raw.bin': self.ref})
        self.git('init', '-q')
        self.git('add', 'research')
        self.git('-c', 'user.name=test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'fixture')
        self.index.write_bytes(self.data)
        self.path.unlink()

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.root), *args]).decode().strip()

    def test_sqlite_round_trip_and_immutable_writer(self):
        self.assertEqual(read_bytes(self.path), self.body)
        self.assertEqual(evidence_digest(self.path), self.sha)
        self.assertEqual(write_report(self.root, self.path, self.body), self.sha)
        self.assertFalse(self.path.exists())
        with self.assertRaises(ValueError):
            write_report(self.root, self.path, b'changed')
        with Reader(self.root, memoize=True) as reader:
            reader.prefetch_digests([self.name])
            self.assertEqual(reader.digest(self.name), hashlib.sha256(self.body).hexdigest())
            self.assertEqual(reader.read_bytes(self.name), self.body)
            self.index.write_bytes(b'truncated')
            with self.assertRaises(ValueError):
                reader.read_bytes(self.name)

    def test_git_views_and_substitution(self):
        self.git('add', 'research')
        changed = {self.name, self.manifest}
        with closing(View(self.root, revision='HEAD')) as old, closing(View(self.root, staged=True)) as staged:
            self.assertEqual(m.check_transition(old, staged, changed), {self.name})
            self.assertEqual(staged.raw(self.name), old.raw(self.name))
            self.assertEqual(staged.payload(self.name), self.body)
            self.index.write_bytes(m.encode({'raw.bin': pointer('0'*64, 3)}))
            with closing(View(self.root)) as working, self.assertRaises(ValueError):
                m.check_transition(old, working, changed)
            self.assertEqual(staged.raw(self.name), self.ref)
        self.git('-c', 'user.name=test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'manifest')
        self.assertEqual(verify_push(self.root, 'ref HEAD ref ' + '0'*40), 2)
        with closing(View(self.root, revision='HEAD')) as view:
            self.assertEqual(view.raw(self.name), self.ref)

    def test_shadow_and_path_rejection(self):
        self.path.write_bytes(self.ref)
        with self.assertRaises(ValueError):
            read_bytes(self.path)
        for data in (self.data[:-1], self.data + self.data[len(m.HEADER):], self.data.replace(b'raw.bin', b'../raw.bin'),
                     self.data.replace(b'raw.bin', b'file.json'), m.HEADER):
            with self.assertRaises(ValueError):
                m.decode(data)
        with self.assertRaises(ValueError):
            m.exact_moves(self.data, m.encode({'raw.bin': pointer('0'*64, 5)}), {})

    def test_v2_multi_extension_upgrade_and_policy_guards(self):
        # Commit v1 manifest first, then upgrade v1 -> v2 with .json, .log and .gz pointers.
        self.git('add', 'research')
        self.git('-c', 'user.name=test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'v1')
        extras = {
            'report.json': b'{"ok":true}\n',
            'run.log': b'line 1\n',
            'trace.gz': b'\x1f\x8b\x08\x00',
        }
        refs = {}
        for basename, body in extras.items():
            target = self.path.with_name(basename)
            write_report(self.root, target, body)
            refs[basename] = target.read_bytes()
        self.git('add', 'research')
        self.git('-c', 'user.name=test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'extras')

        upgraded = m.encode({'raw.bin': self.ref, **refs}, directory='research/runtime/sample-results-01')
        self.assertTrue(upgraded.startswith(m.HEADER_V2))
        self.index.write_bytes(upgraded)
        moved_names = set()
        for basename in extras:
            target = self.path.with_name(basename)
            target.unlink()
            moved_names.add(target.relative_to(self.root).as_posix())
        self.git('add', 'research')

        changed = moved_names | {self.manifest}
        with closing(View(self.root, revision='HEAD')) as old, closing(View(self.root, staged=True)) as staged:
            self.assertEqual(m.check_transition(old, staged, changed), moved_names)
            for basename, body in extras.items():
                rel = self.path.with_name(basename).relative_to(self.root).as_posix()
                self.assertEqual(staged.raw(rel), refs[basename])
                self.assertEqual(staged.payload(rel), body)
        for basename, body in extras.items():
            target = self.path.with_name(basename)
            self.assertEqual(read_bytes(target), body)
            self.assertEqual(evidence_digest(target), hashlib.sha256(body).hexdigest())
        self.git('-c', 'user.name=test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'v2')
        # 1 raw.bin + 1 v1 manifest row + 3 extra pointers + 4 v2 manifest rows = 9
        self.assertEqual(verify_push(self.root, 'ref HEAD ref ' + '0'*40), 9)

        # v2 must still reject disallowed/keep/non-artifact basenames and ordinary prose .md.
        bad_row = pointer('0'*64, 1)
        for bad_name, directory in (
            ('register.json', 'research/runtime/coverage'),
            ('change-reviews.json', 'research/runtime/coverage'),
            ('evidence.manifest', 'research/runtime/sample-results-01'),
            ('notes.md', 'research/runtime/sample-results-01'),
            ('script.py', 'research/runtime/sample-results-01'),
        ):
            payload = m.HEADER_V2 + bad_row[len(b'magic-and-mayhem-evidence-v1 '):-1] + b' ' + bad_name.encode() + b'\n'
            with self.assertRaises(ValueError):
                m.decode(payload, directory=directory)
        # Coverage summary .md and research/formats/ .json are allowed in v2.
        summary_dir = self.root/'research/runtime/coverage'
        summary_dir.mkdir(parents=True, exist_ok=True)
        summary_path = summary_dir/'summary-test-20261213.md'
        write_report(self.root, summary_path, b'# summary\n')
        summary_ref = summary_path.read_bytes()
        summary_manifest = m.encode({'summary-test-20261213.md': summary_ref}, directory='research/runtime/coverage')
        (summary_dir/m.NAME).write_bytes(summary_manifest)
        summary_path.unlink()
        self.assertEqual(read_bytes(summary_path), b'# summary\n')


if __name__ == '__main__':
    unittest.main()
