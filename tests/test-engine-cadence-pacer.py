#!/usr/bin/env python3
"""Check exact, advancing accepted update to pacer pairing."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
from engine_cadence import update_pacer_samples


def event(kind, qpc, world, sequence=1, mode=0):
    row = [0] * 24
    row[1] = kind
    row[3], row[4] = qpc & 0xffffffff, qpc >> 32
    row[5], row[6], row[10] = world, sequence, mode
    return row


class PacerPairing(unittest.TestCase):
    def test_uses_first_pacer_and_separate_wait(self):
        rows = [event(1, 90, 20), event(11, 94, 20), event(2, 100, 20),
                event(3, 105, 21), event(1, 130, 21), event(11, 140, 21),
                event(1, 145, 21), event(11, 150, 21)]
        self.assertEqual(update_pacer_samples(1000, rows), {(1, 21): (30, 10)})

    def test_requires_advancement_same_tick_and_complete_pair(self):
        rows = [event(2, 100, 20), event(1, 110, 20), event(11, 120, 20),
                event(2, 130, 20, mode=1), event(3, 140, 21),
                event(1, 150, 21), event(11, 160, 21),
                event(2, 170, 21), event(3, 180, 22),
                event(1, 190, 23), event(11, 200, 23),
                event(2, 210, 23), event(3, 220, 24), event(1, 230, 24)]
        self.assertEqual(update_pacer_samples(1000, rows), {})

    def test_handles_counter_wrap(self):
        first = 0xfffffffe
        rows = [event(2, first, 0xffffffff, 99), event(3, first+3, 0),
                event(1, first+8, 0), event(11, first+12, 0)]
        self.assertEqual(update_pacer_samples(1000, rows), {(99, 0): (8, 4)})


if __name__ == '__main__':
    unittest.main()
