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

if __name__=='__main__':unittest.main()
