#!/usr/bin/env python3
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from combat_trace import analyze, decode, HEADER, MAX_BYTES
from combat_trace_launch import authorize

class Trace(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data=Path(os.environ['MNM_TEST_COMBAT_TRACE']).read_bytes()

    def test_observations(self):
        trace=decode(self.data)
        report=analyze(trace)
        c=report['observations']
        self.assertEqual(report['frames'],6)
        self.assertEqual(c['maximum_attackers'],2)
        self.assertEqual(c['chosen_destination_changes'],1)
        self.assertEqual(c['stationary_target_destination_changes'],1)
        self.assertEqual(c['movement_destination_changes'],1)
        self.assertEqual(c['fine_position_changes'],1)
        self.assertEqual(c['observed_target_changes'],1)
        self.assertEqual(c['target_health_decrease_frames'],1)
        self.assertGreater(c['unchanged_motion_frames'],0)
        self.assertFalse(report['shadow']['eligible'])

    def test_truncations_and_damage(self):
        for end in (0,16,63,64,127,len(self.data)-1,len(self.data)-64):
            with self.subTest(end=end),self.assertRaises(ValueError):decode(self.data[:end])
        for index in (0,65,130,len(self.data)-65,len(self.data)-1):
            bad=bytearray(self.data);bad[index]^=1
            with self.subTest(index=index),self.assertRaises(ValueError):decode(bad)
        with self.assertRaises(ValueError):decode(self.data+b'junk')

    def test_no_trigger(self):
        footer=struct.pack('<16I',3,0,1,2,0,0,20,0,*([0]*8))
        report=analyze(decode(HEADER+footer))
        self.assertEqual(report['frames'],0)
        self.assertEqual(report['footer']['untriggered'],20)
        self.assertFalse(report['shadow']['eligible'])

    def test_failed_and_wrong_bounds(self):
        bad=bytearray(self.data);struct.pack_into('<I',bad,len(bad)-64+12,3)
        with self.assertRaises(ValueError):decode(bad)
        with self.assertRaises(ValueError):decode(HEADER+b'\0'*MAX_BYTES)

class Admission(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.root=Path(self.tmp.name)
        self.meta=dict(combat_trace=True,original_gameplay=True,campaign_observe=True,
                       origin='menu_observation_only',native_render=False,native_draw=False)
        self.env=dict(MNM_COMBAT_TRACE_ACTIVE='1')

    def tearDown(self):self.tmp.cleanup()

    def test_enabled_and_default(self):
        authorize(self.root,self.meta,self.env)
        self.assertEqual(self.env['MNM_COMBAT_TRACE'],'Z:'+str(self.root/'combat-trace.bin').replace('/','\\'))
        env={};authorize(self.root,{},env);self.assertEqual(env,{})

    def test_refusals(self):
        for key,value in [('combat_trace',1),('combat_trace',False),('original_gameplay',False),
                          ('campaign_observe',False),('origin','menu_action_bridge'),('native_render',True),
                          ('native_draw',True),('resident_world',True),('rts_controls',True)]:
            meta=dict(self.meta);meta[key]=value
            with self.subTest(key=key),self.assertRaises(ValueError):authorize(self.root,meta,dict(self.env))
        for env in ({},{'MNM_COMBAT_TRACE_ACTIVE':'0'},dict(self.env,MNM_COMBAT_TRACE='elsewhere')):
            with self.assertRaises(ValueError):authorize(self.root,self.meta,env)
        path=self.root/'combat-trace.bin'
        for kind in ('file','dangling_symlink'):
            if kind=='file':path.write_bytes(b'old')
            else:path.symlink_to(self.root/'missing')
            with self.assertRaises(ValueError):authorize(self.root,self.meta,dict(self.env))
            path.unlink()

    def test_resident_native_with_existing_controls(self):
        meta=dict(self.meta,original_gameplay=False,origin='menu_action_bridge',native_render=True,
                  native_draw=True,resident_world=True,rts_controls=True)
        authorize(self.root,meta,dict(self.env))
        for key in ('native_render','native_draw','resident_world','campaign_observe'):
            broken=dict(meta);broken[key]=False
            with self.subTest(key=key),self.assertRaises(ValueError):authorize(self.root,broken,dict(self.env))

    def test_prepare_refuses_partial_profiles(self):
        import importlib.util
        spec=importlib.util.spec_from_file_location('prepare',ROOT/'tools/prepare-menu-observer.py')
        module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
        for flags in ({},{'campaign_observe':True},{'campaign_observe':True,'actions':True,'native_render':True}):
            with self.subTest(flags=flags),self.assertRaises(ValueError):module.prepare(combat_trace=True,**flags)

if __name__=='__main__':unittest.main()
