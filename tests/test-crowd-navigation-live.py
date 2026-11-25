#!/usr/bin/env python3
"""Pin live A/B arm admission without launching Wine or touching saves."""
import importlib.util
from pathlib import Path
import sys
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
spec=importlib.util.spec_from_file_location('crowd_live',ROOT/'tools/test-crowd-navigation-live.py')
driver=importlib.util.module_from_spec(spec);spec.loader.exec_module(driver)

class Activation(unittest.TestCase):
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

    def test_three_arms_and_lightweight_profiling(self):
        from rts_controls_launch import performance_from_environment
        for navigation,yielding,profiling in [(False,False,False),(False,False,'control'),(False,False,True),(True,False,True),(True,True,True)]:
            e=driver.probe_environment(ROOT,ROOT,ROOT/'working/save',yielding,navigation,profiling)
            self.assertEqual(e['MNM_CROWD_NAVIGATION'],'1'if navigation else'0')
            self.assertEqual(performance_from_environment(e),bool(profiling))
            self.assertEqual(e['MNM_CAMPAIGN_CASTING_COMBAT'],'0'if profiling else'1')
        for value in ['bad','2']:
            with self.assertRaises(ValueError):performance_from_environment({'MNM_RTS_CONTROLS':'1','MNM_NAV_PERFORMANCE':value})
        with self.assertRaises(ValueError):performance_from_environment({'MNM_RTS_CONTROLS':'selection','MNM_NAV_PERFORMANCE':'1'})
        with self.assertRaises(ValueError):performance_from_environment({'MNM_RTS_CONTROLS':'1','MNM_NAV_PERFORMANCE':'1','MNM_ENGINE_CADENCE_TRACE':'x'})

if __name__=='__main__':unittest.main()
