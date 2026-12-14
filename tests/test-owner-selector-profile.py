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

    @staticmethod
    def clock_channel(publication_us):
        # Guest QPC starts near low-word wrap. The host has a different epoch.
        wire = bytearray(3360)
        struct.pack_into('<7I', wire, 0, 0x31534f4d, 5, len(wire), 1, 3, 3, 4)
        struct.pack_into('<I', wire, 132, 2)
        struct.pack_into('<I', wire, 140, 1)
        struct.pack_into('<2I', wire, 2220, 1000000, 8000)
        struct.pack_into('<4I', wire, 2228, 2, 20, 40, 0)
        struct.pack_into('<11I', wire, 2292, 7, 1, 54, 3, 3, 3, 1, 8500, 0, 0, 6)
        for i in range(3):
            start = 2**32 - 41000 + i * 20000
            host = start * 1000 + 13000000000000
            before = host + (publication_us if i == 2 else 15) * 1000
            poll = (3, 8, 200, 8500, 0) if i == 2 else (1, 20, 0, 20, 26)
            struct.pack_into('<2IQ6I3Q', wire, 2336 + 64*i, i+1, 1, start, *poll, i+1,
                             host + 5000, before, before + 400)
        return wire

    def test_v5_clock_bounds(self):
        data = struct.pack('<8s5I', b'MNMATS01', 4, 1, 2, 1, 3)
        for us, outcome in ((7800, 'published_before_deadline'), (8000, 'overlap'),
                            (8300, 'published_after_deadline')):
            decoded = profile['selector'](data, self.clock_channel(us), 4)['diagnostics']
            history = decoded['history']
            self.assertEqual(history['deadline_outcome'], outcome)
            self.assertEqual(history['anchors'], 2)
            row = history['exchanges'][-1]
            self.assertEqual(row['previous_poll_ms'], 0.2)
            low, high = row['worker']['publication_ms']
            self.assertLess(low, us / 1000)
            self.assertGreater(high, us / 1000)

    def test_v5_missing_or_conflicting_clocks(self):
        last = 2336 + 128
        for offset, value in ((last+36, 2), (last+40, 0), (2336+32, 0),
                              (2336+8, 42), (2292+20, 2)):
            channel = self.clock_channel(7800)
            struct.pack_into('<Q' if offset == last+40 else '<I', channel, offset, value)
            info = profile['diagnostics'](channel)['history']
            self.assertEqual(info['deadline_outcome'], 'unknown')
        for offset, value in ((last, 2), (last+24, 9000), (last+28, 8100),
                              (last+32, 9001), (last+4, 2), (4, 4)):
            channel = self.clock_channel(7800)
            struct.pack_into('<I', channel, offset, value)
            with self.assertRaises(ValueError):
                profile['diagnostics'](channel)

    def test_v6_sweep_counts(self):
        data = struct.pack('<8s5I', b'MNMATS01', 1, 0, 0, 0, 1)
        wire = bytearray(3432)
        struct.pack_into('<7I', wire, 0, 0x31534f4d, 6, len(wire), 1, 1, 1, 5)
        struct.pack_into('<I', wire, 132, 1)
        struct.pack_into('<2I', wire, 2220, 1000000, 8000)
        struct.pack_into('<4I', wire, 2228, 1, 20, 20, 0)
        struct.pack_into('<2IQ6I3Q', wire, 2336, 1, 1, 50, 1, 20, 0, 20, 24, 1, 52000, 57000, 58000)
        struct.pack_into('<5I', wire, 3412, 1, 0, 0, 0, 1)
        result = profile['selector'](data, wire, 5)
        self.assertEqual(result['diagnostics']['sweeps']['finished'], 1)
        self.assertEqual(result['native_transitions'], 1)
        for offset in (3412, 3416, 3420, 3424, 3428):
            changed = wire.copy()
            struct.pack_into('<I', changed, offset, 2)
            with self.assertRaises(ValueError):
                profile['selector'](data, changed, 5)

    def test_v8_sweep6_counts(self):
        data = struct.pack('<8s5I', b'MNMATS01', 1, 0, 3, 1, 1)
        wire = bytearray(1318928)
        # 1 begin + 3 kind6 proposals (1 completed, 1 filtered, 1 declined) + 3 kind6 searches (1 initial, 1 resumed, 1 declined) + 1 exhausted = 8 requests
        struct.pack_into('<7I', wire, 0, 0x31534f4d, 8, len(wire), 1, 8, 8, 6)
        struct.pack_into('<5I', wire, 128, 0, 6, 2, 0, 0)  # matched, applied, refused, failed, mismatched
        struct.pack_into('<3I', wire, 148, 0, 1, 1)         # batched, offers (1 completed kind6), batch_request
        struct.pack_into('<3I', wire, 2208, 0, 0, 1)        # weighted, draw_requests, ranked
        struct.pack_into('<2I', wire, 2220, 1000000, 8000)
        struct.pack_into('<4I', wire, 2228, 1, 20, 20, 0)   # begin
        struct.pack_into('<4I', wire, 2244, 1, 20, 20, 0)   # exhausted
        for seq, event in enumerate((1, 5, 5, 5, 6, 6, 6, 2), 1):
            start = 50 + seq * 100
            elapsed = 12000 if event >= 5 else 20
            struct.pack_into('<2IQ6I3Q', wire, 2336 + (seq - 1) * 64, seq, event, start,
                             1, elapsed, 0, elapsed, elapsed + 4, seq, start * 1000 + 2000,
                             start * 1000 + elapsed * 1000 - 1000, start * 1000 + elapsed * 1000)
        struct.pack_into('<5I', wire, 3412, 1, 0, 0, 0, 1)  # sweeps
        struct.pack_into('<4I', wire, 3432, 0, 1, 1, 1)     # proposal_request, completed, declined, draws
        struct.pack_into('<I', wire, 1171328 + 24, 24000)   # kind6_deadline = 24ms
        struct.pack_into('<4I', wire, 1171328 + 28, 3, 12000, 36000, 0)  # kind6_proposal timing (12ms > 8ms ordinary!)
        struct.pack_into('<4I', wire, 1171328 + 44, 3, 12000, 36000, 0)  # kind6_search timing
        struct.pack_into('<7I', wire, 1171328 + 60, 1, 0, 0, 0, 1, 1, 1) # filtered, search_*, initial, resumed, search_declined
        result = profile['selector'](data, wire, 6)
        self.assertEqual(result['native_transitions'], 2)
        self.assertEqual(result['diagnostics']['kind6_deadline_ms'], 24.0)
        self.assertEqual(result['diagnostics']['kind6'], dict(
            completed=1, filtered=1, declined=1, draws=1,
            initial_applied=1, resumed_applied=1, search_declined=1))
        # Exceeding 24ms kind6_deadline must be rejected.
        bad = wire.copy()
        struct.pack_into('<4I', bad, 1171328 + 28, 3, 24000, 48000, 0)
        with self.assertRaises(ValueError):
            profile['selector'](data, bad, 6)

    def test_v4_first_stop(self):
        data = struct.pack('<8s5I', b'MNMATS01', 4, 1, 2, 1, 3)
        wire = bytearray(2336)
        struct.pack_into('<7I', wire, 0, 0x31534f4d, 4, len(wire), 1, 1, 1, 4)
        struct.pack_into('<I', wire, 140, 1)
        struct.pack_into('<2I', wire, 2220, 1000000, 8000)
        struct.pack_into('<11I', wire, 2292, 7, 1, 54, 3, 1, 0, 1, 8200, 0, 0, 6)
        info = profile['selector'](data, wire, 4)['diagnostics']
        self.assertEqual(info['stop']['reason'], 'deadline')
        self.assertEqual(info['stop']['elapsed_ms'], 8.2)
        self.assertEqual(info['stop']['reply_at_stop'], 0)
        self.assertEqual(info['final_reply'], 1)
        self.assertEqual(info['local_after_stop'], 6)
        for offset, value in ((2220, 0), (2292, 42), (2296, 5), (2320, 7999), (140, 0)):
            changed = wire.copy()
            struct.pack_into('<I', changed, offset, value)
            with self.assertRaises(ValueError):
                profile['selector'](data, changed, 4)
        # A failed first clock read stops before any request has been published.
        struct.pack_into('<2I', wire, 16, 0, 0)
        struct.pack_into('<11I', wire, 2292, 2, 1, 54, 3, 0, 0, 0, 0, 0, 0, 6)
        self.assertEqual(profile['selector'](data, wire, 4)['requests'], 0)

    def test_v4_totals(self):
        wire = bytearray(2336)
        struct.pack_into('<7I', wire, 0, 0x31534f4d, 4, len(wire), 1, 100000, 100000, 4)
        struct.pack_into('<2I', wire, 2220, 10000000, 80000)
        struct.pack_into('<4I', wire, 2228, 100000, 60000, 5000000000 - 2**32, 1)
        info = profile['diagnostics'](wire)
        self.assertEqual(info['timing']['begin'], dict(samples=100000, mean_ms=5, peak_ms=6))
        self.assertIsNone(info['timing']['resolve']['mean_ms'])
        self.assertIsNone(info['stop'])
        for offset, value in ((2228, 99000), (2232, 80000), (2240, 2), (2332, 1)):
            changed = wire.copy()
            struct.pack_into('<I', changed, offset, value)
            with self.assertRaises(ValueError):
                profile['diagnostics'](changed)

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
