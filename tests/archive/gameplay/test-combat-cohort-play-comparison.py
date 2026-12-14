#!/usr/bin/env python3
import importlib.util
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
spec = importlib.util.spec_from_file_location('comparison', ROOT/'tools/compare-combat-cohort-play.py')
comparison = importlib.util.module_from_spec(spec)
spec.loader.exec_module(comparison)


def actor(slot, x, **changes):
    row = dict(slot=slot, type=17, owner=1, profile=1, form=0, width=2, height=2, health=100,
               behavior=3, target=2, target_relation=0, x=x, y=0, z=0, fine_x=32*x, fine_y=0,
               fine_z=0, motion=0, next_valid=0, chosen_x=0, chosen_y=0, chosen_z=0,
               next_x=0, next_y=0, next_z=0, destination_x=0, destination_y=0, destination_z=0,
               route_count=3, route_cursor=2)
    return dict(row, **changes)


def event(slot, tick=17, target=2):
    return dict(slot=slot, tick=tick, target=target, epoch=4, kind=4, pending=0)


class ComparisonTests(unittest.TestCase):
    def test_window_begins_after_the_accepted_attack(self):
        frames = [dict(epoch=2, tick=tick) for tick in range(17, 23)]
        accepted, tick, window = comparison.attack_window(
            dict(frames=frames), [event(5), event(9)], [5, 9], 2, 4)
        self.assertEqual((list(accepted), tick, [f['tick'] for f in window]),
                         ([5, 9], 17, [18, 19, 20, 21]))

    def test_window_rejects_an_unobserved_tick_or_split_batch(self):
        frames = [dict(epoch=2, tick=tick) for tick in (18, 20)]
        with self.assertRaisesRegex(ValueError, 'contiguous'):
            comparison.attack_window(dict(frames=frames), [event(5), event(9)], [5, 9], 2, 2)
        with self.assertRaisesRegex(ValueError, 'attack batch'):
            comparison.attack_window(dict(frames=frames), [event(5), event(9, 18)], [5, 9], 2, 2)

    def test_churn_counts_only_stationary_target_and_continuous_attack(self):
        target = actor(2, 7, owner=3)
        a = actor(5, 0)
        peer = actor(9, 2)
        frames = [
            {5: a, 9: peer, 2: target},
            {5: dict(a, chosen_x=1, destination_x=1, route_cursor=0, next_valid=1, next_x=1),
             9: peer, 2: target},
            {5: dict(a, chosen_x=2, destination_x=2), 9: dict(peer, profile=2),
             2: dict(target, motion=1)},
        ]
        window = [dict(actors=actors, dimensions=(16, 16, 8)) for actors in frames]
        row = comparison.measure(window, [5, 9], 2)['per_actor'][5]
        self.assertEqual(row, dict(active_samples=2, stationary_transitions=1, chosen_changes=1,
                                   destination_changes=1, route_cursor_resets=1, nearby_cohort_contacts=1))


if __name__ == '__main__':
    unittest.main()
