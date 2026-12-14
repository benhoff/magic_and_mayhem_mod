#!/usr/bin/env python3
"""Unit tests for subsystem-sharded register support (tools/coverage_register.py)."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / 'tools'
sys.path.insert(0, str(TOOLS))

from coverage_register import (  # noqa: E402
    REGISTER,
    assemble_register,
    canonical_bytes,
    load_register,
    split_register,
    verify_roundtrip,
)
from coverage_gate import load_json  # noqa: E402


class RegisterShardTests(unittest.TestCase):
    def sample_register(self):
        return {
            'schema': 1,
            'scope': 'Synthetic sharded register test',
            'builds': [{'id': 'b1', 'source_sha256': 'a' * 64, 'inventory': 'research/inv.json', 'inventory_sha256': 'b' * 64}],
            'behaviors': [
                {'id': 'AI.planner', 'status': {'implementation': 'scoped', 'comparison': 'none', 'replacement': 'none'}, 'evidence': ['AI.ev1'], 'documents': [], 'implementation': [], 'tests': [], 'original': []},
                {'id': 'GP.mana', 'status': {'implementation': 'partial', 'comparison': 'none', 'replacement': 'none'}, 'evidence': ['GP.ev1'], 'documents': [], 'implementation': [], 'tests': [], 'original': []},
                {'id': 'NR.terrain', 'status': {'implementation': 'scoped', 'comparison': 'recorded', 'replacement': 'none'}, 'evidence': ['NR.ev1'], 'documents': [], 'implementation': [], 'tests': [], 'original': []},
            ],
            'evidence': [
                {'id': 'AI.ev1', 'kind': 'static', 'record': 'research/runtime/ai.json'},
                {'id': 'GP.ev1', 'kind': 'static', 'record': 'research/runtime/gp.json'},
                {'id': 'NR.ev1', 'kind': 'static', 'record': 'research/runtime/nr.json'},
            ],
            'scenarios': [
                {'id': 'AI.scen1', 'behaviors': ['AI.planner'], 'evidence': ['AI.ev1'], 'tests': []},
                {'id': 'NR.scen1', 'behaviors': ['NR.terrain'], 'evidence': ['NR.ev1'], 'tests': []},
            ],
            'dispatch_tables': [],
            'recovered_ranges': [],
            'classifications': [],
            'api_bindings': [],
        }

    def test_monolithic_passthrough_and_lossless_roundtrip(self):
        reg = self.sample_register()
        self.assertIs(assemble_register(reg, lambda _: b''), reg)
        summary = verify_roundtrip(reg)
        self.assertEqual(summary['subsystems'], 3)
        self.assertEqual(summary['counts'], {'behaviors': 3, 'evidence': 3, 'scenarios': 2})

    def test_load_register_and_gate_load_json_read_sharded_layout(self):
        reg = self.sample_register()
        manifest, shards = split_register(reg)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / REGISTER).parent.mkdir(parents=True, exist_ok=True)
            (root / REGISTER).write_bytes(canonical_bytes(manifest))
            for rel, data in shards.items():
                target = root / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)

            loaded = load_register(root)
            self.assertEqual({b['id']: b for b in loaded['behaviors']}, {b['id']: b for b in reg['behaviors']})
            self.assertEqual({e['id']: e for e in loaded['evidence']}, {e['id']: e for e in reg['evidence']})
            self.assertEqual({s['id']: s for s in loaded['scenarios']}, {s['id']: s for s in reg['scenarios']})

            # coverage_gate.load_json transparently assembles sharded register.json
            via_gate = load_json(root, REGISTER)
            self.assertEqual(via_gate, loaded)

            # Tampering with any shard fails immediately on SHA-256 verification.
            first_shard = next(iter(shards))
            (root / first_shard).write_text('{"schema": 1, "subsystem": "AI", "behaviors": []}\n')
            with self.assertRaisesRegex(ValueError, 'hash mismatch'):
                load_register(root)

    def test_duplicate_id_across_shards_refused(self):
        reg = self.sample_register()
        manifest, shards = split_register(reg)
        # Inject an inline duplicate behavior ID into the manifest.
        manifest['behaviors'] = [reg['behaviors'][0]]
        with self.assertRaisesRegex(ValueError, 'Duplicate behaviors ID'):
            assemble_register(manifest, lambda rel: shards[rel])

    def test_scoped_view_assembles_sharded_register_from_git(self):
        from coverage_scoped import View
        reg = self.sample_register()
        manifest, shards = split_register(reg)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            subprocess.run(['git', '-C', str(root), 'init', '-q'], check=True)
            subprocess.run(['git', '-C', str(root), 'config', 'user.email', 'test@example.com'], check=True)
            subprocess.run(['git', '-C', str(root), 'config', 'user.name', 'Test'], check=True)
            (root / REGISTER).parent.mkdir(parents=True, exist_ok=True)
            (root / REGISTER).write_bytes(canonical_bytes(manifest))
            for rel, data in shards.items():
                target = root / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
            subprocess.run(['git', '-C', str(root), 'add', '.'], check=True)
            subprocess.run(['git', '-C', str(root), 'commit', '-qm', 'sharded register'], check=True)
            view = View(root, revision='HEAD')
            try:
                assembled = view.value(REGISTER)
            finally:
                view.close()
            self.assertEqual(len(assembled['behaviors']), 3)
            self.assertEqual(len(assembled['evidence']), 3)
            self.assertEqual(len(assembled['scenarios']), 2)

    def test_write_update_metadata_git_load_and_artifact_exclusion(self):
        from coverage_evidence import artifact
        from coverage_register import load_register_from_git, update_register_metadata, write_register
        self.assertFalse(artifact('research/runtime/coverage/subsystems/AI.json'))
        reg = self.sample_register()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            subprocess.run(['git', '-C', str(root), 'init', '-q'], check=True)
            subprocess.run(['git', '-C', str(root), 'config', 'user.email', 'test@example.com'], check=True)
            subprocess.run(['git', '-C', str(root), 'config', 'user.name', 'Test'], check=True)
            written = write_register(root, reg, shard=True)
            self.assertIn(REGISTER, written)
            self.assertEqual(len(written), 4)  # manifest + AI + NR + SHARED
            # Metadata-only update touches only the compact manifest, not shards.
            ai_path = root / 'research/runtime/coverage/subsystems/AI.json'
            ai_before = ai_path.read_bytes()
            update_register_metadata(root, {'code_index': {'path': 'research/runtime/coverage/source-index-test.json', 'sha256': 'a' * 64}})
            self.assertEqual(ai_path.read_bytes(), ai_before)
            reloaded = load_register(root)
            self.assertEqual(reloaded['code_index']['sha256'], 'a' * 64)
            self.assertEqual(len(reloaded['behaviors']), 3)
            subprocess.run(['git', '-C', str(root), 'add', '.'], check=True)
            subprocess.run(['git', '-C', str(root), 'commit', '-qm', 'sharded'], check=True)
            from_git = load_register_from_git(root, 'HEAD')
            self.assertEqual(from_git, reloaded)

    def test_all_registered_behaviors_have_subsystem_and_ui_tolerates_missing(self):
        from coverage_ui import spell_view, track_view
        reg = load_register(ROOT)
        missing = [b['id'] for b in reg['behaviors'] if not b.get('subsystem')]
        self.assertEqual(missing, [])
        # Defensive check: UI views do not crash if a synthetic behavior omits subsystem.
        synthetic = [{'id': 'X.one', 'kind': 'recovered', 'status': {'implementation': 'none', 'comparison': 'none', 'integration': 'none', 'replacement': 'none'}, 'evidence': []}]
        tracks = track_view({'tracks': [{'id': 'rendering', 'title': 'R', 'subsystems': ['native_rendering'], 'milestones': []}]}, synthetic, [])
        self.assertEqual(tracks[0]['behaviors'], [])
        self.assertEqual(spell_view({'spell_progress': {'unused_behaviors': [], 'groups': [], 'spells': []}}, synthetic)['named_behaviors'], [])


if __name__ == '__main__':
    unittest.main()
