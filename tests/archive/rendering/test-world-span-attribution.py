#!/usr/bin/env python3
import sys
from pathlib import Path
import unittest
from dataclasses import replace

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from world_queue_probe import Trace
from world_span_attribution import analyze, compare_terrain_equal


def fixture(copy_after_queue=False, version=4, updates=120, controlled=False):
    def row(kind, when, tick, seq):
        words = [0] * 24
        words[1:3] = kind, tick
        words[4] = when
        words[8] = when * 8
        words[19:22] = 12, seq, 48
        return tuple(words)

    rows = [row(5, 0, 10, 20)]
    turns, terrain = [], []
    for i in range(updates+1):
        begin = 50_000 * i
        rows.append(row(3, begin + 100, 10 + i, 20 + i))
        if i == updates:
            break
        marks = [(10, 20_000), (12, 21_000), (13, 22_000), (14, 31_000),
                 (17, 32_000), (8, 33_000)]
        if version >= 5:
            marks += [(kind, 22_100 + (kind-18)*1000) for kind in range(18,25)]
        if version >= 6:
            marks.append((25, 25_500))
        if controlled:
            marks += [(7, 2500), (11, 36_000)]
        at = 24_000 if copy_after_queue else 1000
        marks += [(15, at), (16, at + 100)]
        for kind, offset in sorted(marks, key=lambda mark: mark[1]):
            rows.append(row(kind, begin + offset, 11 + i, 20 + i))
        turn = [0] * 31
        generation = i + 1
        turn[0], turn[5], turn[8] = generation, 7, begin + 3000
        turn[11], turn[14], turn[15] = begin + 5000, begin + 13000, 70000
        if generation & 1:
            rate = 64 if generation & 2 else 32
            turn[26:31] = (50 + 6400 // rate, 50, 100, 50, 50 * rate)
        if controlled:
            if ((generation>>2)^(generation>>3)^(generation>>5))&1:
                turn[5] |= 8
            terrain.append((40,60,80,10,0) if generation&1 else (0,)*5)
        turns.append(tuple(turn))
    rows.append(row(5, 50_000*updates+1000, 10+updates, 20+updates))
    nav = dict(version=version, frequency=1_000_000, rows=rows)
    queue = Trace(6 if controlled else 5, 4, 0, 1_000_000, tuple(turns), (), (), (), (), tuple(terrain))
    return nav, queue


class AttributionTests(unittest.TestCase):
    def test_copy_outside_post_queue_and_two_rates(self):
        result = analyze(*fixture())
        self.assertEqual(result['complete_post_updates'], 120)
        self.assertEqual(result['post_queue']['scene_caller_followup']['cpu_ms'], 7.2)
        self.assertEqual(result['whole_screen_copy']['before_queue_return']['wall_ms'], .1)
        for rate in ('32', '64'):
            self.assertAlmostEqual(result['callback_groups'][rate]['adapter_estimated_wall_ms'], 6.4)

    def test_copy_inside_post_queue(self):
        result = analyze(*fixture(copy_after_queue=True))
        self.assertEqual(result['whole_screen_copy']['within_post_queue']['samples'], 120)

    def test_followup_partitions_add_to_the_call(self):
        result = analyze(*fixture(version=5))
        self.assertAlmostEqual(sum(item['cpu_ms'] for item in result['scene_followup'].values()),
                               result['post_queue']['scene_caller_followup']['cpu_ms'])
        nav, queue = fixture(version=5)
        nav['rows'] = [row for row in nav['rows'] if row[1] != 21]
        with self.assertRaisesRegex(ValueError, 'Incomplete scene-followup'):
            analyze(nav, queue)

    def test_v6_separates_two_conditional_call_windows(self):
        result = analyze(*fixture(version=6))['scene_followup']
        self.assertAlmostEqual(result['conditional_555990']['wall_ms'], .4)
        self.assertAlmostEqual(result['conditional_4dac90']['wall_ms'], .6)
        self.assertNotIn('conditional_555990_and_4dac90', result)

    def test_terrain_phases_correct_the_sample_overhead(self):
        nav, queue = fixture()
        terrain = tuple((40, 60, 80, 10, 0) if t[0] & 1 else (0,)*5 for t in queue.turns)
        result = analyze(nav, replace(queue, version=6, terrain=terrain))
        self.assertEqual(result['complete_post_updates'], 120)
        for rate in (32, 64):
            group = result['callback_groups'][str(rate)]['terrain_callback']
            self.assertEqual(group['samples'], 300)
            self.assertEqual(group['estimated_calls_per_world'], 10 * rate)
            for name, ticks in (('request', 30), ('caller_state', 50), ('publish', 70)):
                self.assertAlmostEqual(group['elapsed_ms_per_world'][name], ticks * rate / 1000)
        missed = ((36, 54, 72, 9, 1), *terrain[1:])
        with self.assertRaisesRegex(ValueError, 'Incomplete terrain callback samples'):
            analyze(nav, replace(queue, version=6, terrain=missed))

    def test_comparator_assignments_and_deadline(self):
        nav, queue = fixture(version=6, updates=256, controlled=True)
        arms = compare_terrain_equal(nav, queue)['arms']
        for arm in arms.values():
            self.assertEqual(arm['updates'], 128)
            self.assertEqual(arm['over_50ms'], 0)
            self.assertAlmostEqual(arm['wall_ms_per_update'], 50)
        a = list(queue.turns[0])
        a[5] ^= 8
        corrupt = (tuple(a), *queue.turns[1:])
        with self.assertRaisesRegex(ValueError, 'Unbalanced terrain control assignment'):
            compare_terrain_equal(nav, replace(queue, turns=corrupt))

    def test_palette_control_checks_identity_and_corrects_request_overhead(self):
        nav, queue = fixture(version=6, updates=256, controlled=True)
        turns = tuple((*t[:5], t[5] | 16, *t[6:]) for t in queue.turns)
        terrain = tuple((140,60,80,10,0,20,30,40,10,10) if t[0]&1 else (0,)*10
                        for t in turns)
        queue = replace(queue, version=7, turns=turns, terrain=terrain)
        with self.assertRaisesRegex(ValueError, 'Unbalanced terrain control assignment'):
            compare_terrain_equal(nav, queue)
        arms = compare_terrain_equal(nav, queue, palette=True)['arms']
        for arm in arms.values():
            for rate in (32, 64):
                result = arm['terrain_by_rate'][str(rate)]
                self.assertAlmostEqual(result['elapsed_ms_per_world']['request'], 80 * rate / 1000)
                for phase, ticks in (('sprite_copy', 10), ('palette_lookup', 20), ('palette_pack', 30)):
                    self.assertAlmostEqual(result['request_detail_ms_per_world'][phase], ticks * rate / 1000)

    def test_sprite_control_pairs_only_sprite_updates(self):
        nav, queue = fixture(version=6, updates=256, controlled=True)
        turns = tuple((*t[:5], t[5] | 32, *t[6:]) for t in queue.turns)
        terrain = tuple((140,60,80,10,0,20,30,40,10,10) if t[0]&1 else (0,)*10
                        for t in turns)
        queue = replace(queue, version=8, turns=turns, terrain=terrain)
        arms = compare_terrain_equal(nav, queue, sprite=True)['arms']
        self.assertEqual(arms['wide']['updates'],128)
        self.assertIn('sprite_copy',arms['wide']['terrain_by_rate']['32']['request_detail_ms_per_world'])
        with self.assertRaisesRegex(ValueError, 'Unbalanced terrain control assignment'):
            compare_terrain_equal(nav, queue, palette=True)

    def test_caller_state_subdivision_and_deadline_stats(self):
        nav, queue = fixture(version=6, updates=256, controlled=True)
        turns = tuple((*t[:5], t[5] | 64, *t[6:]) for t in queue.turns)
        terrain = tuple((140,140,80,10,0,20,30,40,10,10,30,40,10,0) if t[0]&1 else (0,)*14
                        for t in turns)
        queue = replace(queue, version=9, turns=turns, terrain=terrain)
        arms = compare_terrain_equal(nav, queue, state=True)['arms']
        for arm in arms.values():
            self.assertEqual(arm['updates'],128)
            self.assertEqual(arm['over_51ms'],0)
            self.assertGreater(arm['pre_pacer_wall_ms']['mean'],0)
            for rate in (32,64):
                result = arm['terrain_by_rate'][str(rate)]
                self.assertAlmostEqual(result['elapsed_ms_per_world']['caller_state'],90*rate/1000)
                self.assertAlmostEqual(result['caller_detail_ms_per_world']['frame_validation'],20*rate/1000)
                self.assertAlmostEqual(result['caller_detail_ms_per_world']['workspace'],30*rate/1000)

    def test_incomplete_copy_and_wrong_clock_refuse(self):
        nav, queue = fixture()
        nav['rows'] = [r for r in nav['rows'] if r[1] != 16]
        with self.assertRaisesRegex(ValueError, 'Unpaired'):
            analyze(nav, queue)
        nav['frequency'] = 1
        with self.assertRaisesRegex(ValueError, 'matched'):
            analyze(nav, queue)


if __name__ == '__main__':
    unittest.main()
