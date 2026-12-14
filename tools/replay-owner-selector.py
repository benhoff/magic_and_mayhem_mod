#!/usr/bin/env python3
"""Drive the native selector channel from a complete isolated comparison."""
import argparse
import os
import select
import signal
import time
import hashlib
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
import gzip

from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import read_bytes, read_json, write_report
from evidence_local import local_evidence
import owner_selector_launch as launch
from owner_selector_diagnostics import diagnostics
from primary_ai_launch import SOURCE

ROOT = Path(__file__).resolve().parents[1]


def delay_control(root, guest, hold_worker):
    """Force opposite deadline causes without changing production worker code."""
    case = 'worker' if hold_worker else 'poll'
    channel = root / (case + '.bin')
    wake = root / (case + '.wake')
    channel.write_bytes(launch.image(4, 0))
    wake.write_bytes(bytes(4))

    def wait_for_word(offset, value):
        limit = time.monotonic() + 3
        while struct.unpack_from('<I', channel.read_bytes(), offset)[0] != value:
            if time.monotonic() > limit:
                raise TimeoutError('Missing worker timing control signal')
            time.sleep(.001)

    with subprocess.Popen([root/launch.WORKER, channel, wake]) as worker:
        try:
            wait_for_word(12, 1)
            with subprocess.Popen([guest, channel, wake, '--delay-' + case],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE) as peer:
                try:
                    if not select.select([peer.stdout], [], [], 5)[0] or peer.stdout.readline() != b'ready\n':
                        raise RuntimeError('Missing selector warmup')
                    if hold_worker:
                        worker.send_signal(signal.SIGSTOP)
                        _, status = os.waitpid(worker.pid, os.WUNTRACED)
                        if not os.WIFSTOPPED(status):
                            raise RuntimeError('Could not hold selector worker')
                    peer.communicate(b'x', timeout=5)
                    if peer.returncode:
                        raise RuntimeError('Guest timing control failed')
                finally:
                    peer.kill()
                    if hold_worker:
                        worker.send_signal(signal.SIGCONT)
            # Wait for the post-release commit, even for the late publication.
            wait_for_word(2336 + (24 % 16) * 64 + 36, 25)
        finally:
            worker.kill()
    raw = channel.read_bytes()
    info = diagnostics(raw)
    expected = 'published_after_deadline' if hold_worker else 'published_before_deadline'
    if (info['history']['deadline_outcome'] != expected or info['local_after_stop'] != 1
            or info['stop']['reply_at_stop'] != (24 if hold_worker else 25)):
        raise ValueError(f'Unexpected {case} control: {info["history"]["exchanges"][-1]}')
    return dict(outcome=expected, channel_hex=raw.hex(), stop=info['stop'],
                exchange=info['history']['exchanges'][-1])


def combined_control(root, meta, env):
    """Compare V8 against the separate V2 candidate worker and local guest rank."""
    import owner_kind6_launch as kind6
    from summon_worker_launch import worker_session

    # Reuse the staged V8 executable with an independent, initially blank
    # mapping so the i386 stream starts with the original owner state.
    channel = root / 'combined-control.bin'
    wake = root / 'combined-control.bin.wake'
    channel.write_bytes(launch.image(6, 0))
    wake.write_bytes(bytes(4))
    other = root / 'reference'
    other.mkdir()
    ref_env = {kind6.MODE: '1'}
    ref_meta = meta | kind6.stage(other, meta, ref_env)
    paths = kind6.validate(other, ref_meta, ref_env, 0)
    if paths is None:
        raise ValueError('Missing kind-6 reference worker')
    with worker_session((root/launch.WORKER, channel, wake), launch.READY, env), kind6.supervise(
            other, ref_meta, ref_env):
        if not env.get(launch.READY) or not ref_env.get(kind6.READY):
            raise ValueError('Missing combined or reference worker')
        subprocess.run([root/'guest', channel, wake, *paths[1:]], check=True, timeout=10)
    info = diagnostics(channel.read_bytes())
    expected = dict(completed=6, filtered=2, declined=4, draws=5,
                    initial_applied=1, resumed_applied=2, search_declined=2)
    if info['stop'] or info['kind6'] != expected:
        raise ValueError(f'Incomplete kind-6 comparison: {info["kind6"]}')
    return info['kind6']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--comparison', type=Path, required=True)
    parser.add_argument('--traces', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    report = (ROOT / args.report).resolve()
    if report.exists() or not report.is_relative_to(ROOT/'research/runtime'):
        parser.error('Provide a fresh research/runtime report')
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    row = next(b for b in register['behaviors'] if b['id'] == 'AI.host-owner-selector')
    scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.host-owner-selector-stream')
    sources = {p: hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in sorted(required_sources(row))}
    with local_evidence(ROOT, verify_archives=False):
        comparison = read_json(args.comparison, root=ROOT)
    if not comparison['success'] or comparison['original_sha256'] != SOURCE:
        raise ValueError('Require a successful pinned i386 comparison')
    # The channel peer and launcher tests are separate from the trace producer.
    for name in ('tests/owner-selector-trace.h', 'tests/enemy-task-selection-test.c',
                 'tests/hostile-grouped-selector-pe32-test.c', 'tests/rts-controls-freestanding32.h',
                 'runtime/rts-controls/owner_selector_rank.h', 'runtime/rts-controls/owner_selector_step.h',
                 'runtime/rts-controls/owner_task_selection.h', 'runtime/rts-controls/owner_task_hook.h',
                 'tools/test-owner-selector.py', 'tools/test-enemy-task-selection.py',
                 'protocols/include/mnm/owner_selector_v1.h', 'protocols/include/mnm/owner_selector_v6.h',
                 'tools/original_x86.py'):
        if comparison['sources'][name] != sources[name]:
            raise ValueError('Changed trace producer ' + name)
    payload = bytearray()
    retained = args.traces.suffix == '.gz'
    if retained:
        with local_evidence(ROOT, verify_archives=False):
            stream = gzip.decompress(read_bytes(args.traces, root=ROOT))
    for name in ('direct', 'grouped'):
        if retained:
            counts = comparison[name]['host']
            size = (counts['matched'] + counts['refused']) * 100
            summary = json.dumps(comparison[name]['original'], separators=(',', ':'))
            data = stream[:size] + summary.encode() + b'\n'
            stream = stream[size:]
        else:
            data = (args.traces/(name + '.trace')).read_bytes()
        if hashlib.sha256(data).hexdigest() != comparison[name]['trace_sha256']:
            raise ValueError('Unexpected trace ' + name)
        split = data.rindex(b'{"cases":')
        if split % 100 or json.loads(data[split:]) != comparison[name]['original']:
            raise ValueError('Partial trace')
        payload.extend(data[:split])
    events = [row[0] for row in struct.iter_unpack('<I96x', payload)]
    exhausted, offers = events.count(2), events.count(3)
    if not exhausted or not offers or not set(events) <= {1, 2, 3}:
        raise ValueError('Missing or unexpected selector event')
    accepted = sum(comparison[n]['host']['matched'] for n in ('direct', 'grouped'))
    result = dict(sources=sources, claims=[dict(behavior=row['id'], contract_sha256=behavior_contract(
        row, {}), scenarios={scenario['id']: scenario_contract(scenario)})],
        comparison=str(args.comparison), steps=len(payload)//100, scope=scenario['scope'])
    for control in ('test-owner-selector.py', 'test-owner-selector-profile.py'):
        subprocess.run(['python3', '-B', ROOT/'tests'/control], check=True)
    # Only admitted finite offers may prompt a second exchange. The
    # reference's consume bit includes zero-valued draws.
    expected_draws = sum(r[23] for r in struct.iter_unpack('<25I', payload)
                         if r[0] == 3 and all(r[i] & 0x7f800000 != 0x7f800000 for i in (6, 8)))
    if not expected_draws:
        raise ValueError('Missing strategic draw coverage')
    terminal = sum(row[0] == 2 and row[15] != 1 for row in struct.iter_unpack('<25I', payload))
    starts = sum(row[0] == 1 and row[3] == 1 for row in struct.iter_unpack('<25I', payload))
    yields = sum(comparison[n]['host']['yielded'] for n in ('direct', 'grouped'))
    for mode in ('shadow', '1', 'transitions', 'ranking', 'sweep', 'sweep6'):
        with TemporaryDirectory(dir=ROOT/'working') as temp:
            root = Path(temp)
            env = {launch.MODE: mode, 'MNM_ENEMY_TASK_SELECTION': '1', 'MNM_ENEMY_TASK_SELECTION_ACTIVE': '1'}
            meta = dict(source_sha256=SOURCE, origin='menu_action_bridge', resident_world=True,
                        native_render=True, rts_controls_mode='1')
            meta.update(launch.stage(root, meta, env))
            subprocess.run(['clang', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-Wno-unused-function', ROOT/'tests/owner-selector-channel.c',
                            '-o', root/'guest'], check=True)
            if mode == 'ranking':
                result['delay_controls'] = {case: delay_control(root, root/'guest', case == 'worker')
                                            for case in ('poll', 'worker')}
            combined = mode == 'sweep6'
            file = launch.KIND6_FILE if combined else launch.FILE
            if combined:
                result['kind6_control'] = combined_control(root, meta, env)
            with launch.supervise(root, meta, env):
                launch.authorize(root, meta, env)
                if (launch.KIND6_CHANNEL if combined else launch.CHANNEL) not in env:
                    raise ValueError('Missing worker')
                subprocess.run([root/'guest', root/file, root/(file+'.wake'), '--stream'],
                               input=payload, check=True, timeout=180)
            wire = (root/file).read_bytes()
            observation = diagnostics(wire)
            history = observation['history']
            if (history['anchors'] != 16 or history['offset_width_ms'] is None
                    or history.get('clock_conflict')):
                raise ValueError('Missing or inconsistent worker timing history')
            samples = tuple(t['samples'] for t in observation['timing'].values())
            closes = terminal if mode in ('sweep', 'sweep6') else 0
            ranks = mode in ('ranking', 'sweep', 'sweep6')
            expected_samples = (events.count(1), closes, offers, expected_draws if ranks else 0)
            if combined:
                expected_samples += (0, 0)
            if observation['stop'] or samples != expected_samples:
                raise ValueError('Unexpected selector diagnostic counts')
            if mode in ('sweep', 'sweep6'):
                expected_sweeps = dict(started=starts, resumed=events.count(1)-starts, imported=0,
                                       yielded=yields, finished=events.count(1)-yields)
                if observation['sweeps'] != expected_sweeps:
                    raise ValueError('Lost native owner continuation')
            requests, replies = struct.unpack_from('<2I', wire, 16)
            counters = struct.unpack_from('<5I', wire, 128)
            batched, offered = struct.unpack_from('<2I', wire, 148)
            draws, ranked = struct.unpack_from('<2I', wire, 2212)
            expected_ranked = sum(comparison[n]['host']['ranked'] for n in ('direct', 'grouped'))
            if (requests != replies or requests + batched != result['steps'] + draws
                    or (batched, offered) != (exhausted - closes, offers)
                    or (draws, ranked) != ((expected_draws, expected_ranked) if ranks else (0, 0))):
                raise ValueError('Wrong transition, ranking or draw count')
            expected = (accepted, 0) if mode == 'shadow' else (0, accepted)
            if counters != (*expected, result['steps']-accepted, 0, 0):
                raise ValueError(f'Unexpected worker counters {counters}')
            result['apply' if mode == '1' else mode] = dict(zip(
                ('matched', 'applied', 'refused', 'failed', 'mismatched'), counters),
                requests=requests, batched=batched, offers=offered, draw_requests=draws, native_rankings=ranked,
                diagnostics=observation)
    if any(hashlib.sha256((ROOT/p).read_bytes()).hexdigest() != h for p, h in sources.items()):
        raise ValueError('Changed sources during execution')
    result['success'] = True
    result['inputs'] = str(args.traces if retained else report.with_suffix('.gz').relative_to(ROOT))
    if not retained:
        write_report(ROOT, result['inputs'], gzip.compress(payload, mtime=0))
    write_report(ROOT, report, (json.dumps(result, indent=2) + '\n').encode())
    for mode in ('shadow', 'apply', 'transitions', 'ranking', 'sweep', 'sweep6'):
        print(mode, {k: v for k, v in result[mode].items() if k != 'diagnostics'})


if __name__ == '__main__':
    main()
