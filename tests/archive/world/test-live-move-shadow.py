import importlib.util
import io
from pathlib import Path
import struct
import sys
import time
import unittest
from unittest.mock import patch

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools'))
from combat_trace_launch import authorize

spec = importlib.util.spec_from_file_location('move_shadow', root / 'tools/observe-live-move-shadow.py')
move = importlib.util.module_from_spec(spec)
spec.loader.exec_module(move)

header = move.HEADER.pack(b'MNMMOV01', 1, 64, 5, 53, 8, *([0] * 9))
goal = (12, 21, 4)
body = bytearray(92)
body[:8] = b'MNMWLD01'
struct.pack_into('<I3iI', body, 32, 53, *goal, 0)


def record(kind, sequence, order=0, generation=0, epoch=1):
    payload = body if kind == 2 else b''
    return move.ROW.pack(kind, 64 + len(payload), sequence, epoch, 5, generation, order, sequence,
                         *(goal if payload else (0, 0, 0)), move.fnv(payload) if payload else 0,
                         len(payload), 0, 0, 0) + payload


class MoveShadowTest(unittest.TestCase):
    def test_retirements(self):
        data = header + record(2, 1, 1, 1) + record(3, 2, 1, 1) + record(2, 3, 3, 1)
        data += record(4, 4, 3, 1) + record(2, 5, 4, 1) + record(1, 6)
        data += record(2, 7, 5, 2, 2) + record(5, 8, 5, 2, 2) + record(7, 9, epoch=2)
        with patch.object(move, 'replay', return_value={'status': 'pending'}) as replay:
            output = list(move.observe(move.MoveTrace(io.BytesIO(data)), Path('unused'), time.monotonic() + 1))
        self.assertEqual([row['reason'] for row in output if row['event'] == 'retired'],
                         ['stop', 'replacement', 'world', 'identity'])
        self.assertEqual(replay.call_count, 4)
        self.assertEqual(output[5]['key'], (1, 5, 1, 4))

    def test_partial_frames_and_corruption(self):
        row = record(2, 1, 1, 1)
        stream = io.BytesIO(header + row[:-1])
        trace = move.MoveTrace(stream)
        self.assertEqual(list(trace.poll()), [])
        stream.seek(0, io.SEEK_END)
        stream.write(row[-1:])
        stream.seek(len(header))
        self.assertEqual(len(list(trace.poll())), 1)
        bad_cases = (
            row[:-1] + b'X',
            row + record(3, 2, 2, 1),
            row + record(2, 2, 2, 1),
            row + record(1, 2) + record(2, 3, 2, 1),
            record(7, 1) + b'X',
        )
        for bad in bad_cases:
            with self.assertRaises(ValueError):
                list(move.MoveTrace(io.BytesIO(header + bad)).poll())

    def test_launcher_admission(self):
        from tempfile import TemporaryDirectory
        env = dict(MNM_COMBAT_TRACE_ACTIVE='1', MNM_COMBAT_LIVE_ACTIVE='1', MNM_COMBAT_LIVE_SLOT='5')
        meta = dict(combat_trace=True, original_gameplay=False, origin='menu_action_bridge',
                    native_render=True, native_draw=True, resident_world=True, campaign_observe=True, rts_controls=True)
        with TemporaryDirectory() as temp:
            path = Path(temp)
            normal = dict(env)
            authorize(path, meta, normal)
            self.assertNotIn('MNM_ORDINARY_MOVE_TRACE', normal)
            owned = dict(env, MNM_ORDINARY_MOVE_SHADOW='1')
            authorize(path, meta, owned)
            self.assertTrue(owned['MNM_ORDINARY_MOVE_TRACE'].endswith('ordinary-move-shadow.bin'))
            for config in (dict(env, MNM_ORDINARY_MOVE_SHADOW='2'),
                           dict(env, MNM_ORDINARY_MOVE_TRACE='foreign'),
                           dict(MNM_COMBAT_TRACE_ACTIVE='1', MNM_ORDINARY_MOVE_SHADOW='1')):
                with self.assertRaises(ValueError):
                    authorize(path, meta, config)


if __name__ == '__main__':
    unittest.main()
