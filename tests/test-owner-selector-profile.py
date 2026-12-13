"""Campaign selector timing and channel controls, independent of Wine."""
from pathlib import Path
import runpy
import struct
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
profile = runpy.run_path(str(TOOLS / 'profile-owner-selector.py'))


def trace(events):
    words = [1, 96, 1000, 0, len(events), 0, 0, 99, 262144, 0, 0, 0, 0, 0]
    body = b''.join(struct.pack('<24I', i, event, 99, stamp, 0, tick, i, *([0]*17))
                    for i, (event, tick, stamp) in enumerate(events, 1))
    return struct.pack('<8s14I', b'MNMCAD01', *words) + body


class ProfileTests(unittest.TestCase):
    def test_boundaries(self):
        rows = profile['worlds'](trace([
            (2, 10, 1), (3, 10, 2), (1, 10, 3), (11, 10, 5),
            (2, 10, 6), (6, 10, 7), (16, 10, 9), (3, 11, 12),
            (1, 11, 14), (11, 11, 21), (2, 11, 22), (3, 12, 24)]))
        self.assertEqual(list(rows), [11])
        self.assertEqual(rows[11][1], (8, 7, 2))

    def test_bad_clock_and_scheduler(self):
        events = [(2, 10, 1), (6, 10, 2), (16, 10, 4), (3, 11, 5), (1, 11, 6), (11, 11, 7)]
        with self.assertRaises(ValueError):
            profile['worlds'](trace(events[:2] + events[3:]))
        foreign = bytearray(trace(events))
        struct.pack_into('<I', foreign, 64 + 96 + 8, 100)
        with self.assertRaises(ValueError):
            profile['worlds'](foreign)
        changed = bytearray(trace(events))
        struct.pack_into('<I', changed, 64 + 96 + 15*4, 4)
        with self.assertRaises(ValueError):
            profile['compare']({'local': profile['worlds'](trace(events)),
                                'shadow': profile['worlds'](changed)})

    def test_changed_work(self):
        base = {1: ((1,), (1, 2, 3)), 2: ((1,), (2, 4, 6))}
        arm = {1: ((0,), (30, 40, 50)), 2: ((1,), (3, 2, 4))}
        result = profile['compare']({'local': base, 'apply': arm})
        self.assertEqual(result['matched'], 1)
        self.assertEqual(result['time_to_pacer_ms']['apply']['median'], 3)
        self.assertEqual(result['inside_pacer_ms']['paired_delta_from_local']['apply']['median'], -2)
        with self.assertRaises(ValueError):
            profile['compare']({'local': base, 'apply': {1: arm[1]}})

    def test_batched_counters(self):
        data = struct.pack('<8s5I', b'MNMATS01', 4, 1, 2, 1, 3)
        wire = [0x31534f4d, 2, 2208, 1, 6, 6, 2] + [0]*25 + [0, 26, 0, 0, 0, 20, 2, 3]
        def decode(words):
            return profile['selector'](data, struct.pack('<40I', *words) + bytes(2048), 2)
        self.assertEqual(decode(wire)['batched'], 20)
        self.assertEqual(decode(wire)['offers'], 2)
        for last in ([19, 2, 3], [20, 3, 3], [20, 2, 0], [20, 2, 7]):
            with self.assertRaises(ValueError):
                decode(wire[:-3] + last)

    def test_native_transitions(self):
        data = struct.pack('<8s5I', b'MNMATS01', 4, 1, 2, 1, 3)
        wire = [0x31534f4d, 2, 2208, 1, 6, 6, 3] + [0]*25 + [0, 26, 0, 0, 0, 20, 2, 3]
        def decode(words):
            return profile['selector'](data, struct.pack('<40I', *words) + bytes(2048), 3)
        self.assertEqual(decode(wire)['native_transitions'], 24)
        self.assertEqual(decode(wire)['checked_rankings'], 2)
        with self.assertRaises(ValueError):
            decode(wire[:-2] + [1, 3])
        wire[33:35] = [25, 1]
        self.assertNotIn('native_transitions', decode(wire))

    def test_native_ranking(self):
        data = struct.pack('<8s5I', b'MNMATS01', 4, 1, 2, 1, 3)
        wire = [0x31534f4d, 3, 2220, 1, 7, 7, 4] + [0]*25 + [0, 26, 0, 0, 0, 20, 2, 3]
        def decode(words, tail):
            image = struct.pack('<40I', *words) + bytes(2048) + struct.pack('<3I', *tail)
            return profile['selector'](data, image, 4)
        result = decode(wire, (1, 1, 2))
        self.assertEqual(result['native_transitions'], 24)
        self.assertEqual(result['native_rankings'], 2)
        self.assertEqual(result['draw_requests'], 1)
        for tail in ((2, 1, 2), (0, 0, 2), (1, 1, 1), (0, 3, 2)):
            with self.assertRaises(ValueError):
                decode(wire, tail)
        wire[33:35] = [25, 1]
        self.assertEqual(decode(wire, (0, 1, 1))['refused'], 1)

    def test_counters(self):
        data = struct.pack('<8s5I', b'MNMATS01', 4, 1, 2, 1, 3)
        wire = [0x31534f4d, 1, 148, 1, 8, 8, 2] + [0]*25 + [0, 7, 1, 0, 0]
        selector = profile['selector']
        result = selector(data, struct.pack('<37I', *wire), 2)
        self.assertEqual(result['applied'], 7)
        self.assertEqual(result['minimum_exhausted_requests'], 2)
        self.assertEqual(result['maximum_offer_requests'], 2)
        for mode in (0, 1):
            with self.assertRaises(ValueError):
                selector(data, struct.pack('<37I', *wire), mode)
        wire[5] = 7
        with self.assertRaises(ValueError):
            selector(data, struct.pack('<37I', *wire), 2)
        wire[-3:] = [0, 1, 0]
        self.assertEqual(selector(data, struct.pack('<37I', *wire), 2)['failed'], 1)


if __name__ == '__main__':
    unittest.main()
