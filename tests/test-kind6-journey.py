#!/usr/bin/env python3
"""Check strict attribution through a kind 15 birth and a later kind 6 task."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from kind6_journey import EXECUTE, HEADER, INSTALL, OFFER, PREPARE, ROW, SLICE, link, read_rows, summon_links


def row(stage, *, world=40, tick=40, clock=300, actor=9, serial=8, route=6,
        features=tuple(range(72)), position=(1, 2, 3), before=2, after=2, result=1):
    return (stage, world, tick, clock, 2, actor, 6, serial, route, 3, 4, 7, 0,
            20, 12, result, *position, before, 6, 7, 3, 0, after, 6, 7, 3, 0, *features)


def record(rows, *, mode=2, dropped=0):
    return HEADER.pack(0x314a364b, 1, ROW.size, mode, len(rows), dropped) + b''.join(
        ROW.pack(*event) for event in rows)


class Attribution(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.trace = Path(directory.name) / 'journey.bin'
        self.events = [row(OFFER), row(INSTALL), row(EXECUTE),
                       row(EXECUTE, world=41, tick=41, position=(2, 2, 3))]

    def read(self, events=None, **kwargs):
        self.trace.write_bytes(record([row(PREPARE), row(SLICE), *(self.events if events is None else events)], **kwargs))
        return read_rows(self.trace, 'host')

    def test_movement_and_birth(self):
        chains = link(self.read(), 'host')
        self.assertEqual(len(chains), 1)
        self.assertEqual(chains[0]['outcome'], 'movement')
        self.assertEqual(chains[0]['prepare'], 1)
        self.assertEqual(len(chains[0]['slices']), 1)
        birth = dict(birth=44, owner=2, creature=9, species=6, host_request=3,
                     cast_request=5, readiness_request=4)
        event = (44, 1, 1, 250, 9, 6, 2, 1, 30)

        def attributed(chain, gameplay):
            return summon_links(chains, [chain], gameplay, require_score=True,
                                require_cast=True, require_readiness=True)

        self.assertEqual(len(attributed(birth, [event])), 1)
        self.assertEqual(attributed(dict(birth, creature=10), [event]), [])
        self.assertEqual(attributed(dict(birth, cast_request=0), [event]), [])
        self.assertEqual(attributed(dict(birth, readiness_request=0), [event]), [])
        self.assertEqual(attributed(birth, [(44, 1, 1, 350, *event[4:])]), [])
        self.assertEqual(attributed(birth, [event, (45, 1, 1, 285, 9, 6, 2, 0, 0)]), [])

    def test_stop_and_rejections(self):
        stop = row(EXECUTE, before=2, after=0, result=0)
        self.assertEqual(link(self.read(self.events[:2] + [stop]), 'host')[0]['outcome'], 'stop')
        for events in (
            [row(OFFER, route=2), *self.events[1:]],
            [self.events[0], row(INSTALL, features=(0,) * 72), *self.events[2:]],
            [self.events[0], row(INSTALL, actor=10), *self.events[2:]],
            self.events[:3] + [row(EXECUTE, position=(2, 2, 3))],
            self.events[:3] + [row(EXECUTE, world=41, actor=10, position=(2, 2, 3))],
            [self.events[0], *self.events],
        ):
            with self.subTest(events=events):
                self.assertEqual(link(self.read(events), 'host'), [])

    def test_initial_search_slice(self):
        self.trace.write_bytes(record([row(PREPARE), row(SLICE, route=16), *self.events]))
        chain, = link(read_rows(self.trace, 'host'), 'host')
        self.assertEqual(chain['slices'], [(2, (20, 12), 16)])

    def test_refuse_bad_capture(self):
        with self.assertRaises(ValueError):
            self.read(dropped=1)
        with self.assertRaises(ValueError):
            self.read(mode=0)
        with self.assertRaises(ValueError):
            self.read([row(SLICE, route=17)])
        self.trace.write_bytes(record(self.events)[:-4])
        with self.assertRaises(ValueError):
            read_rows(self.trace, 'host')


if __name__ == '__main__':
    unittest.main()
