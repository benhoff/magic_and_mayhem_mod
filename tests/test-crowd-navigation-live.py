#!/usr/bin/env python3
"""Pin live A/B arm admission without launching Wine or touching saves."""
import importlib.util
from pathlib import Path
import sys
import struct
import unittest
from unittest.mock import patch
from types import SimpleNamespace

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
spec=importlib.util.spec_from_file_location('crowd_live',ROOT/'tools/test-crowd-navigation-live.py')
driver=importlib.util.module_from_spec(spec);spec.loader.exec_module(driver)

class Activation(unittest.TestCase):
    def test_private_display_avoids_busy_sockets_and_locks(self):
        output = ROOT/'working/private-test'
        with patch.object(driver.os.path, 'lexists', return_value=False):
            first = driver.private_display_number(output)
        self.assertIn(first, range(1024, 4096))
        second = 1024 + (first - 1024 + 1) % 3072
        with patch.object(driver.os.path, 'lexists', side_effect=lambda path:
                          path in {f'/tmp/.X11-unix/X{first}', f'/tmp/.X{second}-lock'}):
            self.assertEqual(driver.private_display_number(output), 1024 + (first - 1024 + 2) % 3072)
        with patch.object(driver.os.path, 'lexists', return_value=True):
            with self.assertRaises(RuntimeError):
                driver.private_display_number(output)

    def test_private_window_enumeration_retains_transient_failure(self):
        with patch.object(driver.subprocess,'run',return_value=SimpleNamespace(returncode=1,stdout='',stderr='Bad Drawable')):
            window,failure=driver.query_workshop_window({})
        self.assertIsNone(window);self.assertEqual(failure['returncode'],1);self.assertIn('Bad Drawable',failure['stderr'])
        with patch.object(driver.subprocess,'run',return_value=SimpleNamespace(returncode=0,stdout='0x600007 "Magic & Mayhem Workshop"',stderr='')):
            self.assertEqual(driver.query_workshop_window({}),(0x600007,None))
        with patch.object(driver.subprocess,'run',return_value=SimpleNamespace(returncode=0,stdout='0x1 "Magic & Mayhem Workshop"\n0x2 "Magic & Mayhem Workshop"',stderr='')):
            with self.assertRaises(ValueError):driver.query_workshop_window({})

    def test_arms_pin_crowd_and_yield_independently_of_launcher_defaults(self):
        from rts_controls_launch import crowd_from_environment, yield_from_environment
        for yielding in (False,True):
            with self.subTest(yielding=yielding):
                environment=driver.probe_environment(ROOT,ROOT,ROOT/'working/private saves',yielding)
                self.assertTrue(crowd_from_environment(environment))
                self.assertEqual(yield_from_environment(environment),yielding)
                self.assertEqual(environment['MNM_CROWD_YIELD'],'1' if yielding else '0')
                self.assertEqual(environment['MNM_CROWD_TRACE_INPUT'],'1')
                self.assertEqual(environment['MNM_MENU_SAVE_STORE'],str(ROOT/'working/private saves'))
                self.assertEqual(environment['MNM_RENDER_SESSION_ARCHIVE'],'0')
                self.assertEqual(environment['MNM_CAMPAIGN_ORDER_ADMISSION'],'0')

    def test_completed_move_hold_is_explicit(self):
        from rts_controls_launch import hold_from_environment
        environment = driver.probe_environment(ROOT, ROOT, ROOT/'working/save', False)
        self.assertFalse(hold_from_environment(environment))
        environment['MNM_CROWD_HOLD_MOVE'] = '1'
        self.assertTrue(hold_from_environment(environment))
        for invalid in ({'MNM_CROWD_NAVIGATION':'0'}, {'MNM_CAMPAIGN_ORDER_ADMISSION':'1'}):
            with self.assertRaises(ValueError):
                hold_from_environment(environment | invalid)

    def test_hold_with_yielding_supports_gameplay_and_profile_modes(self):
        from rts_controls_launch import hold_from_environment, performance_from_environment, yield_from_environment
        for mode, profiling in (('selection',False),('1','stages')):
            with self.subTest(mode=mode):
                e = driver.probe_environment(ROOT, ROOT, ROOT/'working/save', True,
                                             profiling=profiling, holding=True, controls_mode=mode)
                self.assertEqual(e['MNM_RTS_CONTROLS'], mode)
                self.assertTrue(hold_from_environment(e))
                self.assertTrue(yield_from_environment(e))
                self.assertEqual(performance_from_environment(e), bool(profiling))

    def test_completed_move_hold_requires_a_complete_trace(self):
        start = struct.pack('<8sII',b'MNMHOLD1',1,32)
        row = struct.pack('<8I',1,3,1,17681,20,22,45,4)
        clear = struct.pack('<8I',2,3,1,17861,20,22,45,4)
        end = struct.pack('<8sII',b'MNMEND01',2,0)
        raw = start+row+clear+end
        self.assertEqual([r['event'] for r in driver.completed_move_trace(raw)], ['hold','command'])
        for broken in (raw[:-1], start+clear+row+end, raw[:-1]+b'\x01'):
            with self.assertRaises(ValueError):
                driver.completed_move_trace(broken)

    def test_three_arms_and_lightweight_profiling(self):
        from rts_controls_launch import performance_from_environment
        for navigation,yielding,profiling in [(False,False,False),(False,False,'control'),(False,False,'stages'),(True,False,'stages'),(True,True,'stages'),(False,False,True),(True,False,True),(True,True,True)]:
            e=driver.probe_environment(ROOT,ROOT,ROOT/'working/save',yielding,navigation,profiling)
            self.assertEqual(e['MNM_CROWD_NAVIGATION'],'1'if navigation else'0')
            self.assertEqual(performance_from_environment(e),bool(profiling))
            self.assertEqual(e['MNM_CAMPAIGN_CASTING_COMBAT'],'0'if profiling else'1')
        for value in ['bad','2']:
            with self.assertRaises(ValueError):performance_from_environment({'MNM_RTS_CONTROLS':'1','MNM_NAV_PERFORMANCE':value})
        with self.assertRaises(ValueError):performance_from_environment({'MNM_RTS_CONTROLS':'selection','MNM_NAV_PERFORMANCE':'1'})
        with self.assertRaises(ValueError):performance_from_environment({'MNM_RTS_CONTROLS':'1','MNM_NAV_PERFORMANCE':'1','MNM_ENGINE_CADENCE_TRACE':'x'})

if __name__=='__main__':unittest.main()
