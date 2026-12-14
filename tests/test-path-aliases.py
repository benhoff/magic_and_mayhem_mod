#!/usr/bin/env python3
"""Unit tests for tools/path_aliases.py and coverage path-relocation checks."""
from contextlib import closing
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))

import path_aliases as pa
from coverage_scoped import View

spec = importlib.util.spec_from_file_location('source_index_mod', TOOLS / 'index-coverage-sources.py')
source_index = importlib.util.module_from_spec(spec)
spec.loader.exec_module(source_index)


class PathAliasTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.git('init', '-q')
        self.git('config', 'user.email', 'test@example.invalid')
        self.git('config', 'user.name', 'Test')
        self.old_rel = 'tools/old-probe.py'
        self.new_rel = 'tools/archive/rendering/old-probe.py'
        self.body = b'print("probe")\n'
        (self.root / 'tools').mkdir(parents=True)
        (self.root / self.old_rel).write_bytes(self.body)
        (self.root / 'research/runtime/coverage').mkdir(parents=True)
        self.git('add', '-A')
        self.git('commit', '-qm', 'initial')

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.root), *args], stderr=subprocess.PIPE).decode().strip()

    def test_exact_move_view_resolution_and_source_index(self):
        dst = self.root / self.new_rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        os.replace(self.root / self.old_rel, dst)
        alias_data = pa.encode({self.old_rel: self.new_rel})
        (self.root / pa.ALIASES).write_bytes(alias_data)
        self.git('add', '-A')

        changed = {self.old_rel, self.new_rel, pa.ALIASES}
        with closing(View(self.root, revision='HEAD')) as old_v, closing(View(self.root, staged=True)) as staged_v:
            moved, rev = pa.check_transition(old_v, staged_v, changed)
            self.assertEqual(moved, {self.old_rel, self.new_rel})
            self.assertEqual(rev, set())
            self.assertEqual(staged_v.raw(self.old_rel), self.body)
            self.assertEqual(staged_v.sha(self.old_rel), staged_v.sha(self.new_rel))

        # Source index maps historical register links to the relocated path.
        reg = {'behaviors': [{'id': 'NR.sample', 'implementation': [self.old_rel], 'tests': [], 'validation_dependencies': []}]}
        refs = source_index.source_references(reg['behaviors'], aliases={self.old_rel: self.new_rel})
        self.assertEqual(refs, {self.new_rel: [{'behavior': 'NR.sample', 'role': 'implementation'}]})

        self.git('commit', '-qm', 'move')

        # Subsequent edit to the archived target must reverse-flag the historical path.
        dst.write_bytes(b'print("modified")\n')
        self.git('add', self.new_rel)
        with closing(View(self.root, revision='HEAD')) as prev_v, closing(View(self.root, staged=True)) as edit_v:
            moved2, rev2 = pa.check_transition(prev_v, edit_v, {self.new_rel})
            self.assertEqual(moved2, set())
            self.assertEqual(rev2, {self.old_rel})

    def test_rejects_content_change_shadowing_and_invalid_paths(self):
        dst = self.root / self.new_rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        (self.root / self.old_rel).unlink()
        dst.write_bytes(b'print("tampered")\n')
        (self.root / pa.ALIASES).write_bytes(pa.encode({self.old_rel: self.new_rel}))
        self.git('add', '-A')

        changed = {self.old_rel, self.new_rel, pa.ALIASES}
        with closing(View(self.root, revision='HEAD')) as old_v, closing(View(self.root, staged=True)) as staged_v:
            with self.assertRaises(ValueError):
                pa.check_transition(old_v, staged_v, changed)

        # Shadowing check when old physical file exists alongside alias
        dst.write_bytes(self.body)
        (self.root / self.old_rel).write_bytes(self.body)
        with self.assertRaises(ValueError):
            pa.resolve(self.root, self.old_rel)

        # Disallowed prefixes, chains, and duplicates
        for bad in (
            {'original/a.bin': 'tools/a.bin'},
            {'tools/a.py': 'research/a.py'},
            {'tools/a.py': 'tools/b.py', 'tools/b.py': 'tools/c.py'},
            {'tools/a.py': 'tools/c.py', 'tools/b.py': 'tools/c.py'},
        ):
            payload = json.dumps({'schema': 1, 'aliases': bad}).encode()
            with self.assertRaises(ValueError):
                pa.decode(payload)

    def test_drawing_corpus_load_tool_resolves_archived_tools(self):
        import drawing_corpus
        surface = drawing_corpus.load_tool('check-surface-fixtures')
        retain = drawing_corpus.load_tool('retain-drawing-session')
        self.assertEqual(surface.ROOT, drawing_corpus.ROOT)
        self.assertTrue(callable(retain.retain))


if __name__ == '__main__':
    unittest.main()
