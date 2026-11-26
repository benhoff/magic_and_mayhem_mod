#!/usr/bin/env python3
"""Bind paired route timing and first-World render/return witnesses."""
import argparse
import hashlib
import json
from pathlib import Path

from coverage_evidence import Reader, write_report
from world_queue_probe import decode

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ('tools/compare-world-reply-wake.py', 'tools/world_reply_wake.py',
           'tools/analyze-world-queue-probe.py', 'tools/world_queue_probe.py',
           'apps/world-queue-replay/pixels.cpp', 'apps/world-queue-replay/main.cpp',
           'compat/legacy/world_continuous.cpp', 'runtime/scene/world_reply_wake.h',
           'protocols/include/mnm/world_reply_wake_v1.h')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def checked(reader, acquisition, suffix):
    items = [value for path, value in acquisition['artifacts'].items() if path.endswith('/'+suffix)]
    if len(items) != 1:
        raise ValueError('Expected one retained '+suffix)
    item, = items
    raw = reader.read_bytes(item['record'])
    if len(raw) != item['bytes'] or sha(raw) != item['sha256']:
        raise ValueError('Acquisition payload identity changed')
    return raw


def capture(reader, replay_record, signalled):
    acquired = reader.read_bytes(replay_record['capture']['record'])
    if sha(acquired) != replay_record['capture']['sha256']:
        raise ValueError('Replay acquisition identity changed')
    data = json.loads(acquired)
    if not replay_record['success'] or not data['success']:
        raise ValueError('Replay or acquisition failed')
    mode = data['requested_activation'].get('MNM_WORLD_REPLY_WAKE')
    notification = data.get('reply_wake_notification_published', signalled)
    if mode not in (('1',) if signalled else ('0', None)) or notification != signalled:
        raise ValueError('Captured reply mode differs')
    trace = decode(checked(reader, data, 'resident-world/world-queue-probe.bin'))
    seed = {name: meta['sha256'] for name, meta in data['seed'].items()}
    return data, trace, seed


def ordered_calls(calls):
    """Remove each archive's startup ordinal and the unused stack words."""
    first = calls[0][8]
    for tag, caller, source, x, y, shade, ordinal, ax, record, *clip in calls:
        if tag == 25 and caller == 0x500548:
            # The 0x57e540 hook consumes one stack word, Y. The common
            # producer witness copies two further stack words out of its
            # saved frame. The three-argument World backend uses neither.
            shade = ordinal = 0
        yield (tag, caller, source, x, y, shade, ordinal, ax, record-first, *clip)


def compare(reader, report, timing, poll, signal):
    if not timing['success'] or not timing['reply_wake_comparison']:
        raise ValueError('No admitted paired reply timing')
    p, off, seed = capture(reader, poll, False)
    s, on, signal_seed = capture(reader, signal, True)
    if (seed != signal_seed or seed != {key: value['sha256'] for key, value in timing['seed'].items()}
            or p['host_binary']['sha256'] != s['host_binary']['sha256']
            or timing['host_binary']['sha256'] != s['host_binary']['sha256']
            or poll['capture']['scene_dll_sha256'] != signal['capture']['scene_dll_sha256']
            or poll['binaries'] != signal['binaries']
            or sha(checked(reader,timing,'game/MnmScene.dll')) != signal['capture']['scene_dll_sha256']):
        raise ValueError('Expected common seed and exact original/native binaries')
    report['timing'] = timing['reply_wake_comparison']
    report['raw_capture_differences'] = {
        'first_raster_record_delta': off.calls[0][8] - on.calls[0][8],
        'unused_stack_word_differences': sum(a[5:7] != b[5:7] for a,b in zip(off.calls,on.calls)
                                             if a[:2] == b[:2] == (25,0x500548)),
        'raw_call_rows_equal': off.calls == on.calls,
    }
    report['agreement'] = {
        'entry_and_exit_rows': off.rows == on.rows,
        'interleaved_commands_and_clip': tuple(ordered_calls(off.calls)) == tuple(ordered_calls(on.calls)),
        'queue_state': off.states == on.states and off.final == on.final,
        'native_rgb565_bytes': poll['pixels']['rgb565_sha256'] == signal['pixels']['rgb565_sha256'],
    }
    report['witnesses'] = {'poll': poll['queue_replay'], 'signal': signal['queue_replay'],
                           'poll_pixels': poll['pixels'], 'signal_pixels': signal['pixels']}
    report['success'] = all(report['agreement'].values())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('timing','poll','signal','report'):
        parser.add_argument('--'+arg,type=Path,required=True)
    args = parser.parse_args()
    if args.report.exists():
        parser.error('Require a new evidence reference')
    source = {name: sha((ROOT/name).read_bytes()) for name in SOURCES}
    report = dict(schema=1,success=False,sources=source,scope=
                  'One instrumented ABBA timing process and two bounded first-World captures. '
                  'Captured commands and exit fields plus independent native CPU and OpenGL planes. '
                  'No independent original pixel oracle or full simulation state.')
    with Reader(ROOT) as reader:
        try:
            payloads = {k: reader.read_bytes(getattr(args,k)) for k in ('timing','poll','signal')}
            report['inputs'] = {k: {'record': str(getattr(args,k)), 'sha256': sha(raw)}
                                for k,raw in payloads.items()}
            compare(reader,report,**{k: json.loads(raw) for k,raw in payloads.items()})
        except (ValueError,KeyError,OSError) as error:
            report['error'] = str(error)
    report['sources_stable'] = all(sha((ROOT/name).read_bytes()) == digest
                                   for name,digest in source.items())
    report['success'] &= report['sources_stable']
    write_report(ROOT,args.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps({name:report[name] for name in ('success','agreement','error') if name in report}))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
