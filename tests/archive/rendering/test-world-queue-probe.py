import importlib.util
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import world_queue_probe as probe

spec = importlib.util.spec_from_file_location('replay_queue', ROOT/'tools/replay-world-queue.py')
replay = importlib.util.module_from_spec(spec)
spec.loader.exec_module(replay)


def trace(mode, turns=(), rows=(), calls=(), states=(), final=(), version=3, terrain=()):
    terrain_layout = probe.TERRAIN_V9 if version >= 9 else probe.TERRAIN_V7 if version >= 7 else probe.TERRAIN
    header = probe.HEADER.pack(b'MNMNWQ01', version, mode, len(turns), len(rows), len(calls),
                              0, 10000000, 0, int(mode == 2), 0, int(mode == 2),
                              probe.TURN.size, probe.ROW.size, probe.CALL.size)
    return b''.join((header,
        *(probe.TURN.pack(*turn) for turn in turns),
        *(terrain_layout.pack(*row) for row in terrain),
        *(probe.STATE.pack(*state) for state in (states or ((0,) * 17,) * 2)),
        *(probe.FINAL.pack(*args) for args in (final or ((0,) * 3,) * 2)),
        *(probe.ROW.pack(*row) for row in rows),
        *(probe.CALL.pack(*call) for call in calls),
        probe.FOOTER.pack(b'MNMNQEND', len(turns), int(mode == 2))))


def turn(generation, elapsed=0):
    start = 1000000 + elapsed
    stamps = tuple(field for delta in (0, 1, 7, 9, 13, 14)
                   for field in (start + delta * 10000, 80000, 40000 + delta * 10000))
    return (generation, 0, generation, generation+11, 0x4FD559, 0, 4500, 88,
            *stamps, 0, 0, 0, 0, 0)


class WorldQueueProbe(unittest.TestCase):
    def test_partition_and_deadline(self):
        capture = probe.decode(trace(1, turns=(turn(48), turn(49, 510000), turn(51, 1000000))))
        result = probe.timing_summary(capture)
        self.assertEqual(result['mean_engine_thread_cpu_ms']['whole'], 14)
        self.assertEqual(result['mean_engine_thread_cpu_ms']['traversal_and_callbacks'], 6)
        self.assertEqual(result['mean_wall_ms']['request_to_ack'], 4)
        self.assertEqual(result['advancing_intervals_over_50ms'], 1)
        self.assertEqual(result['consecutive_advancing_intervals'], 1)

    def test_refuse_order_tamper(self):
        capture = probe.decode(trace(1, turns=(turn(48), turn(47, 510000))))
        with self.assertRaisesRegex(ValueError, 'ordering'):
            probe.timing_summary(capture)
        words = list(turn(48))
        words[11] = 999
        capture = probe.decode(trace(1, turns=(words,)))
        with self.assertRaisesRegex(ValueError, 'clock boundaries'):
            probe.timing_summary(capture)

    def test_refuse_extent_footer_and_flag_tamper(self):
        valid = trace(1, turns=(turn(48),))
        for data in (valid[:-1], valid[:-16]+bytes(16), valid+bytes(1)):
            with self.subTest(length=len(data)), self.assertRaises(ValueError):
                probe.decode(data)
        invalid = bytearray(valid)
        struct.pack_into('<I', invalid, 28, 1)
        with self.assertRaisesRegex(ValueError, 'header'):
            probe.decode(invalid)

    def test_reply_wake_flags_are_scoped_to_coarse_v4(self):
        row = list(turn(48))
        row[5] = 7
        result = probe.timing_summary(probe.decode(trace(1, turns=(row,), version=4)))
        self.assertEqual(result['mean_engine_thread_cpu_ms']['request_to_ack'], 4)
        for version, flags in ((3, 7), (4, 4), (4, 15)):
            with self.subTest(version=version, flags=flags), self.assertRaises(ValueError):
                row[5] = flags
                probe.timing_summary(probe.decode(trace(1, turns=(row,), version=version)))

    def test_terrain_subdivision_matches_adapter_sample_count(self):
        row = list(turn(49))
        row[5] = 7
        row[26:] = [10, 1, 10, 1, 32]
        data = trace(4, turns=(row,), terrain=((3, 3, 3, 1, 0),), version=6)
        self.assertEqual(probe.decode(data).terrain, ((3, 3, 3, 1, 0),))
        for invalid in ((3, 3, 3, 0, 0), (3, 3, 3, 1, 1)):
            with self.subTest(terrain=invalid), self.assertRaisesRegex(ValueError,'subdivision'):
                probe.decode(trace(4, turns=(row,), terrain=(invalid,), version=6))

    def test_terrain_request_detail_is_bounded_by_outer_sample(self):
        row = list(turn(49))
        row[5] = 23
        row[26:] = [100, 1, 100, 1, 32]
        detail = (70, 5, 5, 1, 0, 15, 20, 25, 1, 1)
        valid = trace(4, turns=(row,), terrain=(detail,), version=7)
        capture = probe.decode(valid)
        self.assertEqual(capture.terrain, (detail,))
        probe.timing_summary(capture)
        for column, value in ((8, 2), (9, 0), (8, 0), (7, 40)):
            bad = list(detail)
            bad[column] = value
            with self.subTest(column=column), self.assertRaisesRegex(ValueError, 'request subdivision'):
                probe.decode(trace(4, turns=(row,), terrain=(bad,), version=7))
        with self.assertRaisesRegex(ValueError, 'extent'):
            probe.decode(valid[:-1])
        with self.assertRaisesRegex(ValueError, 'ordering'):
            probe.timing_summary(probe.decode(trace(4, turns=(row,), terrain=(detail[:5],), version=6)))

    def test_sprite_control_requires_v8_and_excludes_palette_control(self):
        row = list(turn(49))
        row[5] = 47
        row[26:] = [100, 1, 100, 1, 32]
        detail = (70, 5, 5, 1, 0, 15, 20, 25, 1, 1)
        probe.timing_summary(probe.decode(trace(4, turns=(row,), terrain=(detail,), version=8)))
        with self.assertRaisesRegex(ValueError, 'ordering'):
            probe.timing_summary(probe.decode(trace(4, turns=(row,), terrain=(detail,), version=7)))
        row[5] |= 16
        with self.assertRaisesRegex(ValueError, 'ordering'):
            probe.timing_summary(probe.decode(trace(4, turns=(row,), terrain=(detail,), version=8)))

    def test_state_subdivision_and_v9_flag(self):
        row = list(turn(49))
        row[5] = 71
        row[26:] = [100, 1, 100, 1, 32]
        detail = (30, 40, 5, 1, 0, 5, 6, 7, 1, 1, 15, 20, 1, 0)
        probe.timing_summary(probe.decode(trace(4, turns=(row,), terrain=(detail,), version=9)))
        for tail in ((15, 26, 1, 0), (15, 20, 2, 0), (15, 20, 0, 0), (15, 20, 1, 1)):
            with self.subTest(tail=tail), self.assertRaisesRegex(ValueError, 'caller-state subdivision'):
                probe.decode(trace(4, turns=(row,), terrain=((*detail[:10], *tail),), version=9))
        for version, cells in ((8, detail[:10]), (9, detail)):
            row[5] |= 16
            with self.assertRaisesRegex(ValueError, 'ordering'):
                probe.timing_summary(probe.decode(trace(4, turns=(row,), terrain=(cells,), version=version)))

    def test_native_queue_replay(self):
        walker = ROOT/'working/build/world-queue-probe/replay'
        self.assertTrue(walker.is_file(), 'Compile the walker before executing the replay check')
        state = (1, 1, 0, 1, 1, 0, 0, 0, 0, 800, 600, 0, 0, 800, 600, 36, 0)
        row = (9, 1, 12, 13, 0, 33, 0x8AD08AD0, 0, 16, 4, 1, 13, 0x8AD0, 0, 0, 0, 0, 0)
        observed = (15, 0x5003C9, 1, 12, 13, 0, 2, 0, 3, 0, 0, 800, 600)
        capture = probe.decode(trace(2, rows=(row,), calls=(observed,), states=(state, state)))
        self.assertEqual(replay.replay(capture, walker)['direct_draws_compared'], 1)
        for column in (0, 2, 3, 6, 7):
            wrong = list(observed)
            wrong[column] ^= 1
            capture = probe.decode(trace(2, rows=(row,), calls=(wrong,), states=(state, state)))
            with self.subTest(column=column), self.assertRaises(ValueError):
                replay.replay(capture, walker)


if __name__ == '__main__':
    unittest.main()
