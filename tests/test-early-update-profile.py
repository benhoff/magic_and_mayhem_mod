#!/usr/bin/env python3
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))

from early_update_profile import AI_BUDGET, EARLY, LATE, analyze_early_update
from navigation_performance import FOOTER, HEADER, LIMIT, ROW, decode


class EarlyUpdateProfile(unittest.TestCase):
    def capture(self):
        population, owner = 12, 7
        rows = []

        def emit(kind, tick, sequence, wall, cpu):
            row = [0] * 24
            row[:5] = [len(rows) + 1, kind, tick % 2**32, owner, wall]
            row[6], row[10] = wall, cpu
            row[19:23] = [population, sequence % 2**32, 56, wall // 1000]
            rows.append(row)

        wall = cpu = 0
        emit(5, -10, -1, wall, cpu)
        wall += 100
        for update in range(102):
            emit(3, update - 10, update - 1, wall, cpu)
            for index, kind in enumerate([kind for kind, _ in EARLY] + list(LATE)):
                tick = update - 10 if index < 2 else update - 9
                stamp, usage = wall + (index + 1) * 1000, cpu + (index + 1) * 5000
                if kind == 34:
                    for i, ai_kind in enumerate(AI_BUDGET, 1):
                        emit(ai_kind, tick, update - 1, stamp - 1000 + i * 200,
                             usage - 5000 + i * 500)
                        rows[-1][23] = {36: 1, 37: 60}.get(ai_kind, 0)
                        if ai_kind in (36, 37):
                            inner = (39, 40, 41, 42) if ai_kind == 36 else (41, 42)
                            for j, sub in enumerate(inner, 1):
                                emit(sub, tick, update - 1, stamp - 1000 + i * 200 + j * 20,
                                     usage - 5000 + i * 500 + j * 50)
                emit(kind, tick, update - 1, stamp, usage)
            wall += 50_000 if update % 2 else 52_000
            cpu += 80_000
        emit(5, 92, 101, wall, cpu)
        header = HEADER.pack(b'MNMNPF01', 7, ROW.size, 1_000_000, 0, LIMIT, 8, *([0] * 8))
        footer = FOOTER.pack(b'MNMNPEND', len(rows), 0, 0, 0, owner, 0)
        return header + b''.join(ROW.pack(*row) for row in rows) + footer

    def test_disjoint_intervals_with_zero_crossing(self):
        result = analyze_early_update(decode(self.capture()), 12)
        self.assertEqual((result['updates'], result['over_51ms']), (101, 51))
        self.assertEqual(result['all']['early_total']['wall_ms']['p95'], 11)
        self.assertEqual(result['all']['early_total']['mean_engine_cpu_ms'], 5.5)
        self.assertEqual(result['all']['creature_maintenance_loop']['wall_ms']['mean'], 1)
        self.assertEqual(result['ai_budget_modes'], {1: 101})
        self.assertEqual(result['ai_allocations'], {60: 101})
        self.assertAlmostEqual(result['all']['budgeted_ai_pair']['wall_ms']['mean'], .4)
        self.assertAlmostEqual(result['all']['primary_regional_danger']['wall_ms']['mean'], .02)
        self.assertEqual(result['all']['secondary_planning']['wall_ms']['samples'], 101)
        self.assertNotIn('secondary_regional_danger', result['all'])
        self.assertEqual(result['all']['pre_pacer']['wall_ms']['p95'], 14)
        self.assertEqual(result['cohorts']['on_time']['update']['wall_ms']['p95'], 50)

    def test_rejects_malformed_partitions(self):
        for index, column, value in [(2, 1, 1), (2, 1, 28), (4, 2, 123), (5, 19, 13), (7, 1, 41)]:
            with self.subTest(index=index, column=column, value=value):
                trace = decode(self.capture())
                trace['rows'][index] = list(trace['rows'][index])
                trace['rows'][index][column] = value
                with self.assertRaises(ValueError):
                    analyze_early_update(trace, 12)

    def test_refresh_and_disabled_ai_do_not_enter_pair_totals(self):
        trace = decode(self.capture())
        trace['rows'] = [row for row in trace['rows']
                         if (row[20], row[1]) not in {(2**32 - 1, 36), (2**32 - 1, 37),
                                                      (0, 36), (0, 37), (0, 38)}]
        result = analyze_early_update(trace, 12)
        self.assertEqual((result['refreshed_ai'], result['skipped_ai']), (1, 1))
        self.assertEqual(result['all']['primary_ai']['wall_ms']['samples'], 99)

    def test_previous_wire_version_refuses_early_markers(self):
        raw = bytearray(self.capture())
        raw[8] = 6
        with self.assertRaises(ValueError):
            decode(raw)


if __name__ == '__main__':
    unittest.main()
