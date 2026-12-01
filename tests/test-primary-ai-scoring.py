#!/usr/bin/env python3
"""Exercise the owned scoring launch and the native worker's exact wire results."""
import ctypes
import mmap
from pathlib import Path
import random
import struct
import subprocess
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
            # Publish ordinals with the same atomic width as the PE32 guest.
            # struct.pack_into can temporarily clear the destination while packing.
            atomic_library = root/'channel-atomics.so'
            subprocess.run(['clang', '-std=c11', '-shared', '-fPIC', '-x', 'c', '-',
                            '-o', str(atomic_library)], check=True, text=True, input="""
#include <stdint.h>
#include <stdatomic.h>
void publish(_Atomic uint32_t *word, uint32_t value) {
    atomic_store_explicit(word, value, memory_order_release);
}
uint32_t observe(const _Atomic uint32_t *word) {
    return atomic_load_explicit(word, memory_order_acquire);
}
""")
            atomic = ctypes.CDLL(str(atomic_library))
            atomic.publish.argtypes = (ctypes.c_void_p, ctypes.c_uint32)
            atomic.publish.restype = None
            atomic.observe.argtypes = (ctypes.c_void_p,)
            atomic.observe.restype = ctypes.c_uint32
            manifest = self.metadata | launch.stage(root, self.metadata, env)
            with launch.supervise(root, manifest, env):
                guest = dict(env)
                launch.authorize(root, manifest, guest)
                self.assertIn(launch.CHANNEL, guest)
                with (root/launch.FILE).open('r+b') as channel, mmap.mmap(channel.fileno(), launch.SIZE) as wire:
                    address = ctypes.addressof(ctypes.c_char.from_buffer(wire))
                    sequence = 0

                    def submit(count, inputs=(), matrix=()):
                        nonlocal sequence
                        sequence += 1
                        struct.pack_into('<I', wire, 7*4, count)
                        wire[64:64+4*len(inputs)] = floats(inputs)
                        matrix_start = 64 + 128*4
                        wire[matrix_start:matrix_start+4*len(matrix)] = floats(matrix)
                        atomic.publish(address + 5*4, sequence)
                        deadline = time.monotonic() + 2
                        while atomic.observe(address + 6*4) != sequence:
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
                    # An earlier rounding must stay inexact. Invalid or
                    # cancelled intermediate scores must refuse the layer.
                    rounded = 1.0 + 2**-23
                    self.assertEqual(submit(1, [rounded], [rounded]), (1, 0x3f800003, 1))
                    self.assertEqual(submit(2, [1, 0], [1, 1, 1, 1]), (1, 0x3f800000, 0))
                    self.assertEqual(submit(1, [2], [-3]), (1, 0xc1400000, 0))
                    self.assertEqual(submit(2, [1, 1], [1, -1, 3, 4])[0], 0)
                    self.assertEqual(submit(2, [1, 1], [1, 1, float('nan'), 1])[0], 0)
                    self.assertEqual(submit(1, [2**-63], [1])[0], 0)
                    self.assertEqual(submit(1, [2**90], [2**90])[0], 0)
                    self.assertEqual(submit(1, [2], [3]), (1, 0x41400000, 0))
                with self.assertRaises(ValueError):
                    launch.authorize(root, manifest, dict(env))
            self.assertNotIn('MNM_PRIMARY_AI_READY', env)


if __name__ == '__main__':
    unittest.main()
