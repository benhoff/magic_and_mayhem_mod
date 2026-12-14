#!/usr/bin/env python3
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))

from early_update_profile import AI_BUDGET, EARLY, LATE, analyze_early_update
from navigation_performance import EVALUATOR_LIMIT, FOOTER, HEADER, LIMIT, ROW, decode


class EarlyUpdateProfile(unittest.TestCase):
    def capture(self, version=7):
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
                                inner_wall = stamp - 1000 + i * 200 + j * 20
                                inner_cpu = usage - 5000 + i * 500 + j * 50
                                emit(sub, tick, update - 1, inner_wall, inner_cpu)
                                if version == 12 and ai_kind == 36 and sub == 42:
                                    mode = 1 if update < 32 else 2 + update % 2
                                    rows[-1][15:19] = [64 if mode != 2 else 0, 64 if mode == 3 else 0, 0, 0]
                                    rows[-1][23] = mode
                                if version >= 8 and ai_kind == 36 and sub == 41:
                                    for offset, stage in enumerate((43, 44, 45, 46, 47, 48), 1):
                                        step = 3 if version >= 9 else 2
                                        emit(stage, tick, update - 1, inner_wall + offset * step,
                                             inner_cpu + offset * step)
                                        if version >= 9 and stage == 45:
                                            for j, detail in enumerate((49, 50), 1):
                                                emit(detail, tick, update - 1,
                                                     inner_wall + offset * step + j,
                                                     inner_cpu + offset * step + j)
                                                if version == 12 and detail == 49:
                                                    emit(57, tick, update - 1,
                                                         inner_wall + offset * step + j,
                                                         inner_cpu + offset * step + j)
                                                    rows[-1][23] = 0x023f
                                                    emit(58, tick, update - 1,
                                                         inner_wall + offset * step + j + 1,
                                                         inner_cpu + offset * step + j)
                emit(kind, tick, update - 1, stamp, usage)
            wall += 50_000 if update % 2 else 52_000
            cpu += 80_000
        emit(5, 92, 101, wall, cpu)
        header = HEADER.pack(b'MNMNPF01', version, ROW.size, 1_000_000, 0, EVALUATOR_LIMIT if version >= 10 else LIMIT, 8, *([0] * 8))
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

    def test_planner_calls_are_disjoint_and_counted_per_update(self):
        trace = decode(self.capture(8))
        result = analyze_early_update(trace, 12)
        self.assertEqual(result['all']['primary_grouped_evaluator']['calls'], 101)
        self.assertEqual(result['all']['primary_general_evaluator']['updates_with_calls'], 101)
        self.assertEqual(result['all']['secondary_grouped_evaluator']['calls'], 0)
        self.assertAlmostEqual(result['all']['primary_planning_snapshot']['wall_ms']['mean'], .002)
        self.assertAlmostEqual(result['all']['primary_other_planning']['wall_ms']['mean'], .014)
        row = next(i for i, row in enumerate(trace['rows']) if row[1] == 46)
        trace['rows'].pop(row)
        with self.assertRaisesRegex(ValueError, 'Unmatched planning call'):
            analyze_early_update(trace, 12)

    def test_grouped_subcalls_require_their_parent(self):
        trace = decode(self.capture(9))
        result = analyze_early_update(trace, 12)
        self.assertEqual(result['all']['primary_task_selector']['calls'], 101)
        self.assertEqual(result['all']['primary_merge_distance']['calls'], 0)
        row = next(i for i, row in enumerate(trace['rows']) if row[1] == 45)
        trace['rows'][row] = list(trace['rows'][row])
        trace['rows'][row][1] = 47
        trace['rows'][row + 3] = list(trace['rows'][row + 3])
        trace['rows'][row + 3][1] = 48
        with self.assertRaisesRegex(ValueError, 'outside its original evaluator'):
            analyze_early_update(trace, 12)

    def test_energy_trial_qualification_and_original_arm(self):
        trace = decode(self.capture(12))
        result = analyze_early_update(trace, 12)['energy_trial']
        self.assertTrue(result['parity_pass'])
        self.assertTrue(result['timing_qualified'])
        self.assertEqual(result['arms']['sse2']['applied_rows'], 34 * 64)
        self.assertEqual(result['arms']['original']['applied_rows'], 0)
        row = next(i for i, row in enumerate(trace['rows']) if row[1] == 42 and row[23] == 2)
        trace['rows'][row] = list(trace['rows'][row])
        trace['rows'][row][16] = 1
        with self.assertRaisesRegex(ValueError, 'AI energy trial record is inconsistent'):
            analyze_early_update(trace, 12)

    def test_previous_wire_version_refuses_early_markers(self):
        raw = bytearray(self.capture())
        raw[8] = 6
        with self.assertRaises(ValueError):
            decode(raw)


if __name__ == '__main__':
    unittest.main()
