#!/usr/bin/env python3
"""Compare the recovered native World queue walker against one observed queue."""
import argparse
import importlib.util
import json
from pathlib import Path
import struct
import subprocess

from resident_capture import records
from world_queue_probe import decode

ROOT = Path(__file__).resolve().parents[1]
# QueueBackend order. Narrow the live comparison to directly observed rasters.
DIRECT = {
    0: {3: {12}, 5: {11, 13, 14, 15, 16}},
    1: {5: {15, 16}},
    2: {5: {17}},
    3: {3: {22, 36}},
    4: {3: {25}},
    9: {3: {23, 24}},
    6: {5: {20}},
    7: {5: {18}},
    8: {5: {19}},
    10: {5: {58}},
    11: {5: {57}},
    12: {5: {60}},
    13: {7: {59}},
    14: {4: {21}},
    17: {5: {22, 36}},
    18: {5: {13, 14}},
    19: {5: {12}},
    20: {5: {17}},
    21: {5: {19}},
    22: {5: {18}},
    23: {5: {20}},

}


def require(predicate, message):
    if not predicate:
        raise ValueError(message)


def signed32(word):
    return word - 2**32 if word >= 2**31 else word


def bind_archive(trace, archive):
    """Use source/request bytes only, and independently check the per-call join."""
    spec = importlib.util.spec_from_file_location('producer_decoder', ROOT/'tools/inspect-canvas-producers.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    for generation, chunk, source, request in records(archive):
        if generation != trace.generation or chunk:
            continue
        _, stream = module.decode(source, complete=False)
        header = struct.unpack_from('<16I', request)
        require(request[:8] == b'MNMWBQ03' and header[2] in (5, 6)
                and header[3:7] == (64, 1, 1, len(stream))
                and header[11] == len(request) - 64, 'Resident request identity or extent differs')
        digest = 2166136261
        for byte in request[64:]:
            digest = ((digest ^ byte) * 16777619) & 0xffffffff
        require(digest == header[12], 'Resident batch row checksum differs')
        batch = list(struct.iter_unpack('<4I', request[64:]))
        require(len(batch) == header[14] == len(trace.calls),
                'Resident request contains different raster calls')
        for index, (call, batch_row) in enumerate(zip(trace.calls, batch, strict=True)):
            tag, caller, _, x, y, shade, _, ax, sequence, *bounds = call
            require(sequence == batch_row[0] and 0 < sequence <= len(stream),
                    f'World call {index}: producer sequence differs')
            raw, _ = stream[sequence-1]
            require(raw[2] == 9 and raw[1] == sequence and raw[8:14] == (x, y, *bounds) and
                    raw[22] == caller and raw[16] == shade and batch_row[2] & 0xffff == ax,
                    f'World call {index}: producer arguments or AX differ (tag {tag})')
        entries = [i for i, (raw, _) in enumerate(stream) if raw[2] == 11]
        require(len(entries) == 1, 'Resident queue entry is ambiguous')
        events = []
        for raw, _ in stream[entries[0]+1:]:
            require(raw[2] in (4, 9, 25), 'Actor or other producer effect inside the queue')
            if raw[2] == 4:
                events.append(('clip', *map(signed32, raw[10:14])))
            elif raw[2] == 9:
                events.append(('draw', raw[1]))
        require([event[1] for event in events if event[0] == 'draw'] == [call[8] for call in trace.calls],
                'Extra or reordered raster records in the resident queue')
        return events
    raise ValueError('Archived source generation absent')


def replay(trace, binary, expected_events=None):
    require(trace.mode == 2 and trace.version == 3, 'Require a version 3 queue capture')
    before, after = trace.states
    # Keep caller-owned prepare/retire outside this comparison.
    require(before[:11] == after[:11] and before[15:] == after[15:],
            'Live dispatch changed the envelope or base clip')
    require(not before[5], 'A real finalizer call needs a separate witness')
    require(not any(row[13] for row in trace.rows), 'Queue fields changed outside modeled updates')
    require(all(row[5] not in (8, 9) for row in trace.rows),
            'Virtual object and helper rows need separate boundary records')
    require(all(call[2] for call in trace.calls), 'Captured nested frame lacked an entry source ID')
    parts = [before[3:15], trace.final[0], (before[16], len(trace.rows),)]
    for row in trace.rows:
        parts.append((row[5], row[1], row[2], row[3], row[4], row[6],
                      row[8], row[9], row[10], 0, 0, 0, 0, *row[14:]))
    parts.append((len(trace.calls),))
    parts.append(tuple(call[7] for call in trace.calls))
    result = subprocess.run([str(binary.resolve())], input='\n'.join(' '.join(map(str, row)) for row in parts),
                            text=True, capture_output=True, check=False, timeout=15)
    draws = changed = 0
    observed_rows = []
    events = []
    exit_state = None
    for line in result.stdout.splitlines():
        kind, *tokens = line.split()
        values = tuple(map(int, tokens))
        if kind == 'draw':
            backend, count, *arguments = values
            require(draws < len(trace.calls) and len(arguments) == count + 4,
                    f'Unexpected native draw {draws}')
            tag, caller, source, x, y, shade, ordinal, _, _, *bounds = trace.calls[draws]
            require(tag in DIRECT.get(backend, {}).get(count, set()) and
                    arguments[:3] == [source, x, y] and
                    arguments[count:] == list(map(signed32, bounds)),
                    f'Draw {draws} differs: native backend {backend} {arguments}; '
                    f'original tag {tag} caller {caller:#x} {(source, x, y, *bounds)}')
            if count == 5 and backend in (0, 1, 2, 6, 7, 8, 10, 11, 12, 18, 20, 21, 22, 23):
                require(arguments[3:5] == [shade, ordinal], f'Draw {draws} shade or ordinal differs')
            events.append(('draw', trace.calls[draws][8]))
            draws += 1
        elif kind == 'row':
            observed_rows.append(values)
        elif kind == 'state':
            require(exit_state is None, 'Duplicate native exit state')
            exit_state = values
        elif kind == 'clip':
            events.append(('clip', *values))
            changed += 1
        else:
            raise ValueError(f'Unexpected native replay event {kind!r}')
    require(result.returncode == 0, result.stderr.strip() or 'Native walker refused')
    require(draws == len(trace.calls), 'Draw call count differs')
    expected_rows = [(row[11], row[12] & 65535, row[12] >> 16) for row in trace.rows]
    require(observed_rows == expected_rows, 'Native row Y or clip metadata differs at return')
    require(exit_state == (*map(signed32, after[11:15]), *trace.final[1]),
            'Native active clip or finalizer arguments differ at return')
    if expected_events is not None:
        require(events == expected_events, 'Original and replay interleaved clip and draw order differ')
    return {'generation': trace.generation, 'rows_compared': len(trace.rows),
            'direct_draws_compared': draws, 'native_clip_calls': changed,
            'exact_interleaved_clip_order_compared': expected_events is not None,
            'recorded_ax_supplied': True, 'pixel_comparison': False,
            'scope': 'Recorded raster arguments and caller-visible queue/clip state. '
                     'The walker consumes recorded AX for lower raster calls.'}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--trace', type=Path, required=True)
    p.add_argument('--walker', type=Path, required=True)
    p.add_argument('--archive', type=Path)
    a = p.parse_args()
    trace = decode(a.trace.read_bytes())
    events = bind_archive(trace, a.archive) if a.archive else None
    result = replay(trace, a.walker, events)
    if events is not None:
        result['archive_calls_joined'] = sum(event[0] == 'draw' for event in events)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
