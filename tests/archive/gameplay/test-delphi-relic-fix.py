#!/usr/bin/env python3
"""Exact installed script edits, private staging and launch selection controls."""
import argparse
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import delphi_relic_fix as fix
from coverage_evidence import write_report


class DelphiTests(unittest.TestCase):
    def test_exact_edits_and_idempotence(self):
        self.assertEqual(fix.digest(SCRIPT_BYTES), fix.ORIGINAL_SHA256)
        result = fix.patch_bytes(SCRIPT_BYTES)
        self.assertEqual(fix.patch_bytes(result), result)
        self.assertEqual(fix.original_bytes(result), SCRIPT_BYTES)
        self.assertEqual(len(result)-len(SCRIPT_BYTES), len(fix.EVENTS)*len(fix.GUARD))
        original = SCRIPT_BYTES.split(b'[EVENT_')
        changed = result.split(b'[EVENT_')
        self.assertEqual(len(original), len(changed))
        for before, after in zip(original[1:], changed[1:]):
            number = int(before.split(b']', 1)[0])
            if number in fix.EVENTS:
                self.assertEqual(after, before.replace(b']\r\n', b']\r\n'+fix.GUARD, 1))
            else:
                self.assertEqual(after, before)

    def test_drift_and_partial_patch_refuse(self):
        result = fix.patch_bytes(SCRIPT_BYTES)
        for data in (b'', SCRIPT_BYTES[:-1], SCRIPT_BYTES+b'\r\n',
                     result.replace(fix.GUARD, b'', 1),
                     result.replace(b'IS_VISIBLE', b'INVISIBLE', 1)):
            with self.subTest(digest=fix.digest(data)), self.assertRaises(ValueError):
                fix.patch_bytes(data)

    def test_private_copy_and_atomic_hardlink_separation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root/'source.cfg'
            source.write_bytes(SCRIPT_BYTES)
            game = root/'working/runtime/game'
            target = game/fix.SCRIPT
            target.parent.mkdir(parents=True)
            target.hardlink_to(source)
            result = fix.stage(root, game)
            self.assertTrue(result['applied'])
            self.assertEqual(source.read_bytes(), SCRIPT_BYTES)
            self.assertEqual(target.read_bytes(), fix.patch_bytes(SCRIPT_BYTES))
            self.assertEqual(fix.stage(root, game), result)

    def test_unknown_script_preserved(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            game = root/'working/game'
            target = game/fix.SCRIPT
            target.parent.mkdir(parents=True)
            target.write_bytes(SCRIPT_BYTES+b'; custom\r\n')
            before = target.read_bytes()
            self.assertFalse(fix.stage(root, game)['applied'])
            self.assertEqual(target.read_bytes(), before)

    def test_unsafe_writes_refuse_and_disabled_does_no_io(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            game = root/'working/game'
            target = game/fix.SCRIPT
            target.parent.mkdir(parents=True)
            other = root/'source.cfg'
            other.write_bytes(SCRIPT_BYTES)
            target.symlink_to(other)
            with self.assertRaises(ValueError):
                fix.stage(root, game)
            for unsafe in (root/'original', root/'working/check-inputs/game'):
                with self.assertRaises(ValueError):
                    fix.stage(root, unsafe)
            self.assertEqual(fix.stage(root, game, enabled=False), {'enabled': False})
            self.assertEqual(other.read_bytes(), SCRIPT_BYTES)

    def test_launcher_staging_uses_guard_and_passive_observation_does_not(self):
        # Execute the actual prepare() prefix through its first staging call;
        # stop there, before any renderer builds or executable modifications.
        spec = importlib.util.spec_from_file_location('delphi_menu_prepare', ROOT/'tools/prepare-menu-observer.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        import experiment_environment
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root/'working/source'
            source.mkdir(parents=True)
            (source/'Chaos.exe').write_bytes(b'fixture executable')
            module.REPO = root
            module.HASH = fix.digest(b'fixture executable')

            def stage(_root, target, _source, **_kwargs):
                (target/fix.SCRIPT).parent.mkdir(parents=True)
                (target/fix.SCRIPT).write_bytes(SCRIPT_BYTES)

            class StopAfterGuard(Exception):
                pass

            real_stage = fix.stage
            calls = []

            def guard(root, game, *, enabled):
                result = real_stage(root, game, enabled=enabled)
                calls.append((enabled, (game/fix.SCRIPT).read_bytes(), result))
                raise StopAfterGuard()

            with patch.dict('os.environ', {}, clear=True), \
                    patch.object(module, 'build_adapter', return_value=Path('unused.dll')), \
                    patch.object(experiment_environment, 'stage', side_effect=stage), \
                    patch.object(fix, 'stage', side_effect=guard):
                for options in ({'actions': True}, {}, {'campaign_observe': True, 'original_gameplay': True}):
                    with self.assertRaises(StopAfterGuard):
                        module.prepare(source_game=source, **options)
            self.assertEqual([c[0] for c in calls], [True, False, False])
            self.assertEqual(calls[0][1], fix.patch_bytes(SCRIPT_BYTES))
            self.assertEqual(calls[1][1], SCRIPT_BYTES)
            self.assertEqual(calls[2][1], SCRIPT_BYTES)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--script', type=Path, required=True, help='Read-only original installed GreekScript4.CFG')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    SCRIPT_BYTES = args.script.read_bytes()
    sources = {p: fix.digest((ROOT/p).read_bytes()) for p in (
        'tools/delphi_relic_fix.py', 'tools/prepare-menu-observer.py',
        'tools/run-game.sh', 'tests/test-delphi-relic-fix.py')}
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(DelphiTests))
    report = {'success': result.wasSuccessful(), 'tests': result.testsRun,
              'sources': sources, 'script_sha256': fix.digest(SCRIPT_BYTES),
              'patched_sha256': fix.digest(fix.patch_bytes(SCRIPT_BYTES)),
              'scope': __doc__, 'live_validated': False,
              'source_stable': all(fix.digest((ROOT/p).read_bytes()) == h for p, h in sources.items())}
    if args.report:
        write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    raise SystemExit(0 if report['success'] and report['source_stable'] else 1)
