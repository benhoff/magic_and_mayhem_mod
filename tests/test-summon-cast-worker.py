#!/usr/bin/env python3
"""Exercise installed tickets through the real native worker and launcher."""
import mmap
from pathlib import Path
import struct
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import summon_cast_launch as launch


class SummonCastWorkerTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(dir=ROOT / 'working')
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.metadata = dict(source_sha256=launch.SOURCE, origin='menu_action_bridge',
                             resident_world=True, native_render=True, rts_controls_mode='1')
        self.env = {launch.MODE: '1', 'MNM_RTS_CONTROLS_ACTIVE': '1'}

    def test_launcher_admission(self):
        self.assertFalse(launch.selected(self.metadata, {}))
        for changes in ({launch.MODE: 'invalid'}, {launch.CHANNEL: 'external'},
                        {'MNM_SUMMON_EXECUTION': '1'}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                launch.selected(self.metadata, self.env | changes)
        with self.assertRaises(ValueError):
            launch.selected(self.metadata | {'rts_controls_mode': 'selection'}, self.env)

    def test_worker_binds_one_submission_to_its_installed_winner(self):
        self.metadata.update(launch.stage(self.root, self.metadata, self.env))
        channel = self.root / launch.FILE
        wake = self.root / launch.WAKE
        winner = (4, 2, 7, 15, 20)
        other_world = (5, *winner[1:])
        other_caster = (*winner[:2], 8, *winner[3:])
        other_spell = (*winner[:3], 19, winner[-1])
        point = (123, 456, 0xffffffff)
        empty = (0,) * 6
        with launch.supervise(self.root, self.metadata, self.env), channel.open('r+b') as stream:
            self.assertEqual(self.env[launch.READY], '1')
            admitted = self.env.copy()
            launch.authorize(self.root, self.metadata, admitted)
            self.assertTrue(admitted[launch.CHANNEL].endswith(launch.FILE))
            with mmap.mmap(stream.fileno(), launch.SIZE) as wire, wake.open('r+b', buffering=0) as signal:
                def request(sequence, operation, ticket, identity=winner, location=(0, 0, 0)):
                    struct.pack_into('<10I', wire, 24, operation, ticket, *identity, *location)
                    struct.pack_into('<I', wire, 16, sequence)
                    signal.seek(0)
                    signal.write(struct.pack('<I', sequence))
                    deadline = time.monotonic() + 2
                    while struct.unpack_from('<I', wire, 20)[0] != sequence:
                        self.assertLess(time.monotonic(), deadline)
                        time.sleep(.001)
                    accepted, *result = struct.unpack_from('<7I', wire, 64)
                    return accepted, tuple(result)

                self.assertEqual(request(1, 2, 1), (0, empty))
                self.assertEqual(request(2, 1, 0), (1, empty))
                for seq, identity in enumerate((other_world, other_caster, other_spell), 3):
                    self.assertEqual(request(seq, 2, 2, identity, point), (0, empty))
                self.assertEqual(request(6, 2, 2, winner, point), (1, (7, 15, 1, *point)))
                self.assertEqual(request(7, 2, 2, winner, point), (0, empty))
                self.assertEqual(request(8, 1, 0, (*winner[:3], 22, 0)), (0, empty))
                self.assertEqual(request(9, 1, 0, other_spell), (1, empty))
                self.assertEqual(request(10, 2, 9, other_spell, point), (1, (7, 19, 1, *point)))
            with self.assertRaises(ValueError):
                launch.authorize(self.root, self.metadata, self.env.copy())
        self.assertNotIn(launch.READY, self.env)


if __name__ == '__main__':
    unittest.main()
