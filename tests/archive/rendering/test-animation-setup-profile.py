#!/usr/bin/env python3
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))

from animation_setup_profile import PARTS, analyze_animation_setup
from navigation_performance import EVALUATOR_LIMIT, FOOTER, HEADER, LIMIT, ROW, decode


class AnimationSetupProfile(unittest.TestCase):
    def capture(self, mutation=None, limit=LIMIT):
        owner = 7
        rows = []

        def emit(kind, tick, sequence, wall, engine_cpu):
            row = [0] * 24
            row[:5] = [len(rows) + 1, kind, tick % 2**32, owner, wall]
            row[6], row[10] = wall, engine_cpu
            row[19:23] = [12, sequence % 2**32, 56, wall // 1000]
            rows.append(row)

        emit(5, -1, -1, 0, 0)
        kinds = (6, *(kind for kind, _ in PARTS), 10, 8, 11)
        for update in range(102):
            wall, engine_cpu = 100 + 50000 * update, 100000 * update
            emit(3, update - 1, update - 1, wall, engine_cpu)
            for i, kind in enumerate(kinds, 1):
                emit(kind, update, update - 1, wall + 1000 * i, engine_cpu + 1000 * i)
        emit(5, 101, 101, 5150000, 10200000)
        if mutation:
            mutation(rows)
        header = HEADER.pack(b'MNMNPF01', 13, ROW.size, 1_000_000, 0, limit, 8, *([0] * 8))
        footer = FOOTER.pack(b'MNMNPEND', len(rows), 0, 0, 0, owner, 0)
        return header + b''.join(ROW.pack(*row) for row in rows) + footer

    def test_scene_and_animation_partition(self):
        result = analyze_animation_setup(decode(self.capture()), 12)
        self.assertEqual(result['complete_updates'], 101)
        self.assertEqual(result['updates_over_51ms'], 0)
        parts = result['parts']
        self.assertEqual(parts['animation_to_queue']['wall_ms']['mean'], len(PARTS))
        self.assertEqual(parts['global_animation']['wall_ms']['mean'], 1)
        self.assertEqual(parts['scene_method_before_queue']['wall_ms']['mean'], 6)
        self.assertAlmostEqual(parts['scene_view_build_4fcf50']['mean_cpu_ms'], 0.1)

    def test_missing_duplicate_or_reordered_boundary(self):
        with self.assertRaisesRegex(ValueError, 'Incomplete or reordered'):
            analyze_animation_setup(decode(self.capture(lambda rows: rows[3].__setitem__(1, 60))), 12)

    def test_wrong_counter_at_valid_boundary(self):
        with self.assertRaisesRegex(ValueError, 'crossed a counter boundary'):
            analyze_animation_setup(decode(self.capture(lambda rows: rows[3].__setitem__(20, 6))), 12)

    def test_v13_admits_only_its_rows_and_capacity(self):
        with self.assertRaisesRegex(ValueError, 'sequence/thread/clock'):
            decode(self.capture(lambda rows: rows[3].__setitem__(1, 12)))
        with self.assertRaisesRegex(ValueError, 'performance identity'):
            decode(self.capture(limit=EVALUATOR_LIMIT))


if __name__ == '__main__':
    unittest.main()
