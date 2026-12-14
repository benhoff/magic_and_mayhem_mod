#!/usr/bin/env python3
"""Exercise the owned scoring launch and the native worker's exact wire results."""
import ctypes
import mmap
import os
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


def channel_atomics(root):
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
    return atomic


class PrimaryAiScoring(unittest.TestCase):
    metadata = dict(origin='menu_action_bridge', source_sha256=launch.SOURCE,
                    resident_world=True, native_render=True, rts_controls_mode='1')

    def test_policy(self):
        with patch.object(launch.platform, 'machine', return_value='aarch64'):
            self.assertIsNone(launch.policy(self.metadata, {}))
            self.assertEqual(launch.policy(self.metadata, {launch.MODE: 'shadow'}).mode, 1)
            self.assertEqual(launch.policy(self.metadata, {launch.MODE: '1'}).mode, 2)
            for field in ('resident_world', 'native_render', 'rts_controls_mode', 'source_sha256'):
                with self.subTest(field=field), self.assertRaises(ValueError):
                    launch.policy(dict(self.metadata, **{field: None}), {launch.MODE: '1'})
            for env in ({launch.MODE: '1', 'MNM_CAMPAIGN_AI_SSE2': '0'},
                        {launch.CHANNEL: 'redirected'}, {launch.MODE: 'bad'}):
                with self.assertRaises(ValueError):
                    launch.policy(self.metadata, env)
            with self.assertRaises(ValueError):
                launch.policy(dict(self.metadata, navigation_performance=True), {launch.MODE: '1'})
            for env in ({launch.TRACE:'1'}, {launch.MODE:'shadow',launch.EVALUATOR:'1'},
                        {launch.MODE:'1',launch.TRACE:'1',launch.EVALUATOR:'shadow'},
                        {launch.MODE:'1',launch.WAKE:'1'}, {launch.WAKE_ACTIVE:'1'}):
                with self.assertRaises(ValueError):
                    launch.policy(self.metadata, env)
            self.assertEqual(launch.policy(self.metadata,{launch.MODE:'1',launch.EVALUATOR:'shadow'}).mode,2)

    def test_automatic_policy_and_overrides(self):
        with patch.object(launch.platform, 'machine', return_value='aarch64'):
            for overrides, expected in (
                    ({}, (2, False, '1', True)),
                    ({launch.WAKE: '0'}, (2, False, '1', False)),
                    ({launch.EVALUATOR: '0'}, (2, False, '0', False)),
                    ({launch.EVALUATOR: 'shadow'}, (2, False, 'shadow', True)),
                    ({launch.TRACE: '1'}, (2, True, '0', False)),
                    ({launch.MODE: '0'}, None),
                    ({launch.MODE: '1'}, (2, False, '0', False)),
                    ({launch.MODE: 'shadow'}, (1, False, '0', False))):
                with self.subTest(overrides=overrides):
                    self.assertEqual(launch.policy(self.metadata, {launch.MODE: 'auto', **overrides}), expected)
            for ineligible in (dict(resident_world=False), dict(rts_controls_mode='0'),
                               dict(navigation_performance=True), dict(source_sha256='other')):
                with self.subTest(ineligible=ineligible):
                    self.assertIsNone(launch.policy({**self.metadata, **ineligible}, {launch.MODE: 'auto'}))
            self.assertIsNone(launch.policy(self.metadata, {launch.MODE: 'auto', 'MNM_CAMPAIGN_AI_SSE2': '0'}))
        with patch.object(launch.platform, 'machine', return_value='x86_64'):
            self.assertIsNone(launch.policy(self.metadata, {launch.MODE: 'auto'}))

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
            atomic = channel_atomics(root)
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

    def test_owned_model_slot(self):
        workdir = ROOT/'working/tests'
        workdir.mkdir(parents=True, exist_ok=True)
        env = {launch.MODE:'1', launch.EVALUATOR:'1', 'MNM_ENGINE_CADENCE_CPU':'1'}
        with tempfile.TemporaryDirectory(dir=workdir) as owned, patch.object(launch.platform, 'machine', return_value='aarch64'):
            root = Path(owned)
            atomic = channel_atomics(root)
            manifest = self.metadata | launch.stage(root, self.metadata, env)
            with launch.supervise(root, manifest, env):
                guest = dict(env)
                launch.authorize(root, manifest, guest)
                self.assertEqual(guest[launch.EVALUATOR_ACTIVE], '1')
                with (root/launch.FILE).open('r+b') as channel, mmap.mmap(channel.fileno(), 0) as wire:
                    self.assertEqual(len(wire),launch.SIZE+launch.EVAL_SIZE)
                    address = ctypes.addressof(ctypes.c_char.from_buffer(wire))
                    base = launch.SIZE
                    model = base + (20+6+128)*4
                    layer_bytes = (1+128*(12+128))*4
                    struct.pack_into('<2I',wire, model,2,2)
                    struct.pack_into('<2i',wire,base+(20+6)*4,0,1)
                    for layer in (0,1):
                        start = model+8+layer*layer_bytes
                        struct.pack_into('<f',wire,start,2.0)
                        for node in (0,1):
                            struct.pack_into('<12f',wire,start+4+node*48,0.0,1.0,*([1.0]*10))
                        struct.pack_into('<4f',wire,start+4+128*48,*([1.0+layer]*4))

                    def submit(ordinal):
                        atomic.publish(address + 5*4, ordinal)
                        deadline = time.monotonic()+2
                        while atomic.observe(address+6*4)!=ordinal:
                            self.assertLess(time.monotonic(),deadline)
                            time.sleep(.0001)
                        return struct.unpack_from('<3I',wire,base+5*4)

                    self.assertEqual(submit(1),(1,0,1))
                    self.assertEqual(struct.unpack_from('<2f',wire,base+20*4),(9.0,18.0))
                    p,q = struct.unpack_from('<2f',wire,base+23*4)
                    self.assertGreater(p,q)
                    self.assertAlmostEqual(p+q,1.0)
                    struct.pack_into('<f',wire,model+8+4+128*48,2.0)
                    self.assertEqual(submit(2),(1,0,1))
                    self.assertEqual(struct.unpack_from('<2f',wire,base+20*4),(10.0,18.0))
                    struct.pack_into('<I',wire,base+4*4,4)
                    self.assertEqual(submit(3)[0],0)
            label,cpu = struct.unpack('<8sQ',(root/launch.CPU_FILE).read_bytes())
            self.assertEqual(label,b'MNMCPU01')
            self.assertGreater(cpu,0)


    def test_request_notification_and_missing_hint(self):
        workdir = ROOT/'working/tests'
        workdir.mkdir(parents=True, exist_ok=True)
        env = {launch.MODE: 'auto'}
        with tempfile.TemporaryDirectory(dir=workdir) as owned, patch.object(launch.platform, 'machine', return_value='aarch64'):
            root = Path(owned)
            atomic = channel_atomics(root)
            manifest = self.metadata | launch.stage(root, self.metadata, env)
            wake = root/launch.WAKE_FILE
            self.assertEqual(wake.read_bytes(), launch.WAKE_HEADER)
            with self.assertRaises(ValueError):
                launch.validate(root, manifest, {**env, launch.WAKE: '0'}, 0)
            with patch.object(launch.subprocess, 'Popen', side_effect=OSError('test failure')):
                with launch.supervise(root, manifest, env):
                    guest = dict(env)
                    launch.authorize(root, manifest, guest)
                    self.assertNotIn(launch.CHANNEL, guest)
                    self.assertNotIn(launch.EVALUATOR_ACTIVE, guest)
                    self.assertNotIn(launch.WAKE_ACTIVE, guest)
            with launch.supervise(root, manifest, env):
                guest = dict(env)
                launch.authorize(root, manifest, guest)
                self.assertEqual(guest[launch.EVALUATOR_ACTIVE], '1')
                self.assertEqual(guest[launch.WAKE_ACTIVE], '1')
                with ((root/launch.FILE).open('r+b') as channel,
                      mmap.mmap(channel.fileno(), 0) as wire, wake.open('r+b', buffering=0) as hints):
                    address = ctypes.addressof(ctypes.c_char.from_buffer(wire))

                    def await_reply(request):
                        deadline = time.monotonic() + 1
                        while atomic.observe(address+6*4) != request:
                            self.assertLess(time.monotonic(), deadline)
                            time.sleep(.0002)

                    # A hint without a published request has no ownership.
                    os.pwrite(hints.fileno(), struct.pack('<I', 19), 8)
                    deadline = time.monotonic() + 1
                    while not struct.unpack('<6I', wake.read_bytes())[3]:
                        self.assertLess(time.monotonic(), deadline)
                        time.sleep(.0002)
                    self.assertEqual(atomic.observe(address+6*4), 0)
                    atomic.publish(address+5*4, 1)
                    self.assertEqual(os.pwrite(hints.fileno(), struct.pack('<I', 1), 8), 4)
                    await_reply(1)

                    # Omit the hint. The worker must acknowledge the request
                    # and continue in polling mode even without another hint.
                    request = 2
                    for request in range(2, 6):
                        time.sleep(.008)
                        atomic.publish(address+5*4, request)
                        await_reply(request)
                        if struct.unpack('<6I', wake.read_bytes())[5]:
                            break
                    self.assertEqual(struct.unpack('<6I', wake.read_bytes())[4:], (1, 1))
                    atomic.publish(address+5*4, request+1)
                    await_reply(request+1)


if __name__ == '__main__':
    unittest.main()
