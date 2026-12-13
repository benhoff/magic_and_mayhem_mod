#!/usr/bin/env python3
import subprocess
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import owner_selector_launch as launch
from primary_ai_launch import SOURCE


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

    def test_unavailable(self):
        env = self.env | {launch.MODE: '1'}
        with patch.object(launch, 'stage_worker', return_value=None):
            meta = self.metadata | launch.stage(ROOT, self.metadata, env)
        with launch.supervise(ROOT, meta, env):
            launch.authorize(ROOT, meta, env)
            self.assertNotIn(launch.CHANNEL, env)

    def test_exchange(self):
        for mode, args in (('1', []), ('shadow', []), ('1', ['--batch']), ('shadow', ['--batch']),
                           ('transitions', []), ('transitions', ['--batch']),
                           ('transitions', ['--timeout']), ('transitions', ['--stale']),
                           ('transitions', ['--invalid']), ('transitions', ['--refusal']),
                           ('ranking', ['--authority']), ('ranking', ['--weighted']),
                           ('ranking', ['--pending']), ('ranking', ['--after-draw']),
                           ('ranking', ['--reuse']), ('ranking', ['--bad-rank']), ('ranking', ['--refusal'])):
            with TemporaryDirectory(dir=ROOT/'working') as directory:
                root = Path(directory)
                env = self.env | {launch.MODE: mode}
                meta = self.metadata | launch.stage(root, self.metadata, env)
                with self.assertRaises(ValueError):
                    launch.validate(root, meta, env | {launch.MODE: '0'}, 0)
                subprocess.run(['clang', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror',
                                '-Wno-unused-function', ROOT/'tests/owner-selector-channel.c',
                                '-o', root/'guest'], check=True)
                with launch.supervise(root, meta, env):
                    self.assertEqual(env[launch.READY], '1')
                    launch.authorize(root, meta, env)
                    self.assertTrue(env[launch.CHANNEL].endswith(launch.FILE))
                    subprocess.run([root/'guest', root/launch.FILE, root/(launch.FILE + '.wake'), *args],
                                   check=True, timeout=5)
                env.pop(launch.CHANNEL)
                with self.assertRaises(ValueError):
                    launch.validate(root, meta, env, 0)


if __name__ == '__main__':
    unittest.main()
