#!/usr/bin/env python3
"""Compare checked selector modes on common advancing campaign World ticks."""
import argparse
from collections import Counter
from io import BytesIO
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from coverage_evidence import read_bytes
from engine_cadence import decode_bytes, distribution, update_pacer_samples
from evidence_local import local_evidence
from primary_ai_launch import SOURCE
from owner_selector_diagnostics import SIZE, V4_SIZE, V5_SIZE, V7_SIZE, V8_SIZE, diagnostics

ROOT = Path(__file__).resolve().parents[1]
MODES = {'local': 0, 'shadow': 1, 'apply': 2}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def selector(data, channel, mode):
    magic, calls, forwarded, candidates, saves, sweeps = struct.unpack('<8s5I', data)
    require(magic == b'MNMATS01' and calls and max(saves, sweeps) <= calls,
            'Missing or malformed task selection observation')
    summary = dict(calls=calls, forwarded=forwarded, candidates=candidates,
                   saving_calls=saves, completed_sweeps=sweeps)
    if mode == 0:
        require(channel is None, 'Unexpected local worker')
        return summary
    version = {148: 1, 2208: 2, 2220: 3, V4_SIZE: 4, V5_SIZE: 5, SIZE: 6, V7_SIZE: 7, V8_SIZE: 8}.get(len(channel))
    require(version and (mode < 3 or (version >= 7 if mode == 6 else version >= mode - 1)),
            'Wrong selector channel size or mode')
    wire = struct.unpack_from('<37I', channel)
    require(wire[:4] == (0x31534f4d, version, len(channel), 1) and wire[6] == mode,
            'Wrong selector version, readiness or mode')
    request, reply = wire[4:6]
    matched, applied, refused, failed, mismatched = wire[-5:]
    batched = 0
    if version >= 2:
        batched, offers, batch_request = struct.unpack_from('<3I', channel, 148)
        require(batch_request <= request and (not batched or batch_request)
                and offers <= min(request, candidates) and batched <= calls * 256,
                'Invalid selector batch counters')
        summary.update(batched=batched, offers=offers)
    draws = 0
    if version >= 3:
        weighted, draws, ranked = struct.unpack_from('<3I', channel, 2208)
        require(weighted <= 1 and draws <= offers and ranked <= min(offers, applied)
                and draws + offers <= request and (mode >= 4 or not (weighted or draws or ranked)),
                'Invalid native ranking counters')
        summary.update(draw_requests=draws, native_rankings=ranked)
    # A preflight stop can occur before the first request or before a
    # cached step is counted. A failed resolve still has its initial offer.
    early = 0
    stopped = False
    if version >= 4:
        summary['diagnostics'] = diagnostics(channel)
        stop = summary['diagnostics']['stop']
        if stop:
            stopped = True
            early = int(stop['phase'] == 'before_send' and stop['event'] != 'resolve')
    require((request or early) and request <= 1000000 and request + batched + early == sum(wire[-5:]) + draws
            and request - failed <= reply <= request and failed + mismatched <= 1
            and (matched or applied or stopped) and (not applied if mode == 1 else not matched), 'Inconsistent selector counters')
    summary.update(requests=request, replies=reply, matched=matched, applied=applied,
                   refused=refused, failed=failed, mismatched=mismatched)
    if version >= 2:
        if mode == 6 and not (failed or mismatched):
            totals = summary['diagnostics']['sweeps']
            timings = summary['diagnostics']['timing']
            k6 = summary['diagnostics']['kind6']
            if version == 8:
                require(totals['yielded'] + totals['finished'] == calls and totals['finished'] == sweeps
                        and timings['begin']['samples'] == calls
                        and timings['offer']['samples'] + k6['completed'] == offers
                        and timings['resolve']['samples'] == draws
                        and timings['kind6_proposal']['samples'] == k6['completed'] + k6['filtered'] + k6['declined']
                        and timings['kind6_search']['samples'] == (
                            k6['initial_applied'] + k6['resumed_applied'] + k6['search_declined'])
                        and ranked + refused - k6['declined'] - k6['search_declined'] == offers
                        and draws <= ranked - k6['completed'],
                        'Missing combined sweep6 decision')
                summary.update(native_transitions=applied - ranked - k6['filtered']
                               - k6['initial_applied'] - k6['resumed_applied'])
            else:
                require(totals['yielded'] + totals['finished'] == calls and totals['finished'] == sweeps
                        and timings['begin']['samples'] == calls and timings['offer']['samples'] == offers
                        and timings['resolve']['samples'] == draws and ranked + refused == offers
                        and draws <= ranked - k6['completed'],
                        'Missing combined sweep6 decision')
                summary.update(native_transitions=applied - ranked)
        if mode == 5 and not (failed or mismatched):
            totals = summary['diagnostics']['sweeps']
            timings = summary['diagnostics']['timing']
            require(totals['yielded'] + totals['finished'] == calls and totals['finished'] == sweeps
                    and timings['begin']['samples'] == calls and timings['offer']['samples'] == offers
                    and timings['resolve']['samples'] == draws and ranked + refused == offers
                    and draws <= ranked, 'Missing owner sweep decision')
            summary.update(native_transitions=applied - ranked)
        if mode == 4 and not (failed or mismatched):
            require(request - offers - draws == calls and ranked + refused == offers
                    and draws <= ranked, 'Missing native decision')
            summary.update(native_transitions=applied - ranked)
        if mode == 3 and not (refused or failed or mismatched):
            require(request - offers == calls, 'Missing native slice entry')
            summary.update(native_transitions=applied - offers, checked_rankings=offers)
        return summary
    # Each admitted call starts at most once. Each generated candidate
    # can yield at most one offer after previous-task filtering. This
    # lower bound also holds if the worker stops partway through a sweep.
    summary['minimum_exhausted_requests'] = max(0, request - calls - candidates)
    summary['maximum_offer_requests'] = min(request, candidates)
    return summary


def worlds(raw):
    frequency, rows = decode_bytes(raw)
    samples = update_pacer_samples(frequency, rows)
    result = {}
    active = None
    for row in rows:
        event = row[1]
        stamp = row[3] | row[4] << 32
        if event == 2:
            active = row
            events = Counter()
            scheduler = []
            elapsed = 0
            start = None
        elif active is not None:
            events[event] += 1
            if event in (6, 16):
                scheduler.append(row[15:19])
            if event == 6:
                require(start is None, 'Nested scheduler')
                start = stamp
            elif event == 16:
                require(start is not None, 'Unpaired scheduler')
                elapsed += stamp - start
                start = None
            elif event == 11:
                tick = row[5]
                key = active[6], tick
                if key in samples:
                    require(start is None and tick not in result, 'Ambiguous World timing')
                    witness = (*active[7:11], *(events[i] for i in (5, 6, 7, 8)), *scheduler)
                    result[tick] = witness, (*samples[key], elapsed * 1000 / frequency)
                active = None
    return result


def compare(arms):
    common = set.intersection(*(set(rows) for rows in arms.values()))
    ticks = sorted(t for t in common if len({rows[t][0] for rows in arms.values()}) == 1)
    require(ticks, 'No matching advancing World ticks')
    result = dict(first=ticks[0], last=ticks[-1], matched=len(ticks), common=len(common),
                  available={name: len(rows) for name, rows in arms.items()})
    for i, metric in enumerate(('time_to_pacer_ms', 'inside_pacer_ms', 'scheduler_ms')):
        values = {name: [rows[t][1][i] for t in ticks] for name, rows in arms.items()}
        result[metric] = {name: distribution(sample) for name, sample in values.items()}
        result[metric]['paired_delta_from_local'] = {
            name: distribution([a - b for a, b in zip(sample, values['local'])])
            for name, sample in values.items() if name != 'local'}
    return result


def analyze(bundle):
    configs = []
    workers = set()
    clocks = {}
    counters = {}
    names = bundle.namelist()
    require(len(names) == len(set(names)), 'Ambiguous campaign inputs')
    modes = MODES.copy()
    for candidate, number in (('transitions', 3), ('ranking', 4), ('sweep', 5), ('sweep6', 6)):
        if any(entry.startswith(candidate + '/') for entry in names):
            require('apply' in modes and not any(entry.startswith('apply/') for entry in names),
                    'Ambiguous apply modes')
            del modes['apply']
            modes[candidate] = number
    for name, mode in modes.items():
        def read(file):
            info = bundle.getinfo(f'{name}/{file}')
            require(info.file_size <= 64 + 262144 * 96, 'Oversized campaign input')
            return bundle.read(info)

        flow = json.loads(read('flow.json'))
        realm = json.loads(read('realm.json'))
        require(realm['success'] and not realm['simulation_writes'] and realm['main']['depth'] == 2,
                'Missing confirmed return from Realm')
        owner = json.loads(read('owner/launch-result.json'))
        require(owner['success'] and owner['shell_exit'] == 0 and owner['native_only_requested'],
                'Unsuccessful native launch')
        loaded = [c for c in flow['checkpoints'] if c['phase'] == 'after-load']
        require(len(loaded) == 1 and loaded[0]['native_active'] and not loaded[0]['fallback']
                and not loaded[0]['error'] and int(loaded[0]['source_generation']) > int(loaded[0]['source_base'])
                and 'Apple M1' in loaded[0]['renderer'], 'No new native World after Load')
        require(flow['success'] and flow['normal_quit'] and flow['resident_world_requested']
                and not flow['native_command_fallback'] and not flow['native_recoveries']
                and flow['native_command_frames'] > 0 and 'Apple M1' in flow['renderer'], 'Unconfirmed private campaign route')
        config = dict(line.split('=', 1) for line in read('config').decode().splitlines())
        require(config.pop('MNM_OWNER_SELECTOR_NATIVE') == ('0', 'shadow', '1', 'transitions', 'ranking', 'sweep', 'sweep6')[mode]
                and config['MNM_ENEMY_TASK_SELECTION'] == config['MNM_ENEMY_TASK_SELECTION_OBSERVE'] == '1'
                and flow['saved_sha256'] == config['MNM_CAMPAIGN_CHECKPOINT_SEED_SHA256'],
                'Wrong mode or save')
        meta = json.loads(read('manifest.json'))
        seed = meta['save_store']['baseline']
        store = config.pop('MNM_MENU_SAVE_STORE')
        require(meta['source_sha256'] == SOURCE and meta['resident_world'] and meta['native_render']
                and meta['engine_cadence'] and meta['rts_controls_mode'] == '1'
                and seed[flow['saved_name'] + '.sav'] == flow['saved_sha256']
                and meta['save_store']['store'] == store,
                'Unexpected build, selector route or staged seed')
        staged = meta.get('owner_selector')
        require((not mode and staged is None) or
                (mode and staged and staged['mode'] == mode and staged['worker_sha256']),
                'Worker was not staged as requested')
        if mode:
            workers.add(staged['worker_sha256'])
        configs.append((config, seed, meta['primary_ai_scoring'], meta['engine_cadence_sha256'],
                        meta['rts_controls_dll_sha256'], meta['rts_controls_config_sha256']))
        files = [f'owner-selector-v{v}.bin' for v in range(1, 9)
                 if f'{name}/owner-selector-v{v}.bin' in names]
        require(len(files) == int(bool(mode)), 'Missing or unexpected selector channel')
        channel = read(files[0]) if mode else None
        counters[name] = selector(read('enemy-task-selection.bin'), channel, mode)
        if mode:
            version = struct.unpack_from('<I', channel, 4)[0]
            require(files[0] == f'owner-selector-v{version}.bin', 'Mislabeled selector version')
        clocks[name] = worlds(read('engine-cadence.bin'))
    require(len(workers) == (2 if 6 in modes.values() else 1), 'Different selector binaries')
    require(configs[0] == configs[1] == configs[2], 'Inconsistent launch configurations')
    return dict(counters=counters, timing=compare(clocks))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inputs', type=Path)
    parser.add_argument('--channel', action='store_true', help='Decode a closed V4 through V8 channel directly')
    args = parser.parse_args()
    if args.channel:
        print(json.dumps(diagnostics(args.inputs.read_bytes()), indent=2))
        return
    with local_evidence(ROOT, verify_archives=False):
        raw = read_bytes(args.inputs, root=ROOT)
    with ZipFile(BytesIO(raw)) as bundle:
        print(json.dumps(analyze(bundle), indent=2))


if __name__ == '__main__':
    main()
