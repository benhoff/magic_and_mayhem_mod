#!/usr/bin/env python3
"""Compare guarded hostile PE32 stages with the pinned No-CD bodies."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import platform
import shlex
import subprocess
import struct
import tarfile

from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report
from original_x86 import PE32
from rts_controls_launch import HASH

ROOT = Path(__file__).resolve().parents[1]
SOURCE_QUEUE_BEHAVIORS = ('AI.live-source-queue-admission', 'AI.live-source-maintenance')
WIZARD_CANDIDATE_BEHAVIORS = ('AI.live-kind8-candidate', 'AI.live-kind9-candidate')
WIZARD_CANDIDATE_COUNTERS = ('targets', 'probes', 'yields', 'candidates', 'misses', 'forwarded')
WIZARD_PROBE_RESULTS = tuple(
    (f'MNM_KIND{kind}_CANDIDATE', f'kind{kind}-candidate.bin', f'MNMA0{kind}01'.encode(),
     tuple(f'kind{kind}_{counter}' for counter in WIZARD_CANDIDATE_COUNTERS))
    for kind in (8, 9)
)
WINE_FIXTURES = {
    'task-execution': (
        'ai.hostile-wizard-source-execution-pe32-fixture',
        ('cases', 'wizard_singletons', 'wizard_groups', 'wizard_busy_attacks', 'wizard_spread_stops',
         'wizard_ranged_attacks', 'wizard_wrapped', 'wizard_dirty'),
        (('MNM_HOSTILE_TASK_EXECUTION', 'hostile-task-execution.bin', b'MNMATE01',
          ('applied', 'grouped', 'attacks', 'moves', 'stops', 'blocked', 'completed', 'forwarded')),),
    ),
    'owner-snapshot': (
        'ai.owner-snapshot-pe32-fixture',
        ('refresh_calls', 'swap_calls', 'expected_forwarded', 'tile_clears', 'tile_installs', 'empty_swaps'),
        (('MNM_OWNER_SNAPSHOT', 'owner-snapshot.bin', b'MNMOSN01',
          ('refreshed', 'swapped', 'forwarded', 'cleared', 'placed', 'second_route')),),
    ),
    'actor-regional-support': (
        'ai.actor-regional-support-pe32-fixture',
        ('direct', 'movement_scoring', 'nonzero', 'disconnected', 'expected_forwarded', 'descriptor_flags'),
        (('MNM_ACTOR_REGIONAL_SUPPORT', 'actor-regional-support.bin', b'MNMARS01',
          ('applied', 'ineligible', 'broad', 'narrow', 'connected', 'forwarded')),),
    ),
    'group-task-execution': (
        'ai.group-task-execution-pe32-fixture',
        ('cases', 'kind12_finished', 'kind13_finished', 'expected_forwarded', 'adjusted_moves', 'effect_rebound'),
        (('MNM_GROUP_TASK_EXECUTION', 'group-task-execution.bin', b'MNMGTE01',
          ('kind12_calls', 'kind13_calls', 'forwarded', 'kind12_moves', 'kind12_stops',
           'kind13_target_moves', 'kind13_follow_moves', 'kind13_stops')),),
    ),
    'task-valuation': (
        'ai.task-valuation-pe32-fixture',
        ('cases', 'controls', 'masked_indefinite', 'exception_status'),
        (('MNM_TASK_VALUATION', 'task-valuation.bin', b'MNMTVL01',
          ('creature', 'wizard', 'forwarded')),),
    ),
    'summon-candidate': (
        'ai.summon-candidate-pe32-fixture',
        ('cases', 'slices', 'candidates', 'expired', 'profile_errors', 'expected_forwarded'),
        (('MNM_SUMMON_CANDIDATE', 'summon-candidate.bin', b'MNMSMC01',
          ('emitted', 'exhausted', 'forwarded', 'penalties')),),
    ),
    'candidate-scoring': (
        'ai.candidate-scoring-pe32-fixture', ('cases',),
        (('MNM_CANDIDATE_SCORING', 'candidate-scoring.bin', b'MNMCSS01',
          ('score_calls', 'weight_calls')),),
    ),
    'regional-threat-support': (
        'ai.regional-classification-pe32-fixture',
        ('slices', 'threat_pending', 'support_pending', 'base_cells', 'danger_cells',
         'deduction_cells', 'commander_threat', 'commander_support', 'spell_pairs',
         'hazard_pairs', 'fallback_pairs'),
        (('MNM_REGIONAL_THREAT_SUPPORT', 'regional-threat-support.bin', b'MNMRTS01',
          ('memory_records', 'friendly_actors', 'danger_rows', 'support_rows',
           'base_rows', 'region_yields', 'forwarded')),),
    ),
    'wizard-task-execution': (
        'ai.wizard-actor-execution-pe32-fixture',
        ('cases', 'cure_finished', 'sphere_finished', 'cure_casts', 'sphere_casts', 'orders',
         'composed_cases', 'rebound', 'erased_health', 'actor_finished', 'actor_casts',
         'after_mana', 'spell79_dead_position', 'spell79_refreshes', 'spell79_moves',
         'spell79_move_rebinds', 'spell79_move_flags', 'expected_forwarded'),
        (('MNM_WIZARD_TASK_EXECUTION', 'wizard-task-execution.bin', b'MNMWTE01',
          ('native_cure', 'native_sphere', 'forwarded', 'native_finished', 'native_mana',
           'native_cure_casts', 'native_sphere_casts', 'native_orders')),
         ('MNM_SPELL_READINESS', 'spell-readiness.bin', b'MNMASR01',
          ('readiness_calls', 'readiness_forwarded', 'max_cost', 'inventory_scans',
           'readiness_ready', 'production_scans', 'calculated_wait', 'unavailable'))),
    ),
    'general-queue-candidates': (
        'ai.general-queue-candidates-pe32-fixture',
        ('cases', 'accepted', 'completed', 'observations', 'defaults', 'grown'),
        (('MNM_GENERAL_QUEUE_CANDIDATES', 'general-queue-candidates.bin', b'MNMGQC01',
          ('kind5_checked', 'kind5_published', 'kind12_ranked', 'kind12_built', 'kind14_probes',
           'kind14_yielded', 'kind14_missed', 'kind14_built', 'forwarded', 'kind5_refunded',
           'kind12_probes', 'kind12_yielded', 'kind12_missed')),),
    ),
    'wizard-candidate-features': (
        'ai.wizard-candidate-features-pe32-fixture',
        ('cases', 'slices', 'kind8_completed', 'kind9_completed', 'observations', 'defaults',
         'grown', 'long_lifetimes', 'composed'),
        WIZARD_PROBE_RESULTS + tuple(
            (f'MNM_KIND{kind}_FEATURES', f'kind{kind}-features.bin', f'MNMWF{kind}01'.encode(),
             (f'kind{kind}_built', f'kind{kind}_feature_forwarded'))
            for kind in (8, 9)
        ),
    ),
    'wizard-spell-availability': (
        'ai.cross-owner-wait-pe32-fixture',
        ('cases', 'composed', 'unknown', 'ready', 'finite', 'infinite', 'negative',
         'cross_wait_cases', 'cross_wait_ready', 'cross_wait_finite', 'cross_wait_never', 'cross_wait_negative'),
        (('MNM_WIZARD_SPELL_AVAILABILITY', 'wizard-spell-availability.bin', b'MNMWAV01',
          ('availability_calls', 'availability_forwarded', 'known', 'observed_waits')),
         ('MNM_SPELL_READINESS', 'spell-readiness.bin', b'MNMASR01',
          ('readiness_calls', 'readiness_forwarded', 'max_cost', 'inventory_scans',
           'readiness_ready', 'production_scans', 'calculated_wait', 'unavailable'))),
    ),
    'general-queue-evaluator': (
        'ai.general-queue-evaluator-pe32-fixture',
        ('cases', 'slices', 'completed', 'retained_specialized'),
        (('MNM_GENERAL_QUEUE_EVALUATOR', 'general-queue-evaluator.bin', b'MNMGQE01',
          ('applied', 'forwarded', 'kind5_prepared', 'kind12_prepared', 'kind14_prepared',
           'yielded', 'installed')),),
    ),
    'friendly-source-proposals': (
        'ai.friendly-source-proposals-pe32-fixture',
        ('cases', 'slices', 'composed_cases', 'committed_splits', 'committed_merges', 'allocation_refusals'),
        (('MNM_FRIENDLY_SOURCE_PROPOSALS', 'friendly-source-proposals.bin', b'MNMFSP01',
          ('shortlists', 'matches', 'draws', 'split_proposals', 'proposal_leaves',
           'combined', 'proposal_forwarded', 'out_of_memory')),
         ('MNM_ENEMY_TASK_SELECTION', 'enemy-task-selection.bin', b'MNMATS01',
          ('selector_applied', 'selector_forwarded', 'selector_candidates',
           'selector_saved_slices', 'selector_completed_sweeps'))),
    ),
    'friendly-source-formation': (
        'ai.friendly-source-formation-pe32-fixture',
        ('cases', 'formed', 'composed_cases', 'allocation_refusals'),
        (('MNM_FRIENDLY_SOURCE_FORMATION', 'friendly-source-formation.bin', b'MNMFSM01',
          ('formation_native', 'formation_forwarded', 'blocked', 'draws', 'leaves', 'new_groups',
           'joined_groups', 'recipient_transfers', 'registered', 'out_of_memory')),
         ('MNM_SOURCE_QUEUE_ADMISSION', 'admission.bin', b'MNMSQA01',
          ('admission_native', 'admission_forwarded', 'general_pushes', 'wizard_pushes', 'other_pushes'))),
    ),
    'grouped-selector': (
        'ai.grouped-selector-pe32-fixture',
        ('cases', 'direct_slices', 'split_slices', 'merge_slices'),
        (('MNM_ENEMY_TASK_SELECTION', 'enemy-task-selection.bin', b'MNMATS01',
          ('applied', 'forwarded', 'candidates', 'saved_slices', 'completed_sweeps')),),
    ),
    'wizard-probed-candidates': (
        'ai.wizard-probed-candidates-pe32-fixture',
        ('cases', 'slices', 'kind8_completed', 'kind9_completed'),
        WIZARD_PROBE_RESULTS,
    ),
    'source-queue': (
        'ai.source-queue-pe32-fixture',
        ('cases', 'admission_calls', 'maintenance_calls'),
        (('MNM_SOURCE_QUEUE_ADMISSION', 'admission.bin', b'MNMSQA01',
          ('admission_native', 'admission_forwarded', 'general_pushes', 'wizard_pushes', 'other_pushes')),
         ('MNM_SOURCE_MAINTENANCE', 'maintenance.bin', b'MNMSQM01',
          ('maintenance_native', 'maintenance_forwarded', 'maintained', 'removed'))),
    ),
    'friendly-source-commit': (
        'ai.friendly-source-commit-pe32-fixture',
        ('cases', 'completed', 'released', 'training_releases'),
        (('MNM_FRIENDLY_SOURCE_COMMIT', 'friendly-commit.bin', b'MNMFSC01',
          ('splits', 'merges', 'forwarded', 'native_retired', 'moved', 'groups', 'out_of_memory')),),
    ),
}
STAGES = {
    'owner-snapshot': (
        'AI.live-owner-snapshot',
        'Paired owner snapshot refresh and swap with original actor iteration and supplied occupancy endpoints',
    ),
    'actor-regional-support': (
        'AI.live-actor-regional-support',
        'Paired per-actor regional support and original movement scoring with original connectivity and distance',
    ),
    'group-task-execution': (
        'AI.live-group-task-execution',
        'Paired original kind 12 and 13 execution with original iterators, owner checks and geometry and supplied powers and commands',
    ),
    'task-valuation': (
        'AI.live-task-valuation',
        'Paired original task credit valuation with packed catalogs, stock profile accessors and x87 controls',
    ),
    'summon-candidate': (
        'AI.live-summon-candidate',
        'Paired original kind 15 summon callbacks with supplied actor lifetime, profile and score endpoints',
    ),
    'candidate-scoring': (
        'AI.live-candidate-scoring',
        'Paired original score and owner weighting with real commander lookup and packed task inputs',
    ),
    'regional-threat-support': (
        ('AI.live-regional-threat-support', 'AI.live-regional-classification'),
        'Paired original spell and hazard classifiers and regional producers with pinned engine topology and publication',
    ),
    'wizard-task-execution': (
        ('AI.live-wizard-task-execution', 'AI.live-wizard-actor-execution'),
        'Actor-target and Magic Sphere execution in paired original and PE32 callbacks with supplied command endpoints',
    ),
    'general-queue-candidates': (
        'AI.live-general-queue-candidates',
        'Paired original kind 5, 12 and 14 candidate blocks with supplied world and model inputs',
    ),
    'wizard-candidate-features': (
        'AI.live-wizard-candidate-features',
        'Isolated i386 kind 8 and kind 9 feature tails with original iterator, vector and scoring services',
    ),
    'wizard-spell-availability': (
        ('AI.live-wizard-spell-availability', 'AI.live-cross-owner-spell-wait'),
        'Paired original cross-owner wait arithmetic and composed observation, traversal, readiness and signed wait reduction',
    ),
    'general-queue-evaluator': (
        'AI.live-general-queue-evaluator',
        'Isolated i386 0x421f70 routing, budget continuation and first-candidate installation with original queue cleanup',
    ),
    'friendly-source-proposals': (
        'AI.live-friendly-source-proposals',
        'Original 0x423590 split and merge generation, temporary tree assembly and count-mode continuation',
    ),
    'friendly-source-formation': (
        'AI.live-friendly-source-formation',
        'Isolated i386 0x416590 formation, vector growth, recipient transfer and source admission',
    ),
    'grouped-selector': (
        'AI.live-grouped-enemy-task-selection',
        'Isolated i386 0x4284e0 grouped and biased selection, previous-task filters and original source traversal',
    ),
    'wizard-probed-candidates': (
        WIZARD_CANDIDATE_BEHAVIORS,
        'Isolated i386 candidate bodies 0x434500 and 0x4369d0 with original regional search and feature suffixes',
    ),
    'friendly-source-commit': ('AI.live-friendly-source-commit',
                               'Isolated i386 0x423590 with original winning-proposal gates and split and merge commit branches'),
    'source-queue': (SOURCE_QUEUE_BEHAVIORS,
                     'Isolated i386 source admission and maintenance with original traversal, deque growth, pruning and destruction'),
    'kind13-candidate': ('AI.live-kind13-candidate',
                         'Isolated i386 kind 13 target selection, probes, feature order and candidate continuation through original 0x43b4c0'),
    'spell-readiness': ('AI.live-spell-readiness',
                        'Isolated i386 spell mana, ordered inventory, production and shared pool cursors through original 0x51e530'),
    'task-target-refresh': ('AI.live-task-target-refresh',
                            'Isolated i386 task-owned target resolution, source cursors and center through original 0x407c10'),
    'owner-scheduler': (('AI.live-owner-scheduler', 'HOST.primary-owner-count-slice', 'HOST.primary-owner-count-cache'),
                        'Isolated i386 count-mode owner scheduling through both original brain families and their queue continuations, including one-shot and repeated cached native programs and refusal'),
    'creature-memory': ('AI.live-creature-memory',
                        'Isolated i386 creature-memory cache, sightings and matching through the original owner update'),
    'task-retirement': ('AI.live-hostile-task-retirement',
                        'Isolated i386 task-map retirement with original progress, expiry dispatch and cleanup continuations'),
    'task-execution': ('AI.live-hostile-task-execution',
                       'Paired original kind 6 melee and wizard-source execution with original refresh, danger, traversal and distance and supplied command endpoints'),
    'initial-groups': ('AI.live-hostile-initial-groups',
                       'Isolated i386 cache-miss root and singleton construction with original clone ownership'),
    'task-install': ('AI.live-hostile-task-install',
                     'Isolated i386 direct-root installation with original map and evaluator factories'),
    'target-probes': ('AI.live-hostile-target-probes',
                      'Isolated i386 kind 6 target and probe loop with original regional search'),
    'task-replacement': ('AI.live-hostile-task-replacement',
                         'Isolated i386 direct-root decision with original progress and power services'),
    'winner-save': ('AI.live-hostile-winner-save',
                     'Isolated i386 kind 6 winner-save vtable comparison with a supplied allocator'),
    'features': ('AI.live-hostile-features',
                 'Isolated i386 comparison of the 67-feature prefix with original iterator, allocation, danger, mana and income helpers and a supplied spell-wait endpoint'),
    'candidate': ('AI.live-hostile-candidate',
                  'Isolated i386 candidate completion and fallback with supplied inference and allocator'),
    'preparation': ('AI.live-hostile-preparation',
                    'Isolated i386 preparation and fallback with supplied special-cell, distress and memory group services'),
    'grouping': ('AI.live-hostile-grouping',
                 'Isolated i386 full builder and clone with guarded cache-miss merging, supplied allocator and reachability'),
}


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def wine_fixture(run, stage, output, prefix, executable, expected, sources, host_score=False):
    _, fields, results = WINE_FIXTURES[stage]
    dll = Path(run('wine-release', ['python3', '-B', 'tools/build-rts-controls.py',
                                   '--output', output]).strip())
    build = json.loads((output / 'manifest.json').read_bytes())
    for name, value in build['sources'].items():
        if digest(ROOT / name) != value or (name in sources and sources[name] != value):
            raise ValueError('Release DLL dependency changed during compilation: ' + name)
        sources[name] = value
    if digest(dll) != build['sha256']:
        raise ValueError('Unexpected release DLL SHA-256')
    definition = output / 'fixture-kernel32.def'
    imports = {'VirtualAlloc': 16, 'VirtualProtect': 16, 'GetFileSize': 8, 'LoadLibraryA': 4,
               'FreeLibrary': 4, 'GetModuleHandleA': 4, 'GetProcessHeap': 0, 'HeapAlloc': 12,
               'HeapFree': 12, 'GetEnvironmentVariableA': 12, 'GetLastError': 0, 'SetLastError': 4,
               'GetCurrentProcess': 0, 'FlushInstructionCache': 12, 'CreateFileA': 28,
               'ReadFile': 20, 'WriteFile': 20, 'CloseHandle': 4, 'ExitProcess': 4}
    if stage == 'summon-candidate':
        imports.update(QueryPerformanceCounter=4, QueryPerformanceFrequency=4,
                       CreateFileMappingA=24, MapViewOfFile=20, UnmapViewOfFile=4, SetFilePointer=16)
    definition.write_text('LIBRARY KERNEL32.dll\nEXPORTS\n'
                          + ''.join(f'{key}@{size}\n' for key, size in imports.items()))
    library, obj, program = (output / name for name in ('fixture-kernel32.lib', 'fixture.obj', 'fixture.exe'))
    run('wine-imports', ['llvm-dlltool', '-m', 'i386', '-k', '-d', definition, '-l', library])
    run('wine-build', ['clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding',
                       '-fno-builtin', '-fno-stack-protector', '-mno-sse', '-mno-mmx', '-Wall', '-Wextra',
                       '-Werror', '-Wno-unused-function', '-DMNM_SOURCE_WINE', '-c',
                       f'tests/hostile-{stage}-pe32-test.c', '-o', obj])
    run('wine-link', ['lld-link', '/machine:x86', '/entry:start', '/subsystem:console',
                      '/base:0x400000', '/dynamicbase:no', '/include:_original_reservation',
                      '/nodefaultlib', '/safeseh:no', '/timestamp:0', f'/out:{program}', obj, library])
    script = output / 'wine.sh'
    options = {
        'WINEPREFIX': str(prefix), 'WINEDEBUG': '-all',
        'MNM_ORIGINAL_IMAGE': 'Z:' + str(executable).replace('/', chr(92)),
        'MNM_RTS_CONTROLS_ACTIVE': '1',
    }
    for option, filename, _, _ in results:
        options[option + '_ACTIVE'] = '1'
        options[option + '_RESULT'] = filename
    def execute():
        script.write_text('cd ' + shlex.quote(str(output)) + ' || exit 2\nunset DISPLAY WAYLAND_DISPLAY\n'
                          + ''.join('export ' + shlex.quote(f'{key}={value}') + '\n'
                                    for key, value in options.items())
                          + 'code=0\ntimeout 60 wine ./fixture.exe > wine-guest.log 2>&1 || code=$?\n'
                            'wineserver -k || true\nwineserver -w\ncat wine-guest.log\nexit "$code"\n')
        command = ['/bin/sh', script]
        if platform.machine() == 'aarch64':
            # The host-score campaign route needs Wine and the native worker
            # to share the same kernel's channel mapping.
            use_vm = True
            if host_score:
                import shutil
                wine = shutil.which('wine')
                if wine is None:
                    raise ValueError('Wine is unavailable for the host-score comparison')
                wine_image = run('wine-runtime-architecture', ['file', '-L', '-b', wine])
                use_vm = 'ARM aarch64' not in wine_image
            if use_vm:
                command = ['muvm', '--', *command]
        run('wine-execute', command)
    score_result = {}
    if host_score:
        from summon_score_launch import FILE, SIZE, stage as stage_score, supervise, authorize
        score_metadata = dict(source_sha256=HASH, origin='menu_action_bridge', resident_world=True,
                              native_render=True, rts_controls_mode='1')
        options.update(MNM_SUMMON_SCORE_HOST='1', MNM_SUMMON_CANDIDATE='1')
        score_metadata.update(stage_score(output, score_metadata, options))
        with supervise(output, score_metadata, options):
            authorize(output, score_metadata, options)
            execute()
        wire = struct.unpack(f'<{SIZE // 4}I', (output / FILE).read_bytes())
        requests, replies = wire[4:6]
        applied, timed_out, refused, disagreed, species = wire[16:]
        score_result = dict(requests=requests, replies=replies, applied=applied, timed_out=timed_out,
                            refused=refused, disagreed=disagreed, last_applied_species=species,
                            worker_sha256=score_metadata.get('summon_score_host'))
        if not applied or refused or disagreed or applied + timed_out != requests:
            raise ValueError(f'Host score failed the released summon fixture: {score_result}')
    else:
        execute()
    values = struct.unpack(f'<{len(fields)}I', (output / 'compared.bin').read_bytes())
    result = dict(zip(fields, values))
    for _, filename, signature, keys in results:
        magic, *counters = struct.unpack(f'<8s{len(keys)}I', (output / filename).read_bytes())
        if magic != signature:
            raise ValueError('Incorrect Wine fixture counter signature: ' + filename)
        result.update(zip(keys, counters))
    if stage == 'wizard-task-execution' and result['forwarded'] != result['expected_forwarded']:
        raise ValueError('Wine wizard task forwarding disagrees with the fixture guard schedule')
    if result != expected:
        raise ValueError(f'Wine release counters disagree with isolated comparison: {result}')
    return {'result': result, 'dll_sha256': build['sha256'], 'fixture_sha256': digest(program),
            **({'host_score': score_result} if host_score else {})}


def wine_fixture_bundle(stage, output, report_path):
    path = report_path.with_suffix('.tar.gz')
    payload = io.BytesIO()
    members = ('MnmRtsControls.dll', 'manifest.json', 'fixture.exe', 'fixture-kernel32.def',
               'wine.sh', 'wine-execute.log', 'wine-guest.log', 'compared.bin',
               'original-before.log', 'original-after.log', 'difference.bin', 'summon-score-v1.bin',
               'mnm-summon-score-worker',
               *(filename for _, filename, _, _ in WINE_FIXTURES[stage][2]))
    with tarfile.open(fileobj=payload, mode='w:gz') as archive:
        for name in members:
            if (output / name).is_file():
                archive.add(output / name, arcname=name, recursive=False)
    raw = payload.getvalue()
    write_report(ROOT, path, raw)
    return {'record': str(path.relative_to(ROOT)), 'sha256': hashlib.sha256(raw).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--report', required=True, type=Path)
    parser.add_argument('--wine-prefix', type=Path, help='Owned initialized Wine prefix for a supported release comparison')
    choice = parser.add_mutually_exclusive_group()
    choice.add_argument('--preparation', action='store_true',
                        help='Compare the kind 6 preparation slot instead of candidate completion')
    choice.add_argument('--grouping', action='store_true',
                        help='Compare the kind 6 hostile cache-miss grouping detour')
    choice.add_argument('--features', action='store_true',
                        help='Compare the hostile candidate model prefix')
    choice.add_argument('--winner-save', action='store_true',
                        help='Compare the kind 6 winner-save vtable slot')
    choice.add_argument('--task-replacement', action='store_true',
                        help='Compare the direct-root active-task replacement gate')
    choice.add_argument('--target-probes', action='store_true',
                        help='Compare kind 6 target enumeration and count-budgeted probes')
    choice.add_argument('--task-install', action='store_true',
                        help='Compare the direct-root chosen-task installer')
    choice.add_argument('--initial-groups', action='store_true',
                        help='Compare initial hostile-memory cache construction')
    choice.add_argument('--task-execution', action='store_true',
                        help='Compare ordinary-melee hostile active task execution')
    choice.add_argument('--task-retirement', action='store_true',
                        help='Compare the active task retirement decisions and cleanup dispatch')
    choice.add_argument('--creature-memory', action='store_true',
                        help='Compare both cache banks and the original mode 1/2 creature-memory lifecycle')
    choice.add_argument('--owner-scheduler', action='store_true',
                        help='Compare independent budgets, queues and resume order in the count-mode scheduler')
    choice.add_argument('--task-target-refresh', action='store_true',
                        help='Compare installed-task sighting resolution and centering')
    choice.add_argument('--spell-readiness', action='store_true',
                        help='Compare spell-mana readiness and actor-pool traversal')
    choice.add_argument('--kind13-candidate', action='store_true',
                        help='Compare kind 13 target selection, search budget and candidate assembly')
    choice.add_argument('--source-queue', action='store_true',
                        help='Compare source queue admission followed by source maintenance')
    choice.add_argument('--friendly-source-commit', action='store_true',
                        help='Compare accepted friendly split and merge commits inside the original planner')
    choice.add_argument('--wizard-probed-candidates', action='store_true',
                        help='Compare kind 8 cell and kind 9 world-effect probing')
    choice.add_argument('--grouped-selector', action='store_true',
                        help='Compare direct, grouped split and biased merge selection')
    choice.add_argument('--friendly-source-formation', action='store_true',
                        help='Compare leaf and group formation with original and native queue admission')
    choice.add_argument('--friendly-source-proposals', action='store_true',
                        help='Compare proposal generation and optional native selector composition')
    choice.add_argument('--general-queue-evaluator', action='store_true',
                        help='Compare the general queue evaluator and its original queue cleanup')
    choice.add_argument('--wizard-spell-availability', action='store_true',
                        help='Compare peer spell knowledge and wait reduction with optional native readiness')
    choice.add_argument('--wizard-candidate-features', action='store_true',
                        help='Compare both wizard feature tails with optional native probe composition')
    choice.add_argument('--general-queue-candidates', action='store_true',
                        help='Compare the kind 5, 12 and 14 general-queue candidate blocks')
    choice.add_argument('--wizard-task-execution', action='store_true',
                        help='Compare actor-target and Magic Sphere execution with native readiness composition')
    choice.add_argument('--regional-threat-support', action='store_true',
                        help='Compare both regional threat and friendly support producers')
    choice.add_argument('--candidate-scoring', action='store_true',
                        help='Compare shared candidate scoring and owner weighting')
    choice.add_argument('--summon-candidate', action='store_true',
                        help='Compare kind 15 summon candidate enumeration and scoring')
    choice.add_argument('--task-valuation', action='store_true',
                        help='Compare task contribution valuation and its packed profile lookups')
    choice.add_argument('--group-task-execution', action='store_true',
                        help='Compare installed kind 12 and 13 execution and order selection')
    choice.add_argument('--owner-snapshot', action='store_true',
                        help='Compare owner snapshot refresh, swap and occupancy command order')
    choice.add_argument('--actor-regional-support', action='store_true',
                        help='Compare per-actor regional support and its movement-scoring caller')
    parser.add_argument('--summon-score-host', action='store_true',
                        help='Exercise the host handoff in the released summon candidate fixture')
    args = parser.parse_args()
    stage = next((name for name in ('owner-snapshot', 'actor-regional-support', 'group-task-execution', 'task-valuation', 'summon-candidate', 'candidate-scoring', 'regional-threat-support', 'wizard-task-execution', 'general-queue-candidates', 'wizard-candidate-features', 'wizard-spell-availability', 'general-queue-evaluator', 'friendly-source-proposals', 'friendly-source-formation', 'grouped-selector', 'wizard-probed-candidates', 'friendly-source-commit', 'source-queue', 'kind13-candidate', 'spell-readiness', 'task-target-refresh', 'owner-scheduler', 'creature-memory', 'task-retirement', 'task-execution', 'initial-groups', 'task-install', 'target-probes', 'task-replacement', 'winner-save', 'features', 'grouping', 'preparation') if getattr(args, name.replace('-', '_'))),
                 'candidate')
    prefix = args.wine_prefix.resolve() if args.wine_prefix else None
    if prefix and (stage not in WINE_FIXTURES or not prefix.is_relative_to(ROOT / 'working')
                   or not (prefix / 'system.reg').is_file()):
        parser.error('Release comparison requires a supported stage and an owned, initialized working/ prefix')
    if args.summon_score_host and (stage != 'summon-candidate' or not prefix):
        parser.error('Host score comparison requires --summon-candidate and --wine-prefix')
    behavior_ids, scope = STAGES[stage]
    ids = (behavior_ids,) if isinstance(behavior_ids, str) else behavior_ids
    output = args.output.resolve()
    report_path = (ROOT / args.report).resolve()
    if (output.exists() or not output.is_relative_to(ROOT / 'working')
            or report_path.exists() or (prefix and report_path.with_suffix('.tar.gz').exists())):
        parser.error('Use fresh owned output and report paths')
    register = json.loads((ROOT / 'research/runtime/coverage/register.json').read_bytes())
    if args.summon_score_host:
        ids += ('AI.host-summon-score',)
    behaviors = [next(row for row in register['behaviors'] if row['id'] == bid) for bid in ids]
    builds = {row['id']: row for row in register['builds']}
    scenario = next(row for row in register['scenarios'] if row['id'] == WINE_FIXTURES[stage][0]) if prefix else None
    names = set().union(*(required_sources(row) for row in behaviors))
    if scenario:
        names.update(scenario['tests'])
    host_scenario = next(row for row in register['scenarios']
                         if row['id'] == 'ai.summon-score-host-wine-fixture') if args.summon_score_host else None
    if host_scenario:
        names.update(host_scenario['tests'])
    if stage == 'summon-candidate':
        names.update(('runtime/rts-controls/summon_score_guest.h', 'protocols/include/mnm/summon_score_v1.h'))
    if args.summon_score_host:
        names.update(('tools/summon_score_launch.py', 'tools/summon-score-worker.cpp',
                      'tools/primary_ai_launch.py', 'reconstruction/creature-ai/owner_campaign_summon_score.hpp'))
    sources = {path: digest(ROOT / path) for path in sorted(names)}
    report = dict(success=False, sources=sources, original_sha256=HASH, commands=[],
                  claims=[dict(behavior=row['id'], scenarios={},
                               contract_sha256=behavior_contract(row, builds)) for row in behaviors],
                  scope=scope)
    output.mkdir()

    def run(label, command):
        command = [str(arg) for arg in command]
        report['commands'].append(command)
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
        (output / (label + '.log')).write_text(result.stdout + result.stderr)
        if result.returncode:
            raise ValueError(f'{label} exited {result.returncode}: ' + (result.stdout + result.stderr)[-2000:])
        return result.stdout

    original_root = args.original_root.resolve()
    manifest = original_root / 'tools/original-manifest.sh'
    executable = original_root / 'original/Arcane_Nocd/Chaos.exe'
    try:
        run('original-before', [manifest, 'verify'])
        image = PE32(executable.read_bytes())
        if image.sha256 != HASH:
            raise ValueError('Unsupported original image')
        if stage == 'task-execution':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex()
                for address, size in ((0x5c5980, 4), (0x432900, 12), (0x432af3, 21), (0x432c5f, 12),
                                      (0x432e8f, 12), (0x432ed4, 12), (0x40e290, 12), (0x40e8a0, 12))
            }
        if stage == 'owner-snapshot':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex()
                for address, size in ((0x428e40, 9), (0x428f80, 8), (0x52a670, 10),
                                      (0x428fa2, 5), (0x428ffc, 5), (0x429256, 5),
                                      (0x5093e0, 8), (0x509230, 8))
            }
        if stage == 'actor-regional-support':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex()
                for address, size in ((0x529e40, 8), (0x41dbbb, 5), (0x52a11a, 5),
                                      (0x542810, 7), (0x40a6b0, 9), (0x59bee0, 11))
            }
            report['original_support_constants'] = image.read(0x5c72a0, 16).hex()
        if stage == 'group-task-execution':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex()
                for address, size in ((0x43b290, 12), (0x43c3c0, 12), (0x5c5a28, 4), (0x5c5a44, 4),
                                      (0x52a430, 12), (0x419920, 8), (0x50fd50, 10), (0x50fef0, 10))
            }
        if stage == 'task-valuation':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex()
                for address, size in ((0x416d80, 6), (0x416d86, 11), (0x505bf0, 12),
                                      (0x505c50, 15), (0x59bee0, 11))
            }
            report['original_valuation_constants'] = image.read(0x5c53dc, 20).hex()
        if stage == 'summon-candidate':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex()
                for address, size in ((0x4422a0, 12), (0x4422df, 6), (0x442606, 23), (0x44262d, 22))
            }
            report['original_scoring_constants'] = image.read(0x5c5b90, 36).hex()
        if stage == 'candidate-scoring':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex()
                for address, size in ((0x414ff0, 7), (0x40edb0, 9))
            }
        if stage == 'regional-threat-support':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, 6).hex()
                for address in (0x41a060, 0x41d270, 0x41a0ea, 0x41d2be, 0x41f6a0, 0x4202e0, 0x420e20)
            }
            report['original_effect_dispatch'] = {
                'handlers': image.read(0x41f948, 20).hex(),
                'selectors': image.read(0x41f95c, 28).hex(),
            }
        if stage == 'wizard-spell-availability':
            report['original_entry_anchors'] = {
                '0x40a950': image.read(0x40a950, 8).hex(),
                '0x40a9ff': image.read(0x40a9ff, 5).hex(),
                '0x51e6c0': image.read(0x51e6c0, 7).hex(),
            }
        if stage == 'wizard-task-execution':
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex()
                for address, size in ((0x4466f0, 6), (0x45d2b0, 6), (0x44f9d0, 6),
                                      (0x450780, 6), (0x44c560, 6), (0x4500c0, 6),
                                      (0x450ee0, 6), (0x45bb60, 6), (0x44ae70, 5))
            }
            report['spell79_followup_bytes'] = image.read(0x44c659, 0x26).hex()
        if stage == 'general-queue-candidates':
            addresses = {0x440960: 6, 0x440a4c: 6, 0x441360: 8, 0x441436: 6,
                         0x43a000: 6, 0x43a5e1: 6, 0x43ad12: 8, 0x43aefc: 5,
                         0x43c800: 6, 0x43cdbb: 8, 0x43cf75: 6}
            report['original_entry_anchors'] = {
                hex(address): image.read(address, size).hex() for address, size in addresses.items()
            }
        (output / 'original.S').write_text(
            '.section .rodata\n.global original_bytes\noriginal_bytes:\n.incbin '
            + json.dumps(str(executable)) + '\n')
        sections = ',\n'.join('{' + f"{s['address']},{s['offset']},{s['stored']}" + '}'
                              for s in image.sections if s['stored'])
        (output / 'hostile-original-image.h').write_text(
            f'#define ORIGINAL_BASE {image.base}\n#define ORIGINAL_LENGTH {image.length}\n'
            'extern const unsigned char original_bytes[];\n'
            'static const struct {unsigned address, offset, size;} original_sections[] = {\n'
            + sections + '\n};\n')
        binary = output / stage
        report['compiler'] = run('compiler', ['clang', '--version']).splitlines()[0]
        extra = []
        if stage == 'owner-scheduler':
            model = output / 'owner-count-program.o'
            run('build-owner-count-program', [
                'clang++', '--target=i386-linux-gnu', '-std=c++17', '-O2',
                '-ffreestanding', '-fno-pie', '-mno-sse', '-mno-mmx',
                '-Wall', '-Wextra', '-Werror', '-c',
                'tests/owner-count-program-pe32.cpp', '-o', model,
            ])
            extra.append(model)
        run('build', ['clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra',
                      '-Werror', '-Wno-unused-function', '-mno-sse', '-mno-mmx', '-ffreestanding',
                      '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static',
                      '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000', '-I', output,
                      f'tests/hostile-{stage}-pe32-test.c', output / 'original.S', *extra, '-o', binary])
        report['binary_sha256'] = digest(binary)
        if platform.machine() == 'aarch64':
            log = output / 'guest.log'
            script = output / 'guest.sh'
            script.write_text('exec > ' + shlex.quote(str(log)) + ' 2>&1\nexec '
                              + shlex.join(['FEXInterpreter', str(binary)]) + '\n')
            try:
                run('execute', ['muvm', '--', '/bin/sh', script])
            except ValueError as error:
                if log.exists():
                    raise ValueError(str(error) + '\n' + log.read_text()[-2000:]) from error
                raise
            result = log.read_text()
        else:
            result = run('execute', [binary])
        report['comparison'] = json.loads(result)
        if prefix:
            report['wine_release'] = wine_fixture(run, stage, output, prefix, executable, report['comparison'], sources,
                                                  args.summon_score_host)
            for claim in report['claims']:
                relevant = host_scenario if claim['behavior'] == 'AI.host-summon-score' else scenario
                claim['scenarios'][relevant['id']] = scenario_contract(relevant)
        report['success'] = True
    except (OSError, ValueError, struct.error, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        try:
            run('original-after', [manifest, 'verify'])
            report['original_unchanged'] = digest(executable) == HASH
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            report['original_unchanged'] = False
            report['original_error'] = str(error)
        report['sources_stable'] = all(digest(ROOT / path) == value for path, value in sources.items())
        report['success'] &= report['original_unchanged'] and report['sources_stable']
        if prefix:
            report['artifact_bundle'] = wine_fixture_bundle(stage, output, report_path)
        write_report(ROOT, report_path, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({k: report[k] for k in ('success', 'comparison', 'wine_release', 'error') if k in report}))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
