#!/usr/bin/env python3
import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from world_queue_probe import Trace
from world_span_attribution import analyze


def fixture(copy_after_queue=False, version=4):
    def row(kind, when, tick, seq):
        words = [0] * 24
        words[1:3] = kind, tick
        words[4] = when
        words[8] = when * 8
        words[19:22] = 12, seq, 48
        return tuple(words)

    rows = [row(5, 0, 10, 20)]
    turns = []
    for i in range(121):
        begin = 50_000 * i
        rows.append(row(3, begin + 100, 10 + i, 20 + i))
        if i == 120:
            break
        marks = [(10, 20_000), (12, 21_000), (13, 22_000), (14, 31_000),
                 (17, 32_000), (8, 33_000)]
        if version >= 5:
            marks += [(kind, 22_100 + (kind-18)*1000) for kind in range(18,25)]
        if version >= 6:
            marks.append((25, 25_500))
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
        turns.append(tuple(turn))
    rows.append(row(5, 6_001_000, 130, 140))
    nav = dict(version=version, frequency=1_000_000, rows=rows)
    queue = Trace(5, 4, 0, 1_000_000, tuple(turns), (), (), (), ())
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
