#!/usr/bin/env python3
import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from rts_controls_config import load, chord, DEFAULT
from rts_controls_launch import enabled_from_environment, authorize, stage, crowd_from_environment, yield_from_environment

class Controls(unittest.TestCase):
    def test_crowd_activation(self):
        self.assertFalse(crowd_from_environment({}))
        self.assertTrue(crowd_from_environment({'MNM_CROWD_NAVIGATION':'1','MNM_RTS_CONTROLS':'selection'}))
        for environment in ({'MNM_CROWD_NAVIGATION':'yes'}, {'MNM_CROWD_NAVIGATION':'1','MNM_RTS_CONTROLS':'0'},
                            {'MNM_CROWD_NAVIGATION':'1','MNM_RTS_CONTROLS':'selection','MNM_ENGINE_CADENCE_TRACE':'1'}):
            with self.assertRaises(ValueError):crowd_from_environment(environment)
        env={'MNM_CROWD_NAVIGATION_ACTIVE':'inherited','MNM_CROWD_NAVIGATION_TRACE':'outside'}
        authorize(Path('/tmp'),{},env)
        self.assertNotIn('MNM_CROWD_NAVIGATION_ACTIVE',env)
        self.assertNotIn('MNM_CROWD_NAVIGATION_TRACE',env)

    def test_yield_activation(self):
        self.assertFalse(yield_from_environment({}))
        valid={'MNM_RTS_CONTROLS':'selection','MNM_CROWD_NAVIGATION':'1','MNM_CROWD_YIELD':'1'}
        self.assertTrue(yield_from_environment(valid))
        for env in ({'MNM_CROWD_YIELD':'1'},dict(valid,MNM_CROWD_YIELD='yes'),dict(valid,MNM_CAMPAIGN_ORDER_ADMISSION='1')):
            with self.assertRaises(ValueError):yield_from_environment(env)
        env={'MNM_CROWD_YIELD_ACTIVE':'inherited','MNM_CROWD_YIELD_TRACE':'outside'}
        authorize(Path('/tmp'),{},env)
        self.assertNotIn('MNM_CROWD_YIELD_ACTIVE',env)
        self.assertNotIn('MNM_CROWD_YIELD_TRACE',env)

    def test_defaults(self):
        settings, entries = load()
        self.assertEqual(settings['bindings']['wizard'],'F1')
        self.assertEqual(chord('Ctrl+Shift+F8'),(119,3))
        self.assertEqual(len(entries),20)

    def test_invalid_settings(self):
        original = json.loads(DEFAULT.read_text())
        cases = [('schema',True),('mouse_scroll_speed',0),('double_tap_ms',1001),
                 ('ctrl_additive_selection',1),('spell_slots',{'Alt+Q':26}),
                 ('bindings',{}),('spell_slots',{'F1':0}),('spell_slots',{'1':0})]
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/'settings.json'
            for key, value in cases:
                test=copy.deepcopy(original);test[key]=value;p.write_text(json.dumps(test))
                with self.subTest(key=key,value=value),self.assertRaises(ValueError):load(p)
            p.write_text('{"schema":1,"schema":1}')
            with self.assertRaises(ValueError):load(p)

    def test_bad_chords(self):
        for s in ('Ctrl+Ctrl+T','Meta+T','Ctrl+mouse1','Alt+','a',12):
            with self.subTest(chord=s),self.assertRaises(ValueError):chord(s)

    def test_explicit_activation(self):
        self.assertFalse(enabled_from_environment({}))
        self.assertFalse(enabled_from_environment({'MNM_RTS_CONTROLS':'0'}))
        self.assertTrue(enabled_from_environment({'MNM_RTS_CONTROLS':'1'}))
        self.assertTrue(enabled_from_environment({'MNM_RTS_CONTROLS':'selection'}))
        with self.assertRaises(ValueError):enabled_from_environment({'MNM_RTS_CONTROLS':'yes'})
        environment={'MNM_RTS_CONTROLS_ACTIVE':'inherited'}
        authorize(Path('/tmp'),{},environment)
        self.assertNotIn('MNM_RTS_CONTROLS_ACTIVE',environment)

    def test_unsupported_before_mutation(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            with self.assertRaises(ValueError):stage(root,b'wrong',b'wrong',True)
            self.assertEqual(list(root.iterdir()),[])
            self.assertEqual(stage(root,b'wrong',b'unchanged',False),(b'unchanged',{}))

    def test_activation_rejects_tampering(self):
        import hashlib
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);(root/'game').mkdir()
            dll=root/'game/MnmRtsControls.dll';dll.write_bytes(b'fake')
            config=root/'rts-controls.json';config.write_bytes(b'fake config')
            m={'rts_controls':True,'rts_controls_dll_sha256':hashlib.sha256(dll.read_bytes()).hexdigest(),
               'rts_controls_config_sha256':hashlib.sha256(config.read_bytes()).hexdigest()}
            env={};authorize(root,m,env);self.assertEqual(env['MNM_RTS_CONTROLS_ACTIVE'],'1')
            m['crowd_navigation']=True
            authorize(root,m,env)
            self.assertEqual(env['MNM_CROWD_NAVIGATION_ACTIVE'],'1')
            self.assertEqual(env['MNM_CROWD_NAVIGATION_TRACE'],'Z:'+str(root/'crowd-navigation.bin').replace('/', '\\'))
            (root/'crowd-navigation.bin').write_bytes(b'existing trace')
            with self.assertRaises(ValueError):authorize(root,m,env)
            self.assertNotIn('MNM_CROWD_NAVIGATION_ACTIVE',env)
            self.assertNotIn('MNM_CROWD_NAVIGATION_TRACE',env)
            (root/'crowd-navigation.bin').unlink()
            m['crowd_yield']=True
            authorize(root,m,env)
            self.assertEqual(env['MNM_CROWD_YIELD_ACTIVE'],'1')
            self.assertEqual(env['MNM_CROWD_YIELD_TRACE'],'Z:'+str(root/'crowd-yield.bin').replace('/', '\\'))
            (root/'crowd-yield.bin').write_bytes(b'existing')
            with self.assertRaises(ValueError):authorize(root,m,env)
            self.assertNotIn('MNM_RTS_CONTROLS_ACTIVE',env)
            m['crowd_yield']=False
            m['crowd_navigation']=False
            m['rts_controls_mode']='selection'
            authorize(root,m,env);self.assertEqual(env['MNM_RTS_CONTROLS_ACTIVE'],'selection')
            m['rts_controls_mode']='unexpected'
            with self.assertRaises(ValueError):authorize(root,m,env)
            self.assertNotIn('MNM_RTS_CONTROLS_ACTIVE',env)
            m['rts_controls_mode']='selection'
            config.write_bytes(b'changed')
            with self.assertRaises(ValueError):authorize(root,m,env)
            self.assertNotIn('MNM_RTS_CONTROLS_ACTIVE',env)

    def test_redirected_game_rejected(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);(root/'elsewhere').mkdir();(root/'game').symlink_to(root/'elsewhere',target_is_directory=True)
            with self.assertRaises(ValueError):authorize(root,{'rts_controls':True},{})

    def test_passive_original_observation_rejects_controls(self):
        from unittest.mock import patch
        import rts_controls_launch
        observer=rts_controls_launch.module('rts_passive_guard','tools/prepare-menu-observer.py')
        with patch.dict('os.environ',{'MNM_RTS_CONTROLS':'1'}):
            with self.assertRaisesRegex(ValueError,'passive original-gameplay'):
                observer.prepare(original_gameplay=True,campaign_observe=True)

if __name__=='__main__':unittest.main()
