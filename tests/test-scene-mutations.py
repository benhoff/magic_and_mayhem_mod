#!/usr/bin/env python3
"""Controls for scene repetition endpoint attribution, independent of the archive."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from scene_mutations import audit, audit_case, locate


def witness(address, before=1, after=0, region='module-data-unclassified', base=0x5d8000):
    return dict(case=1, region=region, base=hex(base), offset=address - base,
                before=before, after=after,
                critical=region not in ('module-data-unclassified', 'renderer-unclassified'))


def repeat(module=0, renderer=0, critical=0):
    return dict(case=1, world_counter=8, update_sequence=12, extra_worlds=1, scene_refusals=0,
                status='critical-difference' if critical else 'equal',
                module_changed_bytes=module, renderer_changed_bytes=renderer,
                critical_changed_regions=int(critical > 0), critical_changed_bytes=critical,
                primary_scene_draws=1, extra_scene_draws=1, raw_scene_changed_bytes=0)


class Mutations(unittest.TestCase):
    def test_alias(self):
        address = 0x689b61
        views = [witness(address), witness(address, region='renderer-unclassified', base=0x689930),
                 witness(address, region='scene-queue-header', base=0x689b59)]
        row = audit_case(repeat(1, 1, 1), views)
        self.assertEqual(row['aliases'], 2)
        self.assertEqual(row['changes']['0x689b61']['field'], 'queue.count')
        self.assertEqual(row['protected_difference_bytes'], 1)
        views[1]['before'] = 3
        with self.assertRaisesRegex(ValueError, 'Contradictory'):
            audit_case(repeat(1, 1, 1), views)

    def test_wrap_and_unclassified(self):
        changes = [witness(0x6e8db0 + i, 255, 0) for i in range(4)]
        row = audit_case(repeat(5), changes + [witness(0x641aa1)])
        self.assertEqual(row['submission_delta'], 1)
        self.assertEqual(row['changes']['0x641aa1']['field'], 'unknown')

    def test_rng_boundaries(self):
        self.assertEqual(locate(witness(0x6574c8 + 1007))[1], 'rng.particle')
        self.assertEqual(locate(witness(0x6574c8 + 1008))[1], 'unknown')
        self.assertEqual(locate(witness(0x6e1ac8))[1], 'rng.action')

    def test_pool_relocation(self):
        def actor(base, offset):
            return witness(base + 3 * 0xe4b + offset, region='creature-pool', base=base)
        a = audit_case(repeat(critical=1), [actor(0x7000000, 0x777)])
        b = audit_case(repeat(critical=1), [actor(0x8000000, 0x777)])
        self.assertEqual(a, b)
        self.assertEqual(a['changes']['creature-pool[3]+0x777']['field'], 'actor.history')
        self.assertEqual(locate(actor(0x7000000, 0x778))[1], 'unknown')
        self.assertEqual(locate(actor(0x7000000, 0x6e4))[1], 'actor.target-markers')
        self.assertEqual(locate(actor(0x7000000, 0x28))[1], 'actor.sighting')

    def test_refusals(self):
        samples = [witness(0x641a90 + i) for i in range(16)]
        for case, changes in [(repeat(17), samples), (repeat(2), samples[:1] * 2),
                              (repeat(1), [witness(0x100)]),
                              (repeat(1), [witness(0x641a90, 256)]),
                              (repeat(1), [witness(0x641a90, 1, 1)]),
                              (dict(repeat(), status='refused'), [])]:
            with self.assertRaises(ValueError):
                audit_case(case, changes)
        with self.assertRaises(ValueError):
            audit(dict(mode='slice', cases=[repeat()], refusals=0, foreign=0,
                       differences=[dict(samples[0], case=2)]))


if __name__ == '__main__':
    unittest.main()
