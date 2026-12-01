#!/usr/bin/env python3
"""Exercise the owned scoring launch and the native worker's exact wire results."""
import mmap
from pathlib import Path
import random
import struct
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import primary_ai_launch as launch


class PrimaryAiScoring(unittest.TestCase):
    metadata = dict(origin='menu_action_bridge', source_sha256=launch.SOURCE,
                    resident_world=True, native_render=True, rts_controls_mode='1')

    def test_policy(self):
        with patch.object(launch.platform, 'machine', return_value='aarch64'):
            self.assertIsNone(launch.policy(self.metadata, {}))
            self.assertEqual(launch.policy(self.metadata, {launch.MODE: 'shadow'}), 1)
            self.assertEqual(launch.policy(self.metadata, {launch.MODE: '1'}), 2)
            for field in ('resident_world', 'native_render', 'rts_controls_mode', 'source_sha256'):
                with self.subTest(field=field), self.assertRaises(ValueError):
                    launch.policy(dict(self.metadata, **{field: None}), {launch.MODE: '1'})
            for env in ({launch.MODE: '1', 'MNM_CAMPAIGN_AI_SSE2': '0'},
                        {launch.CHANNEL: 'redirected'}, {launch.MODE: 'bad'}):
                with self.assertRaises(ValueError):
                    launch.policy(self.metadata, env)
            with self.assertRaises(ValueError):
                launch.policy(dict(self.metadata, navigation_performance=True), {launch.MODE: '1'})

    def test_exact_layers_and_refusals(self):
        workdir = ROOT/'working/tests'
        workdir.mkdir(parents=True, exist_ok=True)
        rng = random.Random(0x4769f9)

        def floats(values):
            return struct.pack(f'<{len(values)}f', *values)

        def f32(value):
            return struct.unpack('<f', floats([value]))[0]

        env = {launch.MODE: 'shadow'}
        with tempfile.TemporaryDirectory(dir=workdir) as owned, patch.object(launch.platform, 'machine', return_value='aarch64'):
            root = Path(owned)
            manifest = self.metadata | launch.stage(root, self.metadata, env)
            with launch.supervise(root, manifest, env):
                guest = dict(env)
                launch.authorize(root, manifest, guest)
                self.assertIn(launch.CHANNEL, guest)
                with (root/launch.FILE).open('r+b') as channel, mmap.mmap(channel.fileno(), launch.SIZE) as wire:
                    sequence = 0

                    def submit(count, inputs=(), matrix=()):
                        nonlocal sequence
                        sequence += 1
                        struct.pack_into('<I', wire, 7*4, count)
                        wire[64:64+4*len(inputs)] = floats(inputs)
                        matrix_start = 64 + 128*4
                        wire[matrix_start:matrix_start+4*len(matrix)] = floats(matrix)
                        struct.pack_into('<I', wire, 5*4, sequence)
                        deadline = time.monotonic() + 2
                        while struct.unpack_from('<I', wire, 6*4)[0] != sequence:
                            self.assertLess(time.monotonic(), deadline)
                            time.sleep(.0001)
                        return struct.unpack_from('<3I', wire, 8*4)

                    for count in (1, 7, 21, 72, 128):
                        for _ in range(4):
                            inputs = [f32(rng.uniform(.125, 1.0)) for _ in range(count)]
                            matrix = [f32(rng.uniform(.125, 1.0)) for _ in range(count*count)]
                            expected = 0.0
                            for row, factor in enumerate(inputs):
                                for col, value in enumerate(inputs):
                                    expected = f32((matrix[row*count+col]*value)*factor+expected)
                            accepted, score, inexact = submit(count, inputs, matrix)
                            self.assertEqual(accepted, 1)
                            self.assertEqual(struct.pack('<I', score), floats([expected]))
                            self.assertIn(inexact, (0, 1))
                    self.assertEqual(submit(0)[0], 0)
                    self.assertEqual(submit(129)[0], 0)
                    for special in (0.0, float('nan'), float('inf'), 2**-149):
                        self.assertEqual(submit(1, [1], [special])[0], 0)
                    self.assertEqual(submit(1, [2], [3]), (1, 0x41400000, 0))
                with self.assertRaises(ValueError):
                    launch.authorize(root, manifest, dict(env))
            self.assertNotIn('MNM_PRIMARY_AI_READY', env)


if __name__ == '__main__':
    unittest.main()
