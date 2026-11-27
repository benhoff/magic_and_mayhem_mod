#!/usr/bin/env python3
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from rts_controls_launch import authorize_campaign_ai


class CampaignAiLaunch(unittest.TestCase):
    metadata = {'resident_world': True, 'native_render': True}
    active = 'MNM_CAMPAIGN_AI_ACTIVE'
    result = 'MNM_CAMPAIGN_AI_RESULT'

    def test_default(self):
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1'}
        authorize_campaign_ai(Path('/run/test'), self.metadata, environment, 'aarch64')
        self.assertEqual(environment[self.active], '1')
        self.assertNotIn(self.result, environment)

    def test_ineligible_launches_clear_inherited_activation(self):
        cases = (
            ('aarch64', self.metadata, {'MNM_CAMPAIGN_AI_SSE2': '0'}),
            ('aarch64', self.metadata, {'MNM_NAV_PERFORMANCE_TRACE': 'configured'}),
            ('aarch64', self.metadata, {'MNM_RTS_CONTROLS_ACTIVE': '0'}),
            ('aarch64', {'resident_world': True}, {}),
            ('aarch64', {'native_render': True}, {}),
            ('x86_64', self.metadata, {}),
        )
        for machine, metadata, settings in cases:
            with self.subTest(machine=machine, metadata=metadata, settings=settings):
                environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', self.active: '1',
                               self.result: 'inherited'} | settings
                authorize_campaign_ai(Path('/run/test'), metadata, environment, machine)
                self.assertNotIn(self.active, environment)
                self.assertNotIn(self.result, environment)

    def test_observer_requires_fresh_session_result(self):
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', 'MNM_CAMPAIGN_AI_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            result = root / 'campaign-ai-result.bin'
            authorize_campaign_ai(root, self.metadata, environment, 'aarch64')
            self.assertEqual(environment[self.result], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_campaign_ai(root, self.metadata, environment, 'aarch64')


if __name__ == '__main__':
    unittest.main()
