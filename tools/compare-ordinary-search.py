#!/usr/bin/env python3
"""Compare native tile planning with a captured original search for the same Move."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import tempfile

from combat_live import fnv


HEADER = struct.Struct('<8s14I')
RECORD = struct.Struct('<24I')
LIVE_ROW = struct.Struct('<128I')
WORLD = struct.Struct('<8sI6iI3iIfI7I')
ROUTE_BYTES = 524
MAX_PACKET = 32 * 1024 * 1024
MAX_CALLS = 4
CALLERS = {0x512852: 0x690148, 0x5131B8: 0x6C4BD0}
STOPS = {1: 'budget_exhausted', 2: 'queue_empty', 3: 'target_bound'}


def accepted_orders(data, slot):
    header = struct.unpack_from('<16I', data)
    if header != (0x4C4D4E4D, 0x31305649, 1, 128, 8192, slot, 0x40209CA7, *([0] * 9)):
        raise ValueError('Original accepted-order header')
    pending = {}
    accepted = {}
    pos = 64
    for seq in range(1, 8193):
        if pos == len(data) or (len(data) - pos == 64 and struct.unpack_from('<I', data, pos)[0] == 3):
            return accepted
        raw = data[pos:pos + LIVE_ROW.size]
        if len(raw) != LIVE_ROW.size:
            raise ValueError('Incomplete accepted-order row')
        row = LIVE_ROW.unpack(raw)
        if row[0] != 1 or row[1] != seq or fnv(raw[:-4]) != row[-1]:
            raise ValueError('Original accepted-order checksum')
        _, _, _, tick, kind, actor, generation, epoch = row[:8]
        if actor == slot:
            identity = epoch, generation
            if kind == 3:
                pending.pop(identity, None)
                if row[117] in (5, 12) and row[118:120] == (21, 2) and row[15]:
                    pending[identity] = row[15]
            elif kind in (2, 4, 6, 8):
                pending.pop(identity, None)
            elif kind == 5 and not row[15]:
                submission = pending.pop(identity, None)
                if submission:
                    accepted[epoch, generation, row[11], submission] = (tick, row[16:19], row[21:23])
        pos += LIVE_ROW.size
    if pos == len(data) or (len(data) - pos == 64 and struct.unpack_from('<I', data, pos)[0] == 3):
        return accepted
    raise ValueError('Accepted-order stream exceeds its bound')


def decode(data, live):
    if not 64 <= len(data) <= 128 + MAX_CALLS * MAX_PACKET or len(live) < 64:
        raise ValueError('Ordinary search stream sizes')
    magic, version, count, route_size, cap, slot, build, *reserved = HEADER.unpack_from(data)
    if ((magic, version, count, route_size, cap, build) !=
            (b'MNMOMS01', 1, 24, ROUTE_BYTES, MAX_CALLS, 0x40209CA7) or slot >= 256 or any(reserved)):
        raise ValueError('Ordinary search header')
    orders = accepted_orders(live, slot)
    pos = 64
    rows = []
    completed = False
    while pos < len(data):
        if len(data) - pos == 64:
            footer = struct.unpack_from('<16I', data, pos)
            if footer[:3] not in ((0, len(rows), 1), (0, len(rows), 2)) or any(footer[3:]):
                raise ValueError('Ordinary search completion')
            completed = True
            break
        if len(data) - pos < RECORD.size or len(rows) >= MAX_CALLS:
            raise ValueError('Ordinary search record bound')
        raw = data[pos:pos + RECORD.size]
        (size, seq, epoch, actor, generation, order, submission, tick, caller, receiver,
         init, before, after, stop, exit_flag, best, world_size, world_hash, route_hash,
         *tail) = RECORD.unpack(raw)
        if (seq != len(rows) + 1 or actor != slot or not epoch or not generation or
                not order or (rows and order <= rows[-1]['order']) or not submission or
                CALLERS.get(caller) != receiver or init != 1 or not 0 < before <= 4096 or
                after > before or stop not in STOPS or exit_flag != (stop != 1) or
                (stop == 1 and after) or any(tail[:-1]) or fnv(raw[:-4]) != tail[-1] or
                size != RECORD.size + ROUTE_BYTES + world_size or size > MAX_PACKET or
                pos + size > len(data) or world_size < 92):
            raise ValueError('Ordinary search record identity/selectors')
        route_at = pos + RECORD.size
        route = data[route_at:route_at + ROUTE_BYTES]
        world = data[route_at + ROUTE_BYTES:pos + size]
        if fnv(route) != route_hash or fnv(world) != world_hash:
            raise ValueError('Ordinary search payload checksums')
        (magic, obj, nx, ny, nz, plane, boundary, world_budget, unknown, x, y, z,
         scalar, slope, cells, *sizes) = WORLD.unpack_from(world)
        goal = (x, y, z)
        ctick, committed, (pool, ccells) = orders.get((epoch, generation, order, submission),
                                                      (None, None, (None, None)))
        if (magic != b'MNMWLD01' or ctick is None or ctick > tick or
                committed != tuple(n & 0xffffffff for n in goal) or
                obj != pool + slot * 0xE4B or ccells != cells or world_budget != before or
                not (4 <= nx <= 256 and 4 <= ny <= 256 and 1 <= nz <= 32) or plane != nx * ny or
                not 0 <= boundary <= nz or not math.isfinite(slope) or
                sizes != [ny*4, nz*4, plane*nz*12, sizes[3], 0xD07, 0x198, 0x5C9] or
                not 0 < sizes[3] <= 4096*0x164 or sizes[3] % 0x164 or len(world) != 92 + sum(sizes)):
            raise ValueError('Ordinary search World and accepted order disagree')
        obj_at = 92 + sum(sizes[:4])
        if struct.unpack_from('<I', world, obj_at)[0] != slot:
            raise ValueError('Ordinary search World actor slot')
        start = struct.unpack_from('<3i', world, obj_at + 8)
        length = struct.unpack_from('<I', route, 16)[0]
        if length > 16 or struct.unpack_from('<3i', route) != goal or best < cells or (best-cells) % 12:
            raise ValueError('Original route result')
        offset = (best-cells)//12
        best_cell = (offset % nx, (offset % plane)//nx, offset//plane)
        path = [struct.unpack_from('<3i', route, 20 + i*28) for i in range(length)]
        if any(not (0 <= a < nx and 0 <= b < ny and 0 <= c < nz)
               for a, b, c in (start, goal, best_cell, *path)):
            raise ValueError('Original route cell outside the captured World')
        rows.append(dict(epoch=epoch, slot=slot, generation=generation, order=order,
                         submission=submission, commit_tick=ctick, tick=tick, caller=caller,
                         context=receiver, unknown_argument=unknown, start=start, goal=goal,
                         budget_before=before, budget_after=after, original_expansions=before-after,
                         original_stop=STOPS[stop], original_best=best_cell, original_route=path,
                         original_prefix_end=path[-1] if path else start,
                         world_sha256=hashlib.sha256(world).hexdigest(), world=world,
                         original_best_token=best, original_flag=exit_flag, route_bytes=route))
        pos += size
    return rows, completed


def run_json(binary, *args):
    run = subprocess.run([str(binary), *args], capture_output=True, check=True, timeout=15)
    return json.loads(run.stdout)


def compare(data, live, planner, recovered=None):
    rows, completed = decode(data, live)
    for row in rows:
        route = row.pop('route_bytes')
        with tempfile.NamedTemporaryFile(prefix='mnm-search-', suffix='.bin') as saved:
            saved.write(row.pop('world'))
            saved.flush()
            native = run_json(planner, saved.name, *map(str, row['goal']), '128')
            if recovered:
                reconstructed = run_json(recovered, saved.name)
                returned = bytes.fromhex(reconstructed['snapshot_hex'])
                used = 20 + 28 * len(row['original_route'])
                row['reconstructed'] = dict(
                    stop=reconstructed['stop'], expansions=reconstructed['expansions'],
                    stop_and_budget_match=(reconstructed['stop'] == row['original_stop'] and
                                           reconstructed['budget_remaining'] == row['budget_after'] and
                                           reconstructed['expansions'] == row['original_expansions']),
                    flag_and_best_match=(reconstructed['flag'] == row['original_flag'] and
                                         reconstructed['best_node'] == row['original_best_token']),
                    route_prefix_match=returned[:used] == route[:used],
                    full_route_scratch_match=returned == route)
        if (native['start'] != list(row['start']) or native['destination'] != list(row['goal']) or
                not native['work_per_slice'] or not all(0 <= n <= 53 for n in native['work_per_slice'])):
            raise ValueError('Native replay result differs from captured request')
        row['native'] = native
        row['native_frontier_entries'] = sum(native['work_per_slice'])
        row['both_reached'] = row['original_best'] == row['goal'] and native['status'] == 'reached'
        row['matching_prefix'] = None
        if native['status'] == 'reached' and row['original_route']:
            row['matching_prefix'] = native['path'][:len(row['original_route'])] == [
                list(p) for p in row['original_route']]

    return dict(stream_completed=completed, compared_calls=rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('search', type=Path)
    parser.add_argument('orders', type=Path)
    parser.add_argument('planner', type=Path)
    parser.add_argument('--recovered', type=Path, help='Also run the reconstructed original search replay')
    args = parser.parse_args()
    try:
        recovered = args.recovered.resolve(strict=True) if args.recovered else None
        result = compare(args.search.read_bytes(), args.orders.read_bytes(), args.planner.resolve(strict=True), recovered)
        if not result['compared_calls']:
            raise ValueError('No complete original Move search pair')
        print(json.dumps(result))
    except (OSError, ValueError, struct.error, subprocess.SubprocessError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
