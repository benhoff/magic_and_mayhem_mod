#!/usr/bin/env python3
"""Exercise the native scheduler program through its real file transport."""
import mmap
from pathlib import Path
import platform
import struct
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import owner_count_slice_launch as launch

REQUEST = struct.Struct('<4I')
PROGRAM = struct.Struct('<88I')
NOTIFY = launch.SIZE - 12


@unittest.skipUnless(sys.platform == 'linux' and sys.byteorder == 'little',
                     'needs Linux little-endian shared files')
class OwnerCountSlice(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        scratch = tempfile.TemporaryDirectory()
        cls.addClassCleanup(scratch.cleanup)
        cls.folder = Path(scratch.name)
        cls.worker = cls.folder/launch.WORKER
        subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra',
                        '-Werror', '-pedantic-errors', str(ROOT/'tools/owner-count-slice-worker.cpp'),
                        '-o', str(cls.worker)], check=True)

    def request(self, total, held, valid=True):
        with tempfile.TemporaryDirectory(dir=self.folder) as folder:
            channel = Path(folder)/launch.FILE
            channel.write_bytes(launch.header(0))
            with channel.open('r+b', buffering=0) as file, mmap.mmap(file.fileno(), 0) as wire:
                with subprocess.Popen([self.worker, channel], stdin=subprocess.DEVNULL) as worker:
                    try:
                        deadline = time.monotonic() + 2
                        while wire[12:16] != struct.pack('<I', 1):
                            self.assertIsNone(worker.poll())
                            self.assertLess(time.monotonic(), deadline)
                            time.sleep(.001)
                        self.assertEqual(wire[16:], bytes(launch.SIZE - 16))
                        wire[32:48] = REQUEST.pack(23, 9, total, held)
                        wire[16:20] = struct.pack('<I', 1)
                        file.seek(NOTIFY)
                        file.write(struct.pack('<I', 1))
                        self.assertEqual(worker.wait(timeout=2), 0 if valid else 2)
                        self.assertEqual(struct.unpack_from('<3I', wire, 20),
                                         (1, 1, 0) if valid else (0, 0, 0))
                        return PROGRAM.unpack_from(wire, 48)
                    finally:
                        if worker.poll() is None:
                            worker.kill()

    def test_complete_program(self):
        for total, held in ((1, 0), (2, 1), (19, 2), (20, 3), (1000000, 4)):
            with self.subTest(total=total, held=held):
                program = self.request(total, held)
                self.assertEqual(program[:3], (total // 2, total - total // 2, bool(held)))
                for phase in range(5):
                    for mask in range(16):
                        queued = [p for p in (1, 2, 3, 4) if mask & (1 << (p - 1))]
                        expected = min((p for p in queued if p >= phase), default=0)
                        self.assertEqual(program[3 + phase * 16 + mask], expected)
                self.assertEqual(program[-5:], (7, 4, 14, 8, 8))

    def test_bad_request_is_unanswered(self):
        for total, held in ((0, 0), (1000001, 2), (18, 5)):
            with self.subTest(total=total, held=held):
                self.assertTrue(all(word == 0 for word in self.request(total, held, False)))

    def test_cached_artifact_matches_the_unbound_program(self):
        cache = self.folder/'cache.bin'
        subprocess.run([self.worker, '--cache', cache], check=True)
        raw = cache.read_bytes()
        self.assertEqual(len(raw), launch.CACHE_BYTES)
        self.assertEqual(raw[:12], launch.CACHE_PREFIX)
        static = PROGRAM.unpack_from(raw, 12)
        self.assertEqual(static[:3], (0, 0, 0))
        self.assertEqual(static[3:], self.request(21, 4)[3:])

    def test_admission_is_opt_in(self):
        metadata = {'source_sha256': launch.SOURCE, 'origin': 'menu_action_bridge',
                    'resident_world': True, 'native_render': True, 'rts_controls_mode': '1'}
        self.assertFalse(launch.selected(metadata, {}))
        with self.assertRaises(ValueError):
            launch.selected(metadata, {launch.CHANNEL: 'external'})
        with self.assertRaises(ValueError):
            launch.selected(metadata, {launch.CACHE_CHANNEL: 'external'})
        if platform.machine() == 'aarch64':
            self.assertEqual(launch.selected(metadata | {'rts_controls_mode': 'selection'},
                                             {launch.MODE: 'cached'}), 'cached')
            self.assertTrue(launch.selected(metadata, {launch.MODE: '1'}))
            with self.assertRaises(ValueError):
                launch.selected(metadata | {'rts_controls_mode': 'selection'}, {launch.MODE: '1'})
            with self.assertRaises(ValueError):
                launch.selected(metadata | {'navigation_performance': True}, {launch.MODE: '1'})


if __name__ == '__main__':
    unittest.main()
