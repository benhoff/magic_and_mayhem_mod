#!/usr/bin/env python3
"""Check the combined ordinary and wizard native planner with installed assets."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess

from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
SOURCES = (
    'apps/native-encounter/CMakeLists.txt', 'apps/native-encounter/main.cpp',
    'apps/native-encounter/encounter.hpp',
    'apps/native-encounter/navigation.cpp', 'apps/native-encounter/profile.cpp',
    'apps/native-encounter/combat.cpp', 'apps/native-encounter/wizard_profile.cpp',
    'apps/native-encounter/wizards.cpp', 'apps/command-session/CMakeLists.txt',
    'apps/command-session/native_owner_planner.cpp',
    'apps/command-session/native_owner_campaign_scoring.cpp',
    'apps/command-session/native_owner_group_planner.cpp',
    'apps/command-session/native_owner_group_planner_internal.hpp',
    'apps/command-session/native_owner_source_lifecycle.cpp',
    'apps/command-session/native_owner_sources.cpp',
    'apps/command-session/native_owner_sources.hpp',
    'apps/command-session/native_owner_sources_internal.hpp',
    'apps/command-session/native_owner_retreat.cpp',
    'apps/command-session/native_owner_retreat.hpp',
    'apps/command-session/native_owner_retreat_state.hpp',
    'apps/command-session/native_owner_task_inputs.cpp',
    'apps/command-session/native_owner_task_inputs.hpp',
    'apps/command-session/native_state.hpp',
    'apps/command-session/native_regional_danger.cpp',
    'apps/command-session/native_wizard_state.cpp',
    'apps/command-session/native_providers.cpp',
    'apps/command-session/codec.cpp',
    'apps/command-session/runtime.cpp',
    'game/simulation/creature_rules_session.cpp',
    'game/simulation/world.cpp',
    'reconstruction/creature-ai/owner_group_task.cpp',
    'reconstruction/creature-ai/owner_group_task.hpp',
    'reconstruction/creature-ai/owner_planner.cpp',
    'reconstruction/creature-ai/owner_task_probe.cpp',
    'reconstruction/creature-ai/owner_task_lifecycle.cpp',
    'reconstruction/creature-ai/owner_task_lifecycle.hpp',
    'reconstruction/creature-ai/owner_brain_driver.cpp', 'reconstruction/creature-ai/owner_brain_driver.hpp',
    'reconstruction/creature-ai/source_controller.cpp', 'reconstruction/creature-ai/source_controller.hpp',
    'reconstruction/creature-ai/source_decision.cpp', 'reconstruction/creature-ai/source_decision.hpp',
    'reconstruction/creature-ai/source_lifecycle.cpp', 'reconstruction/creature-ai/source_lifecycle.hpp',
    'reconstruction/creature-ai/source_pending.cpp', 'reconstruction/creature-ai/source_pending.hpp',
    'reconstruction/creature-ai/owner_campaign_summon.cpp', 'reconstruction/creature-ai/owner_campaign_summon.hpp',
    'apps/command-session/native_wizard_state.hpp', 'apps/command-session/native_owner_planner.hpp',
    'tests/native-wizard-encounter-test.cpp', 'tests/native-owner-skirmish-test.cpp',
    'tests/test-kind6-journey.py', 'tools/kind6_journey.py', 'tools/test-combined-planner.py',
)


def fingerprints(sources):
    return {name: sha256((ROOT / name).read_bytes()).hexdigest() for name in sorted(sources)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--report', required=True, type=Path)
    parser.add_argument('--claims', type=Path)
    args = parser.parse_args()
    out = args.output.resolve()
    if not out.is_relative_to(ROOT / 'working') or out.exists() or args.report.exists():
        parser.error('Require fresh output under working/ and a new report')
    out.mkdir()
    install = args.original_root.resolve() / 'working/game-nocd'
    original = args.original_root.resolve() / 'tools/original-manifest.sh'
    declaration = json.loads(args.claims.read_text()) if args.claims else dict(sources={}, claims=[])
    sources = fingerprints(set(SOURCES) | declaration['sources'].keys())
    if any(sources[name] != expected for name, expected in declaration['sources'].items()):
        raise ValueError('Combined planner claim sources changed before execution')
    report = dict(schema=1, success=False, sources=sources, claims=[], commands=[], results={})

    def run(name, *argv, seconds=240):
        command = list(map(str, argv))
        report['commands'].append(command)
        result = subprocess.run(command, cwd=ROOT, text=True, capture_output=True, timeout=seconds)
        report['results'][name] = dict(stdout=result.stdout, stderr=result.stderr, code=result.returncode)
        result.check_returncode()
        return result.stdout

    try:
        before = run('original_before', original, 'verify')
        build = out / 'native'
        run('configure', 'cmake', '-S', ROOT / 'apps/native-encounter', '-B', build,
            '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=clang++', '-DCMAKE_BUILD_TYPE=Release')
        run('build', 'cmake', '--build', build, '-j2', '--target', 'native-encounter',
            'native-wizard-encounter-test', 'native-owner-skirmish-test')
        run('lineage_controls', 'python3', '-B', ROOT / 'tests/test-kind6-journey.py')
        lifecycle = json.loads(run('mixed_lifecycle', build / 'native-wizard-encounter-test',
                                   install, '--mixed-lifecycle'))
        report['mixed_lifecycle'] = lifecycle
        world_sources = json.loads(run('world_source_lifecycle', build / 'native-wizard-encounter-test',
                                       install, '--world-source-lifecycle'))
        report['world_source_lifecycle'] = world_sources
        report['world_source_reuse'] = (
            world_sources['success'] and world_sources['stale_handle_rejected']
            and world_sources['byte_identical_resume'] and lifecycle['v22_restore']
            and world_sources['pending_checkpoint'] < world_sources['death_tick']
            <= world_sources['release_tick'] < world_sources['rebirth_tick']
            and world_sources['old_task_serial'] < world_sources['new_task_serial'])
        group = json.loads(run('mixed_group_lifecycle', build / 'native-wizard-encounter-test',
                               install, '--mixed-group-lifecycle'))
        report['mixed_group_lifecycle'] = group
        report['shared_group_after_member_loss'] = (
            group['success'] and group['per_member_paths']
            and group['joined_at'] < group['pending_checkpoint'] < group['death_tick']
            and group['joined_at'] <= group['group_task_installed_at'] < group['death_tick']
            and group['first_group_task'] == group['task_at_death'] == group['continuing_group_task']
            and group['resume_ticks'] >= group['death_tick'] - group['pending_checkpoint'])
        automatic_pending = out / 'automatic-pending.snapshot'
        automatic = json.loads(run('automatic_mixed_lifecycle', build / 'native-wizard-encounter-test',
                                   install, '--automatic-mixed-lifecycle', automatic_pending))
        report['automatic_mixed_lifecycle'] = automatic
        report['automatic_merge_to_kind6'] = (
            automatic['success'] and 6 in automatic['members'] and len(automatic['members']) >= 2
            and len(set(automatic['retired_serials'])) == 2
            and automatic['kind6_serial'] > max(automatic['retired_serials'])
            and automatic['birth_tick'] < automatic['merge_checkpoint'] < automatic['merge_tick']
            <= automatic['kind6_execution_tick']
            and automatic['resumed_ticks'] == automatic['kind6_execution_tick'] - automatic['merge_checkpoint'])
        split_pending = out / 'split-pending.snapshot'
        split = json.loads(run('automatic_mixed_split', build / 'native-wizard-encounter-test',
                               install, '--automatic-mixed-split', split_pending))
        report['automatic_mixed_split'] = split
        parts = split['sources']
        report['automatic_split_to_kind6'] = (
            split['success'] and len(parts) == 2
            and sorted(member for part in parts for member in part['members']) == [1, 2, 6]
            and len({part['serial'] for part in parts}) == 2
            and all(part['serial'] > split['shared_serial'] for part in parts)
            and split['merge_tick'] < split['retirement_tick'] <= split['split_checkpoint']
            < split['split_tick'] <= min(part['execution_tick'] for part in parts)
            and split['resumed_ticks'] == max(part['execution_tick'] for part in parts)
            - split['split_checkpoint'])
        retreat_pending = out / 'retreat-pending.snapshot'
        retreat = json.loads(run('mixed_retreat', build / 'native-wizard-encounter-test',
                                 install, '--mixed-retreat', retreat_pending))
        report['mixed_retreat'] = retreat
        report['retreat_to_order'] = (
            retreat['success'] and retreat['pending_tick'] == 1
            and retreat['install_tick'] == retreat['execution_tick'] == 4
            and retreat['serial'] == 1 and retreat['orders'] == 2
            and retreat['resumed_ticks'] == 3 and retreat['destination'] == [12, 13, 7])
        guard_pending = out / 'guard-pending.snapshot'
        guard = json.loads(run('mixed_guard', build / 'native-wizard-encounter-test',
                                install, '--mixed-guard', guard_pending))
        report['mixed_guard'] = guard
        report['guard_to_order'] = (
            guard['success'] and 0 < guard['pending_tick'] < guard['install_tick']
            <= guard['execution_tick'] and guard['serial'] == 1 and guard['orders'] == 2
            and guard['resumed_ticks'] == guard['execution_tick'] - guard['pending_tick'])
        interaction_pending = out / 'interaction-pending.snapshot'
        interaction = json.loads(run('mixed_interaction', build / 'native-wizard-encounter-test',
                                     install, '--mixed-interaction', interaction_pending))
        report['mixed_interaction'] = interaction
        report['interaction_to_completion'] = (
            interaction['success'] and 0 < interaction['pending_tick'] < interaction['install_tick']
            <= interaction['order_tick'] < interaction['completion_tick'] <= interaction['clear_tick']
            < interaction['final_tick'] and interaction['serial'] == 1
            and interaction['resumed_ticks'] == interaction['final_tick'] - interaction['pending_tick'])
        bank_guard_checkpoint = out / 'bank-guard-pending.snapshot'
        bank_retreat_checkpoint = out / 'bank-retreat-pending.snapshot'
        bank = json.loads(run('mixed_general_bank', build / 'native-wizard-encounter-test', install,
                              '--mixed-general', bank_guard_checkpoint, bank_retreat_checkpoint))
        report['mixed_general_bank'] = bank
        report['general_bank_handoffs'] = (
            bank['success'] and bank['interaction_finished'] < bank['guard_pending'] < bank['guard_tick']
            <= bank['guard_orders'] < bank['damage_tick'] <= bank['guard_retired']
            < bank['retreat_pending'] < bank['retreat_tick'] <= bank['first_retreat_order']
            < bank['retreat_orders']
            and bank['interaction_serial'] < bank['guard_serial'] < bank['retreat_serial']
            and bank['guard_replay_ticks'] == bank['retreat_orders'] - bank['guard_pending']
            and bank['retreat_replay_ticks'] == bank['retreat_orders'] - bank['retreat_pending'])
        report['birth_to_kind6_movement'] = (
            lifecycle['success'] and lifecycle['v21_restore']
            and lifecycle['summon_serial'] != lifecycle['summoned_kind6_serial']
            and lifecycle['birth_tick'] < lifecycle['kind6_install_tick']
            <= lifecycle['kind6_order_tick'] <= lifecycle['kind6_move_tick']
            and lifecycle['birth_resume_ticks']
            >= lifecycle['kind6_move_tick'] - lifecycle['birth_tick'])
        run('wizard_regression', build / 'native-wizard-encounter-test', install, out / 'wizard', seconds=420)
        run('owner_regression', build / 'native-owner-skirmish-test', install, out / 'owner', seconds=420)
        cli = build / 'native-encounter'
        start = (cli, 'run-combined-planner', install, 0, 0, 32, 32, 17)
        halfway = out / 'halfway.snapshot'
        resumed = out / 'resumed.snapshot'
        continuous = out / 'continuous.snapshot'
        first = json.loads(run('combined_halfway', *start, 128, halfway))
        restored = json.loads(run('combined_resumed', cli, 'resume', halfway, 32, resumed))
        full = json.loads(run('combined_continuous', *start, 160, continuous))
        report['continuous_equals_resumed'] = full == restored and resumed.read_bytes() == continuous.read_bytes()
        report['snapshot_sha256'] = sha256(continuous.read_bytes()).hexdigest()
        report['ordinary_task_and_spell_delivery'] = (
            lifecycle['success'] and lifecycle['movement_serial'] != lifecycle['summon_serial']
            and lifecycle['summon_retired'] and lifecycle['pending_restore']
            and lifecycle['completion_restore'] and first['owner_planner']['shared_scheduler']
            and full['owner_planner']['shared_scheduler'] and full['owner_planner']['kind6_active']
            and full['wizard']['summons'] > 0 and full['wizard']['impacts'] > 0)
        grouped = (cli, 'run-combined-group-planner', install, 0, 0, 32, 32, 42)
        group_checkpoint = out / 'grouped-halfway.snapshot'
        group_resumed = out / 'grouped-resumed.snapshot'
        group_full = out / 'grouped-continuous.snapshot'
        run('grouped_halfway', *grouped, 48, group_checkpoint)
        after_restore = json.loads(run('grouped_resumed', cli, 'resume',
                                       group_checkpoint, 32, group_resumed))
        original_run = json.loads(run('grouped_continuous', *grouped, 80, group_full))
        report['grouped_continuous_equals_resumed'] = (
            original_run == after_restore and group_resumed.read_bytes() == group_full.read_bytes()
            and original_run['owner_planner']['shared_scheduler']
            and original_run['owner_planner']['kind6_active']
            and original_run['owner_planner']['group_members'] == [1, 2, 6])
        automatic_start = (cli, 'run-combined-auto-planner', install, 0, 0, 32, 32, 42)
        automatic_halfway = out / 'automatic-halfway.snapshot'
        automatic_resumed = out / 'automatic-resumed.snapshot'
        automatic_full = out / 'automatic-continuous.snapshot'
        run('automatic_halfway', *automatic_start, 48, automatic_halfway)
        after_restore = json.loads(run('automatic_resumed', cli, 'resume',
                                       automatic_halfway, 32, automatic_resumed))
        original_run = json.loads(run('automatic_continuous', *automatic_start, 80, automatic_full))
        report['automatic_continuous_equals_resumed'] = (
            original_run == after_restore and automatic_resumed.read_bytes() == automatic_full.read_bytes()
            and original_run['owner_planner']['shared_scheduler']
            and original_run['wizard']['summons'] > 0 and original_run['source_merges'] > 0
            and 'source_splits' in original_run
            and any(s['kind6_serial'] and len(s['members']) > 1 for s in original_run['ordinary_sources']))
        retreat_start = (cli, 'run-combined-retreat-planner', install, 0, 0, 32, 32, 19)
        retreat_checkpoint = out / 'retreat-cli-pending.snapshot'
        retreat_resumed = out / 'retreat-cli-resumed.snapshot'
        retreat_full = out / 'retreat-cli-continuous.snapshot'
        first = json.loads(run('retreat_cli_pending', *retreat_start, 1, retreat_checkpoint))
        restored = json.loads(run('retreat_cli_resumed', cli, 'resume',
                                  retreat_checkpoint, 3, retreat_resumed))
        full = json.loads(run('retreat_cli_continuous', *retreat_start, 4, retreat_full))
        report['retreat_cli_equals_resumed'] = (
            first['retreat'] == dict(pending=True, installations=0, orders=0, active_serial=0)
            and full['retreat'] == dict(pending=False, installations=1, orders=2, active_serial=1)
            and full['owner_planner']['shared_scheduler'] and full == restored
            and retreat_resumed.read_bytes() == retreat_full.read_bytes())
        guard_start = (cli, 'run-combined-guard-planner', install, 0, 0, 32, 32, 19)
        guard_checkpoint = out / 'guard-cli-pending.snapshot'
        guard_resumed = out / 'guard-cli-resumed.snapshot'
        guard_full = out / 'guard-cli-continuous.snapshot'
        first = json.loads(run('guard_cli_pending', *guard_start, guard['pending_tick'], guard_checkpoint))
        restored = json.loads(run('guard_cli_resumed', cli, 'resume',
                                  guard_checkpoint, guard['resumed_ticks'], guard_resumed))
        full = json.loads(run('guard_cli_continuous', *guard_start, guard['execution_tick'], guard_full))
        report['guard_cli_equals_resumed'] = (
            first['guard'] == dict(pending=True, installations=0, orders=0, active_serial=0,
                                   completed_interaction_visits=1)
            and full['guard'] == dict(pending=False, installations=1, orders=2, active_serial=1,
                                      completed_interaction_visits=1)
            and full['owner_planner']['shared_scheduler'] and full == restored
            and guard_resumed.read_bytes() == guard_full.read_bytes())
        interaction_start = (cli, 'run-combined-interaction-planner', install, 0, 0, 32, 32, 19)
        interaction_checkpoint = out / 'interaction-cli-pending.snapshot'
        interaction_resumed = out / 'interaction-cli-resumed.snapshot'
        interaction_full = out / 'interaction-cli-continuous.snapshot'
        first = json.loads(run('interaction_cli_pending', *interaction_start,
                               interaction['pending_tick'], interaction_checkpoint))
        restored = json.loads(run('interaction_cli_resumed', cli, 'resume', interaction_checkpoint,
                                  interaction['resumed_ticks'], interaction_resumed))
        full = json.loads(run('interaction_cli_continuous', *interaction_start,
                              interaction['final_tick'], interaction_full))
        report['interaction_cli_equals_resumed'] = (
            first['interaction'] == dict(pending=True, installations=0, orders=0, active_serial=0,
                                         completed=False)
            and full['interaction'] == dict(pending=False, installations=1, orders=1, active_serial=0,
                                            completed=True)
            and full['actors'][1]['position'] == interaction['target']
            and full['owner_planner']['shared_scheduler'] and full == restored
            and interaction_resumed.read_bytes() == interaction_full.read_bytes())
        bank_start = (cli, 'run-combined-general-planner', install, 0, 0, 32, 32, 19)
        bank_full = out / 'bank-continuous.snapshot'
        full = json.loads(run('general_bank_cli_continuous', *bank_start,
                              bank['retreat_orders'], bank_full))
        report['general_bank_cli_equals_resumed'] = (
            full['general'] == dict(pending=False, installations=3, orders=4,
                                    active_serial=bank['retreat_serial'], active_kind=12, completed=True)
            and full['owner_planner']['shared_scheduler'])
        for kind, checkpoint, replay_ticks, orders in (
            ('guard', bank_guard_checkpoint, bank['guard_replay_ticks'], 1),
            ('retreat', bank_retreat_checkpoint, bank['retreat_replay_ticks'], 2),
        ):
            start = json.loads(run(f'general_bank_cli_{kind}_pending', cli, 'resume', checkpoint, 0,
                                   out / f'bank-{kind}-zero.snapshot'))
            resumed = out / f'bank-{kind}-resumed.snapshot'
            restored = json.loads(run(f'general_bank_cli_{kind}_resumed', cli, 'resume',
                                      checkpoint, replay_ticks, resumed))
            report['general_bank_cli_equals_resumed'] &= (
                start['general'] == dict(pending=True, installations=orders, orders=orders,
                                         active_serial=0, active_kind=0, completed=True)
                and full == restored and resumed.read_bytes() == bank_full.read_bytes())
        report['original_unchanged'] = run('original_after', original, 'verify') == before
        report['sources_stable'] = fingerprints(sources) == sources
        report['success'] = all(report[key] for key in ('continuous_equals_resumed', 'birth_to_kind6_movement',
            'world_source_reuse', 'shared_group_after_member_loss', 'grouped_continuous_equals_resumed',
            'automatic_merge_to_kind6', 'automatic_split_to_kind6', 'automatic_continuous_equals_resumed',
            'retreat_to_order', 'retreat_cli_equals_resumed',
            'guard_to_order', 'guard_cli_equals_resumed',
            'interaction_to_completion', 'interaction_cli_equals_resumed',
            'general_bank_handoffs', 'general_bank_cli_equals_resumed',
            'ordinary_task_and_spell_delivery', 'original_unchanged', 'sources_stable'))
        if report['success']:
            report['claims'] = declaration['claims']
            report['artifacts'] = {}
            for artifact in (cli, build / 'native-wizard-encounter-test',
                             build / 'native-owner-skirmish-test', halfway, group_checkpoint,
                             automatic_halfway, automatic_pending, split_pending,
                             retreat_pending, retreat_checkpoint, guard_pending, guard_checkpoint,
                             interaction_pending, interaction_checkpoint,
                             bank_guard_checkpoint, bank_retreat_checkpoint):
                record = args.report.with_name(args.report.stem + '-' + artifact.stem + '.bin')
                payload = artifact.read_bytes()
                report['artifacts'][artifact.name] = dict(
                    record=record.as_posix(), bytes=len(payload),
                    sha256=write_report(ROOT, record, payload))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        payload = (json.dumps(report, indent=2) + '\n').encode()
        print(write_report(ROOT, args.report, payload))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
