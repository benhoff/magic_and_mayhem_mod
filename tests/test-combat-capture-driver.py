import copy
import os
from pathlib import Path
import struct
import sys
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from combat_trace import decode,analyze
from combat_capture_driver import CONTEXT_HEADER,fnv,discovery,choose_scenario,selected_group,captured_case

class Capture(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.raw=Path(os.environ['MNM_TEST_COMBAT_TRACE']).read_bytes()
        cls.trace=decode(cls.raw)

    def context(self):
        rows=[]
        for f in self.trace['frames']:
            r=[f['sequence'],f['epoch'],f['tick'],3,3,0,0,0,0,0,0,0,f['thread'],len(f['actors']),1<<6,1]+[0]*15
            data=struct.pack('<31I',*r);rows.append(data+struct.pack('<I',fnv(data)))
        footer=struct.pack('<32I',0xffffffff,len(rows),self.trace['frames'][-1]['epoch'],2,*([0]*28))
        return CONTEXT_HEADER+b''.join(rows)+footer

    def snapshots(self):
        f=copy.deepcopy(self.trace['frames'][0]);f['context']=dict(owner=3,hostile_owners=[6],selected=[0,1])
        for slot in (0,1):f['actors'][slot].update(owner=3,type=17)
        f['actors'][2]['owner']=6
        return [copy.deepcopy(f) for _ in range(3)]

    def test_context_and_streaming_are_distinct_from_completed_proof(self):
        full=discovery(self.raw,self.context(),complete=True)
        self.assertTrue(full['complete']);self.assertEqual(len(full['snapshots']),6)
        self.assertEqual(full['snapshots'][0]['context']['owner'],3)
        self.assertEqual(full['snapshots'][0]['context']['selected'],[0,1])
        prefix=discovery(self.raw[:-64],self.context()[:-128])
        self.assertFalse(prefix['complete']);self.assertEqual(len(prefix['snapshots']),6)
        with self.assertRaises(ValueError):analyze(decode(self.raw[:-64],complete=False))
        with self.assertRaises(ValueError):discovery(self.raw[:-64],self.context()[:-128],complete=True)

    def test_mismatches_damage_and_unknown_owner(self):
        for index in (0,64,80,len(self.context())-1):
            bad=bytearray(self.context());bad[index]^=1
            with self.subTest(index=index),self.assertRaises(ValueError):discovery(self.raw,bad,complete=True)
        bad=bytearray(self.context());struct.pack_into('<I',bad,64+12,8)
        struct.pack_into('<I',bad,64+124,fnv(bad[64:188]))
        with self.assertRaises(ValueError):discovery(self.raw,bad)
        # Context can lag one frame during the two independent file reads.
        prefix=self.context()[:64+5*128]
        self.assertEqual(len(discovery(self.raw,prefix)['snapshots']),5)

    def test_role_discovery_uses_owner_profiles_and_hostility(self):
        snapshots=self.snapshots()
        for f in snapshots:
            for slot in (0,1):f['actors'][slot]['type_44']=3
        case=choose_scenario(snapshots)
        self.assertEqual((case['owner'],case['type'],case['slots'],case['target']),(3,17,[0,1],2))
        self.assertEqual(case['focus_slot'],1)
        self.assertTrue(selected_group(snapshots[-1],case))
        snapshots[-1]['context']['selected']=[0]
        self.assertFalse(selected_group(snapshots[-1],case))
        snapshots[-1]['context']['owner']=0
        with self.assertRaises(ValueError):selected_group(snapshots[-1],case)

    def test_refuses_unstable_unsupported_and_nonhostile_cases(self):
        mutations=[lambda f:f['actors'][2].update(motion=1),
                   lambda f:f['actors'][1].update(width=1),
                   lambda f:f['actors'][1].update(object_723=1),
                   lambda f:f['context'].update(hostile_owners=[]),
                   lambda f:f['actors'][2].update(health=0)]
        for mutation in mutations:
            snapshots=self.snapshots()
            for f in snapshots:mutation(f)
            with self.assertRaises(ValueError):choose_scenario(snapshots)
        snapshots=self.snapshots();snapshots[0]['actors'][2]['x']+=1
        with self.assertRaises(ValueError):choose_scenario(snapshots)
        with self.assertRaises(ValueError):choose_scenario(self.snapshots()[:2])

    def test_case_requires_real_recorded_cohort_and_stationary_interval(self):
        snapshots=self.snapshots();case=choose_scenario(snapshots)
        trace=dict(complete=True,footer={'reason':2},frames=[copy.deepcopy(snapshots[-1]) for _ in range(20)])
        self.assertTrue(captured_case(trace,case)['qualified'])
        for i,f in enumerate(trace['frames']):f['actors'][2]['x']+=i
        self.assertFalse(captured_case(trace,case)['qualified'])
        trace['complete']=False
        with self.assertRaises(ValueError):captured_case(trace,case)

if __name__=='__main__':unittest.main()
