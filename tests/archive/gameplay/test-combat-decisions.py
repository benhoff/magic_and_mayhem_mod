#!/usr/bin/env python3
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT/'tools'))
from combat_decisions import decode_decisions,analyze_decisions,checksum
from combat_trace_launch import authorize
class DecisionsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.trace=Path(os.environ['MNM_DECISION_TRACE']).read_bytes();cls.data=Path(os.environ['MNM_DECISION_INPUT']).read_bytes();cls.replay=Path(os.environ['MNM_DECISION_REPLAY'])
    def mutate(self,index,field,value):
        data=bytearray(self.data);offset=64+512*index;r=list(struct.unpack_from('<128I',data,offset));r[field]=value;r[127]=checksum(r);struct.pack_into('<128I',data,offset,*r);return bytes(data)
    def test_witness_identifies_actual_call_return_reset(self):
        d=decode_decisions(self.data,self.trace);a=analyze_decisions(d)
        self.assertEqual(d['covered_post_sequences'],[2]);self.assertEqual(d['unobserved_post_sequences'],[])
        self.assertEqual(a['request_outcomes'],{'0':1,'1':0,'2':0});self.assertEqual(len(a['failed_request_reset_witnesses']),1)
        w=a['failed_request_reset_witnesses'][0];self.assertTrue(w['observed_idle']and w['post_target_alive']);self.assertEqual(w['requested'],[12,8,1,1,1]);self.assertEqual(w['request_after']['shared']['request_budget'],0)
        self.assertIn('unproven',w['failure_reason'])
    def test_pending_or_ready_is_not_failure_evidence(self):
        for result in(1,2):
            d=decode_decisions(self.mutate(1,19,result),self.trace)
            self.assertEqual(analyze_decisions(d)['failed_request_reset_witnesses'],[])
    def test_target_change_or_death_is_not_same_living_target(self):
        # The reset return can observe a changed target, but cannot qualify the
        # specific same-living-enemy order loss claim.
        for field,value in((49,1),(115,0),(114,2),(119,0x800099)):
            d=decode_decisions(self.mutate(3,field,value),self.trace)
            self.assertFalse(analyze_decisions(d)['failed_request_reset_witnesses'])
    def test_malformed_completion_and_checksum_refuse(self):
        for data in(self.data[:-1],self.data[:-64],self.data+b'x',b'bad',self.data[:100]):
            with self.assertRaises(ValueError):decode_decisions(data,self.trace)
        bad=bytearray(self.data);bad[200]^=1
        with self.assertRaisesRegex(ValueError,'checksum'):decode_decisions(bad,self.trace)
        for index in(4,5,6,7):
            bad=bytearray(self.data);struct.pack_into('<I',bad,len(bad)-64+index*4,1)
            with self.assertRaises(ValueError):decode_decisions(bad,self.trace)
    def test_call_parent_site_world_and_frame_binding(self):
        for index,field,value in((1,6,100),(2,7,100),(0,8,0x5060a0),(1,2,3),(4,5,1),(4,4,99),(0,11,0x710000)):
            with self.assertRaises(ValueError):decode_decisions(self.mutate(index,field,value),self.trace)
    def test_recovered_result_dispatch_matrix_and_captured_suffix(self):
        for phase in(1,2):
            for result in(0,1,2):
                for cooldown in(0,1):
                    r=subprocess.run([self.replay,str(result),str(phase),str(cooldown),'12','8','1','0'],capture_output=True,timeout=20)
                    self.assertEqual(r.returncode,0,r.stderr.decode());out=json.loads(r.stdout);self.assertEqual(out['reset_calls'],int(result==0));self.assertEqual(out['pending'],result==2)
        event=analyze_decisions(decode_decisions(self.data,self.trace))['failed_request_reset_witnesses'][0]['request_before']
        r=subprocess.run([self.replay,'0',str(event['actor']['route_phase']),str(event['actor']['cooldown']),*map(str,event['arguments'][:3]),str(event['marker'])],capture_output=True,timeout=20)
        self.assertEqual(r.returncode,0,r.stderr.decode());self.assertEqual(json.loads(r.stdout)['reset_calls'],1)
    def test_launcher_requires_explicit_decision_opt_in(self):
        metadata=dict(combat_trace=True,original_gameplay=False,origin='menu_action_bridge',native_render=True,native_draw=True,resident_world=True,campaign_observe=True)
        with tempfile.TemporaryDirectory()as temp:
            root=Path(temp);env=dict(MNM_COMBAT_TRACE_ACTIVE='1');authorize(root,metadata,env);self.assertNotIn('MNM_COMBAT_DECISIONS',env)
            env=dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_DECISIONS_ACTIVE='1');authorize(root,metadata,env);self.assertTrue(env['MNM_COMBAT_DECISIONS'].endswith('combat-decisions.bin'))
            for flags in(dict(MNM_COMBAT_DECISIONS='Z:inherited'),dict(MNM_COMBAT_DECISIONS_ACTIVE='0')):
                with self.assertRaises(ValueError):authorize(root,metadata,dict(MNM_COMBAT_TRACE_ACTIVE='1',**flags))
            (root/'combat-decisions.bin').symlink_to(root/'missing')
            with self.assertRaises(ValueError):authorize(root,metadata,dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_DECISIONS_ACTIVE='1'))
        with self.assertRaises(ValueError):authorize(Path('/tmp'),dict(combat_trace=False),dict(MNM_COMBAT_DECISIONS_ACTIVE='1'))
if __name__=='__main__':unittest.main()
