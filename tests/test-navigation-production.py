#!/usr/bin/env python3
import copy
from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from campaign_gameplay import HEADER
from navigation_fixture import legs, load
from navigation_production import assess, goal_observed, goals_sampled, ground_hover, population_window


class ProductionCadence(unittest.TestCase):
    def setUp(self):
        self.fixture = load(ROOT/'tests/fixtures/navigation-active-route-18.json')
        self.points = legs(self.fixture, 40)
        self.clock = dict(initial=[7, 10], final=[7, 960], start_ns=0, end_ns=50_000_000_000)
        self.original_picks = [20010 + index*100 for index in range(8)]
        self.policy = dict(minimum_advancing_hz=19, minimum_updates=500)
        self.population = dict(samples=200, minimum=18, maximum=18)
        self.movement = dict(rows=[], completed=True, capped=False)
        for index in range(8):
            for slot in self.fixture['actors']:
                row = dict(session=7, order=index+1, slot=slot, generation=1, owner=1,
                           tick=20015+index*100, original_goal=self.fixture['points'][index % 2]['goals'][str(slot)])
                self.movement['rows'].append(dict(row, kind='plan', outcome='unchanged'))
                self.movement['rows'].append(dict(row, kind='sample', outcome='arrived', tick=row['tick']+50))

    def result(self):
        return assess(self.fixture, self.clock, self.movement, self.population, self.points, self.policy,
                      self.original_picks, 20960)

    def test_exact_floor_with_all_group_arrivals(self):
        self.assertTrue(self.result()['passed'])
        self.clock['end_ns'] += 1_000_000
        result = self.result()
        self.assertTrue(result['route_pass'])
        self.assertFalse(result['passed'])

    def test_partial_group_and_wrong_order_fail_even_when_fast(self):
        original = copy.deepcopy(self.movement)
        self.movement['rows'][1]['outcome'] = 'moved'
        self.assertEqual(self.result()['arrived_moves'], 7)
        self.assertFalse(self.result()['route_pass'])
        self.movement = original
        self.movement['rows'][0]['tick'] = self.original_picks[1]
        self.assertFalse(self.result()['route_pass'])

    def test_epoch_change_and_population_drift(self):
        self.population['minimum'] = 17
        self.assertFalse(self.result()['route_pass'])
        self.clock['final'][0] += 1
        with self.assertRaises(ValueError):
            self.result()

    def test_complete_population_batches_preserve_a_death(self):
        def actor(seq, clock, slot, health):
            return struct.pack('<16I', seq, 1, 9, clock, slot, 17, 0, 1, health, 0, 0, 1, 0, 0, 0, 0)
        with tempfile.TemporaryDirectory() as path:
            trace = Path(path)/'gameplay.bin'
            trace.write_bytes(HEADER + b''.join(actor(*row) for row in (
                (1, 100, 1, 100), (2, 100, 2, 100), (3, 350, 1, 100),
                (4, 350, 2, 100), (5, 600, 1, 0), (6, 600, 2, 100))))
            self.assertEqual(population_window(trace, 1, 5), dict(samples=3, minimum=1, maximum=2))

    def test_arrival_requires_fresh_actual_actor_positions(self):
        goals = self.fixture['points'][1]['goals']
        actors = {int(slot): dict(active=1, health=100, sequence=15, x=x, y=y, z=z)
                  for slot, (x,y,z) in goals.items()}
        self.assertTrue(goal_observed(actors, goals, 14))
        self.assertFalse(goal_observed(actors, goals, 15))
        actors[19]['y'] += 1
        self.assertFalse(goal_observed(actors, goals, 14))

    def test_each_leg_accepts_arrivals_at_different_times(self):
        goals = self.fixture['points'][0]['goals']
        def sample(sequence, slot, position, health=20):
            return (sequence, 1, 9, sequence*250, slot, 11, 1, 1, health, *position, 1, 1, 0, 0)
        rows = [sample(1, 19, goals['19']), sample(2, 19, [20, 46, 4]), sample(3, 20, goals['20'])]
        self.assertTrue(goals_sampled(rows, goals, 0))
        self.assertFalse(goals_sampled(rows, goals, 1))
        rows[2] = sample(3, 20, goals['20'], health=0)
        self.assertFalse(goals_sampled(rows, goals, 0))

    def test_ground_requires_post_motion_world_and_expected_layer(self):
        before = dict(kind=1, sequence=1, flags=172, world_return_ordinal=7, x=10, y=20, input_active=1)
        motion = dict(kind=3, sequence=2, flags=192, mouse=[30, 40], mouse_flags=0,
                      callback_mask=16, world_return_ordinal=8)
        hover = dict(before, sequence=3, world_return_ordinal=9, x=30, y=40, hit_class=1,
                     mode=1, ground=[21, 46, 4], ground_bounds=[100, 100, 25])
        ground = self.fixture['points'][0]['ground']
        self.assertIs(ground_hover([before, motion, hover], 1, ground), hover)
        for update in (dict(world_return_ordinal=8), dict(hit_class=2), dict(ground=[21, 45, 5]),
                       dict(ground=[50, 45, 4]), dict(mode=2)):
            self.assertIsNone(ground_hover([before, motion, dict(hover, **update)], 1, ground))
        next_world = dict(hover, sequence=4, world_return_ordinal=10)
        self.assertIsNone(ground_hover([before, motion, hover], 1, ground, settled=True))
        self.assertIs(ground_hover([before, motion, hover, next_world], 1, ground, settled=True), next_world)
        self.assertIsNone(ground_hover([before, motion, dict(hover, hit_class=2), next_world],
                                       1, ground, settled=True))


if __name__ == '__main__':
    unittest.main()
