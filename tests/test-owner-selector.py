#!/usr/bin/env python3
import subprocess
import json
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import owner_selector_launch as launch
from primary_ai_launch import SOURCE
from owner_selector_diagnostics import diagnostics


class Selector(unittest.TestCase):
    metadata = dict(source_sha256=SOURCE, origin='menu_action_bridge', resident_world=True,
                    native_render=True, rts_controls_mode='1')
    env = {'MNM_ENEMY_TASK_SELECTION': '1', 'MNM_ENEMY_TASK_SELECTION_ACTIVE': '1'}

    def test_guards(self):
        self.assertEqual(launch.stage(ROOT, {}, {}), {})
        for extra in ({launch.MODE: 'yes'}, {launch.CHANNEL: 'bad'},
                      {launch.MODE: '1', 'MNM_ENEMY_TASK_SELECTION': '0'}):
            with self.assertRaises(ValueError):
                launch.selected(self.metadata, self.env | extra)
        for key in ('source_sha256', 'origin', 'resident_world', 'native_render', 'rts_controls_mode'):
            with self.assertRaises(ValueError):
                launch.selected(self.metadata | {key: None}, self.env | {launch.MODE: 'shadow'})

    def test_combined_guards(self):
        env = self.env | {launch.MODE: 'sweep6'}
        self.assertEqual(launch.selected(self.metadata, env), 6)
        for key in (launch.KIND6_CHANNEL, 'MNM_OWNER_KIND6_NATIVE', 'MNM_HOSTILE_PREPARATION',
                    'MNM_HOSTILE_TARGET_PROBES', 'MNM_HOSTILE_CANDIDATE'):
            with self.assertRaises(ValueError):
                launch.selected(self.metadata, env | {key: '1'})

    def test_unavailable(self):
        env = self.env | {launch.MODE: '1'}
        with patch.object(launch, 'stage_worker', return_value=None):
            meta = self.metadata | launch.stage(ROOT, self.metadata, env)
        with launch.supervise(ROOT, meta, env):
            launch.authorize(ROOT, meta, env)
            self.assertNotIn(launch.CHANNEL, env)

    def test_stop_snapshot(self):
        with TemporaryDirectory(dir=ROOT/'working') as directory:
            guest = Path(directory)/'guest'
            self.compile_peer(guest)
            for case in ('start_clock', 'wait_clock', 'wake_seek', 'wake_short',
                         'changed_input', 'deadline', 'late'):
                with self.subTest(case=case), TemporaryDirectory(dir=directory) as session:
                    root = Path(session)
                    env = self.env | {launch.MODE: 'ranking'}
                    meta = self.metadata | launch.stage(root, self.metadata, env)
                    channel = root/launch.FILE
                    with launch.supervise(root, meta, env):
                        subprocess.run([guest, channel, root/(launch.FILE + '.wake'),
                                        '--diagnose-' + case], check=True, timeout=5)
                    decoded = json.loads(subprocess.check_output(
                        [sys.executable, '-B', ROOT/'tools/profile-owner-selector.py', '--channel', channel]))
                    self.assertEqual(decoded['local_after_stop'], 1)
                    self.assertEqual(decoded['deadline_ms'], 8)
                    detail = decoded['stop']
                    self.assertEqual(detail['reason'], 'deadline' if case == 'late' else case)
                    self.assertEqual((detail['event'], detail['count'], detail['slot']), ('begin', 54, 3))
                    self.assertEqual(detail['sequence'], int(case != 'start_clock'))
                    self.assertEqual(detail['win32_error'], 47 if case == 'wake_seek' else 0)
                    if case in ('late', 'deadline'):
                        self.assertEqual(decoded['final_reply'], 1)
                        self.assertEqual(detail['reply_at_stop'], int(case == 'deadline'))
                        self.assertEqual(detail['elapsed_ms'], 8)
                    elif case != 'changed_input':
                        self.assertIsNone(detail['elapsed_ms'])

    @staticmethod
    def compile_peer(executable):
        subprocess.run(['clang', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-function', ROOT/'tests/owner-selector-channel.c',
                        '-o', executable], check=True)

    def test_exchange(self):
        for mode, args in (('1', []), ('shadow', []), ('1', ['--batch']), ('shadow', ['--batch']),
                           ('transitions', []), ('transitions', ['--batch']),
                           ('transitions', ['--timeout']), ('transitions', ['--stale']),
                           ('transitions', ['--invalid']), ('transitions', ['--refusal']),
                           ('sweep', ['--owners']), ('sweep', ['--wrong-owner']), ('sweep', ['--sweep-draw']),
                           ('ranking', ['--authority']), ('ranking', ['--weighted']),
                           ('ranking', ['--pending']), ('ranking', ['--after-draw']),
                           ('ranking', ['--reuse']), ('ranking', ['--bad-rank']), ('ranking', ['--refusal'])):
            with TemporaryDirectory(dir=ROOT/'working') as directory:
                root = Path(directory)
                env = self.env | {launch.MODE: mode}
                meta = self.metadata | launch.stage(root, self.metadata, env)
                with self.assertRaises(ValueError):
                    launch.validate(root, meta, env | {launch.MODE: '0'}, 0)
                self.compile_peer(root/'guest')
                with launch.supervise(root, meta, env):
                    self.assertEqual(env[launch.READY], '1')
                    launch.authorize(root, meta, env)
                    self.assertTrue(env[launch.CHANNEL].endswith(launch.FILE))
                    subprocess.run([root/'guest', root/launch.FILE, root/(launch.FILE + '.wake'), *args],
                                   check=True, timeout=5)
                if args != ['--pending']:  # raw requests outside the step protocol
                    info = diagnostics((root/launch.FILE).read_bytes())
                    if args == ['--owners']:
                        self.assertEqual(info['sweeps'], dict(started=2, resumed=1, imported=1,
                                                             yielded=3, finished=1))
                    elif args == ['--wrong-owner']:
                        self.assertEqual(info['stop']['reason'], 'batch_context')
                    elif args in (['--reuse'], ['--after-draw'], ['--sweep-draw']):
                        self.assertTrue(info['stop']['draw_already_taken'])
                        self.assertEqual(info['stop']['event'], 'resolve')
                        self.assertEqual(info['stop']['reason'], 'wake_write')
                        self.assertEqual(info['timing']['offer']['samples'], 1)
                    elif args == ['--weighted']:
                        self.assertIsNone(info['stop'])
                        self.assertEqual(info['timing']['resolve']['samples'], 3)
                    elif args == ['--refusal']:
                        self.assertIsNone(info['stop'])
                    elif args == ['--stale']:
                        self.assertEqual(info['stop']['reason'], 'batch_context')
                        self.assertEqual(info['stop']['event'], 'exhausted')
                    elif args == ['--batch'] and mode == '1':
                        self.assertEqual(info['stop']['reason'], 'disagreement')
                        self.assertEqual(info['stop']['phase'], 'batch')
                env.pop(launch.CHANNEL)
                with self.assertRaises(ValueError):
                    launch.validate(root, meta, env, 0)


if __name__ == '__main__':
    unittest.main()
