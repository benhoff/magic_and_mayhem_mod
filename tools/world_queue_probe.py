"""Decode bounded World queue diagnostics and partition their CPU and wall time."""
import argparse
from collections import Counter
from dataclasses import dataclass
import json
from pathlib import Path
import statistics
import struct

HEADER = struct.Struct('<8s14I')
TURN = struct.Struct('<8I21Q2I')
TERRAIN = struct.Struct('<3Q2I')
TERRAIN_V7 = struct.Struct('<3Q2I3Q2I')
TERRAIN_V9 = struct.Struct('<3Q2I3Q2I2Q2I')
ROW_V2 = struct.Struct('<14I')
ROW = struct.Struct('<18I')
CALL = struct.Struct('<13I')
STATE_V2 = struct.Struct('<16I')
STATE = struct.Struct('<17I')
FINAL = struct.Struct('<3I')
FOOTER = struct.Struct('<8s2I')
PHASES = ('entry_setup', 'traversal_and_callbacks', 'batch_pack_and_checksum',
          'request_to_ack', 'ack_to_done')
CALLERS = {0x4FD4B0, 0x4FD559}


@dataclass(frozen=True)
class Trace:
    version: int
    mode: int
    generation: int
    frequency: int
    turns: tuple
    states: tuple
    final: tuple
    rows: tuple
    calls: tuple
    terrain: tuple = ()


def decode(data):
    if len(data) < HEADER.size + 2 * (STATE_V2.size + FINAL.size) + FOOTER.size:
        raise ValueError('Truncated World queue trace')
    (magic, version, mode, turns, rows, calls, failed, frequency_low,
     frequency_high, generation, pending, sources, turn_size, row_size,
     call_size) = HEADER.unpack_from(data)
    frequency = frequency_low | frequency_high << 32
    row_layout, state_layout = (ROW, STATE) if version >= 3 else (ROW_V2, STATE_V2)
    if (magic != b'MNMNWQ01' or version not in (1, 2, 3, 4, 5, 6, 7, 8, 9) or mode not in (1, 2, 3, 4) or
            ((version >= 5) != (mode == 4)) or
            (version == 4 and mode != 1) or
            (turn_size, row_size, call_size) != (TURN.size, row_layout.size, CALL.size) or
            not frequency or turns > (4096 if version >= 4 else 512) or rows > 12320 or calls > 24576 or
            sources > rows * (4 if version >= 3 else 1) or failed or pending):
        raise ValueError('Invalid, failed, or incomplete World queue trace header')
    terrain_layout = None
    if version >= 6:
        terrain_layout = TERRAIN_V9 if version >= 9 else TERRAIN_V7 if version >= 7 else TERRAIN
    terrain_size = terrain_layout.size if terrain_layout else 0
    expected = (HEADER.size + turns * (TURN.size + terrain_size) + 2 * (state_layout.size + FINAL.size) +
                rows * row_layout.size + calls * CALL.size + FOOTER.size)
    if len(data) != expected or FOOTER.unpack_from(data, expected - FOOTER.size) != (
            b'MNMNQEND', turns, generation):
        raise ValueError('World queue trace extent or footer differs')
    if mode == 2:
        if turns or not (generation and rows and calls and sources):
            raise ValueError('Expected a completed capture with rows and calls')
    elif rows or calls or generation or sources or not turns:
        raise ValueError('Expected a completed timing capture')
    offset = HEADER.size

    def read(layout, count):
        nonlocal offset
        end = offset + count * layout.size
        result = tuple(layout.iter_unpack(memoryview(data)[offset:end]))
        offset = end
        return result

    turn_rows = read(TURN, turns)
    terrain_rows = read(terrain_layout, turns) if terrain_layout else ()
    result = Trace(version, mode, generation, frequency, turn_rows, read(state_layout, 2),
                   read(FINAL, 2), read(row_layout, rows), read(CALL, calls), terrain_rows)
    if any(t[3] + t[4] > row[29] or (not t[3] and any(t[:3]))
           for row, t in zip(turn_rows, terrain_rows)):
        raise ValueError('Invalid terrain callback subdivision')
    if version >= 7 and any(not t[3] >= t[8] >= t[9] or (not t[8] and t[5]) or
                            (not t[9] and any(t[6:8])) or sum(t[5:8]) > t[0] for t in terrain_rows):
        raise ValueError('Invalid terrain request subdivision')
    if version >= 9 and any(t[13] or t[12] > t[3] or (not t[12] and any(t[10:12])) or
                            sum(t[10:12]) > t[1] for t in terrain_rows):
        raise ValueError('Invalid terrain caller-state subdivision')
    if any(row[1] > sources or row[10] > 1 or row[13] & ~63 for row in result.rows):
        raise ValueError('Invalid queue source identity or row state')
    if version >= 3 and (any(state[16] > 1 for state in result.states) or
            any(row[14] & ~14 or any(source > sources for source in row[15:])
                for row in result.rows)):
        raise ValueError('Invalid packed sprite input')
    if any(call[2] > sources or call[7] > 0xffff or not call[8] for call in result.calls):
        raise ValueError('Invalid observed raster identity or return')
    if result.rows and any(state[0] != rows or state[1] < rows or
                           state[2] > 3 or any(flag > 1 for flag in state[3:6])
                           for state in result.states):
        raise ValueError('Queue size or mode changed during capture')
    return result


def timing_summary(trace):
    if trace.mode not in (1, 3, 4):
        raise ValueError('Queue timing mode required')
    wall = {phase: [] for phase in (*PHASES, 'whole', 'adapter_entry', 'walk_remainder')}
    cpu = {phase: [] for phase in wall}
    intervals = []
    last = None
    for turn in trace.turns:
        generation, high, tick, counter, caller, flags, source, request = turn[:8]
        wake_flags = flags & 7 if trace.version >= 6 else flags
        allowed_flags = (0, 1, 3, 7) if trace.version >= 4 else (0,)
        flag_mask = (1 << min(trace.version - 2, 7)) - 1 if trace.version >= 6 else 15
        control = flags & 112
        if (not generation or high or caller not in CALLERS or wake_flags not in allowed_flags or flags & ~flag_mask or control & (control-1) or
                not source or not request or (trace.mode != 4 and turn[-1]) or (last and generation <= last[0])):
            raise ValueError('Queue timing identity, stage, or ordering differs')
        stamps = [turn[i:i + 3] for i in range(8, 26, 3)]
        if (not stamps[0][0] or any(a > b for a, b in zip(stamps[0], stamps[-1])) or
                any(not b[0] or any(x > y for x, y in zip(a, b))
                    for a, b in zip(stamps, stamps[1:]))):
            raise ValueError('Incomplete or unordered clock boundaries')
        if last and generation == last[0] + 1 and tick == (last[2] + 1) % 2**32 and counter == (last[3] + 1) % 2**32:
            intervals.append((stamps[0][0] - last[8]) / trace.frequency * 1000)
        last = turn
        for phase, a, b in (*zip(PHASES, stamps, stamps[1:]), ('whole', stamps[0], stamps[-1])):
            wall[phase].append((b[0] - a[0]) / trace.frequency * 1000)
            cpu[phase].append((b[1] + b[2] - a[1] - a[2]) / 10000)
        adapter_wall, adapter_kernel, adapter_user, adapter_calls = turn[26:30]
        if trace.mode == 3:
            if not adapter_calls:
                raise ValueError('Detailed sample has no adapter calls')
            wall['adapter_entry'].append(adapter_wall / trace.frequency * 1000)
            cpu['adapter_entry'].append((adapter_kernel + adapter_user) / 10000)
            for values in (wall, cpu):
                values['walk_remainder'].append(values['traversal_and_callbacks'][-1] -
                                                values['adapter_entry'][-1])
        elif trace.mode == 4:
            eligible = turn[-1]
            if (not generation & 1 and any((eligible, adapter_wall, adapter_kernel, adapter_user, adapter_calls))
                    or adapter_calls > eligible or adapter_user > adapter_wall
                    or (not adapter_calls and any((adapter_wall, adapter_kernel, adapter_user)))):
                raise ValueError('Invalid sampled adapter counters')
        elif any((adapter_wall, adapter_kernel, adapter_user, adapter_calls)):
            raise ValueError('Coarse mode contains per-adapter work')
    def means(values):
        return {phase: round(statistics.mean(samples), 5) for phase, samples in values.items() if samples}
    return {'mode': trace.mode, 'queues': len(trace.turns), 'mean_wall_ms': means(wall),
            'mean_engine_thread_cpu_ms': means(cpu), 'consecutive_advancing_intervals': len(intervals),
            'advancing_intervals_over_50ms': sum(interval > 50 for interval in intervals),
            'mean_advancing_interval_ms': round(statistics.mean(intervals), 5) if intervals else None,
            'mean_source_bytes': round(statistics.mean(turn[6] for turn in trace.turns), 1),
            'mean_adapter_entry_calls': round(statistics.mean(turn[-2] for turn in trace.turns), 1),
            'scope': 'Queue-only samples. ACK includes waiting and validation up to observed return; '
                     'walk remainder includes uninstrumented work and timing overhead. '
                     'CPU clock samples are quantized. Adjacent queue intervals include pacing.'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    args = parser.parse_args()
    trace = decode(args.trace.read_bytes())
    if trace.mode == 2:
        report = {'generation': trace.generation, 'rows': len(trace.rows), 'calls': len(trace.calls),
                  'kinds': Counter(row[5] for row in trace.rows),
                  'tags': Counter(call[0] for call in trace.calls),
                  'changed_rows': Counter(row[13] for row in trace.rows if row[13]),
                  'entry_state': trace.states[0], 'exit_state': trace.states[1],
                  'finalizer': trace.final}
    else:
        report = timing_summary(trace)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
