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
from combat_search import decode_search,search_cases,fnv
from combat_trace_launch import authorize
class SearchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.events=Path(os.environ['MNM_SEARCH_EVENTS']).read_bytes();cls.worlds=Path(os.environ['MNM_SEARCH_WORLDS']).read_bytes();cls.trace=Path(os.environ['MNM_SEARCH_TRACE']).read_bytes();cls.replay=Path(os.environ['MNM_SEARCH_REPLAY'])
    def decode(self,events=None,worlds=None,trace=None):return decode_search(events or self.events,worlds or self.worlds,trace or self.trace)
    def mutate(self,index,field,value):
        raw=bytearray(self.events);at=64+index*1280;struct.pack_into('<I',raw,at+field*4,value);struct.pack_into('<I',raw,at+1276,fnv(raw[at:at+1276]));return bytes(raw)
    def test_actual_stop_and_matching_world(self):
        d=self.decode();c=search_cases(d);self.assertEqual(len(c),1);self.assertEqual(c[0]['request'],[12,8,1,1,1]);self.assertEqual(c[0]['searches'][0]['stop'],'queue_empty');self.assertEqual(c[0]['searches'][0]['budget_after'],23)
        self.assertEqual(d['covered_post_sequences'],[2]);self.assertEqual(d['unobserved_post_sequences'],[1]);self.assertEqual(len(d['worlds']),1)
    def test_completion_checksum_and_error_refusal(self):
        for bad in(self.events[:-1],self.events[:-64],self.events+b'x',b'invalid'):
            with self.assertRaises(ValueError):self.decode(events=bad)
        for field in(4,5,6,7):
            bad=bytearray(self.events);struct.pack_into('<I',bad,len(bad)-64+field*4,1)
            with self.assertRaises(ValueError):self.decode(events=bytes(bad))
        bad=bytearray(self.events);bad[100]^=1
        with self.assertRaises(ValueError):self.decode(events=bytes(bad))
    def test_stack_site_world_and_actor_identity(self):
        for index,field,value in((1,4,4),(2,22,99),(0,6,0x5060a0),(1,5,99),(1,7,8),(1,224+5,0),(5,16,1),(5,100,1),(0,60,0xffffffff)):
            with self.assertRaises(ValueError):self.decode(events=self.mutate(index,field,value))
    def test_budget_exhaustion_requires_observed_budget(self):
        # The stop flag is the original shared checkpoint, not an inferred
        # interpretation of the outer request's result0.
        with self.assertRaisesRegex(ValueError,'positive budget'):self.decode(events=self.mutate(2,195,0))
        bad=bytearray(self.mutate(2,195,0));at=64+2*1280;struct.pack_into('<I',bad,at+298*4,0);struct.pack_into('<I',bad,at+1276,fnv(bad[at:at+1276]));d=self.decode(events=bytes(bad));self.assertEqual(search_cases(d)[0]['searches'][0]['stop'],'budget_exhausted')
    def test_world_call_join_and_truncation(self):
        for bad in(self.worlds[:-1],self.worlds[:-64],self.worlds+b'x'):
            with self.assertRaises(ValueError):self.decode(worlds=bad)
        for field,value in((3,99),(7,0),(9,0x700001),(12,54)):
            raw=bytearray(self.worlds);struct.pack_into('<I',raw,64+field*4,value)
            with self.assertRaises(ValueError):self.decode(worlds=bytes(raw))
        raw=bytearray(self.worlds);raw[200]^=1
        with self.assertRaisesRegex(ValueError,'checksum'):self.decode(worlds=bytes(raw))
    def test_existing_native_world_replay_consumes_full_inputs(self):
        d=self.decode();w=d['worlds'][0];body=self.worlds[w['offset']:w['offset']+w['bytes']]
        with tempfile.TemporaryDirectory()as folder:
            p=Path(folder)/'world.bin';p.write_bytes(body);r=subprocess.run([self.replay,p],capture_output=True,timeout=30);self.assertEqual(r.returncode,0,r.stderr.decode());v=json.loads(r.stdout);self.assertEqual(v['status'],'replayed');self.assertEqual(len(bytes.fromhex(v['snapshot_hex'])),0x20c)
    def test_launcher_default_opt_in_slot_and_stale_outputs(self):
        meta=dict(combat_trace=True,original_gameplay=False,origin='menu_action_bridge',native_render=True,native_draw=True,resident_world=True,campaign_observe=True)
        with tempfile.TemporaryDirectory()as folder:
            root=Path(folder);env=dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_DECISIONS_ACTIVE='1');authorize(root,meta,env);self.assertNotIn('MNM_COMBAT_SEARCH',env)
            for extra in(dict(MNM_COMBAT_SEARCH_ACTIVE='0'),dict(MNM_COMBAT_SEARCH_ACTIVE='1'),dict(MNM_COMBAT_SEARCH_ACTIVE='1',MNM_COMBAT_SEARCH_SLOT='256'),dict(MNM_COMBAT_SEARCH_ACTIVE='1',MNM_COMBAT_SEARCH_SLOT='-1'),dict(MNM_COMBAT_SEARCH='inherited')):
                with self.assertRaises(ValueError):authorize(root,meta,dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_DECISIONS_ACTIVE='1',**extra))
            env=dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_DECISIONS_ACTIVE='1',MNM_COMBAT_SEARCH_ACTIVE='1',MNM_COMBAT_SEARCH_SLOT='0');authorize(root,meta,env);self.assertTrue(env['MNM_COMBAT_SEARCH_WORLD'].endswith('combat-search-world.bin'))
            (root/'combat-search.bin').symlink_to(root/'missing')
            with self.assertRaises(ValueError):authorize(root,meta,dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_DECISIONS_ACTIVE='1',MNM_COMBAT_SEARCH_ACTIVE='1',MNM_COMBAT_SEARCH_SLOT='0'))
if __name__=='__main__':unittest.main()
