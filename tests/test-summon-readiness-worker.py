#!/usr/bin/env python3
"""Check the native immediate-mana worker through its real launch channel."""
import mmap
from pathlib import Path
import struct
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from primary_ai_launch import SOURCE
import summon_readiness_launch as launch


class SummonReadinessWorkerTest(unittest.TestCase):
    def setUp(self):
        self.metadata = dict(source_sha256=SOURCE, origin='menu_action_bridge',
                             resident_world=True, native_render=True, rts_controls_mode='1')
        self.env = {launch.MODE: 'shadow', 'MNM_RTS_CONTROLS_ACTIVE': '1'}

    def test_mode_and_channel_ownership(self):
        self.assertEqual(launch.selected(self.metadata, {}), 0)
        for extra in ({launch.MODE:'invalid'}, {launch.CHANNEL:'external'}, {'MNM_SPELL_READINESS':'1'}):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                launch.selected(self.metadata, self.env | extra)

    def test_inventory_exact_cost_and_one_short(self):
        self.env[launch.INVENTORY] = '1'
        self.check_requests(inventory=True)

    def test_immediate_ready_and_original_only_inputs(self):
        self.check_requests(inventory=False)

    def check_requests(self, inventory):
        with tempfile.TemporaryDirectory(dir=ROOT / 'working') as directory:
            root = Path(directory)
            self.metadata.update(launch.stage(root, self.metadata, self.env))
            channel = root / launch.FILE
            wake = root / (launch.FILE + '.wake')
            with launch.supervise(root, self.metadata, self.env), channel.open('r+b') as stream:
                self.assertEqual(self.env[launch.READY], '1')
                admitted = self.env.copy()
                launch.authorize(root, self.metadata, admitted)
                self.assertTrue(admitted[launch.CHANNEL].endswith(launch.FILE))
                with mmap.mmap(stream.fileno(), launch.SIZE) as wire, wake.open('r+b', buffering=0) as signal:
                    # caller, caster, owner, spell, count, cost, maximum, mana
                    cases = ((1, 0, 2, 15, 1, 6, 20, 1536, True),
                             (2, 1, 7, 23, 1, 0, 0, 0, True),
                             (2, 1, 7, 23, 1, 6, 20, 1535, False),
                             (2, 1, 7, 23, 1, 6, 5, 1536, False),
                             (2, 1, 7, 23, 2, 6, 20, 3072, False),
                             (2, 1, 7, 22, 1, 1, 20, 256, False),
                             (2, 1, 8, 23, 1, 1, 20, 256, False),
                             (2, 1, 7, 23, 1, 1, 20, 0x80000000, False),
                             (2, 1, 7, 23, 1, 0x800000, 0xffffff, 0x7fffffff, False))
                    requests = [(row[:-1], int(row[-1]), [0] * 42) for row in cases]
                    if inventory:
                        first_and_last = [2] + [0] * 40 + [3]
                        requests[2] = (requests[2][0], 2, requests[2][2])
                        requests.extend([
                            ((1, 2, 1, 15, 1, 6, 20, 256), 1, first_and_last),
                            ((2, 2, 1, 15, 1, 6, 20, 255), 2, first_and_last),
                            ((2, 2, 1, 15, 1, 6, 20, 256), 2, [0x800000] + [0] * 41),
                        ])
                    for sequence, (request, accepted, magnitudes) in enumerate(requests, 1):
                        struct.pack_into('<8I', wire, 28, *request)
                        struct.pack_into('<42I', wire, 100, *magnitudes)
                        struct.pack_into('<I', wire, 16, sequence)
                        signal.seek(0)
                        signal.write(struct.pack('<I', sequence))
                        deadline = time.monotonic() + 2
                        while struct.unpack_from('<I', wire, 20)[0] != sequence:
                            self.assertLess(time.monotonic(), deadline)
                            time.sleep(.001)
                        self.assertEqual(struct.unpack_from('<2I', wire, 60),
                                         (accepted, 0 if accepted == 1 else 0x7fffffff))
            self.assertNotIn(launch.READY, self.env)


if __name__ == '__main__':
    unittest.main()
