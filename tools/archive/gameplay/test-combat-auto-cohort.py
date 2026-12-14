#!/usr/bin/env python3
"""Exercise automatic Attack admission, lifetime fences, and the route channels."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess

from combat_approach_launch import (AUTOMATIC, AUTO_ENV, GROUP_ENV, HANDOFF_ENV, LARGE_AUTOMATIC, PUBLIC_DEFAULT_ENV,
                                    SLOT_ENV, authorize, check_mode, selection, stage, supervise)
from combat_trace_launch import authorize as authorize_trace
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'NP.combat-auto-cohort'
SCENARIO = 'combat.auto-cohort-controls'


def require(condition, message):
    if not condition:
        raise ValueError(message)


def module(kind):
    spec = importlib.util.spec_from_file_location(kind, ROOT/f'tools/test-combat-{kind}-session.py')
    implementation = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(implementation)
    return implementation


def controls(out, parent):
    for invalid in ({AUTO_ENV: ''}, {AUTO_ENV: '2'}, {AUTO_ENV: 'large', SLOT_ENV: '11'},
                    {AUTO_ENV: '1', SLOT_ENV: '11'}, {AUTO_ENV: '1', GROUP_ENV: '9,11'}):
        try:
            selection(invalid)
        except ValueError:
            continue
        raise ValueError('Invalid automatic selection accepted')
    defaults = {HANDOFF_ENV: '2'}
    authorize(out, {}, defaults)
    require(not defaults and selection({AUTO_ENV: '0'}) is None, 'Raw automatic activation survived')
    metadata = dict(origin='menu_action_bridge', resident_world=True, rts_controls=True,
                    original_gameplay=False, native_render=True, native_draw=True, campaign_observe=True,
                    combat_trace=True, crowd_navigation=True, crowd_yield=True, crowd_hold_move=True)
    check_mode(metadata, AUTOMATIC)
    public = {PUBLIC_DEFAULT_ENV: '1'}
    require(selection(public, metadata) == LARGE_AUTOMATIC, 'Eligible public profile did not select V4')
    require(selection(dict(public, **{AUTO_ENV: '1'}), metadata) == AUTOMATIC, 'Explicit V3 was ignored')
    require(selection({}, metadata) is None, 'Private launch inherited the public default')
    require(selection(dict(public, **{AUTO_ENV: '0'}), metadata) is None, 'Explicit opt-out was ignored')
    require(selection(dict(public, **{SLOT_ENV: '11'}), metadata) == 11, 'Single slot lost precedence')
    require(selection(dict(public, **{GROUP_ENV: '9,11'}), metadata) == (9,11), 'Manual group lost precedence')
    for field,value in (('origin','menu_observation_only'), ('resident_world',False),
                        ('rts_controls',False), ('crowd_navigation',False),
                        ('navigation_performance',True)):
        require(selection(public, dict(metadata, **{field:value})) is None, 'Public default escaped '+field)
    for flag in ('MNM_ENGINE_CADENCE_TRACE', 'MNM_CAMPAIGN_ORDER_ADMISSION'):
        require(selection(dict(public, **{flag:'1'}), metadata) is None, 'Public default disrupted '+flag)
    default_stage = out/'public'
    default_stage.mkdir()
    staged = dict(metadata, **stage(default_stage, metadata, selection(public, metadata)))
    require(staged['combat_approach']['version'] == 4, 'Public staging did not use a V4 channel')
    with supervise(default_stage, staged, public):
        authorize(default_stage, staged, public)
        require(public[HANDOFF_ENV] == '2', 'Public staging and runner resolved different policies')
    for mode, profile in ((11, metadata), ((9, 11), metadata),
                          (AUTOMATIC, dict(metadata, crowd_navigation=False)),
                          (AUTOMATIC, dict(metadata, navigation_performance=True))):
        try:
            check_mode(profile, mode)
        except ValueError:
            continue
        raise ValueError('Unqualified combat and idle yield profile accepted')
    metadata['combat_approach'] = dict(automatic=True, version=3)
    diagnostics = dict(MNM_COMBAT_TRACE_ACTIVE='1', MNM_COMBAT_LIVE_ACTIVE='1',
                       MNM_COMBAT_LIVE_SLOT='11')
    for handoff in (None, '1'):
        environment = dict(diagnostics)
        if handoff:
            environment[HANDOFF_ENV] = handoff
        try:
            authorize_trace(out, metadata, environment)
        except ValueError:
            continue
        raise ValueError('Idle yield accepted an unqualified combat observation owner')
    diagnostics[HANDOFF_ENV] = '2'
    authorize_trace(out, metadata, diagnostics)
    require('MNM_COMBAT_LIVE' in diagnostics, 'Combined shared live observation refused')
    flags = ['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
             'tests/combat-auto-cohort-test.c']
    sanitized_env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',
                         UBSAN_OPTIONS='halt_on_error=1')
    for label, options in (('strict', ['-O2']), ('sanitized', ['-O1', '-fsanitize=address,undefined'])):
        binary = out/label
        subprocess.run([*flags, *options, '-o', binary], cwd=ROOT, check=True)
        subprocess.run([binary], env=sanitized_env, check=True)
    cohort, single = module('cohort'), module('route')
    for name in ('auto', 'manual', 'single', 'large'):
        (out/name).mkdir()
    packet, record = single.retained_snapshot(parent)
    return dict(accepted_batch_fences=True, empty_and_replacement_rosters=True, default_off=True,
                automatic_yield_admitted=True, unshared_yield_observer_refused=True, public_default_verified=True,
                automatic=cohort.channel_checks(out/'auto', automatic=True),
                large=cohort.channel_checks(out/'large', large=True),
                manual=cohort.channel_checks(out/'manual'),
                single=single.check_launch(out/'single', packet), retained_single_input=record)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('output', 'report', 'parent-root'):
        parser.add_argument('--'+option, required=True, type=Path)
    args = parser.parse_args()
    out, report = args.output.resolve(), (ROOT/args.report).resolve()
    if (out.exists() or report.exists() or not out.is_relative_to(ROOT/'working')
            or not report.is_relative_to(ROOT/'research/runtime')):
        parser.error('Require a fresh owned output and evidence path')
    out.mkdir(parents=True)
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior, = (b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    scenario, = (s for s in register['scenarios'] if s['id'] == SCENARIO)
    builds = {b['id']: b for b in register['builds']}
    sha = lambda name: hashlib.sha256((ROOT/name).read_bytes()).hexdigest()
    sources = {name: sha(name) for name in sorted(required_sources(behavior))}
    result = dict(success=False, sources=sources, original_game_executed=False,
                  simulation_writes=False, claims=[dict(behavior=BEHAVIOR,
                  contract_sha256=behavior_contract(behavior, builds),
                  scenarios={SCENARIO: scenario_contract(scenario)})])
    try:
        result.update(controls(out, args.parent_root.resolve()))
        result['sources_stable'] = all(sha(n) == d for n, d in sources.items())
        require(result['sources_stable'], 'Sources changed during controls')
        result['success'] = True
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        result['error'] = str(error)
    write_report(ROOT, report, (json.dumps(result, indent=2)+'\n').encode())
    print(json.dumps({k: result[k] for k in ('success', 'accepted_batch_fences', 'empty_and_replacement_rosters',
                                            'default_off', 'error') if k in result}))
    return not result['success']


if __name__ == '__main__':
    raise SystemExit(main())
