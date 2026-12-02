#!/usr/bin/env python3
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import summon_score_launch as summon_score
from rts_controls_launch import (authorize_campaign_ai, authorize_enemy_task_selection,
                                 authorize_hostile_candidate, authorize_hostile_features, authorize_hostile_grouping,
                                 authorize_hostile_preparation, authorize_hostile_task_replacement,
                                 authorize_hostile_target_probes, authorize_hostile_task_install,
                                 authorize_hostile_initial_groups, authorize_hostile_task_execution,
                                 authorize_hostile_task_retirement, authorize_hostile_winner_save,
                                 authorize_creature_memory, authorize_owner_scheduler,
                                 authorize_task_target_refresh, authorize_spell_readiness,
                                 authorize_kind13_candidate, authorize_source_queues,
                                 authorize_friendly_source_commit, authorize_wizard_probed_candidates,
                                 authorize_wizard_candidate_features,
                                 authorize_friendly_source_formation, authorize_friendly_source_proposals,
                                 authorize_general_queue_evaluator, authorize_wizard_spell_availability,
                                 authorize_general_queue_candidates, authorize_wizard_task_execution,
                                 authorize_regional_threat_support, authorize_candidate_scoring,
                                 authorize_summon_candidate, authorize_task_valuation,
                                 authorize_group_task_execution, authorize_actor_regional_support,
                                 authorize_owner_snapshot)


class CampaignAiLaunch(unittest.TestCase):
    metadata = {'resident_world': True, 'native_render': True}
    active = 'MNM_CAMPAIGN_AI_ACTIVE'
    result = 'MNM_CAMPAIGN_AI_RESULT'

    def test_default(self):
        for controls_mode in ('1', 'selection'):
            with self.subTest(controls_mode=controls_mode):
                environment = {'MNM_RTS_CONTROLS_ACTIVE': controls_mode}
                authorize_campaign_ai(Path('/run/test'), self.metadata, environment, 'aarch64')
                self.assertEqual(environment[self.active], '1')
                self.assertNotIn(self.result, environment)

    def test_ineligible_launches_clear_inherited_activation(self):
        cases = (
            ('aarch64', self.metadata, {'MNM_CAMPAIGN_AI_SSE2': '0'}),
            ('aarch64', self.metadata, {'MNM_NAV_PERFORMANCE_TRACE': 'configured'}),
            ('aarch64', self.metadata, {'MNM_RTS_CONTROLS_ACTIVE': '0'}),
            ('aarch64', self.metadata, {'MNM_RTS_CONTROLS_ACTIVE': 'selection',
                                        'MNM_CAMPAIGN_AI_SSE2': '0'}),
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


class EnemyTaskSelectionLaunch(unittest.TestCase):
    metadata = {'resident_world': True, 'native_render': True}
    active = 'MNM_ENEMY_TASK_SELECTION_ACTIVE'
    result = 'MNM_ENEMY_TASK_SELECTION_RESULT'

    def test_opt_in_clears_inherited_activation(self):
        for settings in ({}, {'MNM_ENEMY_TASK_SELECTION': '0'},
                         {'MNM_ENEMY_TASK_SELECTION': '1', 'MNM_RTS_CONTROLS_ACTIVE': 'selection'},
                         {'MNM_ENEMY_TASK_SELECTION': '1', 'MNM_NAV_PERFORMANCE_TRACE': 'profile'}):
            with self.subTest(settings=settings):
                environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', self.active: '1',
                               self.result: 'inherited'} | settings
                authorize_enemy_task_selection(Path('/run/test'), self.metadata, environment)
                self.assertNotIn(self.active, environment)
                self.assertNotIn(self.result, environment)

    def test_opt_in_and_observation(self):
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', 'MNM_ENEMY_TASK_SELECTION': '1',
                       'MNM_ENEMY_TASK_SELECTION_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_enemy_task_selection(root, self.metadata, environment)
            self.assertEqual(environment[self.active], '1')
            result = root / 'enemy-task-selection.bin'
            self.assertEqual(environment[self.result], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_enemy_task_selection(root, self.metadata, environment)
            self.assertNotIn(self.active, environment)


class HostileCandidateLaunch(unittest.TestCase):
    metadata = {'resident_world': True, 'native_render': True}
    active = 'MNM_HOSTILE_CANDIDATE_ACTIVE'
    result = 'MNM_HOSTILE_CANDIDATE_RESULT'

    def test_refuses_unsupported_launches_and_clears_inherited_state(self):
        for metadata, settings in (
            (self.metadata, {'MNM_HOSTILE_CANDIDATE': '0'}),
            (self.metadata, {'MNM_RTS_CONTROLS_ACTIVE': 'selection'}),
            (self.metadata, {'MNM_NAV_PERFORMANCE_TRACE': 'configured'}),
            ({'native_render': True}, {}),
            ({'resident_world': True}, {}),
        ):
            with self.subTest(metadata=metadata, settings=settings):
                environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', 'MNM_HOSTILE_CANDIDATE': '1',
                               self.active: '1', self.result: 'inherited'} | settings
                authorize_hostile_candidate(Path('/run/test'), metadata, environment)
                self.assertNotIn(self.active, environment)
                self.assertNotIn(self.result, environment)

    def test_opt_in_uses_fresh_observation_path(self):
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', 'MNM_HOSTILE_CANDIDATE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_candidate(root, self.metadata, environment)
            self.assertEqual(environment[self.active], '1')
            self.assertNotIn(self.result, environment)
            environment['MNM_HOSTILE_CANDIDATE_OBSERVE'] = '1'
            authorize_hostile_candidate(root, self.metadata, environment)
            result = root / 'hostile-candidate.bin'
            self.assertEqual(environment[self.result], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_candidate(root, self.metadata, environment)
            self.assertNotIn(self.active, environment)


class HostilePreparationLaunch(unittest.TestCase):
    def test_independent_activation_and_observation(self):
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', 'MNM_HOSTILE_PREPARATION': '1',
                       'MNM_HOSTILE_PREPARATION_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_candidate(root, metadata, environment)
            authorize_hostile_preparation(root, metadata, environment)
            self.assertEqual(environment['MNM_HOSTILE_PREPARATION_ACTIVE'], '1')
            self.assertNotIn('MNM_HOSTILE_CANDIDATE_ACTIVE', environment)
            result = root / 'hostile-preparation.bin'
            self.assertEqual(environment['MNM_HOSTILE_PREPARATION_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_preparation(root, metadata, environment)
            environment['MNM_HOSTILE_PREPARATION_ACTIVE'] = '1'
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_hostile_preparation(root, metadata, environment)
            self.assertNotIn('MNM_HOSTILE_PREPARATION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_PREPARATION_RESULT', environment)


class HostileGroupingLaunch(unittest.TestCase):
    def test_grouping_has_independent_opt_in_and_clears_inherited_activation(self):
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', 'MNM_HOSTILE_GROUPING': '1',
                       'MNM_HOSTILE_GROUPING_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_grouping(root, metadata, environment)
            self.assertEqual(environment['MNM_HOSTILE_GROUPING_ACTIVE'], '1')
            self.assertNotIn('MNM_HOSTILE_PREPARATION_ACTIVE', environment)
            result = root / 'hostile-grouping.bin'
            self.assertEqual(environment['MNM_HOSTILE_GROUPING_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_grouping(root, metadata, environment)
            environment['MNM_HOSTILE_GROUPING'] = '0'
            authorize_hostile_grouping(root, metadata, environment)
            self.assertNotIn('MNM_HOSTILE_GROUPING_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_GROUPING_RESULT', environment)


class HostileFeatureLaunch(unittest.TestCase):
    def test_features_require_the_authorized_candidate_hook(self):
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', 'MNM_HOSTILE_FEATURES': '1',
                       'MNM_HOSTILE_FEATURES_OBSERVE': '1', 'MNM_HOSTILE_FEATURES_ACTIVE': '1',
                       'MNM_HOSTILE_FEATURES_RESULT': 'stale'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_candidate(root, metadata, environment)
            authorize_hostile_features(root, metadata, environment)
            self.assertNotIn('MNM_HOSTILE_FEATURES_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_FEATURES_RESULT', environment)
            environment['MNM_HOSTILE_CANDIDATE'] = '1'
            authorize_hostile_candidate(root, metadata, environment)
            authorize_hostile_features(root, metadata, environment)
            self.assertEqual(environment['MNM_HOSTILE_FEATURES_ACTIVE'], '1')
            result = root / 'hostile-features.bin'
            self.assertEqual(environment['MNM_HOSTILE_FEATURES_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_features(root, metadata, environment)


class HostileWinnerSaveLaunch(unittest.TestCase):
    def test_winner_save_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_HOSTILE_WINNER_SAVE'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_winner_save(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            result = root / 'hostile-winner-save.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_winner_save(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_hostile_winner_save(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class HostileTaskReplacementLaunch(unittest.TestCase):
    def test_task_replacement_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_HOSTILE_TASK_REPLACEMENT'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_task_replacement(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_WINNER_SAVE_ACTIVE', environment)
            result = root / 'hostile-task-replacement.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_task_replacement(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_hostile_task_replacement(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class HostileTargetProbesLaunch(unittest.TestCase):
    def test_target_probes_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_HOSTILE_TARGET_PROBES'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_target_probes(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_WINNER_SAVE_ACTIVE', environment)
            result = root / 'hostile-target-probes.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_target_probes(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_hostile_target_probes(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class HostileTaskInstallLaunch(unittest.TestCase):
    def test_task_install_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_HOSTILE_TASK_INSTALL'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_task_install(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_WINNER_SAVE_ACTIVE', environment)
            result = root / 'hostile-task-install.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_task_install(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_hostile_task_install(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class HostileInitialGroupsLaunch(unittest.TestCase):
    def test_initial_groups_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_HOSTILE_INITIAL_GROUPS'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_initial_groups(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_GROUPING_ACTIVE', environment)
            result = root / 'hostile-initial-groups.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_initial_groups(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_hostile_initial_groups(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class HostileTaskExecutionLaunch(unittest.TestCase):
    def test_task_execution_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_HOSTILE_TASK_EXECUTION'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_task_execution(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_TASK_INSTALL_ACTIVE', environment)
            result = root / 'hostile-task-execution.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_task_execution(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_hostile_task_execution(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class HostileTaskRetirementLaunch(unittest.TestCase):
    def test_task_retirement_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_HOSTILE_TASK_RETIREMENT'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_hostile_task_retirement(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_TASK_INSTALL_ACTIVE', environment)
            result = root / 'hostile-task-retirement.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_hostile_task_retirement(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_hostile_task_retirement(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class CreatureMemoryLaunch(unittest.TestCase):
    def test_creature_memory_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_CREATURE_MEMORY'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_creature_memory(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_TASK_INSTALL_ACTIVE', environment)
            result = root / 'creature-memory.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_creature_memory(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_creature_memory(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class OwnerSchedulerLaunch(unittest.TestCase):
    def test_owner_scheduler_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_OWNER_SCHEDULER'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_owner_scheduler(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_TASK_INSTALL_ACTIVE', environment)
            result = root / 'owner-scheduler.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_owner_scheduler(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_owner_scheduler(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class TaskTargetRefreshLaunch(unittest.TestCase):
    def test_refresh_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_TASK_TARGET_REFRESH'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_task_target_refresh(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_OWNER_SCHEDULER_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_TASK_EXECUTION_ACTIVE', environment)
            result = root / 'task-target-refresh.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_task_target_refresh(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_task_target_refresh(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class SpellReadinessLaunch(unittest.TestCase):
    def test_readiness_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_SPELL_READINESS'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_spell_readiness(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_TASK_TARGET_REFRESH_ACTIVE', environment)
            result = root / 'spell-readiness.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_spell_readiness(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_spell_readiness(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class Kind13CandidateLaunch(unittest.TestCase):
    def test_kind13_candidate_has_an_independent_opt_in(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_KIND13_CANDIDATE'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_kind13_candidate(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_HOSTILE_CANDIDATE_ACTIVE', environment)
            result = root / 'kind13-candidate.bin'
            self.assertEqual(environment[option + '_RESULT'], 'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_kind13_candidate(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_kind13_candidate(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class SourceQueueLaunch(unittest.TestCase):
    def test_source_hooks_are_independent_and_clear_inherited_activation(self):
        metadata = {'resident_world': True, 'native_render': True}
        options = (('MNM_SOURCE_QUEUE_ADMISSION', 'source-queue-admission.bin'),
                   ('MNM_SOURCE_MAINTENANCE', 'source-maintenance.bin'))
        with TemporaryDirectory() as directory:
            root = Path(directory)
            for index, (option, filename) in enumerate(options):
                with self.subTest(option=option):
                    other = options[1 - index][0]
                    environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1',
                                   option + '_OBSERVE': '1', other + '_ACTIVE': '1',
                                   other + '_RESULT': 'inherited'}
                    authorize_source_queues(root, metadata, environment)
                    self.assertEqual(environment[option + '_ACTIVE'], '1')
                    self.assertNotIn(other + '_ACTIVE', environment)
                    self.assertNotIn(other + '_RESULT', environment)
                    result = root / filename
                    self.assertEqual(environment[option + '_RESULT'],
                                     'Z:' + result.as_posix().replace('/', chr(92)))
                    result.touch()
                    with self.assertRaises(ValueError):
                        authorize_source_queues(root, metadata, environment)
                    environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
                    authorize_source_queues(root, metadata, environment)
                    self.assertNotIn(option + '_ACTIVE', environment)
                    self.assertNotIn(option + '_RESULT', environment)


class FriendlySourceCommitLaunch(unittest.TestCase):
    def test_commit_is_independent_of_source_queues_and_task_replacement(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_FRIENDLY_SOURCE_COMMIT'
        result = 'friendly-source-commit.bin'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_friendly_source_commit(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_SOURCE_QUEUE_ADMISSION_ACTIVE', environment)
            self.assertNotIn('MNM_HOSTILE_TASK_REPLACEMENT_ACTIVE', environment)
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + (root / result).as_posix().replace('/', chr(92)))
            (root / result).touch()
            with self.assertRaises(ValueError):
                authorize_friendly_source_commit(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_friendly_source_commit(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)



class WizardProbedCandidateLaunch(unittest.TestCase):
    def test_each_kind_activates_independently(self):
        metadata = {'resident_world': True, 'native_render': True}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            for kind, other_kind in ((8, 9), (9, 8)):
                with self.subTest(kind=kind):
                    option = f'MNM_KIND{kind}_CANDIDATE'
                    other = f'MNM_KIND{other_kind}_CANDIDATE'
                    environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1',
                                   option + '_OBSERVE': '1', other + '_ACTIVE': '1',
                                   other + '_RESULT': 'inherited'}
                    authorize_wizard_probed_candidates(root, metadata, environment)
                    self.assertEqual(environment[option + '_ACTIVE'], '1')
                    self.assertNotIn(other + '_ACTIVE', environment)
                    self.assertNotIn(other + '_RESULT', environment)
                    result = root / f'kind{kind}-candidate.bin'
                    self.assertEqual(environment[option + '_RESULT'],
                                     'Z:' + result.as_posix().replace('/', chr(92)))
                    result.touch()
                    with self.assertRaises(ValueError):
                        authorize_wizard_probed_candidates(root, metadata, environment)
                    environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
                    authorize_wizard_probed_candidates(root, metadata, environment)
                    self.assertNotIn(option + '_ACTIVE', environment)
                    self.assertNotIn(option + '_RESULT', environment)



class FriendlySourceFormationLaunch(unittest.TestCase):
    def test_formation_is_independent_of_admission_and_commit(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_FRIENDLY_SOURCE_FORMATION'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_friendly_source_formation(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_SOURCE_QUEUE_ADMISSION_ACTIVE', environment)
            self.assertNotIn('MNM_FRIENDLY_SOURCE_COMMIT_ACTIVE', environment)
            result = root / 'friendly-source-formation.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_friendly_source_formation(root, metadata, environment)
            environment['MNM_NAV_PERFORMANCE_TRACE'] = 'configured'
            authorize_friendly_source_formation(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)



class FriendlySourceProposalsLaunch(unittest.TestCase):
    def test_proposals_are_independent_of_selection_and_commit(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_FRIENDLY_SOURCE_PROPOSALS'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': '1', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_friendly_source_proposals(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            self.assertNotIn('MNM_FRIENDLY_SOURCE_COMMIT_ACTIVE', environment)
            result = root / 'friendly-source-proposals.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_friendly_source_proposals(root, metadata, environment)
            environment['MNM_RTS_CONTROLS_ACTIVE'] = 'selection'
            authorize_friendly_source_proposals(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class GeneralQueueEvaluatorLaunch(unittest.TestCase):
    def test_requires_full_controls_and_keeps_owner_scheduler_independent(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_GENERAL_QUEUE_EVALUATOR'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_general_queue_evaluator(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_general_queue_evaluator(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_OWNER_SCHEDULER_ACTIVE', environment)
            self.assertNotIn('MNM_ENEMY_TASK_SELECTION_ACTIVE', environment)
            result = root / 'general-queue-evaluator.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_general_queue_evaluator(root, metadata, environment)


class SummonCandidateLaunch(unittest.TestCase):
    def test_resident_full_controls_and_independent_scheduler(self):
        option = 'MNM_SUMMON_CANDIDATE'
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_summon_candidate(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_summon_candidate(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_OWNER_SCHEDULER_ACTIVE', environment)
            result = root / 'summon-candidate.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_summon_candidate(root, metadata, environment)

            metadata['resident_world'] = False
            authorize_summon_candidate(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class SummonScoreHostLaunch(unittest.TestCase):
    metadata = dict(source_sha256=summon_score.SOURCE, origin='menu_action_bridge',
                    resident_world=True, native_render=True, rts_controls_mode='1')
    enabled = {summon_score.MODE: '1', 'MNM_SUMMON_CANDIDATE': '1'}

    def test_explicit_candidate_and_platform(self):
        with patch.object(summon_score.platform, 'machine', return_value='aarch64'):
            self.assertEqual(summon_score.stage(Path('/unused'), self.metadata, {}), {})
            self.assertTrue(summon_score.selected(self.metadata, self.enabled))
            with self.assertRaises(ValueError):
                summon_score.selected(self.metadata, {summon_score.MODE: '1'})
            with self.assertRaises(ValueError):
                summon_score.selected(self.metadata, self.enabled | {summon_score.CHANNEL: 'foreign'})

    def test_ready_file_and_guest_adapter_required(self):
        with TemporaryDirectory() as directory, \
             patch.object(summon_score.platform, 'machine', return_value='aarch64'), \
             patch.object(summon_score, 'ROOT', Path(directory)):
            root = Path(directory) / 'working'
            root.mkdir()
            worker, channel = root / summon_score.WORKER, root / summon_score.FILE
            worker.write_bytes(b'worker')
            (root / summon_score.WAKE).write_bytes(bytes(4))
            metadata = self.metadata | {'summon_score_host': summon_score.digest(worker)}
            channel.write_bytes(summon_score.header(0))
            active = self.enabled | {'MNM_SUMMON_CANDIDATE_ACTIVE': '1', summon_score.READY: '1'}
            with self.assertRaises(ValueError):
                summon_score.authorize(root, metadata, active.copy())
            channel.write_bytes(summon_score.header(1))
            with self.assertRaises(ValueError):
                summon_score.authorize(root, metadata, self.enabled | {summon_score.READY: '1'})
            summon_score.authorize(root, metadata, active)
            self.assertEqual(active[summon_score.CHANNEL], 'Z:' + str(channel).replace('/', chr(92)))
            self.assertNotIn(summon_score.READY, active)


class TaskValuationLaunch(unittest.TestCase):
    def test_resident_full_controls_and_independent_scheduler(self):
        option = 'MNM_TASK_VALUATION'
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_task_valuation(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_task_valuation(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_OWNER_SCHEDULER_ACTIVE', environment)
            result = root / 'task-valuation.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_task_valuation(root, metadata, environment)

            metadata['resident_world'] = False
            authorize_task_valuation(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class OwnerSnapshotLaunch(unittest.TestCase):
    def test_resident_full_controls_and_independent_scheduler(self):
        option = 'MNM_OWNER_SNAPSHOT'
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_owner_snapshot(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_owner_snapshot(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_OWNER_SCHEDULER_ACTIVE', environment)
            result = root / 'owner-snapshot.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_owner_snapshot(root, metadata, environment)

            metadata['resident_world'] = False
            authorize_owner_snapshot(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class ActorRegionalSupportLaunch(unittest.TestCase):
    def test_resident_full_controls_and_independent_regional_producer(self):
        option = 'MNM_ACTOR_REGIONAL_SUPPORT'
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_actor_regional_support(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_actor_regional_support(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_REGIONAL_THREAT_SUPPORT_ACTIVE', environment)
            result = root / 'actor-regional-support.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_actor_regional_support(root, metadata, environment)

            metadata['resident_world'] = False
            authorize_actor_regional_support(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class GroupTaskExecutionLaunch(unittest.TestCase):
    def test_resident_full_controls_and_independent_scheduler(self):
        option = 'MNM_GROUP_TASK_EXECUTION'
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_group_task_execution(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_group_task_execution(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_OWNER_SCHEDULER_ACTIVE', environment)
            self.assertNotIn('MNM_GENERAL_QUEUE_CANDIDATES_ACTIVE', environment)
            self.assertNotIn('MNM_KIND13_CANDIDATE_ACTIVE', environment)
            result = root / 'group-task-execution.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_group_task_execution(root, metadata, environment)

            metadata['resident_world'] = False
            authorize_group_task_execution(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class CandidateScoringLaunch(unittest.TestCase):
    def test_resident_full_controls_and_independent_candidate_hooks(self):
        option = 'MNM_CANDIDATE_SCORING'
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_candidate_scoring(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_candidate_scoring(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_KIND13_CANDIDATE_ACTIVE', environment)
            result = root / 'candidate-scoring.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_candidate_scoring(root, metadata, environment)

            metadata['resident_world'] = False
            authorize_candidate_scoring(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class RegionalThreatSupportLaunch(unittest.TestCase):
    def test_resident_full_controls_and_independent_owner_scheduler(self):
        option = 'MNM_REGIONAL_THREAT_SUPPORT'
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_regional_threat_support(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_regional_threat_support(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_OWNER_SCHEDULER_ACTIVE', environment)
            result = root / 'regional-threat-support.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_regional_threat_support(root, metadata, environment)

            metadata['resident_world'] = False
            authorize_regional_threat_support(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class WizardTaskExecutionLaunch(unittest.TestCase):
    def test_resident_full_controls_and_independent_readiness_admission(self):
        option = 'MNM_WIZARD_TASK_EXECUTION'
        metadata = {'resident_world': True, 'native_render': True}
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_wizard_task_execution(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_wizard_task_execution(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_SPELL_READINESS_ACTIVE', environment)
            result = root / 'wizard-task-execution.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_wizard_task_execution(root, metadata, environment)

            metadata['resident_world'] = False
            authorize_wizard_task_execution(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)


class GeneralQueueCandidatesLaunch(unittest.TestCase):
    def test_requires_resident_full_controls_and_admits_independently_of_the_queue_evaluator(self):
        option = 'MNM_GENERAL_QUEUE_CANDIDATES'
        environment = {option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            metadata = {'resident_world': True, 'native_render': True}
            for controls, resident, renderer, trace in (
                ('selection', True, True, ''), ('1', False, True, ''),
                ('1', True, False, ''), ('1', True, True, 'trace.bin'),
            ):
                metadata.update(resident_world=resident, native_render=renderer)
                environment.update(MNM_RTS_CONTROLS_ACTIVE=controls, MNM_NAV_PERFORMANCE_TRACE=trace)
                environment[option + '_ACTIVE'] = 'inherited'
                environment[option + '_RESULT'] = 'inherited'
                authorize_general_queue_candidates(root, metadata, environment)
                self.assertNotIn(option + '_ACTIVE', environment)
                self.assertNotIn(option + '_RESULT', environment)

            del environment['MNM_NAV_PERFORMANCE_TRACE']
            authorize_general_queue_candidates(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_GENERAL_QUEUE_EVALUATOR_ACTIVE', environment)
            result = root / 'general-queue-candidates.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_general_queue_candidates(root, metadata, environment)


class WizardSpellAvailabilityLaunch(unittest.TestCase):
    def test_full_controls_and_independent_mana_readiness(self):
        metadata = {'resident_world': True, 'native_render': True}
        option = 'MNM_WIZARD_SPELL_AVAILABILITY'
        environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            authorize_wizard_spell_availability(root, metadata, environment)
            self.assertNotIn(option + '_ACTIVE', environment)
            self.assertNotIn(option + '_RESULT', environment)

            environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
            authorize_wizard_spell_availability(root, metadata, environment)
            self.assertEqual(environment[option + '_ACTIVE'], '1')
            self.assertNotIn('MNM_SPELL_READINESS_ACTIVE', environment)
            result = root / 'wizard-spell-availability.bin'
            self.assertEqual(environment[option + '_RESULT'],
                             'Z:' + result.as_posix().replace('/', chr(92)))
            result.touch()
            with self.assertRaises(ValueError):
                authorize_wizard_spell_availability(root, metadata, environment)


class WizardCandidateFeaturesLaunch(unittest.TestCase):
    def test_feature_controls_are_independent_of_each_other_and_probes(self):
        metadata = {'resident_world': True, 'native_render': True}
        for kind in (8, 9):
            option = f'MNM_KIND{kind}_FEATURES'
            other = f'MNM_KIND{17 - kind}_FEATURES_ACTIVE'
            with self.subTest(kind=kind), TemporaryDirectory() as directory:
                root = Path(directory)
                environment = {'MNM_RTS_CONTROLS_ACTIVE': 'selection', option: '1', option + '_OBSERVE': '1'}
                authorize_wizard_candidate_features(root, metadata, environment)
                self.assertNotIn(option + '_ACTIVE', environment)
                environment['MNM_RTS_CONTROLS_ACTIVE'] = '1'
                authorize_wizard_candidate_features(root, metadata, environment)
                self.assertEqual(environment[option + '_ACTIVE'], '1')
                self.assertNotIn(other, environment)
                self.assertNotIn(f'MNM_KIND{kind}_CANDIDATE_ACTIVE', environment)
                result = root / f'kind{kind}-features.bin'
                self.assertEqual(environment[option + '_RESULT'],
                                 'Z:' + result.as_posix().replace('/', chr(92)))
                result.touch()
                with self.assertRaises(ValueError):
                    authorize_wizard_candidate_features(root, metadata, environment)


if __name__ == '__main__':
    unittest.main()
