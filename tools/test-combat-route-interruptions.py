#!/usr/bin/env python3
"""Run the guarded original-call controls with authored and retained input."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys

from combat_live import decode_live
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import Reader, write_report

ROOT = Path(__file__).resolve().parents[1]
SOURCES = (
    'runtime/combat-observe/route_application.h',
    'runtime/combat-observe/live_identity.h',
    'runtime/combat-observe/decision_entry.S',
    'tests/combat-decision-abi.S',
    'tests/combat-route-interruptions-test.c',
    'tools/combat_live.py',
    'tools/combat_trace.py',
    'tools/test-combat-route-interruptions.py',
)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def observed_session(reader, path):
    session = reader.json(path)
    require(session['success'] and session['original_game_executed'] and
            session['original_unchanged'], 'Unqualified retained original session')
    artifacts = {Path(path).name: item for path, item in session['artifacts'].items()}
    inputs = []
    for name in ('combat-live.bin', 'combat-live-world.bin'):
        entry = artifacts[name]
        data = reader.read_bytes(entry['record'])
        require(len(data) == entry['bytes'] and sha(data) == entry['sha256'],
                'Retained source identity mismatch')
        inputs.append(data)
    return decode_live(*inputs), inputs[1]


def retained_cases(output):
    combined = 'research/runtime/combat-live-combined-session-20261126.json'
    exercise_path = 'research/runtime/combat-live-combined-exercise-20261126.json'
    crossing_path = 'research/runtime/combat-reachable-crossing-fixture-20261126.json'
    with Reader(ROOT) as reader:
        decoded, _ = observed_session(reader, combined)
        exercise = reader.json(exercise_path)['intent_exercise']
        crossing = reader.json(crossing_path)
        origin = reader.json(crossing['source'])['capture_record']
        capture, worlds = observed_session(reader, origin)
    witness = {event['sequence']: event for event in decoded['records']}
    before = witness[exercise['first_sequence']]
    move = witness[exercise['stop_move_sequence']]
    again = witness[exercise['reattack_sequence']]
    actor = exercise['slot']
    pending, = [e for e in decoded['records'] if before['sequence'] < e['sequence'] < move['sequence']
                and e['kind'] == 3 and e['slot'] == actor and e['raw'][119] == 2]
    require(actor == decoded['slot'] and all(e['slot'] == actor for e in (before, pending, move, again))
            and before['intent'] == again['intent'] == 1 and before['target'] == again['target']
            and before['eligible'] and before['order'] == exercise['first_order']
            and pending['pending'] and pending['order'] == before['order']
            and move['kind'] == 5 and move['intent'] == 2 and move['order'] == exercise['stop_move_order']
            and again['eligible'] and again['order'] == exercise['reattack_order']
            and before['order'] < move['order'] < again['order'], 'Original Stop/reattack witness mismatch')
    path, = [entry for entry in capture['worlds'] if entry['sequence'] == crossing['source_world_sequence']]
    first = worlds[path['offset']:path['offset'] + path['bytes']]
    header = struct.unpack_from('<21I', first, 8)
    x, y, z = crossing['occupant']['cell']
    cell = 92 + header[14] + header[15] + 12 * ((z * header[2] + y) * header[1] + x)
    require(first[cell + 10] & 3 == 0, 'Occupancy fixture cell already in use')
    changed = bytearray(first)
    struct.pack_into('<H', changed, cell + 4, crossing['occupant']['slot'])
    changed[cell + 10] |= 3
    worlds = (first, bytes(changed), first)
    hashes = [sha(world) for world in worlds]
    require(hashes == crossing['worlds_sha256'], 'Occupancy fixture World identity mismatch')
    # Revisions advance on transitions, including a return to identical bytes.
    revisions = [1]
    for prior, current in zip(worlds, worlds[1:]):
        revisions.append(revisions[-1] + int(prior != current))
    events = [before, pending, move, again]
    lines = [f'static const unsigned recorded_actor = {actor}u;',
             'static const ObservedOrder observed_orders[] = {']
    for event in events:
        fields = [event[key] or 0 for key in
                  ('epoch', 'generation', 'order', 'intent', 'target', 'target_generation', 'pending')]
        lines.append('    {' + ', '.join(str(value) + 'u' for value in fields) + '},')
    lines.extend(['};', 'static const unsigned occupancy_revisions[] = {' +
                  ', '.join(str(value) + 'u' for value in revisions) + '};'])
    (output / 'retained-route-cases.h').write_text('\n'.join(lines) + '\n')
    return dict(session=combined, exercise=exercise_path, original_events=[
                    dict(sequence=e['sequence'], tick=e['tick'], order=e['order'], pending=e['pending'])
                    for e in events],
                occupancy_source=crossing_path, occupancy_hashes=hashes, occupancy_revisions=revisions)


def abi_source(output):
    source = (ROOT / 'tests/combat-decision-abi.S').read_text()
    check = '    cmpl $5,4(%esp)'
    require(source.count(check) == 1, 'Request-call fixture entry changed')
    source = source.replace(check, '''    cmpl $1,iteration
    jne unchanged_request
    cmpl $77,4(%esp)
    jne failed
    cmpl $24,8(%esp)
    jne failed
    cmpl $6,12(%esp)
    jne failed
    jmp request_options
unchanged_request:
''' + check, 1)
    check = '    cmpl $1,16(%esp)'
    require(source.count(check) == 1, 'Original request route flags changed')
    source = source.replace(check, 'request_options:\n' + check, 1)
    source = source.replace('combat decision ABI request passed', 'combat route guard ABI request passed')
    path = output / 'route-request.S'
    path.write_text(source)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out, target = args.output.resolve(), args.report.resolve()
    if (out.exists() or target.exists() or not out.is_relative_to(ROOT / 'working')
            or not target.is_relative_to(ROOT / 'research/runtime')):
        parser.error('Require fresh owned build output and evidence record')
    register = json.loads((ROOT / 'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == 'NP.combat-route-interruptions')
    scenario = next(s for s in register['scenarios'] if s['id'] == 'combat.route-interruption-controls')
    require(set(SOURCES) == required_sources(behavior) | set(scenario['tests']),
            'Undeclared or unused test dependencies')
    sources = {name: sha((ROOT / name).read_bytes()) for name in SOURCES}
    report = dict(schema=1, success=False, sources=sources, original_game_executed=False,
                  simulation_writes=False, commands=[], scope=scenario['scope'],
                  claims=[dict(behavior=behavior['id'],
                               contract_sha256=behavior_contract(behavior, {b['id']: b for b in register['builds']}),
                               scenarios={scenario['id']: scenario_contract(scenario)})])
    out.mkdir(parents=True)

    def run(label, command, env=None):
        command = list(map(str, command))
        completed = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, timeout=100)
        log = completed.stdout + completed.stderr
        (out / (label + '.log')).write_bytes(log)
        report['commands'].append(dict(command=command, label=label, status=completed.returncode))
        require(completed.returncode == 0, label + ': ' + log.decode(errors='replace')[-900:])
        return completed.stdout

    try:
        report['retained_inputs'] = retained_cases(out)
        fixture = 'tests/combat-route-interruptions-test.c'
        flags = ['-std=c11', '-Wall', '-Wextra', '-Werror', '-DMNM_COMBAT_ROUTE_RETAINED', '-I', out]
        outputs = []
        for label, options in [('native', ['-O2']),
                               ('sanitized', ['-O1', '-g', '-fsanitize=address,undefined',
                                              '-fno-omit-frame-pointer'])]:
            binary = out / label
            run(label + '-build', ['clang', *flags, *options, fixture, '-o', binary])
            outputs.append(run(label + '-run', [binary],
                               dict(os.environ, ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',
                                    UBSAN_OPTIONS='halt_on_error=1')))
        require(outputs[0] == outputs[1], 'Sanitized route decisions differ')
        report['controls'] = int(outputs[0].decode().strip().split()[-1])

        binary = out / 'i386'
        run('i386-build', ['clang', *flags, '--target=i386-linux-gnu', '-O2', '-ffreestanding',
                          '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-mno-sse', '-mno-mmx',
                          '-nostdlib', '-static', '-fuse-ld=lld', '-Wl,-e,_start',
                          '-DMNM_COMBAT_ROUTE_ABI', fixture, abi_source(out),
                          'runtime/combat-observe/decision_entry.S', '-o', binary])
        launcher = out / 'i386.sh'
        status, log = out / 'i386.exit', out / 'i386-executed.log'
        launcher.write_text(f'FEXInterpreter {shlex.quote(str(binary))} > {shlex.quote(str(log))} 2>&1\n'
                            f'code=$?\nprintf "%s\\n" "$code" > {shlex.quote(str(status))}\nexit "$code"\n')
        run('i386-muvm', ['muvm', '--', '/bin/bash', launcher])
        require(status.read_text().strip() == '0' and
                log.read_text().splitlines() == ['combat route guard ABI request passed'] * 3,
                'Missing executed original-call ABI controls')
        report.update(success=True, i386_requests=3)
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        report['sources_stable'] = all(sha((ROOT / n).read_bytes()) == h for n, h in sources.items())
        report['success'] &= report['sources_stable']
        report['artifacts'] = {}
        for path in sorted(out.iterdir()):
            if path.is_file():
                ref = target.with_name(target.stem + '-' + path.name + '.bin')
                data = path.read_bytes()
                report['artifacts'][path.name] = dict(record=ref.relative_to(ROOT).as_posix(),
                                                       bytes=len(data), sha256=write_report(ROOT, ref, data))
        write_report(ROOT, target, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({key: report.get(key) for key in ('success', 'controls', 'i386_requests', 'error')}))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    sys.exit(main())
