#!/usr/bin/env python3
"""Read optional original-menu load timing; this does not launch a game."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]


def analyze(events, timing):
    if events[:8] != b'MNMMENU1' or len(events) < 16 or (len(events)-16) % 64:
        raise ValueError('Invalid original menu event extent')
    if timing[:8] != b'MNMMLP01' or len(timing) < 32 or (len(timing)-16) % 16:
        raise ValueError('Invalid map-load timing extent')
    version, stride = struct.unpack_from('<2I', timing, 8)
    if version not in (1, 2) or stride != 16:
        raise ValueError('Unsupported map-load timing version')
    records = {r[0]: r for r in struct.iter_unpack('<16I', events[16:])}
    rows = list(struct.iter_unpack('<4I', timing[16:]))
    if rows[0][:2] != (0, 0) or rows[0][3] not in (0, 1):
        raise ValueError('Missing adapter-install witness')
    output = dict(cache_installed=bool(rows[0][3]), new_maps=[], saved_loads=[], restarts=[])
    starts = {};last_clock = rows[0][2];seen = set()
    for sequence, event, tick, screen in rows[1:]:
        if event == 0xfffffffc and version == 2:
            output['cache_disk_loaded'], output['cache_disk_writes'] = tick, screen
            continue
        if event in (0xfffffffe, 0xfffffffd):
            output['cache_hits' if event == 0xfffffffe else 'cache_bytes'] = tick
            output['cache_misses' if event == 0xfffffffe else 'cache_evictions'] = screen
            continue
        if sequence in seen or sequence not in records or records[sequence][1] != event or records[sequence][3] != screen:
            raise ValueError('Timing/event identity differs')
        if (tick-last_clock) & 0xffffffff > 600000:
            raise ValueError('Nonmonotonic or excessive timing interval')
        seen.add(sequence);last_clock=tick;r=records[sequence]
        if event == 2 and screen == 18 and r[9] == 0:
            starts['new_maps'] = (sequence, tick)
        if event == 2 and screen == 12:
            starts['saved_loads'] = (sequence, tick)
        if event == 33:
            starts['restarts'] = (sequence, tick)
        kind = 'new_maps' if event == 11 and r[9] == 0 else ('saved_loads' if 'saved_loads' in starts else 'restarts') if event == 35 else None
        if kind in starts:
            first, begin = starts.pop(kind)
            output[kind].append(dict(begin_sequence=first, end_sequence=sequence, milliseconds=(tick-begin)&0xffffffff))
    if seen != set(records):
        raise ValueError('Incomplete timing coverage of retained menu events')
    return output


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--session', type=Path, required=True)
    parser.add_argument('--report', required=True)
    args=parser.parse_args();session=args.session.resolve()
    if not session.is_relative_to(ROOT/'working') or not args.report.startswith('research/runtime/') or (ROOT/args.report).exists():
        parser.error('Require an owned session and new immutable research report')
    inputs={name:(session/name).read_bytes() for name in ('events.bin','events.bin.timing','manifest.json','bridge-build.json')}
    result=analyze(inputs['events.bin'],inputs['events.bin.timing'])
    for name,raw in inputs.items():
        record=args.report.removesuffix('.json')+'-'+name+'.bin'
        write_report(ROOT,record,raw)
    report=dict(schema=1,success=True,session=str(session),measurements=result,
                sources={'tools/profile-map-load.py':hashlib.sha256(Path(__file__).read_bytes()).hexdigest()},
                inputs={name:hashlib.sha256(raw).hexdigest() for name,raw in inputs.items()},
                scope='Original callback-to-first-World-entry for fresh maps, original Load callback-to-regeneration return for saved maps, and admitted restart request-to-regeneration return. Wine millisecond wall clock includes scheduling; excludes final native drawing/scanout. Bounded diagnostic routes do not establish normal Quit or whole-engine equivalence.')
    write_report(ROOT,args.report,(json.dumps(report,indent=2)+'\n').encode());print(json.dumps(report))


if __name__=='__main__':
    main()
