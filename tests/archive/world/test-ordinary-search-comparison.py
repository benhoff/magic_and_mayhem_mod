"""Pair synthetic entry/return packets and accepted orders through the host decoder."""
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import struct
import sys
import unittest
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from combat_trace_launch import authorize


def load(name, path):
    spec = spec_from_file_location(name, Path(__file__).resolve().parent / path)
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


capture = load('ordinary_search', '../tools/compare-ordinary-search.py')
fixture = load('captured_world', 'test-live-movement-replay.py')
pool = 0x700000
slot = 5
goal = (2, 1, 1)


def live_row(seq, kind, cells, *, submission=0, order=0):
    row = [0]*128
    row[:8] = [1, seq, 1, 100, kind, slot, 1, 2]
    row[11] = order
    row[15] = submission
    row[16:19] = goal
    row[21:23] = [pool, cells]
    if kind == 3:
        row[117:120] = [5, 21, 2]
    raw = struct.pack('<127I', *row[:-1])
    return raw + struct.pack('<I', capture.fnv(raw))


def payload(**edits):
    body = fixture.world(8, 5)
    cells, = struct.unpack_from('<I', body, 60)
    struct.pack_into('<I', body, 8, pool + slot*0xE4B)
    struct.pack_into('<5I', body, 32, 53, 1, *goal)
    route = bytearray(524)
    struct.pack_into('<3iII', route, 0, *goal, 0, 1)
    struct.pack_into('<7i', route, 20, *goal, 2, 0, 0, 0)
    best = cells + (2 + 8 + 8*5)*12
    row = [96 + len(route) + len(body), 1, 2, slot, 1, 3, 9, 102, 0x5131B8, 0x6C4BD0,
           1, 53, 49, 3, 1, best, len(body), capture.fnv(body), capture.fnv(route), 0, 0, 0, 0]
    for key, index in (('order', 5), ('submission', 6), ('context', 9), ('best', 15), ('size', 0)):
        if key in edits:
            row[index] = edits[key]
    raw = struct.pack('<23I', *row)
    search = (capture.HEADER.pack(b'MNMOMS01', 1, 24, 524, 4, slot, 0x40209CA7, *([0]*8)) +
              raw + struct.pack('<I', capture.fnv(raw)) + route + body)
    accepted = struct.pack('<16I', 0x4C4D4E4D, 0x31305649, 1, 128, 8192, slot, 0x40209CA7, *([0]*9))
    accepted += live_row(1, 3, cells, submission=9) + live_row(2, 5, cells, order=3)
    return search, accepted


class OrdinarySearchTest(unittest.TestCase):
    def test_pair_and_budget(self):
        search, accepted = payload()
        report, complete = capture.decode(search, accepted)
        self.assertFalse(complete)
        self.assertEqual(report[0]['goal'], goal)
        self.assertEqual(report[0]['start'], (1, 1, 1))
        self.assertEqual(report[0]['original_expansions'], 4)
        self.assertEqual(report[0]['original_best'], goal)
        self.assertEqual(report[0]['original_route'], [goal])
        footer = struct.pack('<16I', 0, 1, 2, *([0]*13))
        self.assertTrue(capture.decode(search + footer, accepted)[1])

    def test_refuses_mismatched_and_torn_records(self):
        for field in ({'submission': 10}, {'order': 4}, {'context': 0x690148}, {'best': 5}, {'size': 800}):
            with self.subTest(field=field), self.assertRaises(ValueError):
                capture.decode(*payload(**field))
        search, accepted = payload()
        for bad in (search[:-1], search[:-1] + bytes([search[-1] ^ 1])):
            with self.assertRaises(ValueError):
                capture.decode(bad, accepted)
        with self.assertRaises(ValueError):
            capture.decode(search, accepted[:-512])

    def test_exclusive_probe_opt_in(self):
        meta = dict(combat_trace=True, original_gameplay=False, origin='menu_action_bridge',
                    native_render=True, native_draw=True, resident_world=True, campaign_observe=True,
                    rts_controls=True)
        env = dict(MNM_COMBAT_TRACE_ACTIVE='1', MNM_COMBAT_LIVE_ACTIVE='1', MNM_COMBAT_LIVE_SLOT='5',
                   MNM_ORDINARY_MOVE_SHADOW='1', MNM_ORDINARY_SEARCH='1')
        with TemporaryDirectory() as folder:
            root = Path(folder)
            admitted = dict(env)
            authorize(root, meta, admitted)
            self.assertTrue(admitted['MNM_ORDINARY_SEARCH_TRACE'].endswith('ordinary-search.bin'))
            for flags in (dict(MNM_ORDINARY_MOVE_SHADOW='0'), dict(MNM_COMBAT_DECISIONS_ACTIVE='1'),
                          dict(MNM_ORDINARY_SEARCH_TRACE='foreign')):
                with self.assertRaises(ValueError):
                    authorize(root, meta, dict(env, **flags))


if __name__ == '__main__':
    unittest.main()
