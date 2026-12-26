#!/usr/bin/env python3
"""In-memory player launch controls; no Wine, original inputs or test payload writes."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
spec = importlib.util.spec_from_file_location('native_player', ROOT / 'tools/run-native-game.py')
player = importlib.util.module_from_spec(spec)
spec.loader.exec_module(player)


class PlayerLaunch(unittest.TestCase):
    @staticmethod
    def wine_main(argv=None):
        return player.main(["--wine-hosted", *(argv or [])])

    @contextlib.contextmanager
    def launch(self, existing=False, environment=None):
        with contextlib.ExitStack() as stack:
            stack.enter_context(patch.dict(os.environ, dict(MNM_MENU_GAME_SOURCE=str(ROOT/'working/player-launch-fixture-game'), **(environment or {})), clear=True))
            stack.enter_context(patch.object(player.platform, 'machine', return_value='x86_64'))
            stack.enter_context(patch.object(player.sys, 'platform', 'linux'))
            stack.enter_context(patch.object(player.sys, 'byteorder', 'little'))
            stack.enter_context(patch.object(Path, 'exists', return_value=existing))
            stack.enter_context(patch.object(Path, 'is_file', return_value=True))
            stack.enter_context(patch.object(Path, 'is_symlink', return_value=False))
            stack.enter_context(patch.object(Path, 'mkdir'))
            stack.enter_context(patch.object(Path, 'open', return_value=MagicMock()))
            stack.enter_context(patch.object(player.shutil, 'which', return_value='/bin/fixture'))
            stack.enter_context(patch.object(player, 'owned_prefix'))
            stack.enter_context(patch.object(player, 'player_settings', return_value={}))
            stack.enter_context(patch.object(player, 'launch_source_identity', return_value=('fixture-revision', 'false')))
            prepare = stack.enter_context(patch.object(player, 'prepare_prefix'))
            flock = stack.enter_context(patch.object(player.fcntl, 'flock'))
            run = stack.enter_context(patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)))
            stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
            stack.enter_context(contextlib.redirect_stderr(io.StringIO()))
            yield prepare, flock, run

    def test_default_requires_native_renderer_and_dedicated_prefix(self):
        with self.launch() as (prepare, _, run):
            self.assertEqual(self.wine_main([]), 0)
            command = run.call_args.args[0]
            self.assertEqual(command[-4:], ['--native-only', '--prefix', str(ROOT / 'working/native-player/wineprefix'), '--'])
            environment = run.call_args.kwargs['env']
            self.assertEqual(environment['MNM_AUTO_LAUNCH'], '1')
            self.assertEqual(environment['MNM_NATIVE_ONLY'], '1')
            self.assertEqual(environment['MNM_NATIVE_PIXEL_NO_FORWARD'], '1')
            self.assertEqual(environment['MNM_PUBLIC_RESIDENT_WORLD'], '1')
            self.assertEqual(environment['MNM_MENU_DIRECTPLAY_DX6'], '1')
            self.assertEqual(environment['MNM_TERRAIN_LIGHTING'], 'native')
            self.assertEqual(environment['MNM_MINIMAP_HOST'], 'compose')
            self.assertEqual(environment['MNM_CONTROL_LIMIT_HOST'], 'auto')
            self.assertEqual(environment['MNM_LIVE_TERRAIN_HANDOFF'], 'auto')
            self.assertEqual(environment['MNM_NATIVE_TERRAIN_DIRECT'], 'auto')
            self.assertEqual(environment['MNM_REDCAP_BODY'], 'auto')
            self.assertEqual(environment['MNM_RTS_CONTROLS'], 'selection')
            self.assertEqual(environment['MNM_LIVE_SCENE_MANIFEST'],
                             str((ROOT / player.DEFAULT_SCENE_MANIFEST).resolve()))
            self.assertEqual(environment['MNM_LIVE_SCENE_FOREST_PRESENT'], '1')
            self.assertEqual(environment['MNM_LIVE_SCENE_PE32_DRAW_BYPASS'], '1')
            self.assertEqual(environment['MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS'], '1')
            self.assertNotIn('MNM_CAMPAIGN_PACER_DEADLINE', environment)
            self.assertNotIn('MNM_PRIMARY_AI_NATIVE', environment)
            self.assertEqual(environment['MNM_PERFORMANCE_RECORDING'], '1')
            self.assertEqual(environment['MNM_PERFORMANCE_LAUNCH_REVISION'], 'fixture-revision')
            self.assertEqual(environment['MNM_PERFORMANCE_DATABASE'], str(ROOT / 'working/performance/incidents.sqlite3'))
            self.assertEqual(player.lighting_selection(environment), ('native', 'none'))
            self.assertEqual(prepare.call_args.args[-1]['MNM_TERRAIN_LIGHTING'], 'native')
            self.assertNotIn('MNM_TERRAIN_LIGHTING', os.environ)
            prepare.assert_called_once()
            self.assertEqual(run.call_count, 1)  # No wineserver wait before fresh initialization.

    def test_control_limit_overrides_are_preserved(self):
        for mode in ('0', '1'):
            with self.subTest(mode=mode), self.launch(environment={'MNM_CONTROL_LIMIT_HOST': mode}) as (_, _, run):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_CONTROL_LIMIT_HOST'], mode)

    def test_redcap_body_overrides_are_preserved(self):
        for mode in ('0', '1'):
            with self.subTest(mode=mode), self.launch(environment={'MNM_REDCAP_BODY': mode}) as (_, _, run):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_REDCAP_BODY'], mode)

    def test_required_redcap_cache_refuses_disabled_terrain_handoff(self):
        with self.launch(environment={'MNM_REDCAP_BODY': '1',
                                      'MNM_LIVE_TERRAIN_HANDOFF': '0'}) as (prepare, _, run):
            self.assertEqual(self.wine_main([]), 1)
            prepare.assert_not_called()
            run.assert_not_called()

    def test_live_queue_requires_explicit_assembly_observation(self):
        for mode in ('shadow', 'sort'):
            selection={'MNM_LIVE_TERRAIN_QUEUE':mode}
            with self.subTest(mode=mode), self.launch(environment=selection) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 1)
                prepare.assert_not_called()
                run.assert_not_called()
            selection.update(MNM_LIVE_TERRAIN_HANDOFF='1',MNM_LIVE_TERRAIN_WORLD_CAPTURE='1',
                             MNM_LIVE_TERRAIN_WORLD_ASSEMBLY_SHADOW='1')
            with self.subTest(mode=mode), self.launch(environment=selection) as (_, _, run):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_LIVE_TERRAIN_QUEUE'],mode)

    def test_live_queue_auto_keeps_normal_direct_terrain(self):
        from live_terrain_handoff import mode, one_way_options, plan_options
        with self.launch(environment={'MNM_LIVE_TERRAIN_QUEUE': 'auto'}) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            env=run.call_args.kwargs['env']
            self.assertEqual(env['MNM_LIVE_TERRAIN_QUEUE'], 'auto')
            self.assertEqual(mode(env), 'auto')
            self.assertTrue(one_way_options(env,plan_options(env,True)[2]))
            self.assertNotIn('MNM_LIVE_TERRAIN_WORLD_CAPTURE', env)
        with self.assertRaisesRegex(ValueError, 'requires.*=auto'):
            mode({'MNM_LIVE_TERRAIN_QUEUE': 'auto', 'MNM_LIVE_TERRAIN_HANDOFF': '1'})

    def test_live_queue_profile_admits_disabled_queue_with_direct_terrain(self):
        from live_terrain_handoff import mode, one_way_options, plan_options
        selection={'MNM_LIVE_TERRAIN_QUEUE':'0','MNM_LIVE_TERRAIN_QUEUE_PROFILE':'1'}
        with self.launch(environment=selection) as (_, _, run):
            self.assertEqual(self.wine_main([]),0)
            env=run.call_args.kwargs['env']
            self.assertEqual(env['MNM_LIVE_TERRAIN_QUEUE'],'0')
            self.assertEqual(env['MNM_LIVE_TERRAIN_QUEUE_PROFILE'],'1')
            self.assertEqual(mode(env),'auto')
            self.assertTrue(one_way_options(env,plan_options(env,True)[2]))
        with self.assertRaisesRegex(ValueError,'automatic terrain handoff'):
            mode(dict(selection,MNM_LIVE_TERRAIN_HANDOFF='0'))

    def test_live_queue_auto_sort_requires_automatic_terrain(self):
        from live_terrain_handoff import mode, one_way_options, plan_options
        with self.launch(environment={'MNM_LIVE_TERRAIN_QUEUE': 'auto-sort'}) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            env=run.call_args.kwargs['env']
            self.assertEqual(env['MNM_LIVE_TERRAIN_QUEUE'], 'auto-sort')
            self.assertEqual(mode(env), 'auto')
            self.assertTrue(one_way_options(env,plan_options(env,True)[2]))
        with self.assertRaisesRegex(ValueError, 'requires.*=auto'):
            mode({'MNM_LIVE_TERRAIN_QUEUE': 'auto-sort', 'MNM_LIVE_TERRAIN_HANDOFF': '1'})

    def test_native_terrain_assembly_selects_the_cached_plan(self):
        from live_terrain_handoff import one_way_options, optional_plan
        selection = {'MNM_NATIVE_TERRAIN_ASSEMBLY': '1', 'MNM_NATIVE_TERRAIN_PLAN_WAIT': 'insertion'}
        with self.launch(environment=selection) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            env = run.call_args.kwargs['env']
            self.assertEqual(env['MNM_NATIVE_TERRAIN_ASSEMBLY'], '1')
            self.assertFalse(one_way_options(env, True))
            self.assertFalse(optional_plan(env))
        for conflict in ({'MNM_NATIVE_TERRAIN_ONE_WAY': '1'}, {'MNM_LIVE_TERRAIN_QUEUE': 'auto-sort'},
                         {'MNM_NATIVE_TERRAIN_DIRECT': '0'}):
            with self.subTest(conflict=conflict), self.launch(environment=selection | conflict) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 1)
                prepare.assert_not_called()
                run.assert_not_called()

    def test_one_way_ready_plan_is_opt_in_with_the_legacy_queue(self):
        from live_terrain_handoff import one_way_options, optional_plan, plan_options, ready_plan_options
        option = {'MNM_NATIVE_TERRAIN_ONE_WAY_PLAN': '1', 'MNM_NATIVE_TERRAIN_DRAW_BYPASS': '1'}
        self.assertFalse(ready_plan_options({}, True))
        with self.launch(environment=option) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            env = run.call_args.kwargs['env']
            one_way = one_way_options(env, plan_options(env, True)[2])
            self.assertTrue(ready_plan_options(env, one_way))
            self.assertFalse(optional_plan(env))
        for conflict in ({'MNM_NATIVE_TERRAIN_ONE_WAY': '0'}, {'MNM_LIVE_TERRAIN_QUEUE': 'auto'}):
            with self.subTest(conflict=conflict), self.launch(environment=option | conflict) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 1)
                prepare.assert_not_called()
                run.assert_not_called()

    def test_mixed_world_assembly_requires_the_plan_backed_route(self):
        from live_terrain_handoff import one_way_options
        for selection in ('auto-assemble', 'auto-forward', 'auto-ready'):
            queue = {'MNM_LIVE_TERRAIN_QUEUE': selection, 'MNM_LIVE_TERRAIN_QUEUE_PROFILE': '1'}
            with self.subTest(selection=selection), self.launch(environment=queue) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 1)
                prepare.assert_not_called()
                run.assert_not_called()
            with self.launch(environment=queue | {'MNM_NATIVE_TERRAIN_ASSEMBLY': '1'}) as (_, _, run):
                self.assertEqual(self.wine_main([]), 0)
                env = run.call_args.kwargs['env']
                self.assertEqual(env['MNM_LIVE_TERRAIN_QUEUE'], selection)
                self.assertFalse(one_way_options(env, True))

    def test_early_terrain_append_requires_guarded_mixed_assembly(self):
        guarded = {'MNM_LIVE_TERRAIN_QUEUE': 'auto-assemble',
                   'MNM_NATIVE_TERRAIN_ASSEMBLY': '1',
                   'MNM_NATIVE_TERRAIN_PLAN_WAIT': 'insertion'}
        for arm in ('1', '2', '3', '4'):
            setting = {'MNM_NATIVE_TERRAIN_APPEND': arm}
            with self.subTest(arm=arm), self.launch(environment=guarded | setting) as (_, _, run):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_NATIVE_TERRAIN_APPEND'], arm)
            with self.subTest(arm=arm), self.launch(environment=setting) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 1)
                prepare.assert_not_called()
                run.assert_not_called()

    def test_continuous_terrain_visits_gate_the_selected_witness(self):
        visits = {'MNM_LIVE_TERRAIN_QUEUE': 'auto-assemble',
                  'MNM_NATIVE_TERRAIN_ASSEMBLY': '1',
                  'MNM_NATIVE_TERRAIN_PLAN_WAIT': 'insertion',
                  'MNM_NATIVE_TERRAIN_APPEND': '4'}
        for setting in ({'MNM_NATIVE_TERRAIN_PLAN_WAIT': 'traversal'},
                        {'MNM_TERRAIN_APPEND_TICK': '-1'},
                        {'MNM_TERRAIN_APPEND_TICK': '000'},
                        {'MNM_TERRAIN_APPEND_VISIBILITY_FIXTURE': '1'}):
            with self.subTest(setting=setting), self.launch(environment=visits | setting) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 1)
                prepare.assert_not_called()
                run.assert_not_called()

        witness = {'MNM_TERRAIN_APPEND_TICK': '55', 'MNM_TERRAIN_APPEND_VISIBILITY_FIXTURE': '1'}
        with self.launch(environment=visits | witness) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(run.call_args.kwargs['env']['MNM_TERRAIN_APPEND_TICK'], '55')

    def test_ordinary_terrain_draw_bypass_admits_shipping_one_way(self):
        bypass = {'MNM_NATIVE_TERRAIN_DRAW_BYPASS': '1'}
        with self.launch(environment=bypass) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(run.call_args.kwargs['env']['MNM_NATIVE_TERRAIN_DRAW_BYPASS'], '1')
        for conflict in ({'MNM_NATIVE_TERRAIN_ONE_WAY': '0'}, {'MNM_NATIVE_TERRAIN_DIRECT': '0'}):
            with self.subTest(conflict=conflict), self.launch(environment=bypass | conflict) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 1)
                prepare.assert_not_called()
                run.assert_not_called()

    def test_ordinary_terrain_draw_bypass_requires_compatible_assembly(self):
        bypass = {'MNM_NATIVE_TERRAIN_DRAW_BYPASS': '1', 'MNM_NATIVE_TERRAIN_ASSEMBLY': '1'}
        with self.launch(environment=bypass) as (prepare, _, run):
            self.assertEqual(self.wine_main([]), 1)
            prepare.assert_not_called()
            run.assert_not_called()
        for queue in ('auto-forward', 'auto-ready'):
            with self.subTest(queue=queue), self.launch(environment=bypass | {'MNM_LIVE_TERRAIN_QUEUE': queue}) as (_, _, run):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_NATIVE_TERRAIN_DRAW_BYPASS'], '1')

    def test_live_queue_auto_can_run_without_shared_light(self):
        from live_terrain_handoff import supervise_queue
        with tempfile.TemporaryDirectory() as scratch, contextlib.redirect_stdout(io.StringIO()):
            directory=Path(scratch)
            with patch('live_terrain_handoff.subprocess.Popen') as start:
                with self.assertRaisesRegex(OSError, 'caller failure'):
                    with supervise_queue(directory,directory,{'world_queue':'auto'}):
                        raise OSError('caller failure')
                start.assert_not_called()

    def test_manual_shell_override_is_preserved(self):
        with self.launch(environment={'MNM_AUTO_LAUNCH':'0'}) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(run.call_args.kwargs['env']['MNM_AUTO_LAUNCH'], '0')

    def test_performance_recording_override_is_preserved(self):
        with self.launch(environment={'MNM_PERFORMANCE_RECORDING':'0'}) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(run.call_args.kwargs['env']['MNM_PERFORMANCE_RECORDING'], '0')

    def test_selection_defaults_preserve_explicit_controls_modes(self):
        for mode in ('0','1','selection'):
            with self.subTest(mode=mode), self.launch(environment={'MNM_RTS_CONTROLS':mode}) as (_, _, run):
                self.assertEqual(self.wine_main([]),0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_RTS_CONTROLS'],mode)
        with self.launch(environment={'MNM_RTS_CONTROLS':'invalid'}) as (prepare, _, run):
            self.assertEqual(self.wine_main([]),1)
            prepare.assert_not_called();run.assert_not_called()

    def test_linux_arm_defaults_to_independent_world(self):
        with self.launch() as (prepare, _, run), patch.object(player.platform, 'machine', return_value='aarch64'), patch.object(player.sys, 'platform', 'linux'):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(run.call_args.args[0][-2:], ['--', '--independent-world'])
            self.assertNotIn('MNM_WORLD_SNAPSHOT', prepare.call_args.args[-1])
            self.assertEqual(prepare.call_args.args[-1]['MNM_WORLD_IMAGE_REUSE'], '1')
            self.assertEqual(run.call_args.kwargs['env']['MNM_WORLD_IMAGE_REUSE'], '1')
            self.assertEqual(run.call_args.kwargs['env']['MNM_WORLD_FIRST_SEAL_BASELINE'], '1')
            self.assertEqual(run.call_args.kwargs['env']['MNM_CAMPAIGN_PACER_DEADLINE'], 'auto')
            self.assertEqual(run.call_args.kwargs['env']['MNM_PRIMARY_AI_NATIVE'], 'auto')
            self.assertEqual(run.call_args.kwargs['env']['MNM_MINIMAP_HOST'], 'compose')
            self.assertEqual(run.call_args.kwargs['env']['MNM_LIVE_TERRAIN_HANDOFF'], 'auto')
            self.assertNotIn('MNM_MINIMAP_HOST', os.environ)
            self.assertNotIn('MNM_WORLD_IMAGE_REUSE', os.environ)

    def test_primary_ai_override_is_preserved_on_linux_arm(self):
        for value in ('0', '1', 'shadow'):
            with (self.subTest(value=value),
                  self.launch(environment={'MNM_PRIMARY_AI_NATIVE': value}) as (_, _, run),
                  patch.object(player.platform, 'machine', return_value='aarch64')):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_PRIMARY_AI_NATIVE'], value)

    def test_pacer_default_follows_host_and_effective_world_delivery(self):
        cases = (
            ('aarch64', 'linux', ['--world-delivery', 'synchronous'], None),
            ('aarch64', 'linux', ['--', '--independent-world'], 'auto'),
            ('aarch64', 'darwin', ['--world-delivery', 'independent'], None),
            ('x86_64', 'linux', ['--world-delivery', 'independent'], None),
        )
        for machine, system, options, expected in cases:
            with (self.subTest(machine=machine, system=system, options=options),
                  self.launch() as (_, _, run),
                  patch.object(player.platform, 'machine', return_value=machine),
                  patch.object(player.sys, 'platform', system)):
                self.assertEqual(self.wine_main(options), 0)
                self.assertEqual(run.call_args.kwargs['env'].get('MNM_CAMPAIGN_PACER_DEADLINE'), expected)

    def test_pacer_override_is_preserved_on_linux_arm(self):
        for value in ('0', '1', 'auto', 'compare', 'short', 'short-compare'):
            with (self.subTest(value=value),
                  self.launch(environment={'MNM_CAMPAIGN_PACER_DEADLINE': value}) as (_, _, run),
                  patch.object(player.platform, 'machine', return_value='aarch64')):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_CAMPAIGN_PACER_DEADLINE'], value)

    def test_terrain_handoff_overrides_are_preserved_on_supported_architectures(self):
        for machine in ('x86_64', 'i686', 'aarch64'):
            for value in ('0', '1', 'auto'):
                with self.subTest(machine=machine, value=value), \
                     self.launch(environment={'MNM_LIVE_TERRAIN_HANDOFF':value}) as (_, _, run), \
                     patch.object(player.platform,'machine',return_value=machine):
                    self.assertEqual(self.wine_main([]),0)
                    self.assertEqual(run.call_args.kwargs['env']['MNM_LIVE_TERRAIN_HANDOFF'],value)

    def test_direct_terrain_default_and_overrides(self):
        from live_terrain_handoff import plan_options, planner_map
        cases = [
            ({}, (True, True, True)),
            ({'MNM_NATIVE_TERRAIN_DIRECT': '0'}, (False, False, False)),
            ({'MNM_NATIVE_TERRAIN_BYPASS': '0'}, (False, False, False)),
            ({'MNM_NATIVE_TERRAIN_DIRECT': '1'}, (True, True, True)),
            ({'MNM_NATIVE_TERRAIN_PLAN_MAP': 'compare'}, (True, True, True)),
            ({'MNM_NATIVE_TERRAIN_PLAN_WAIT': 'insertion'}, (True, True, True)),
            ({'MNM_NATIVE_TERRAIN_BYPASS': '1'}, (True, False, False)),
            ({'MNM_LIVE_TERRAIN_HANDOFF': '0'}, (False, False, False)),
            ({'MNM_LIVE_TERRAIN_HANDOFF': '1'}, (False, False, False)),
            ({'MNM_LIVE_TERRAIN_HANDOFF': '1', 'MNM_NATIVE_TERRAIN_BYPASS': '1',
              'MNM_NATIVE_TERRAIN_SOURCES': '1', 'MNM_NATIVE_TERRAIN_DIRECT': '1'},
             (True, True, True)),
        ]
        for overrides, expected in cases:
            with self.subTest(overrides=overrides), self.launch(environment=overrides) as (_, _, run):
                self.assertEqual(self.wine_main([]),0)
                environment=run.call_args.kwargs['env']
                self.assertEqual(plan_options(environment,True),expected)
                reference = overrides.get('MNM_NATIVE_TERRAIN_PLAN_MAP', 'cache')
                self.assertEqual(planner_map(environment,expected[0]),
                            reference if expected[0] and environment['MNM_LIVE_TERRAIN_HANDOFF']=='auto' else '0')
                self.assertNotIn('MNM_LIVE_TERRAIN_WORLD_CAPTURE',environment)
        for system, order in (('darwin','little'),('linux','big')):
            with patch.object(sys,'platform',system),patch.object(sys,'byteorder',order):
                self.assertEqual(plan_options({'MNM_LIVE_TERRAIN_HANDOFF':'auto',
                                               'MNM_NATIVE_TERRAIN_DIRECT':'auto'},True),
                                 (False,False,False))
        self.assertEqual(plan_options({'MNM_LIVE_TERRAIN_HANDOFF':'auto',
                                      'MNM_NATIVE_TERRAIN_DIRECT':'auto'},False),
                         (False,False,False))

    def test_one_way_terrain_uses_the_standard_resident_route(self):
        from live_terrain_handoff import one_way_options, plan_options
        standard = {'MNM_LIVE_TERRAIN_HANDOFF': 'auto', 'MNM_NATIVE_TERRAIN_DIRECT': 'auto'}
        self.assertTrue(one_way_options(standard, plan_options(standard, True)[2]))
        for overrides in ({'MNM_NATIVE_TERRAIN_ONE_WAY': '0'},
                          {'MNM_NATIVE_TERRAIN_DIRECT': '0'},
                          {'MNM_NATIVE_TERRAIN_PLAN_MAP': 'compare'},
                          {'MNM_NATIVE_TERRAIN_PLAN_WAIT': 'insertion'}):
            with self.subTest(overrides=overrides):
                environment = standard | overrides
                self.assertFalse(one_way_options(environment, plan_options(environment, True)[2]))
        with self.assertRaises(ValueError):
            plan_options(standard | {'MNM_NATIVE_TERRAIN_ONE_WAY': '1'}, False)

    def test_deferred_terrain_plan_wait_requires_the_automatic_cached_path(self):
        from live_terrain_handoff import plan_options
        automatic = {'MNM_LIVE_TERRAIN_HANDOFF': 'auto', 'MNM_NATIVE_TERRAIN_DIRECT': 'auto'}
        for overrides in (
            {'MNM_NATIVE_TERRAIN_PLAN_MAP': 'compare'},
            {'MNM_NATIVE_TERRAIN_DIRECT': '0'},
            {'MNM_NATIVE_TERRAIN_BYPASS': '1'},
        ):
            with self.subTest(overrides=overrides), self.assertRaises(ValueError):
                plan_options(automatic | {'MNM_NATIVE_TERRAIN_PLAN_WAIT': 'insertion'} | overrides, True)
        with self.assertRaises(ValueError):
            plan_options(automatic | {'MNM_NATIVE_TERRAIN_PLAN_WAIT': 'unknown'}, True)

    def test_world_assembly_shadow_requires_original_bounded_capture(self):
        from live_terrain_handoff import mode
        environment = {'MNM_LIVE_TERRAIN_HANDOFF': '1', 'MNM_LIVE_TERRAIN_WORLD_CAPTURE': '1',
                       'MNM_LIVE_TERRAIN_WORLD_ASSEMBLY_SHADOW': '1'}
        self.assertEqual(mode(environment), '1')
        for control in ({'MNM_NATIVE_TERRAIN_BYPASS': '1'},
                        {'MNM_LIVE_TERRAIN_WORLD_FLIGHT_CAPTURE': '1'},
                        {'MNM_LIVE_TERRAIN_WORLD_CAPTURE': '0'}):
            with self.subTest(control=control), self.assertRaises(ValueError):
                mode(environment | control)

    def test_world_layout_shadow_requires_assembly_capture(self):
        from live_terrain_handoff import MODE, WORLD_ASSEMBLY, WORLD_CAPTURE, WORLD_LAYOUT, mode
        environment = {MODE: '1', WORLD_CAPTURE: '1', WORLD_LAYOUT: '1'}
        with self.assertRaisesRegex(ValueError, WORLD_ASSEMBLY):
            mode(environment)
        self.assertEqual(mode(environment | {WORLD_ASSEMBLY: '1'}), '1')
        with self.assertRaisesRegex(ValueError, WORLD_LAYOUT):
            mode(environment | {WORLD_ASSEMBLY: '1', WORLD_LAYOUT: '2'})

    def test_automatic_terrain_plan_keeps_ring_when_planner_unavailable(self):
        import hashlib
        import struct
        import live_terrain_handoff as terrain
        with tempfile.TemporaryDirectory() as scratch:
            root=Path(scratch)
            directory=root/'terrain-handoff'
            directory.mkdir()
            (directory/terrain.RING_NAME).touch()
            (directory/terrain.PLAN_NAME).write_bytes(b'MNMWTP01'+struct.pack('<12I',
                terrain.PLAN_BYTES,0,0,0,0,0,0,0,0,0,0,1))
            policy={'planner':hashlib.sha256(b'').hexdigest(),'native_sources':True,
                    'native_direct':True,'plan_map':'cache'}
            metadata={'live_terrain_handoff':policy,'resident_world':True}
            env={terrain.MODE:'auto',terrain.DIRECT:'auto',terrain.PLAN_READY:'1'}
            with patch.object(terrain,'validate',return_value=directory), contextlib.redirect_stderr(io.StringIO()):
                # A missing planner never grants a plan or source channel.
                with terrain.supervise_plan(root,directory,policy,env):
                    self.assertNotIn(terrain.PLAN_READY,env)
                    terrain.authorize(root,metadata,env)
                self.assertIn(terrain.RING,env)
                for key in (terrain.WIRE,terrain.WORLD_WIRE,terrain.PLAN_WIRE,terrain.SOURCE_WIRE,
                            terrain.PLAN_MAP_WIRE,terrain.PLAN_AUTO_WIRE):
                    self.assertNotIn(key,env)
                # A supervised, ready planner adds its two channels to the same ring.
                env[terrain.PLAN_READY]='1'
                with patch.object(terrain,'validate_plan'):
                    terrain.authorize(root,metadata,env)
                self.assertIn(terrain.PLAN_WIRE,env)
                self.assertIn(terrain.SOURCE_WIRE,env)
                self.assertEqual(env[terrain.PLAN_MAP_WIRE],'1')
                self.assertEqual(env[terrain.PLAN_AUTO_WIRE],'1')
                self.assertNotIn(terrain.PLAN_READY,env)
                self.assertNotIn(terrain.WIRE,env)
                self.assertNotIn(terrain.WORLD_WIRE,env)

    def test_minimap_overrides_and_batch_diagnostics_are_preserved(self):
        cases = [
            ({'MNM_MINIMAP_HOST': mode}, mode)
            for mode in ('off', 'native', 'compare', 'timing', 'compose', 'compose-compare', 'compose-timing')
        ] + [
            ({'MNM_MINIMAP_BATCH_STORES': mode}, None) for mode in ('0', 'compare')
        ]
        for environment, expected in cases:
            with self.subTest(environment=environment), self.launch(environment=environment) as (_, _, run):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env'].get('MNM_MINIMAP_HOST'), expected)

    def test_minimap_default_has_no_cpu_architecture_condition(self):
        for machine in ('aarch64', 'x86_64', 'i686', 'riscv64'):
            with (self.subTest(machine=machine), self.launch() as (_, _, run),
                  patch.object(player.platform, 'machine', return_value=machine)):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_MINIMAP_HOST'], 'compose')

    def test_minimap_default_requires_little_endian_linux(self):
        for system, byteorder in (('darwin', 'little'), ('linux', 'big')):
            with (self.subTest(system=system, byteorder=byteorder), self.launch() as (_, _, run),
                  patch.object(player.sys, 'platform', system), patch.object(player.sys, 'byteorder', byteorder)):
                self.assertEqual(self.wine_main([]), 0)
                self.assertNotIn('MNM_MINIMAP_HOST', run.call_args.kwargs['env'])

    def test_local_player_defaults_reuse_configured_prefix_and_saves(self):
        settings = {'schema': 1, 'prefix': 'working/my player/prefix',
                    'save_store': 'working/my player/saves'}
        with self.launch(existing=True) as (prepare, _, run), patch.object(player, 'player_settings', return_value=settings):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(prepare.call_args.args[1], ROOT/'working/my player/prefix')
            self.assertEqual(run.call_args.kwargs['env']['MNM_MENU_SAVE_STORE'], str(ROOT/'working/my player/saves'))
            self.assertNotIn('MNM_MENU_SAVE_STORE', os.environ)

    def test_explicit_prefix_and_save_environment_override_local_defaults(self):
        settings = {'schema': 1, 'prefix': 'working/local/prefix', 'save_store': 'working/local/saves'}
        with self.launch(environment={'MNM_MENU_SAVE_STORE': str(ROOT/'working/explicit/saves')}) as (prepare, _, run), patch.object(player, 'player_settings', return_value=settings):
            self.assertEqual(self.wine_main(['--prefix', 'working/explicit/prefix']), 0)
            self.assertEqual(prepare.call_args.args[1], ROOT/'working/explicit/prefix')
            self.assertEqual(run.call_args.kwargs['env']['MNM_MENU_SAVE_STORE'], str(ROOT/'working/explicit/saves'))

    def test_local_defaults_match_the_previous_manual_arm_launch(self):
        settings={'schema':1,'prefix':'working/existing player/prefix','save_store':'working/existing player/saves'}
        with self.launch(existing=True, environment={'MNM_MENU_SAVE_STORE':str(ROOT/settings['save_store'])}) as (_, _, run), patch.object(player.platform, 'machine', return_value='aarch64'), patch.object(player.sys, 'platform', 'linux'):
            self.assertEqual(self.wine_main(['--prefix',settings['prefix']]), 0)
            manual=run.call_args
        with self.launch(existing=True) as (_, _, run), patch.object(player, 'player_settings', return_value=settings), patch.object(player.platform, 'machine', return_value='aarch64'), patch.object(player.sys, 'platform', 'linux'):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(run.call_args, manual)

    def test_help_does_not_read_local_settings_or_prepare_a_prefix(self):
        with self.launch() as (prepare, _, run), patch.object(player, 'player_settings', side_effect=ValueError('broken settings')) as settings:
            with self.assertRaises(SystemExit) as stopped:player.main(['--help'])
            self.assertEqual(stopped.exception.code, 0)
            settings.assert_not_called(); prepare.assert_not_called(); run.assert_not_called()

    def test_invalid_local_settings_refuse_before_prefix_preparation(self):
        with self.launch() as (prepare, _, run), patch.object(player, 'player_settings', side_effect=ValueError('bad settings')):
            self.assertEqual(self.wine_main([]), 1)
            prepare.assert_not_called(); run.assert_not_called()
        with self.launch() as (prepare, _, run), patch.object(player, 'player_settings', return_value={'schema': 1, 'save_store': '/outside'}):
            self.assertEqual(self.wine_main([]), 1)
            prepare.assert_not_called(); run.assert_not_called()

    def test_arm_image_reuse_explicit_diagnostic_override_is_preserved(self):
        for value in ('0', '1'):
            with self.subTest(value=value), self.launch(environment={'MNM_WORLD_IMAGE_REUSE': value}) as (_, _, run), patch.object(player.platform, 'machine', return_value='aarch64'), patch.object(player.sys, 'platform', 'linux'):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(run.call_args.kwargs['env']['MNM_WORLD_IMAGE_REUSE'], value)

    def test_arm_legacy_independent_flag_also_uses_completed_image(self):
        with self.launch() as (_, _, run), patch.object(player.platform, 'machine', return_value='aarch64'), patch.object(player.sys, 'platform', 'linux'):
            self.assertEqual(self.wine_main(['--', '--independent-world']), 0)
            self.assertEqual(run.call_args.args[0].count('--independent-world'), 1)
            self.assertEqual(run.call_args.kwargs['env']['MNM_WORLD_IMAGE_REUSE'], '1')
            self.assertEqual(run.call_args.kwargs['env']['MNM_WORLD_FIRST_SEAL_BASELINE'], '1')

    def test_arm_inherited_ui_diagnostic_override_is_preserved(self):
        with self.launch(environment={'MNM_WORLD_FIRST_SEAL_BASELINE': '0'}) as (_, _, run), patch.object(player.platform, 'machine', return_value='aarch64'), patch.object(player.sys, 'platform', 'linux'):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(run.call_args.kwargs['env']['MNM_WORLD_FIRST_SEAL_BASELINE'], '0')

    def test_arm_synchronous_override_retains_baseline(self):
        with self.launch() as (_, _, run), patch.object(player.platform, 'machine', return_value='aarch64'):
            self.assertEqual(self.wine_main(['--world-delivery', 'synchronous']), 0)
            self.assertNotIn('--independent-world', run.call_args.args[0])
            self.assertNotIn('MNM_WORLD_IMAGE_REUSE', run.call_args.kwargs['env'])
            self.assertNotIn('MNM_WORLD_FIRST_SEAL_BASELINE', run.call_args.kwargs['env'])

    def test_explicit_independent_mode_preserves_presentation_arguments(self):
        with self.launch() as (_, _, run):
            self.assertEqual(self.wine_main(['--world-delivery', 'independent', '--', '--skip-movies', '--no-native-music']), 0)
            self.assertEqual(run.call_args.args[0][-3:], ['--skip-movies', '--no-native-music', '--independent-world'])
            self.assertNotIn('MNM_WORLD_IMAGE_REUSE', run.call_args.kwargs['env'])

    def test_independent_world_option_is_not_duplicated(self):
        with self.launch() as (_, _, run), patch.object(player.platform, 'machine', return_value='aarch64'):
            self.assertEqual(self.wine_main(['--world-delivery', 'independent', '--', '--independent-world']), 0)
            self.assertEqual(run.call_args.args[0].count('--independent-world'), 1)

    def test_synchronous_conflict_refuses_before_preparation(self):
        with self.launch() as (prepare, _, run):
            self.assertEqual(self.wine_main(['--world-delivery', 'synchronous', '--', '--independent-world']), 1)
            prepare.assert_not_called()
            run.assert_not_called()

    def test_non_linux_arm_keeps_baseline(self):
        with self.launch() as (_, _, run), patch.object(player.platform, 'machine', return_value='aarch64'), patch.object(player.sys, 'platform', 'darwin'):
            self.assertEqual(self.wine_main([]), 0)
            self.assertNotIn('--independent-world', run.call_args.args[0])

    def test_explicit_owner_directory_is_forwarded_before_qt_arguments(self):
        owner=ROOT/'working/pilot/owned-case/owner'
        with self.launch() as (prepare, _, run):
            self.assertEqual(self.wine_main(['--output-owner',str(owner),'--','--skip-movies']),0)
            command=run.call_args.args[0];index=command.index('--output')
            self.assertEqual(command[index:index+4],['--output',str(owner),'--','--skip-movies'])
            prepare.assert_called_once()

    def test_foreign_or_existing_owner_refuses_before_preparation(self):
        for owner,existing in ((Path('/tmp/foreign-owner'),False),(ROOT/'working/pilot/existing-owner',True)):
            with self.subTest(owner=owner),self.launch(existing=existing) as (prepare, _, run):
                self.assertEqual(self.wine_main(['--output-owner',str(owner)]),1)
                prepare.assert_not_called();run.assert_not_called()

    def test_explicit_lighting_modes_reach_preparation_and_owner(self):
        for mode in ('original', 'observe', 'native'):
            with self.subTest(mode=mode), self.launch(environment={'MNM_TERRAIN_LIGHTING': mode}) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(prepare.call_args.args[-1]['MNM_TERRAIN_LIGHTING'], mode)
                self.assertEqual(run.call_args.kwargs['env']['MNM_TERRAIN_LIGHTING'], mode)

    def test_arm_native_lighting_delta_default_and_diagnostics(self):
        cases = (
            ({}, '1'),
            ({'MNM_TERRAIN_LIGHT_DELTA': '0'}, '0'),
            ({'MNM_TERRAIN_LIGHTING': 'original'}, None),
            ({'MNM_TERRAIN_LIGHTING': 'observe'}, None),
            ({'MNM_TERRAIN_LIGHT_CAPTURE': 'first32'}, None),
            ({'MNM_TERRAIN_LIGHT_CAPTURE': 'reload32'}, None),
        )
        for overrides, expected in cases:
            with self.subTest(overrides=overrides), self.launch(environment=overrides) as (prepare, _, run):
                with patch.object(player.platform, 'machine', return_value='aarch64'):
                    self.assertEqual(self.wine_main([]), 0)
                self.assertEqual(prepare.call_args.args[-1].get('MNM_TERRAIN_LIGHT_DELTA'), expected)
                self.assertEqual(run.call_args.kwargs['env'].get('MNM_TERRAIN_LIGHT_DELTA'), expected)

    def test_x86_native_lighting_retains_dense_default(self):
        with self.launch() as (prepare, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertNotIn('MNM_TERRAIN_LIGHT_DELTA', prepare.call_args.args[-1])
            self.assertNotIn('MNM_TERRAIN_LIGHT_DELTA', run.call_args.kwargs['env'])

    def test_lighting_delta_reaches_preparation_and_owner(self):
        with self.launch(environment={'MNM_TERRAIN_LIGHT_DELTA': '1'}) as (prepare, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(prepare.call_args.args[-1]['MNM_TERRAIN_LIGHT_DELTA'], '1')
            self.assertEqual(run.call_args.kwargs['env']['MNM_TERRAIN_LIGHT_DELTA'], '1')

    def test_invalid_lighting_policy_refuses_before_prefix_preparation(self):
        for environment in ({'MNM_TERRAIN_LIGHTING': ''},
                            {'MNM_TERRAIN_LIGHTING': 'auto'},
                            {'MNM_TERRAIN_LIGHT_CAPTURE': 'everything'},
                            {'MNM_TERRAIN_LIGHT_DELTA': 'auto'},
                            {'MNM_TERRAIN_LIGHTING': 'observe', 'MNM_TERRAIN_LIGHT_DELTA': '1'},
                            {'MNM_TERRAIN_LIGHT_CAPTURE': 'first32', 'MNM_TERRAIN_LIGHT_DELTA': '1'},
                            {'MNM_TERRAIN_LIGHTING': 'original', 'MNM_TERRAIN_LIGHT_CAPTURE': 'first32'}):
            with self.subTest(environment=environment), self.launch(environment=environment) as (prepare, _, run):
                self.assertEqual(self.wine_main([]), 1)
                prepare.assert_not_called()
                run.assert_not_called()

    def test_original_lighting_override_bypasses_worker_staging_and_startup(self):
        from terrain_light_session import Session, stage
        root = ROOT / 'working/lighting-override-control'
        environment = {'MNM_TERRAIN_LIGHTING': 'original'}
        self.assertEqual(stage(root, b'no original artifact', b'unchanged', environment),
                         (b'unchanged', {}))
        with Session(root, {}, environment) as session:
            self.assertIsNone(session.child)

    def test_existing_prefix_waits_without_killing_and_reuses(self):
        with self.launch(existing=True) as (prepare, _, run):
            self.assertEqual(self.wine_main(['--', '--skip-movies', '--no-native-music']), 0)
            self.assertEqual(run.call_args_list[0].args[0], ['wineserver', '-w'])
            self.assertEqual(run.call_args_list[0].kwargs['timeout'], 5)
            self.assertEqual(run.call_args.args[0][-2:], ['--skip-movies', '--no-native-music'])
            prepare.assert_called_once()

    def test_active_prefix_refuses_before_preparation(self):
        with self.launch(existing=True) as (prepare, _, run):
            run.side_effect = subprocess.TimeoutExpired('wineserver', 5)
            self.assertEqual(self.wine_main([]), 1)
            prepare.assert_not_called()
            self.assertEqual(run.call_count, 1)

    def test_concurrent_launch_refuses(self):
        with self.launch() as (prepare, flock, run):
            flock.side_effect = BlockingIOError()
            self.assertEqual(self.wine_main([]), 1)
            prepare.assert_not_called()
            run.assert_not_called()

    def test_foreign_prefix_refuses_before_preparation(self):
        with self.launch(existing=True) as (prepare, _, run):
            with patch.object(player, 'owned_prefix', side_effect=ValueError('unowned')):
                self.assertEqual(self.wine_main([]), 1)
            prepare.assert_not_called()
            run.assert_not_called()

    def test_conflicting_fallback_and_environment_refuse_before_preparation(self):
        for arguments, environment in [(['--', '--frame-readback'], {}),
                                        (['--', '--renderer', 'native'], {}),
                                        ([], {'MNM_NATIVE_DRAW': '0'}),
                                        ([], {'MNM_NATIVE_ONLY': '0'}),
                                        ([], {'MNM_MENU_DIRECTPLAY_DX6': '0'})]:
            with self.subTest(arguments=arguments, environment=environment), self.launch(environment=environment) as (prepare, _, run):
                self.assertEqual(self.wine_main(arguments), 1)
                prepare.assert_not_called()
                run.assert_not_called()

    def test_nonzero_owner_exit_is_preserved(self):
        with self.launch() as (_, _, run):
            run.return_value = subprocess.CompletedProcess([], 124)
            self.assertEqual(self.wine_main([]), 124)

    def test_missing_dependencies_refuse_before_preparation(self):
        with self.launch() as (prepare, _, run):
            with patch.object(player.shutil, 'which', return_value=None):
                self.assertEqual(self.wine_main([]), 1)
            prepare.assert_not_called()
            run.assert_not_called()

    def test_prefix_template_never_overwrites_existing_prefix(self):
        with self.launch(existing=True) as (prepare, _, run):
            self.assertEqual(self.wine_main(['--prefix-template', '/template']), 1)
            prepare.assert_not_called()
            run.assert_not_called()

    def test_prefix_must_be_under_working_and_without_symlinks(self):
        with patch.object(Path, 'is_symlink', return_value=False):
            for path in (Path('/outside'), ROOT / 'working', Path('working/../original/prefix')):
                with self.subTest(path=path), self.assertRaises(ValueError):
                    player.prefix_path(ROOT, path)
        with patch.object(Path, 'is_symlink', return_value=True):
            with self.assertRaises(ValueError):
                player.prefix_path(ROOT, Path('working/player/prefix'))

    def test_bootstrap_checks_manifest_even_on_failure_and_preserves_attempt(self):
        with self.launch() as (_, _, run), patch.object(player.tempfile, 'mkdtemp', return_value=str(ROOT / 'working/bootstrap/run')), patch.object(Path, 'write_text'), patch.object(player, 'stage', side_effect=ValueError('hash mismatch')):
            with self.assertRaisesRegex(ValueError, 'hash mismatch'):
                original_prepare(ROOT, ROOT / 'working/new-prefix', None, {})
            self.assertEqual([c.args[0] for c in run.call_args_list],
                             [[str(ROOT / 'tools/original-manifest.sh'), 'verify']] * 2)

    def test_bootstrap_uses_hash_checked_installer(self):
        prefix = ROOT / 'working/new-prefix'
        with self.launch() as (_, _, run), patch.object(player.tempfile, 'mkdtemp', return_value=str(ROOT / 'working/bootstrap/run')), patch.object(Path, 'write_text'), patch.object(player, 'stage', return_value={'fixture': True}) as stage, patch.object(player, 'admit_prefix') as admit, patch.object(player, 'install_prefix') as install:
            # launch() mocks prepare_prefix; invoke the saved implementation below.
            original_prepare(ROOT, prefix, None, {})
            stage.assert_called_once()
            admit.assert_called_once()
            self.assertEqual(install.call_args.args[2]['WINEPREFIX'], str(prefix))
            self.assertEqual(run.call_count, 2)

    def test_template_clone_uses_original_manifest_bookends(self):
        with self.launch() as (_, _, run), patch.object(player, 'clone') as clone:
            original_prepare(ROOT, ROOT / 'working/new-prefix', Path('/template'), {})
            clone.assert_called_once()
            self.assertEqual(run.call_count, 2)

    def capture_shell(self, script, *arguments):
        # Override exec only inside this Bash control; no child launcher runs.
        result = subprocess.run(['bash', '-c',
            'exec(){ printf "%s\\0" "$@"; exit 0; }; uname(){ echo x86_64; }; script=$1; shift; source "$script" "$@"',
            'launcher-control', str(ROOT / script), *arguments],
            capture_output=True, check=True)
        return result.stdout.decode().rstrip('\0').split('\0')

    def test_x86_default_routes_to_native_and_original_requires_opt_in(self):
        self.assertEqual(self.capture_shell('run-x86.sh'), [str(ROOT / 'run-native.sh')])
        self.assertEqual(self.capture_shell('run-x86.sh', '--original-renderer', 'check'),
                         [str(ROOT / 'tools/run-game.sh'), 'check'])

    def test_public_entrypoint_guards_launch_but_help_requires_no_storage(self):
        with tempfile.TemporaryDirectory(prefix='native-player-guard-') as name:
            root = Path(name)
            (root / 'tools').mkdir()
            (root / 'working').mkdir()
            script = root / 'run-native.sh'
            script.write_bytes((ROOT / 'run-native.sh').read_bytes())

            def capture_in_root(env_extra, *arguments):
                env = dict(os.environ)
                env.pop('MNM_WORKING_STORAGE_POLICY', None)
                env.update(env_extra)
                result = subprocess.run(
                    ['bash', '-c',
                     'exec(){ printf "%s\\0" "$@"; exit 0; }; script=$1; shift; source "$script" "$@"',
                     'launcher-control', str(script), *arguments],
                    env=env, capture_output=True, check=True,
                )
                return result.stdout.decode().rstrip('\0').split('\0')

            # When tools/working-retention.py is absent (retired), launch runs run-native-game.py directly.
            direct = capture_in_root(
                {'MNM_WORKING_STORAGE_POLICY': str(root / 'tools/working-retention.json')},
                '--', '--skip-movies',
            )
            self.assertEqual(direct, ['python3', '-B', str(root / 'tools/run-native-game.py'), '--', '--skip-movies'])

            # When tools/working-retention.py is present, storage policy guards launch but --help skips it.
            (root / 'tools/working-retention.py').write_text('# fixture\n')
            command = capture_in_root(
                {'MNM_WORKING_STORAGE_POLICY': str(root / 'tools/working-retention.json')},
                '--', '--skip-movies',
            )
            self.assertEqual(command[:10], ['python3', '-B', str(root / 'tools/working-retention.py'),
                                           '--policy', str(root / 'tools/working-retention.json'),
                                           'run', '--reserve-gib', '4', '--', 'python3'])
            alternate = capture_in_root(
                {'MNM_WORKING_STORAGE_POLICY': '/owned/alternate-policy.json'},
                '--', '--skip-movies',
            )
            self.assertEqual(alternate[3:5], ['--policy', '/owned/alternate-policy.json'])
            self.assertEqual(command[-2:], ['--', '--skip-movies'])
            self.assertEqual(capture_in_root({'MNM_WORKING_STORAGE_POLICY': str(root / 'tools/working-retention.json')}, '--help'),
                             ['python3', '-B', str(root / 'tools/run-native-game.py'), '--help'])

    def test_storage_policy_defaults_are_checkout_local_and_keep_explicit_override(self):
        with tempfile.TemporaryDirectory(prefix='native-player-settings-') as name:
            root = Path(name); (root/'working').mkdir()
            script = root/'run-native.sh'; script.write_bytes((ROOT/'run-native.sh').read_bytes())
            def capture(environment):
                result = subprocess.run(['bash', '-c',
                    'exec(){ printenv MNM_WORKING_STORAGE_POLICY > "$LAUNCH_POLICY_CAPTURE"; printf "%s\\0" "$@"; exit 0; }; script=$1; shift; source "$script" "$@"',
                    'policy-control', str(script), '--', '--skip-movies'], env=environment, capture_output=True, check=True)
                argv = result.stdout.decode().rstrip('\0').split('\0')
                inherited = (root/'inherited-policy').read_text().rstrip('\n')
                return argv, inherited
            environment = dict({k:v for k,v in os.environ.items() if k != 'MNM_WORKING_STORAGE_POLICY'},
                               LAUNCH_POLICY_CAPTURE=str(root/'inherited-policy'))
            argv, inherited = capture(environment)
            self.assertEqual(argv, ['python3', '-B', str(root/'tools/run-native-game.py'), '--', '--skip-movies'])
            self.assertEqual(inherited, 'off')
            (root/'working/storage-policy-local.json').write_text('{}')
            # Without tools/working-retention.py (retired), run-native.sh must not crash!
            argv, inherited = capture(environment)
            self.assertEqual(argv, ['python3', '-B', str(root/'tools/run-native-game.py'), '--', '--skip-movies'])
            self.assertEqual(inherited, 'off')
            # When tools/working-retention.py is present, storage policy wrapping stays active.
            (root/'tools').mkdir(exist_ok=True)
            (root/'tools/working-retention.py').write_text('# fixture\n')
            argv, inherited = capture(environment)
            self.assertEqual(argv[:5], ['python3', '-B', str(root/'tools/working-retention.py'),
                                        '--policy', str(root/'working/storage-policy-local.json')])
            self.assertEqual(inherited, str(root/'working/storage-policy-local.json'))
            argv, inherited = capture(dict(environment, MNM_WORKING_STORAGE_POLICY='/explicit policy.json'))
            self.assertEqual(argv[:5], ['python3', '-B', str(root/'tools/working-retention.py'),
                                        '--policy', '/explicit policy.json'])
            self.assertEqual(inherited, '/explicit policy.json')
            argv, inherited = capture(dict(environment, MNM_WORKING_STORAGE_POLICY='off'))
            self.assertEqual(argv, ['python3', '-B', str(root/'tools/run-native-game.py'), '--', '--skip-movies'])
            self.assertEqual(inherited, 'off')

    def test_experiment_copy_respects_storage_guard_opt_out_and_policy_modes(self):
        import experiment_environment as env_mod
        with tempfile.TemporaryDirectory(prefix='native-player-copy-') as name:
            root = Path(name); (root/'tools').mkdir(); (root/'working').mkdir()
            guard = root/'tools/working-retention.py'; guard.write_text('# fixture')
            source = root/'working/source'; source.mkdir()
            target = root/'working/target'
            with patch.object(env_mod, '_owner', return_value=root), \
                    patch.object(env_mod.subprocess, 'check_output', return_value=b'1048576 source'), \
                    patch.object(env_mod.subprocess, 'run') as run:
                with patch.dict(os.environ, {'MNM_WORKING_STORAGE_POLICY': 'off'}):
                    env_mod._copy(source, target, root)
                self.assertEqual(run.call_args.args[0][0], 'cp')
                with patch.dict(os.environ, {'MNM_WORKING_STORAGE_POLICY': '/owned/local.json'}):
                    env_mod._copy(source, target, root)
                self.assertEqual(run.call_args.args[0][:5],
                                 [sys.executable, str(guard), '--policy', '/owned/local.json', 'run'])
                with patch.dict(os.environ, {}, clear=True):
                    env_mod._copy(source, target, root)
                self.assertEqual(run.call_args.args[0][:3], [sys.executable, str(guard), 'run'])
                self.assertNotIn('--policy', run.call_args.args[0])

    def test_missing_default_music_catalog_falls_back_to_no_native_music(self):
        with self.launch() as (_, _, run), \
                patch.object(player, 'default_music_catalog_available', return_value=False):
            self.assertEqual(self.wine_main([]), 0)
            self.assertEqual(run.call_args.args[0][-2:], ['--', '--no-native-music'])

    def test_explicit_music_options_are_preserved_when_default_catalog_is_missing(self):
        for args, expected_tail in (
            (['--', '--native-music'], ['--', '--native-music']),
            (['--', '--no-native-music'], ['--', '--no-native-music']),
            (['--', '--music-assets', '/tmp/custom-music'], ['--', '--music-assets', '/tmp/custom-music']),
            (['--', '--music-assets=/tmp/custom-music'], ['--', '--music-assets=/tmp/custom-music']),
        ):
            with self.subTest(args=args), self.launch() as (_, _, run), \
                    patch.object(player, 'default_music_catalog_available', return_value=False):
                self.assertEqual(self.wine_main(args), 0)
                self.assertEqual(run.call_args.args[0][-len(expected_tail):], expected_tail)

    def test_player_setup_mode_skips_full_original_manifest_bookends_unless_forced(self):
        with tempfile.TemporaryDirectory(prefix='native-player-mode-') as name:
            root = Path(name)
            marker = root / 'working/manifests/player-setup.json'
            marker.parent.mkdir(parents=True)
            marker.write_text(json.dumps({'schema': 1, 'mode': 'player'}))
            prefix = root / 'working/new-prefix'
            with patch.object(player, 'stage', return_value={'fixture': True}) as stage, \
                    patch.object(player, 'admit_prefix') as admit, \
                    patch.object(player, 'install_prefix') as install, \
                    patch.object(player, 'owned_prefix') as owned, \
                    patch.object(player.subprocess, 'run') as run:
                original_prepare(root, prefix, None, {})
                stage.assert_called_once()
                admit.assert_called_once()
                install.assert_called_once()
                owned.assert_called_once()
                run.assert_not_called()
            with patch.object(player, 'stage', return_value={'fixture': True}), \
                    patch.object(player, 'admit_prefix'), \
                    patch.object(player, 'install_prefix'), \
                    patch.object(player, 'owned_prefix'), \
                    patch.object(player.subprocess, 'run') as run:
                original_prepare(root, prefix, None, {'MNM_VERIFY_ORIGINALS': '1'})
                self.assertEqual([c.args[0] for c in run.call_args_list],
                                 [[str(root / 'tools/original-manifest.sh'), 'verify']] * 2)

    def test_directplay_install_accepts_any_regular_wine_builtins_and_records_hashes(self):
        import hashlib
        import directplay_dx6_launch as dp
        with tempfile.TemporaryDirectory(prefix='directplay-any-wine-') as name:
            tmp = Path(name)
            root = tmp / 'run'; (root / 'game').mkdir(parents=True)
            prefix = tmp / 'working/prefix'
            syswow64 = prefix / 'drive_c/windows/syswow64'
            syswow64.mkdir(parents=True)
            expected_before = {}
            dx6_bytes = {}
            dx6_hashes = {}
            for filename in dp.FILES:
                payload = ('dx6-' + filename).encode()
                dx6_bytes[filename] = payload
                dx6_hashes[filename] = hashlib.sha256(payload).hexdigest()
                (root / 'game' / filename).write_bytes(payload)
            for filename in dp.BUILTIN:
                wine_payload = ('wine-10-builtin-' + filename).encode()
                expected_before[filename] = hashlib.sha256(wine_payload).hexdigest()
                (syswow64 / filename.lower()).write_bytes(wine_payload)
            metadata = {'directplay_prefix': {'path': str(prefix.resolve()), 'initialize': True}}
            with patch.object(dp, 'FILES', dx6_hashes):
                dp.install_prefix(root, metadata, {'WINEPREFIX': str(prefix)})
                self.assertEqual(metadata['directplay_prefix_replaced_builtins'], expected_before)
                for filename in dp.BUILTIN:
                    self.assertEqual((root / 'directplay-prefix-before' / filename).read_bytes(),
                                     ('wine-10-builtin-' + filename).encode())
                    self.assertEqual((syswow64 / filename.lower()).read_bytes(), dx6_bytes[filename])
                dp.check_prefix(prefix)

    def test_directplay_install_refuses_symlinked_wine_builtin(self):
        import directplay_dx6_launch as dp
        with tempfile.TemporaryDirectory(prefix='directplay-symlink-') as name:
            tmp = Path(name)
            root = tmp / 'run'; (root / 'game').mkdir(parents=True)
            prefix = tmp / 'working/prefix'
            syswow64 = prefix / 'drive_c/windows/syswow64'
            syswow64.mkdir(parents=True)
            target = tmp / 'outside.dll'; target.write_bytes(b'outside')
            for filename in dp.BUILTIN:
                (syswow64 / filename.lower()).write_bytes(b'builtin')
            (syswow64 / 'dplayx.dll').unlink()
            (syswow64 / 'dplayx.dll').symlink_to(target)
            metadata = {'directplay_prefix': {'path': str(prefix.resolve()), 'initialize': True}}
            with self.assertRaisesRegex(ValueError, 'Missing or symlinked fresh Wine DirectPlay input: DPLAYX.DLL'):
                dp.install_prefix(root, metadata, {'WINEPREFIX': str(prefix)})

    def test_directplay_stage_falls_back_to_working_source_disc(self):
        import hashlib
        import directplay_dx6_launch as dp
        with tempfile.TemporaryDirectory(prefix='directplay-fallback-') as name:
            repo = Path(name)
            fallback = repo / dp.FALLBACK_SOURCE
            fallback.parent.mkdir(parents=True)
            archive = b'synthetic-dx6-archive'
            fallback.write_bytes(archive)
            run_root = repo / 'working/run'; (run_root / 'game').mkdir(parents=True)
            dx6_hashes = {f: hashlib.sha256(('out-' + f).encode()).hexdigest() for f in dp.FILES}
            def fake_7z(cmd, **kwargs):
                self.assertEqual(cmd[4], str(fallback))
                for filename in dp.FILES:
                    (run_root / 'game' / filename).write_bytes(('out-' + filename).encode())
            with patch.object(dp, 'REPO', repo), \
                    patch.object(dp, 'SOURCE_SHA256', hashlib.sha256(archive).hexdigest()), \
                    patch.object(dp, 'FILES', dx6_hashes), \
                    patch.dict(os.environ, {'MNM_MENU_DIRECTPLAY_DX6': '1'}), \
                    patch.object(dp.subprocess, 'run', side_effect=fake_7z):
                profile = dp.stage(run_root)
                self.assertEqual(profile['source'], dp.SOURCE)
                self.assertEqual(profile['files'], dx6_hashes)

    def test_prepare_working_player_mode_validates_hashes_without_original_manifest(self):
        import hashlib
        with tempfile.TemporaryDirectory(prefix='prepare-player-') as name:
            repo = Path(name)
            (repo / 'tools').mkdir()
            (repo / 'working').mkdir()
            chaos_bytes = b'synthetic-nocd-chaos'
            dx6_bytes = b'synthetic-dx6-installer'
            chaos_sha = hashlib.sha256(chaos_bytes).hexdigest()
            dx6_sha = hashlib.sha256(dx6_bytes).hexdigest()
            script_text = (ROOT / 'tools/prepare-working.sh').read_text()
            script_text = script_text.replace(
                "EXPECTED_NOCD_CHAOS_SHA256='40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'",
                f"EXPECTED_NOCD_CHAOS_SHA256='{chaos_sha}'",
            ).replace(
                "EXPECTED_DX6_SHA256='a9daa6ec591514337ccfa3df83e363bfa29010ffccf654c0e14ff55dabf98f81'",
                f"EXPECTED_DX6_SHA256='{dx6_sha}'",
            )
            script = repo / 'tools/prepare-working.sh'
            script.write_text(script_text)
            script.chmod(0o755)
            # Build synthetic installed tree, CD dir with Dx6eng.exe, and No-CD dir.
            installed = repo / 'installed'
            (installed / 'CFG').mkdir(parents=True)
            (installed / 'Realms').mkdir()
            (installed / 'Chaos.exe').write_bytes(b'retail-chaos')
            cd_dir = repo / 'my-cd'
            (cd_dir / 'DirectX6/Win95').mkdir(parents=True)
            (cd_dir / 'DirectX6/Win95/Dx6eng.exe').write_bytes(dx6_bytes)
            nocd_dir = repo / 'my-nocd'
            nocd_dir.mkdir()
            (nocd_dir / 'Chaos.exe').write_bytes(b'wrong-chaos')
            (nocd_dir / 'CDROMDrive.cfg').write_bytes(b'D:\\\n')
            # Wrong Chaos.exe hash must fail cleanly.
            bad = subprocess.run([str(script), 'install', '--player',
                                  '--cd-dir', str(cd_dir), '--nocd-dir', str(nocd_dir),
                                  '--from-installed', str(installed), '--yes'],
                                 capture_output=True, text=True)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn('Chaos.exe SHA-256 mismatch', bad.stderr)
            # Correct Chaos.exe hash succeeds without research/original-files.tsv.
            (nocd_dir / 'Chaos.exe').write_bytes(chaos_bytes)
            good = subprocess.run([str(script), 'install', '--player',
                                   '--cd-dir', str(cd_dir), '--nocd-dir', str(nocd_dir),
                                   '--from-installed', str(installed), '--yes'],
                                  capture_output=True, text=True, check=True)
            self.assertIn('(player mode)', good.stdout)
            marker = json.loads((repo / 'working/manifests/player-setup.json').read_text())
            self.assertEqual(marker, {
                'schema': 1, 'mode': 'player',
                'nocd_chaos_sha256': chaos_sha, 'dx6_source_verified': True,
            })
            self.assertEqual((repo / 'working/game-nocd/Chaos.exe').read_bytes(), chaos_bytes)
            # Verify mode also works without original-files.tsv.
            subprocess.run([str(script), 'verify', '--player'], capture_output=True, text=True, check=True)

    def test_scene_session_profiles_and_opt_out(self):
        with self.launch() as (_, _, run):
            self.assertEqual(self.wine_main(['--scene-session', 'off']), 0)
            env = run.call_args.kwargs['env']
            for key in ('MNM_LIVE_SCENE_MANIFEST', 'MNM_LIVE_SCENE_FOREST_PRESENT',
                        'MNM_LIVE_SCENE_PE32_DRAW_BYPASS', 'MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS'):
                self.assertNotIn(key, env)
        with self.launch(environment={'MNM_SCENE_SESSION': 'off'}) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertNotIn('MNM_LIVE_SCENE_FOREST_PRESENT', run.call_args.kwargs['env'])
        for mode, expected_draw, expected_prod in (
            ('host', '0', '0'),
            ('draw-bypass', '1', '0'),
            ('full-bypass', '1', '1'),
        ):
            with self.subTest(mode=mode), self.launch() as (_, _, run):
                self.assertEqual(self.wine_main(['--scene-session', mode]), 0)
                env = run.call_args.kwargs['env']
                self.assertEqual(env['MNM_LIVE_SCENE_MANIFEST'],
                                 str((ROOT / player.DEFAULT_SCENE_MANIFEST).resolve()))
                self.assertEqual(env['MNM_LIVE_SCENE_FOREST_PRESENT'], '1')
                self.assertEqual(env['MNM_LIVE_SCENE_PE32_DRAW_BYPASS'], expected_draw)
                self.assertEqual(env['MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS'], expected_prod)

    def test_scene_session_auto_preserves_manual_and_legacy_overrides(self):
        manual = {
            'MNM_LIVE_SCENE_MANIFEST': str(ROOT / player.DEFAULT_SCENE_MANIFEST),
            'MNM_LIVE_SCENE_FOREST_PRESENT': '1',
            'MNM_LIVE_SCENE_COMPARE_FRAMES': '16',
        }
        with self.launch(environment=manual) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            env = run.call_args.kwargs['env']
            self.assertEqual(env['MNM_LIVE_SCENE_COMPARE_FRAMES'], '16')
            self.assertNotIn('MNM_LIVE_SCENE_PE32_DRAW_BYPASS', env)
            self.assertNotIn('MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS', env)
        with self.launch(environment={'MNM_LIVE_TERRAIN_HANDOFF': '0'}) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertNotIn('MNM_LIVE_SCENE_FOREST_PRESENT', run.call_args.kwargs['env'])
        with self.launch(environment={'MNM_NATIVE_TERRAIN_DRAW_BYPASS': '1'}) as (_, _, run):
            self.assertEqual(self.wine_main([]), 0)
            self.assertNotIn('MNM_LIVE_SCENE_FOREST_PRESENT', run.call_args.kwargs['env'])

    def test_scene_session_conflicts_and_missing_manifest_refuse(self):
        for env_override, argv in (
            ({'MNM_SCENE_SESSION': 'bogus'}, []),
            ({'MNM_LIVE_TERRAIN_HANDOFF': '0'}, ['--scene-session', 'full-bypass']),
            ({'MNM_LIVE_SCENE_COMPARE_FRAMES': '8'}, ['--scene-session', 'draw-bypass']),
            ({'MNM_LIVE_SCENE_COMPARE_FRAMES': '8'}, ['--scene-session', 'full-bypass']),
            ({'MNM_LIVE_SCENE_PE32_DRAW_BYPASS': '0'}, ['--scene-session', 'full-bypass']),
            ({'MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS': '0'}, ['--scene-session', 'full-bypass']),
            ({'MNM_LIVE_SCENE_FOREST_PRESENT': '0'}, ['--scene-session', 'host']),
            ({'MNM_LIVE_SCENE_SHADOW': '1'}, ['--scene-session', 'host']),
        ):
            with self.subTest(env=env_override, argv=argv), self.launch(environment=env_override) as (prepare, _, run):
                self.assertEqual(self.wine_main(argv), 1)
                prepare.assert_not_called()
                run.assert_not_called()
        with self.launch() as (prepare, _, run), patch.object(Path, 'is_file', side_effect=lambda p=None: False):
            # Missing default manifest refuses explicit --scene-session full-bypass before prefix preparation.
            self.assertEqual(self.wine_main(['--scene-session', 'full-bypass']), 1)
            prepare.assert_not_called()
            run.assert_not_called()
        with tempfile.TemporaryDirectory(prefix='scene-manifest-symlink-') as name:
            tmp = Path(name)
            real = tmp / 'real.json'; real.write_text('{}')
            link = tmp / 'link.json'; link.symlink_to(real)
            with self.assertRaisesRegex(ValueError, 'Missing or symlinked SceneSession manifest'):
                player.configure_scene_session(tmp, {'MNM_LIVE_SCENE_MANIFEST': str(link)}, 'full-bypass')
            env_default = {'MNM_LIVE_SCENE_MANIFEST': str(real)}
            self.assertEqual(player.configure_scene_session(tmp, env_default, 'full-bypass'), 'full-bypass')
            self.assertEqual(env_default.get('MNM_NATIVE_HUD'), '1')
            env_optout = {'MNM_LIVE_SCENE_MANIFEST': str(real), 'MNM_NATIVE_HUD': '0'}
            self.assertEqual(player.configure_scene_session(tmp, env_optout, 'full-bypass'), 'full-bypass')
            self.assertEqual(env_optout.get('MNM_NATIVE_HUD'), '0')

    def test_pure_native_battle_skips_wine_and_launches_qt_shell_directly(self):
        with self.launch() as (prepare, flock, run):
            with patch.object(player.shutil, 'which', side_effect=lambda name: '/usr/bin/cmake' if name == 'cmake' else None):
                self.assertEqual(player.main(['--pure-native', '--battle-seed', '42', '--battle-commander', '--', '--fullscreen']), 0)
            prepare.assert_not_called()
            flock.assert_not_called()
            run.assert_called_once()
            command = run.call_args.args[0]
            self.assertEqual(command[0], str(ROOT / 'tools/run-qt-shell.sh'))
            self.assertEqual(command[1:], [
                '--native-battle', 'roster',
                '--battle-assets', str((ROOT / 'working/player-launch-fixture-game').resolve()),
                '--battle-seed', '42',
                '--battle-commander',
                '--fullscreen',
            ])

    def test_native_battle_mode_selection_and_conflict_refusal(self):
        for mode in ('realm', 'standard', 'power', 'veterancy', 'roster'):
            with self.subTest(mode=mode), self.launch() as (prepare, _, run):
                self.assertEqual(player.main(['--native-battle', mode]), 0)
                prepare.assert_not_called()
                self.assertEqual(run.call_args.args[0][1:3], ['--native-battle', mode])
        with self.launch() as (prepare, _, run):
            self.assertEqual(player.main([
                '--battle-realm', 'Celtic/Forest/CFsec01',
                '--battle-species', '1,5,19,21',
                '--no-battle-audio',
                '--battle-seed', '99',
            ]), 0)
            prepare.assert_not_called()
            self.assertEqual(run.call_args.args[0][1:], [
                '--native-battle', 'realm',
                '--battle-assets', str((ROOT / 'working/player-launch-fixture-game').resolve()),
                '--battle-realm', 'Celtic/Forest/CFsec01',
                '--battle-species', '1,5,19,21',
                '--no-battle-audio',
                '--battle-seed', '99',
            ])
        with self.launch() as (prepare, _, run):
            saves_dir = (ROOT / 'working/test-campaign-saves').resolve()
            self.assertEqual(player.main([
                '--pure-native-campaign',
                '--campaign-saves', str(saves_dir),
                '--no-battle-audio',
            ]), 0)
            prepare.assert_not_called()
            self.assertEqual(run.call_args.args[0][1:], [
                '--native-campaign',
                '--battle-assets', str((ROOT / 'working/player-launch-fixture-game').resolve()),
                '--campaign-saves', str(saves_dir),
                '--no-battle-audio',
            ])
        for conflict in (['--pure-native', '--prefix', 'working/custom'],
                         ['--pure-native-campaign', '--prefix', 'working/custom'],
                         ['--pure-native-campaign', '--pure-native'],
                         ['--pure-native-campaign', '--battle-realm', 'CFsec01'],
                         ['--wine-hosted', '--campaign-saves', 'working/saves'],
                         ['--battle-realm', 'CFsec01', '--prefix', 'working/custom'],
                         ['--native-battle', 'power', '--scene-session', 'off'],
                         ['--native-battle', 'standard', '--world-delivery', 'synchronous'],
                         ['--battle-seed', '5'],
                         ['--battle-species', 'all'],
                         ['--wine-hosted', '--no-battle-audio'],
                         ['--battle-commander']):
            with self.subTest(conflict=conflict), self.launch() as (prepare, _, run):
                self.assertEqual(player.main(conflict), 1)
                prepare.assert_not_called()
                run.assert_not_called()


class PlayerSettings(unittest.TestCase):
    def test_absent_settings_preserve_default(self):
        with tempfile.TemporaryDirectory() as name:
            self.assertEqual(player.player_settings(Path(name)), {})

    def test_versioned_settings_accept_paths_with_spaces(self):
        with tempfile.TemporaryDirectory() as name:
            root=Path(name); path=root/'working/native-player/launch.json'; path.parent.mkdir(parents=True)
            settings={'schema':1,'prefix':'working/player one/prefix','save_store':'working/player one/saves'}
            path.write_text(json.dumps(settings))
            self.assertEqual(player.player_settings(root), settings)

    def test_malformed_unsupported_and_oversized_settings_refuse(self):
        cases=['{', '[]', '{"schema":true}', '{"schema":2}', '{"schema":1,"unknown":1}',
               '{"schema":1,"prefix":null}', '{"schema":1,"save_store":" "}', ' '*8193]
        with tempfile.TemporaryDirectory() as name:
            root=Path(name); path=root/'working/native-player/launch.json'; path.parent.mkdir(parents=True)
            for content in cases:
                with self.subTest(content=content[:60]):
                    path.write_text(content)
                    with self.assertRaises(ValueError):player.player_settings(root)

    def test_symlinked_settings_refuse(self):
        with tempfile.TemporaryDirectory() as name:
            root=Path(name); path=root/'working/native-player/launch.json'; path.parent.mkdir(parents=True)
            target=root/'settings.json'; target.write_text('{"schema":1}'); path.symlink_to(target)
            with self.assertRaises(ValueError):player.player_settings(root)


class PureNativeDoctorAndSaveImport(unittest.TestCase):
    def _build_synthetic_sav(self, difficulty=2, world_marker=0, bad_controller=False, corrupt=False):
        import struct
        codec_spec = importlib.util.spec_from_file_location('cfg_codec_test', ROOT / 'tools/decode-cfg.py')
        codec = importlib.util.module_from_spec(codec_spec)
        codec_spec.loader.exec_module(codec)

        def make_wizard(active=False, name='', mana=50, hp=200, ctrl=15, xp=0,
                        tals=(0, 0, 0), inv=(), spells=(), grimoire=None):
            prefix = bytearray(0x14a)
            struct.pack_into('<3I', prefix, 0, 1 if active else 0, 1 if active else 0, 0)
            enc = name.encode('ascii')[:15]
            prefix[0x0c:0x0c + len(enc)] = enc
            struct.pack_into('<5i', prefix, 0x3c, mana, hp, ctrl, 45, 45)
            struct.pack_into('<I', prefix, 0x58, xp)
            for i in range(25):
                struct.pack_into('<I', prefix, 0x8c + i * 4, inv[i] if i < len(inv) else 0xffffffff)
            struct.pack_into('<3I', prefix, 0xf0, *tals)
            struct.pack_into('<2I', prefix, 0xfc, 1, 0)
            prefix[0x104:0x10a] = b'noname'
            lst = [0] * 30
            for i, sp in enumerate(spells):
                lst[i] = sp
            ext = b'\x01' + bytes(grimoire) if grimoire is not None else b'\x00'
            return (bytes(prefix) + struct.pack('<I', 0) + bytes(1000)
                    + struct.pack('<3I', len(spells), len(spells), len(lst))
                    + struct.pack(f'<{len(lst)}I', *lst) + ext)

        paths = bytearray(0x200)
        paths[:22] = b'realms\\Greek\\Greek.CFG'
        paths[256:261] = b'greek'
        grim = bytearray(0x57c)
        grim[7] = 3
        wizards = [make_wizard(active=True, name='Cornelius', mana=125, hp=460, ctrl=22, xp=208,
                               tals=(3, 3, 2), inv=(1, 3, 4, 2, 9, 7, 23, 0, 5, 10, 13),
                               spells=(2, 41, 83, 44, 19, 17, 11, 10), grimoire=grim)] + [make_wizard() for _ in range(79)]
        realm = bytearray(0x13dc)
        realm[:5] = b'Greek'
        struct.pack_into('<3i', realm, 0x100, 0, 13, 14)
        for i, owner in enumerate((0, 0, 0, 0, 0, 0, 0, 8, 9, 10, 11, 12, 0, 12)):
            struct.pack_into('<i', realm, 0x138c + i * 4, owner)
        ctrl = bytearray(0x16c)
        struct.pack_into('<3I', ctrl, 0, 3, 3, 2)
        for i in range(63 + 25):
            struct.pack_into('<i', ctrl, 12 + i * 4, -1)
        for slot_idx, ing in ((0, 10), (1, 1), (2, 5), (21, 13), (42, 9)):
            struct.pack_into('<i', ctrl, 12 + slot_idx * 4, ing)
        if bad_controller:
            struct.pack_into('<i', ctrl, 12 + 3 * 4, 2)
        globs = bytearray(0x18)
        struct.pack_into('<I', globs, 0x14, difficulty)
        plain = (struct.pack('<3I', 0x00564153, 20, 999) + bytes(paths) + b''.join(wizards)
                 + bytes(realm) + bytes(ctrl) + bytes(globs) + bytes(0x3268)
                 + struct.pack('<3I', 5800, 3970, world_marker))

        seed = 0x13579bdf
        raw = bytearray(struct.pack('<5I', seed, len(plain),
                                    codec.alternating_checksum(plain),
                                    codec.alternating_checksum(plain), 0) + plain)
        gen = codec.CipherGenerator(seed)
        off = 4
        while off + 4 <= len(raw):
            struct.pack_into('<I', raw, off, struct.unpack_from('<I', raw, off)[0] ^ gen.next())
            off += 4
        for i in range(off, len(raw)):
            raw[i] ^= gen.next() & 0xff
        if corrupt:
            raw[-1] ^= 0xff
        return bytes(raw), plain

    def test_doctor_reports_ready_and_missing_prerequisites(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            game = root / 'working/game-nocd'
            for rel in ('Realms/Celtic/Plains/Terrain.spr', 'Sounds/Sounds.ini',
                        'CFG/music.cfg', 'CFG/Encrypted/spells.cfg'):
                p = game / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(b'fixture')
            music = root / 'working/assets/native-cd-audio-20261012'
            music.mkdir(parents=True)
            (music / 'manifest.json').write_text('{}')
            (music / 'Track02.wav').write_bytes(b'RIFF')

            out = io.StringIO()
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/fixture'), \
                 contextlib.redirect_stdout(out):
                rc = player.main(['--doctor', '--json'], root=root)
            self.assertEqual(rc, 0)
            doc = json.loads(out.getvalue())
            self.assertTrue(doc['pure_native_ready'])
            self.assertTrue(doc['music_catalog']['present'])
            self.assertEqual(doc['music_catalog']['track_wavs'], 1)

            # Remove a required asset -> doctor returns 1 with remediation hint.
            (game / 'Sounds/Sounds.ini').unlink()
            out2 = io.StringIO()
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/fixture'), \
                 contextlib.redirect_stdout(out2):
                rc2 = player.main(['--doctor', '--json'], root=root)
            self.assertEqual(rc2, 1)
            doc2 = json.loads(out2.getvalue())
            self.assertFalse(doc2['pure_native_ready'])
            self.assertFalse(doc2['assets']['sounds_ini'])
            self.assertTrue(doc2['remediation'])

    def test_import_sav_standalone_and_negative_controls(self):
        sav_bytes, vas_bytes = self._build_synthetic_sav()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            # Copy import-original-save.py reference by passing real ROOT for loader,
            # while outputting into temp directory via --campaign-saves.
            sav_path = root / 'greek_slot.sav'
            vas_path = root / 'greek_slot.vas'
            sav_path.write_bytes(sav_bytes)
            vas_path.write_bytes(vas_bytes)
            saves_dir = root / 'out-saves'

            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = player.main([
                    '--import-sav', str(sav_path),
                    '--campaign-saves', str(saves_dir),
                    '--json',
                ], root=ROOT)
            self.assertEqual(rc, 0)
            summary = json.loads(out.getvalue())
            self.assertEqual(summary['wizard_name'], 'Cornelius')
            self.assertEqual(summary['active_realm'], 1)
            self.assertEqual(summary['experience_points'], 208)
            self.assertEqual(summary['controlled_regions'], 8)
            saved_json = json.loads(Path(summary['imported_save']).read_text())
            self.assertEqual(saved_json['schema'], 1)
            self.assertEqual(saved_json['wizard_name'], 'Cornelius')
            self.assertEqual(len(saved_json['talisman_loadout']), 5)
            self.assertEqual(saved_json['stats'][0:3], [125, 460, 22])

            # Plain .vas imports identically with custom slot name.
            out_vas = io.StringIO()
            with contextlib.redirect_stdout(out_vas):
                rc_vas = player.main([
                    '--import-sav', str(vas_path),
                    '--campaign-saves', str(saves_dir),
                    '--import-slot', 'my_greek_run',
                    '--json',
                ], root=ROOT)
            self.assertEqual(rc_vas, 0)
            self.assertTrue((saves_dir / 'my_greek_run.json').is_file())

            # Mid-battle save (worldMarker == 0x17) is refused by default and allowed with --strip-active-battle.
            battle_sav = root / 'midbattle.sav'
            battle_sav.write_bytes(self._build_synthetic_sav(world_marker=0x17)[0])
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                rc_refused = player.main(['--import-sav', str(battle_sav), '--campaign-saves', str(saves_dir)], root=ROOT)
            self.assertEqual(rc_refused, 1)
            self.assertIn('mid-battle', err.getvalue())

            out_stripped = io.StringIO()
            with contextlib.redirect_stdout(out_stripped):
                rc_stripped = player.main([
                    '--import-sav', str(battle_sav),
                    '--campaign-saves', str(saves_dir),
                    '--strip-active-battle',
                    '--json',
                ], root=ROOT)
            self.assertEqual(rc_stripped, 0)

            # Corrupt checksum, bad difficulty, dangling spellbox slot, and symlinks all fail closed.
            for name, payload in (
                ('corrupt.sav', self._build_synthetic_sav(corrupt=True)[0]),
                ('bad_diff.sav', self._build_synthetic_sav(difficulty=4)[0]),
                ('bad_ctrl.sav', self._build_synthetic_sav(bad_controller=True)[0]),
            ):
                bad_path = root / name
                bad_path.write_bytes(payload)
                with contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(
                        player.main(['--import-sav', str(bad_path), '--campaign-saves', str(saves_dir)], root=ROOT),
                        1,
                        msg=f'{name} must be refused',
                    )
            sym = root / 'link.sav'
            sym.symlink_to(sav_path)
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(
                    player.main(['--import-sav', str(sym), '--campaign-saves', str(saves_dir)], root=ROOT), 1
                )

    def test_campaign_alias_spellbook_shortcut_and_music_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            game = root / 'working/game-nocd'
            (game / 'Realms/Celtic/Plains').mkdir(parents=True)
            (game / 'Realms/Celtic/Plains/Terrain.spr').write_bytes(b'SPR')
            music = root / 'music-cat'
            music.mkdir()
            (music / 'manifest.json').write_text('{}')

            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/cmake'), \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run, \
                 contextlib.redirect_stdout(io.StringIO()):
                rc = player.main(['--campaign', '--music-dir', str(music)], root=root)
            self.assertEqual(rc, 0)
            self.assertIn('--native-campaign', run.call_args.args[0])
            self.assertEqual(run.call_args.kwargs['env']['MNM_MUSIC_CATALOG'], str(music.resolve()))

            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/cmake'), \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run, \
                 contextlib.redirect_stdout(io.StringIO()):
                rc2 = player.main(['--spellbook', '--music-dir', str(music)], root=root)
            self.assertEqual(rc2, 0)
            cmd2 = run.call_args.args[0]
            self.assertIn('--native-battle', cmd2)
            self.assertEqual(cmd2[cmd2.index('--native-battle') + 1], 'spellbook')
            self.assertEqual(run.call_args.kwargs['env']['MNM_MUSIC_CATALOG'], str(music.resolve()))

            # Invalid --music-dir (missing manifest.json) is refused cleanly.
            bad_music = root / 'empty-music'
            bad_music.mkdir()
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(player.main(['--campaign', '--music-dir', str(bad_music)], root=root), 1)

    def test_native_replay_routing_and_doctor_mnm_native_flag(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            game = root / 'working/game-nocd'
            for rel in ('Realms/Celtic/Plains/Terrain.spr', 'Sounds/Sounds.ini',
                        'CFG/music.cfg', 'CFG/Encrypted/spells.cfg'):
                p = game / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(b'fixture')
            replay = root / 'sample.mnr'
            replay.write_bytes(b'MNMREP01')
            bin_path = root / 'working/build/qt-shell/mnm-native'
            bin_path.parent.mkdir(parents=True, exist_ok=True)
            bin_path.write_bytes(b'\x7fELF')

            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/cmake'), \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run, \
                 contextlib.redirect_stdout(io.StringIO()):
                rc = player.main(['--native-replay', str(replay), '--no-battle-audio'], root=root)
            self.assertEqual(rc, 0)
            cmd = run.call_args.args[0]
            self.assertEqual(cmd[0], str(root / 'tools/run-qt-shell.sh'))
            self.assertIn('--native-replay', cmd)
            self.assertEqual(cmd[cmd.index('--native-replay') + 1], str(replay.resolve()))
            self.assertIn('--no-battle-audio', cmd)

            # --replay acts as a direct alias for --native-replay.
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/cmake'), \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run_alias, \
                 contextlib.redirect_stdout(io.StringIO()):
                rc_alias = player.main(['--replay', str(replay), '--no-battle-audio'], root=root)
            self.assertEqual(rc_alias, 0)
            cmd_alias = run_alias.call_args.args[0]
            self.assertIn('--native-replay', cmd_alias)
            self.assertEqual(cmd_alias[cmd_alias.index('--native-replay') + 1], str(replay.resolve()))

            # Positional *.mnr argument routes directly into --native-replay (for CLI and .desktop %f).
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/cmake'), \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run_pos, \
                 contextlib.redirect_stdout(io.StringIO()):
                rc_pos = player.main([str(replay), '--', '--fullscreen'], root=root)
            self.assertEqual(rc_pos, 0)
            cmd_pos = run_pos.call_args.args[0]
            self.assertIn('--native-replay', cmd_pos)
            self.assertEqual(cmd_pos[cmd_pos.index('--native-replay') + 1], str(replay.resolve()))
            self.assertIn('--fullscreen', cmd_pos)

            # Mixing --replay and a positional .mnr fails closed.
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(player.main(['--replay', str(replay), str(replay)], root=root), 1)

            # --tutorial / --native-tutorial routes to pure-native Celtic Region 9 Tutorial.
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/cmake'), \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run_tut, \
                 contextlib.redirect_stdout(io.StringIO()):
                rc_tut = player.main(['--tutorial', '--no-battle-audio'], root=root)
            self.assertEqual(rc_tut, 0)
            cmd_tut = run_tut.call_args.args[0]
            self.assertEqual(cmd_tut[0], str(root / 'tools/run-qt-shell.sh'))
            self.assertIn('--native-tutorial', cmd_tut)
            self.assertIn('--no-battle-audio', cmd_tut)

            # Conflicting --tutorial with --wine-hosted or --replay fails closed.
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(player.main(['--tutorial', '--wine-hosted'], root=root), 1)
                self.assertEqual(player.main(['--tutorial', '--replay', str(replay)], root=root), 1)

            # Doctor detects prebuilt mnm-native independently of mnm-qt-shell.
            out = io.StringIO()
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', return_value='/usr/bin/fixture'), \
                 contextlib.redirect_stdout(out):
                rc_doc = player.main(['--doctor', '--json'], root=root)
            self.assertEqual(rc_doc, 0)
            doc = json.loads(out.getvalue())
            self.assertTrue(doc['mnm_native_prebuilt'])
            self.assertFalse(doc['qt_shell_prebuilt'])

            # Conflicting Wine options with --native-replay fail closed.
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(
                    player.main(['--native-replay', str(replay), '--scene-session', 'off'], root=root), 1
                )


class PureNativeDefaultCutover(unittest.TestCase):
    def _create_pure_native_assets(self, game_dir):
        for rel in (
            'Realms/Celtic/Plains/Terrain.spr',
            'Sounds/Sounds.ini',
            'CFG/music.cfg',
            'CFG/Encrypted/spells.cfg',
        ):
            p = game_dir / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b'fixture')

    def test_default_launch_runs_pure_native_campaign_without_wine_or_nocd(self):
        with tempfile.TemporaryDirectory(prefix='pure-native-default-') as tmp:
            root = Path(tmp)
            # Only working/game-clean exists — zero game-nocd, zero Chaos.exe, zero Wine!
            clean = root / 'working/game-clean'
            self._create_pure_native_assets(clean)
            stdout = io.StringIO()
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', side_effect=lambda name: '/usr/bin/cmake' if name == 'cmake' else None), \
                 patch.object(player, 'prepare_prefix') as prepare, \
                 patch.object(player.fcntl, 'flock') as flock, \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run, \
                 contextlib.redirect_stdout(stdout):
                rc = player.main([], root=root)
            self.assertEqual(rc, 0)
            prepare.assert_not_called()
            flock.assert_not_called()
            run.assert_called_once()
            cmd = run.call_args.args[0]
            self.assertEqual(cmd, [
                str(root / 'tools/run-qt-shell.sh'),
                '--native-campaign',
                '--battle-assets', str(clean.resolve()),
            ])
            self.assertIn('zero Wine', stdout.getvalue())

    def test_default_falls_back_to_game_nocd_when_game_clean_absent(self):
        with tempfile.TemporaryDirectory(prefix='pure-native-fallback-') as tmp:
            root = Path(tmp)
            nocd = root / 'working/game-nocd'
            self._create_pure_native_assets(nocd)
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', side_effect=lambda name: '/usr/bin/cmake' if name == 'cmake' else None), \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run, \
                 contextlib.redirect_stdout(io.StringIO()):
                rc = player.main([], root=root)
            self.assertEqual(rc, 0)
            self.assertEqual(run.call_args.args[0], [
                str(root / 'tools/run-qt-shell.sh'),
                '--native-campaign',
                '--battle-assets', str(nocd.resolve()),
            ])

    def test_default_accepts_campaign_saves_no_battle_audio_music_dir_and_extra_args(self):
        with tempfile.TemporaryDirectory(prefix='pure-native-opts-') as tmp:
            root = Path(tmp)
            clean = root / 'working/game-clean'
            self._create_pure_native_assets(clean)
            saves = root / 'working/custom-saves'
            music = root / 'music-catalog'
            music.mkdir()
            (music / 'manifest.json').write_text('{}')
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', side_effect=lambda name: '/usr/bin/cmake' if name == 'cmake' else None), \
                 patch.object(player.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run, \
                 contextlib.redirect_stdout(io.StringIO()):
                rc = player.main([
                    '--campaign-saves', str(saves),
                    '--no-battle-audio',
                    '--music-dir', str(music),
                    '--', '--fullscreen',
                ], root=root)
            self.assertEqual(rc, 0)
            self.assertEqual(run.call_args.args[0], [
                str(root / 'tools/run-qt-shell.sh'),
                '--native-campaign',
                '--battle-assets', str(clean.resolve()),
                '--campaign-saves', str(saves.resolve()),
                '--no-battle-audio',
                '--fullscreen',
            ])
            self.assertEqual(run.call_args.kwargs['env']['MNM_MUSIC_CATALOG'], str(music.resolve()))

    def test_wine_only_flags_require_explicit_wine_hosted(self):
        with tempfile.TemporaryDirectory(prefix='wine-opt-in-') as tmp:
            root = Path(tmp)
            self._create_pure_native_assets(root / 'working/game-clean')
            for argv in (
                ['--prefix', 'working/custom-prefix'],
                ['--prefix-template', 'working/tpl'],
                ['--output-owner', 'working/out'],
                ['--scene-session', 'off'],
                ['--world-delivery', 'synchronous'],
                ['--world-delivery', 'independent'],
            ):
                err = io.StringIO()
                with self.subTest(argv=argv), \
                     patch.dict(os.environ, {}, clear=True), \
                     patch.object(player.subprocess, 'run') as run, \
                     contextlib.redirect_stderr(err):
                    rc = player.main(argv, root=root)
                self.assertEqual(rc, 1)
                self.assertIn('--wine-hosted', err.getvalue())
                run.assert_not_called()

    def test_wine_hosted_refuses_pure_native_flags(self):
        with tempfile.TemporaryDirectory(prefix='wine-conflicts-') as tmp:
            root = Path(tmp)
            self._create_pure_native_assets(root / 'working/game-clean')
            for argv in (
                ['--wine-hosted', '--campaign'],
                ['--wine-hosted', '--pure-native'],
                ['--wine-hosted', '--native-battle', 'roster'],
                ['--wine-hosted', '--battle-realm', 'CFsec01'],
                ['--wine-hosted', '--native-replay', 'sample.mnr'],
                ['--wine-hosted', '--campaign-saves', 'working/saves'],
                ['--wine-hosted', '--no-battle-audio'],
                ['--wine-hosted', '--battle-seed', '7'],
            ):
                err = io.StringIO()
                with self.subTest(argv=argv), \
                     patch.dict(os.environ, {}, clear=True), \
                     patch.object(player.subprocess, 'run') as run, \
                     contextlib.redirect_stderr(err):
                    rc = player.main(argv, root=root)
                self.assertEqual(rc, 1)
                run.assert_not_called()

    def test_prepare_working_player_mode_without_nocd_and_doctor_ready(self):
        with tempfile.TemporaryDirectory(prefix='prepare-pure-native-') as tmp:
            repo = Path(tmp)
            (repo / 'tools').mkdir()
            (repo / 'working').mkdir()
            script = repo / 'tools/prepare-working.sh'
            script.write_text((ROOT / 'tools/prepare-working.sh').read_text())
            script.chmod(0o755)
            # Synthetic installed assets ONLY — no Chaos.exe, no Arcane_Nocd, no Dx6eng.exe!
            installed = repo / 'installed-assets'
            self._create_pure_native_assets(installed)
            res = subprocess.run(
                [str(script), 'install', '--player', '--from-installed', str(installed), '--yes'],
                capture_output=True, text=True, check=True,
            )
            self.assertIn('no Wine or No-CD required', res.stdout)
            self.assertTrue((repo / 'working/game-clean/Realms/Celtic/Plains/Terrain.spr').is_file())
            self.assertFalse((repo / 'working/game-nocd').exists())
            marker = json.loads((repo / 'working/manifests/player-setup.json').read_text())
            self.assertEqual(marker, {
                'schema': 1,
                'mode': 'player',
                'pure_native_only': True,
                'nocd_installed': False,
                'dx6_source_verified': False,
            })
            # verify and auto both succeed in --player mode without game-nocd or original-files.tsv!
            subprocess.run([str(script), 'verify', '--player'], capture_output=True, text=True, check=True)
            subprocess.run([str(script), 'auto', '--player'], capture_output=True, text=True, check=True)
            # --doctor --json reports READY, default_mode=pure-native, wine_required=False!
            out = io.StringIO()
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', side_effect=lambda name: '/usr/bin/' + name if name in ('cmake', 'clang++', 'python3') else None), \
                 contextlib.redirect_stdout(out):
                rc_doc = player.main(['--doctor', '--json'], root=repo)
            self.assertEqual(rc_doc, 0)
            doc = json.loads(out.getvalue())
            self.assertTrue(doc['pure_native_ready'])
            self.assertEqual(doc['default_mode'], 'pure-native')
            self.assertFalse(doc['wine_required'])
            self.assertEqual(doc['assets_root'], str((repo / 'working/game-clean').resolve()))

    def test_doctor_uses_pure_native_saves_and_excludes_preferences_json(self):
        with tempfile.TemporaryDirectory(prefix='pure-native-doctor-saves-') as tmp:
            repo = Path(tmp)
            self._create_pure_native_assets(repo / 'working/game-clean')
            saves = repo / 'working/pure-native-saves'
            saves.mkdir(parents=True)
            (saves / 'preferences.json').write_text('{"schema": 1, "fullscreen": false}\n')
            (saves / 'slot1.json').write_text('{"wizard_name": "Cornelius"}\n')
            (saves / 'slot2.json').write_text('{"wizard_name": "Merlin"}\n')
            out = io.StringIO()
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', side_effect=lambda name: '/usr/bin/' + name if name in ('cmake', 'clang++', 'python3') else None), \
                 contextlib.redirect_stdout(out):
                rc = player.main(['--doctor', '--json'], root=repo)
            self.assertEqual(rc, 0)
            doc = json.loads(out.getvalue())
            self.assertEqual(doc['campaign_saves']['path'], str(saves))
            self.assertEqual(doc['campaign_saves']['slots'], 2)

    def test_import_sav_defaults_to_pure_native_saves(self):
        with tempfile.TemporaryDirectory(prefix='pure-native-import-default-') as tmp:
            repo = Path(tmp)
            sav = repo / 'sample.sav'
            sav.write_bytes(b'fixture')
            fake_importer = MagicMock()
            expected_dest = repo / 'working/pure-native-saves'
            fake_importer.import_save_file.return_value = (
                expected_dest / 'sample.json',
                {
                    'wizard_name': 'Cornelius',
                    'active_realm': 0,
                    'experience_points': 120,
                    'imported_from': {'realm': 'Celtic', 'controlled_regions': 2, 'total_regions': 37},
                },
            )
            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player, '_load_save_importer', return_value=fake_importer), \
                 contextlib.redirect_stdout(io.StringIO()):
                rc = player.main(['--import-sav', str(sav)], root=repo)
            self.assertEqual(rc, 0)
            fake_importer.import_save_file.assert_called_once_with(
                sav, expected_dest, slot_name=None, strip_active_battle=False
            )

    def test_run_qt_shell_preserves_existing_ninja_and_preset_builds(self):
        with tempfile.TemporaryDirectory(prefix='qt-shell-cache-compat-') as tmp:
            repo = Path(tmp)
            (repo / 'tools').mkdir()
            (repo / 'apps/qt-shell').mkdir(parents=True)
            build_dir = repo / 'working/build/qt-shell'
            build_dir.mkdir(parents=True)
            script = repo / 'tools/run-qt-shell.sh'
            script.write_text((ROOT / 'tools/run-qt-shell.sh').read_text())
            script.chmod(0o755)
            fake_bin = repo / 'fake-bin'
            fake_bin.mkdir()
            cmake_log = repo / 'cmake.log'
            (fake_bin / 'cmake').write_text(
                f'#!/usr/bin/env bash\necho "$@" >> "{cmake_log}"\n'
            )
            (fake_bin / 'cmake').chmod(0o755)
            (build_dir / 'mnm-native').write_text('#!/usr/bin/env bash\necho "LAUNCHED:$*"\n')
            (build_dir / 'mnm-native').chmod(0o755)
            (build_dir / 'build.ninja').write_text('# ninja\n')

            # Case 1: Ninja + BUILD_TESTING=ON configured at apps/qt-shell (should NOT reconfigure!).
            (build_dir / 'CMakeCache.txt').write_text(
                f'CMAKE_HOME_DIRECTORY:INTERNAL={repo}/apps/qt-shell\n'
                'CMAKE_BUILD_TYPE:STRING=RelWithDebInfo\n'
                'BUILD_TESTING:BOOL=ON\n'
                'CMAKE_GENERATOR:INTERNAL=Ninja\n'
            )
            env = dict(os.environ, PATH=f'{fake_bin}:{os.environ.get("PATH", "")}')
            res = subprocess.run([str(script), '--native-campaign'], env=env, capture_output=True, text=True, check=True)
            self.assertIn('LAUNCHED:--repo', res.stdout)
            calls = cmake_log.read_text().splitlines()
            self.assertEqual(len(calls), 1)
            self.assertTrue(calls[0].startswith('--build '))
            self.assertIn('--target mnm-native', calls[0])

            # Case 2: Root CMakePresets.json qt-shell preset (CMAKE_HOME_DIRECTORY=repo, MNM_APP=qt-shell).
            cmake_log.unlink()
            (build_dir / 'CMakeCache.txt').write_text(
                f'CMAKE_HOME_DIRECTORY:INTERNAL={repo}\n'
                'MNM_APP:STRING=qt-shell\n'
                'CMAKE_BUILD_TYPE:STRING=RelWithDebInfo\n'
                'BUILD_TESTING:BOOL=ON\n'
                'CMAKE_GENERATOR:INTERNAL=Ninja\n'
            )
            res2 = subprocess.run([str(script), '--native-campaign'], env=env, capture_output=True, text=True, check=True)
            self.assertIn('LAUNCHED:--repo', res2.stdout)
            calls2 = cmake_log.read_text().splitlines()
            self.assertEqual(len(calls2), 1)
            self.assertTrue(calls2[0].startswith('--build '))

            # Case 3: Foreign/moved checkout cache resets CMakeCache.txt before reconfiguring cleanly.
            cmake_log.unlink()
            (build_dir / 'CMakeCache.txt').write_text(
                'CMAKE_HOME_DIRECTORY:INTERNAL=/stale/other/checkout/apps/qt-shell\n'
                'CMAKE_BUILD_TYPE:STRING=RelWithDebInfo\n'
                'BUILD_TESTING:BOOL=OFF\n'
            )
            subprocess.run([str(script), '--native-campaign'], env=env, capture_output=True, text=True, check=True)
            calls3 = cmake_log.read_text().splitlines()
            self.assertEqual(len(calls3), 2)
            self.assertTrue(calls3[0].startswith(f'-S {repo}/apps/qt-shell'))
            self.assertFalse((build_dir / 'CMakeCache.txt').exists())
            self.assertTrue(calls3[1].startswith('--build '))

    def test_pure_native_uses_execvpe_when_subprocess_unmocked(self):
        with tempfile.TemporaryDirectory(prefix='pure-native-exec-') as tmp:
            root = Path(tmp)
            clean = root / 'working/game-clean'
            self._create_pure_native_assets(clean)
            exec_calls = []

            def fake_execvpe(file, args, env):
                exec_calls.append((file, args, env))
                raise SystemExit(0)

            with patch.dict(os.environ, {}, clear=True), \
                 patch.object(player.shutil, 'which', side_effect=lambda name: '/usr/bin/cmake' if name == 'cmake' else None), \
                 patch.object(player.os, 'execvpe', side_effect=fake_execvpe), \
                 contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaises(SystemExit) as cm:
                    player.main([], root=root)
            self.assertEqual(cm.exception.code, 0)
            self.assertEqual(len(exec_calls), 1)
            self.assertEqual(exec_calls[0][0], str(root / 'tools/run-qt-shell.sh'))
            self.assertEqual(exec_calls[0][1], [
                str(root / 'tools/run-qt-shell.sh'),
                '--native-campaign',
                '--battle-assets', str(clean.resolve()),
            ])


original_prepare = player.prepare_prefix

def run_report(path):
    import hashlib
    import json
    tracked = ['tools/run-native-player.py', 'run-native.sh', 'tests/test-native-player-launcher.py']
    sources = {p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest()
               for p in tracked if (ROOT / p).is_file()}
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(PlayerLaunch))
    stable = all(hashlib.sha256((ROOT / p).read_bytes()).hexdigest() == sha for p, sha in sources.items())
    report = dict(schema=1, success=result.wasSuccessful() and stable, sources_stable=stable,
                  sources=sources, tests=result.testsRun,
                  failures=[text for _, text in result.failures], errors=[text for _, text in result.errors],
                  scope='In-memory launch orchestration and actual Bash entrypoint routing. Filesystem initialization, Wine and native-owner execution are mocked.',
                  original_game_executed=False, original_artifacts_consumed=False,
                  actual_prefix_initialized=False, qt_built=False, complete_replacement=False,
                  command='python3 -B tests/test-native-player-launcher.py --report ' + str(path))
    dest = path if path.is_absolute() else (ROOT / path)
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes((json.dumps(report, indent=2) + '\n').encode())
    return 0 if report['success'] else 1


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--report':
        raise SystemExit(run_report(Path(sys.argv[2])))
    unittest.main()
