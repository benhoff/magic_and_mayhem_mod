#!/usr/bin/env python3
"""Focused controls for joining summon scores, casts and observed births."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from rts_controls_launch import authorize_summon_lineage
from summon_lineage import HEADER, ROW, ROW_V2, ROW_V3, inspect, read_lineage


class SummonLineageTest(unittest.TestCase):
    def setUp(self):
        self.lineage = [
            (1, 1, 12, 80, 21, 1, 2, 0, 14, 0, 1, 0),
            (2, 2, 12, 80, 0, 1, 2, 0, 14, 1, 0, 0),
            (3, 3, 12, 85, 0, 1, 2, 0, 14, 2, 20, 0),
            (4, 4, 12, 160, 34, 1, 2, 0, 14, 3, 158, 0),
        ]
        self.spells = [(1, 1, 12, 159, 14, 0, 0, 2, 12800, 10240, 0, 0, 0, 0, 0, 1)]
        self.gameplay = [
            (1, 1, 12, 60, 0, 0, 2, 1, 100, 0, 0, 0, 0, 0, 0, 12800),
            (2, 1, 12, 210, 4, 14, 2, 1, 10, 0, 0, 0, 0, 0, 0, 0),
        ]

    def test_complete_chain(self):
        result = inspect(self.lineage, self.spells, self.gameplay)
        self.assertEqual(result['applied'], 1)
        self.assertEqual(len(result['complete']), 1)
        chain = result['complete'][0]
        self.assertEqual((chain['host_request'], chain['mana_debit'], chain['creature']), (1, 2560, 4))

    def test_version_two_has_independent_readiness_lineage(self):
        rows = [(*row, 0 if row[1] != 4 else 12) for row in self.lineage]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'lineage.bin'
            path.write_bytes(HEADER.pack(b'MNMSSL02', 2, ROW_V2.size)
                             + b''.join(ROW_V2.pack(*row) for row in rows)
                             + HEADER.pack(b'MNMEND01', 4, 0))
            result = inspect(read_lineage(path), self.spells, self.gameplay)
        self.assertEqual(result['native_ready_issues'], 1)
        self.assertEqual(result['complete'][0]['readiness_request'], 12)
        self.assertEqual(result['complete'][0]['cast_request'], 0)

    def test_inventory_use_links_same_installed_generation_to_birth(self):
        rows = [(*row, 0, 0) for row in self.lineage[:3]]
        rows.append((4, 5, 12, 100, 28, 1, 2, 0, 14, 3, 256, 12800, 8, 41))
        rows.append((5, *self.lineage[-1][1:], 12, 4))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'lineage.bin'
            def recorded(items):
                path.write_bytes(HEADER.pack(b'MNMSSL03', 3, ROW_V3.size)
                                 + b''.join(ROW_V3.pack(*row) for row in items)
                                 + HEADER.pack(b'MNMEND01', len(items), 0))
                return read_lineage(path)
            found = inspect(recorded(rows), self.spells, self.gameplay)
            self.assertEqual(found['mana_item_uses'], 1)
            self.assertEqual(found['complete'][0]['inventory_use'],
                             dict(row=4, readiness_request=8, slot=41, mana_before=256, mana_after=12800))
            bad_item = (*rows[3][:5], 2, *rows[3][6:])
            with self.assertRaisesRegex(ValueError, 'unrelated mana item'):
                recorded([*rows[:3], bad_item, rows[-1]])

    def test_winner_generation_change(self):
        self.lineage[1] = (*self.lineage[1][:5], 2, *self.lineage[1][6:])
        self.assertFalse(inspect(self.lineage, self.spells, self.gameplay)['complete'])

    def test_native_submission_is_distinct_from_host_scoring(self):
        self.lineage[-1] = (*self.lineage[-1][:-1], 5)
        result = inspect(self.lineage, self.spells, self.gameplay)
        self.assertEqual(result['native_casts'], 1)
        chain = result['complete'][0]
        self.assertEqual((chain['host_request'], chain['cast_request']), (1, 5))

    def test_existing_and_ambiguous_births(self):
        already_alive = (*self.gameplay[1][:3], 70, *self.gameplay[1][4:])
        self.assertFalse(inspect(self.lineage, self.spells, [already_alive, *self.gameplay])['complete'])
        another = (3, *self.gameplay[1][1:4], 5, *self.gameplay[1][5:])
        self.assertFalse(inspect(self.lineage, self.spells, [*self.gameplay, another])['complete'])

    def test_cast_outside_execution(self):
        cast = (*self.spells[0][:3], 161, *self.spells[0][4:])
        self.assertFalse(inspect(self.lineage, [cast], self.gameplay)['complete'])

    def test_overlapping_cast(self):
        second = (2, *self.spells[0][1:3], 161, *self.spells[0][4:])
        self.assertFalse(inspect(self.lineage, [*self.spells, second], self.gameplay)['complete'])

    def test_trace_authorization(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            metadata = dict(resident_world=True, native_render=True)
            environment = dict(MNM_SUMMON_LINEAGE_RESULT='external')
            authorize_summon_lineage(root, metadata, environment)
            self.assertNotIn('MNM_SUMMON_LINEAGE_RESULT', environment)
            environment['MNM_SUMMON_LINEAGE'] = '1'
            with self.assertRaisesRegex(ValueError, 'full-controls'):
                authorize_summon_lineage(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_summon_lineage(root, metadata, environment)
            self.assertTrue(environment['MNM_SUMMON_LINEAGE_RESULT'].endswith('summon-lineage.bin'))
            (root / 'summon-lineage.bin').touch()
            with self.assertRaisesRegex(ValueError, 'Stale'):
                authorize_summon_lineage(root, metadata, environment)
            self.assertNotIn('MNM_SUMMON_LINEAGE_RESULT', environment)

    def test_wire_envelope(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'lineage.bin'
            prefix = HEADER.pack(b'MNMSSL01', 1, 48) + b''.join(ROW.pack(*row) for row in self.lineage)
            path.write_bytes(prefix + HEADER.pack(b'MNMEND01', 4, 0))
            self.assertEqual(read_lineage(path), self.lineage)
            path.write_bytes(prefix + HEADER.pack(b'MNMEND01', 4, 1))
            with self.assertRaisesRegex(ValueError, 'overflowing'):
                read_lineage(path)


if __name__ == '__main__':
    unittest.main()
