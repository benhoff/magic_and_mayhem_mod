#!/usr/bin/env python3
"""Check the command handoff and authorized combined launcher profile."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess

from combat_approach_launch import CHANNEL_ENV, GROUP_ENV, HANDOFF_ENV, authorize, selection, stage, supervise
from combat_trace_launch import authorize as authorize_trace
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'NP.combat-crowd-handoff'
SCENARIO = 'combat.crowd-handoff-controls'


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def checks(out):
    common = ['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
              'tests/combat-crowd-handoff-test.c']
    for name, flags in (('strict', ['-O2']), ('sanitized', [
            '-O1', '-fsanitize=address,undefined', '-fno-omit-frame-pointer'])):
        binary = out/name
        subprocess.run([*common, *flags, '-o', str(binary)], cwd=ROOT, check=True)
        env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1', UBSAN_OPTIONS='halt_on_error=1')
        subprocess.run([str(binary)], env=env, check=True)
    metadata = dict(origin='menu_action_bridge', resident_world=True, rts_controls=True,
                    original_gameplay=False, native_render=True, native_draw=True, campaign_observe=True,
                    combat_trace=True, crowd_navigation=True, crowd_hold_move=True)
    environment = {GROUP_ENV: '9,11', 'MNM_COMBAT_TRACE_ACTIVE': '1',
                   'MNM_COMBAT_LIVE_ACTIVE': '1', 'MNM_COMBAT_LIVE_SLOT': '11'}
    for flag in ('crowd_yield', 'navigation_performance'):
        try:
            stage(out, dict(metadata, **{flag: True}), selection(environment))
        except ValueError:
            continue
        raise ValueError('Unqualified combined policy accepted: '+flag)
    metadata.update(stage(out, metadata, selection(environment)))
    with supervise(out, metadata, environment):
        authorize(out, metadata, environment)
        require(environment[HANDOFF_ENV] == '1' and CHANNEL_ENV in environment,
                'Admitted group session must request the shared owner')
        no_shared = dict(environment)
        no_shared.pop(HANDOFF_ENV)
        try:
            authorize_trace(out, metadata, no_shared)
        except ValueError:
            pass
        else:
            raise ValueError('Crowd and independent live submit owners were both authorized')
        authorize_trace(out, metadata, environment)
        require('MNM_COMBAT_LIVE' in environment, 'Authorized combined observations refused')
    default = {HANDOFF_ENV: '1', CHANNEL_ENV: 'inherited'}
    authorize(out, {}, default)
    require(not default, 'An inherited raw handoff must never activate the hook')
    return dict(original_move_rewrite_keeps_serial=True, canceled_approach_stays_retired=True,
                later_attack_reacquires=True, completed_move_hold_admitted=True,
                raw_handoff_ignored=True, unshared_diagnostics_refused=True,
                worker_sha256=metadata['combat_approach']['worker_sha256'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('output', 'report', 'parent-root'):
        parser.add_argument('--'+option, type=Path, required=True)
    args = parser.parse_args()
    out, target = args.output.resolve(), (ROOT/args.report).resolve()
    if (out.exists() or target.exists() or not out.is_relative_to(ROOT/'working')
            or not target.is_relative_to(ROOT/'research/runtime')):
        parser.error('Require fresh owned output and research report paths')
    out.mkdir(parents=True)
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior, = [b for b in register['behaviors'] if b['id'] == BEHAVIOR]
    scenario, = [s for s in register['scenarios'] if s['id'] == SCENARIO]
    builds = {b['id']: b for b in register['builds']}
    sha = lambda name: hashlib.sha256((ROOT/name).read_bytes()).hexdigest()
    sources = {name: sha(name) for name in sorted(required_sources(behavior))}
    result = dict(schema=1, success=False, sources=sources, original_game_executed=False,
                  simulation_writes=False, claims=[dict(behavior=BEHAVIOR,
                  contract_sha256=behavior_contract(behavior, builds),
                  scenarios={SCENARIO: scenario_contract(scenario)})])
    try:
        result['handoff'] = checks(out)
        implementations = {}
        for name in ('route', 'cohort'):
            source = ROOT/f'tools/test-combat-{name}-session.py'
            spec = importlib.util.spec_from_file_location(name, source)
            implementations[name] = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(implementations[name])
            (out/name).mkdir()
        packet, record = implementations['route'].retained_snapshot(args.parent_root.resolve())
        result['single'] = implementations['route'].check_launch(out/'route', packet)
        result['retained_single_input'] = record
        result['group'] = implementations['cohort'].channel_checks(out/'cohort')
        result['sources_stable'] = all(sha(name) == digest for name,digest in sources.items())
        require(result['sources_stable'], 'Source changed during execution')
        result['success'] = True
    except (ValueError, OSError, RuntimeError, subprocess.SubprocessError) as error:
        result['error'] = str(error)
    write_report(ROOT, target, (json.dumps(result, indent=2)+'\n').encode())
    print(json.dumps({k: result[k] for k in ('success','handoff','single','group','error') if k in result}))
    return 0 if result['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
