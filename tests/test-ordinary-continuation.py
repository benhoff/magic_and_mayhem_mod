#!/usr/bin/env python3
"""Protect the native replay's pending ordinary Move lifecycle."""
import importlib.util
from pathlib import Path
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[1]/'tools'
sys.path.insert(0,str(TOOLS))
spec = importlib.util.spec_from_file_location('continuation',TOOLS/'observe-ordinary-continuation.py')
observe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(observe)


def call(init=1, predecessor=0, sequence=1, order=3, epoch=2):
    return dict(init=init, predecessor=predecessor, sequence=sequence, key=(epoch,5,1,order,1),
                tick=10+sequence, start=(67,34,1), goal=(61,34,1), object=123, cells=456,
                expect=dict(stop='budget_exhausted'))


def exhausted(_):
    return dict(status='replayed', stop='budget_exhausted')


class ContinuationTest(unittest.TestCase):
    def test_owned_predecessor_and_tick(self):
        state=observe.Continuation()
        self.assertTrue(state.step(call(),exhausted)['matched'])
        self.assertTrue(state.step(call(0,1,2),exhausted)['matched'])
        for selector in ({'predecessor':1}, {'tick':9}, {'cells':0}, {'key':(3,5,1,3,1)}):
            candidate = call(0,2,3)
            candidate.update(selector)
            self.assertEqual(state.step(candidate,exhausted)['reason'],'missing_current_predecessor')

    def test_mismatch_never_arms_the_next_slice(self):
        state=observe.Continuation()
        self.assertFalse(state.step(call(),lambda _: dict(status='inconclusive'))['matched'])
        self.assertEqual(state.step(call(0,1,2),exhausted)['event'],'refused')

    def test_stop_replacement_and_reload_retire_pending(self):
        for kind in (1,3,4,5,7):
            with self.subTest(kind=kind):
                state=observe.Continuation()
                state.fence(observe.moves.CAPTURE,(1,5,1,3),11)
                state.step(call(),exhausted)
                fence=state.fence(kind,(1,5,1,3),15)
                self.assertTrue(fence['discarded_pending'])
                self.assertIsNone(state.pending)
                self.assertIsNone(state.last)
                self.assertEqual(state.step(call(0,1,2),exhausted)['reason'],'retired')
                self.assertTrue(state.step(call(order=4,epoch=3),exhausted)['matched'])


if __name__ == '__main__':
    unittest.main()
