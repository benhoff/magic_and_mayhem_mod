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


if __name__ == '__main__':
    unittest.main()
