#!/usr/bin/env python3
"""Check treatment balancing and refusal to compare mismatched replays."""
import importlib.util
from pathlib import Path
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[1]/'tools'
sys.path.insert(0, str(TOOLS))
spec = importlib.util.spec_from_file_location('crossover', TOOLS/'compare-owner-scheduler-crossover.py')
crossover = importlib.util.module_from_spec(spec)
spec.loader.exec_module(crossover)


def replay(phase):
    offset = 80 * phase
    result = {}
    for ordinal in range(crossover.MEASURED):
        route = crossover.treatment(ordinal, phase)
        result[ordinal + 1000] = {
            'route': route,
            'signature': (ordinal, 7, 8),
            'queue_bytes': (1500, 1000),
            'timing_ms': {'time_to_pacer_wall': offset + 12 + ordinal/64 - 0.25*route},
        }
    return result


class CrossoverTest(unittest.TestCase):
    def test_complementary_four_tick_groups_cancel_run_offsets(self):
        result = crossover.compare(replay(0), replay(1))
        selected = result['cached_minus_pe32']['time_to_pacer_wall']
        self.assertEqual(selected['blocks'], 64)
        self.assertEqual(selected['median_block_ms'], -0.25)
        self.assertEqual(selected['block_bootstrap_95_ms'], [-0.25, -0.25])

    def test_refuses_a_changed_workload(self):
        second = replay(1)
        second[1001]['signature'] = (1, 8, 7)
        self.assertRaisesRegex(ValueError, 'changed scheduler or update witness',
                               crossover.compare, replay(0), second)

    def test_refuses_same_route_and_different_world_window(self):
        self.assertRaisesRegex(ValueError, 'did not cross treatments',
                               crossover.compare, replay(0), replay(0))
        second = replay(1)
        second[999] = second.pop(1000)
        self.assertRaisesRegex(ValueError, 'different World windows',
                               crossover.compare, replay(0), second)


if __name__ == '__main__':
    unittest.main()
