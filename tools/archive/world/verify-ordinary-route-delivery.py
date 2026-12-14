#!/usr/bin/env python3
"""Verify complete ordinary Move delivery and original fallback from private traces."""
import argparse
from collections import defaultdict
import importlib.util
import json
from pathlib import Path
import struct
import tempfile

from combat_live import fnv
from ordinary_route_launch import HEADER, SIZE

SEARCH_SPEC = importlib.util.spec_from_file_location(
    'ordinary_search', Path(__file__).with_name('compare-ordinary-search.py'))
search = importlib.util.module_from_spec(SEARCH_SPEC)
SEARCH_SPEC.loader.exec_module(search)

EVENT = struct.Struct('<32I')
ROUTE_BYTES = 524
ROUTE_OFFSET = HEADER.size
WORLD_OFFSET = ROUTE_OFFSET + ROUTE_BYTES


def read_events(data, slot):
    if data[:64] != struct.pack('<8s14I', b'MNMORD01', 1, 32, slot, 32, 0x40209CA7, *([0] * 9)):
        raise ValueError('Invalid ordinary route event header')
    rows = defaultdict(dict)
    seq = 0
    pos = 64
    while len(data) - pos >= EVENT.size:
        raw = data[pos:pos + EVENT.size]
        row = EVENT.unpack(raw)
        kind, record, ticket = row[:3]
        seq += 1
        if (seq > 128 or record != seq or not 1 <= ticket <= 8 or row[7] != slot or
                kind not in (1, 2, 3, 4) or kind in rows[ticket] or row[30] or fnv(raw[:-4]) != row[31]):
            raise ValueError('Invalid, repeated or failed ordinary route event')
        rows[ticket][kind] = row
        pos += EVENT.size
    tail = data[pos:]
    if tail and tail != struct.pack('<16I', 6, seq, 0, *([0] * 13)):
        raise ValueError('Incomplete ordinary route event or fault at shutdown')
    return rows, bool(tail)


def read_reply(raw, event, order):
    slot, tick, *goal = event[7:12]
    identity = event[3:7]
    ticket = event[2]
    if len(raw) != SIZE:
        raise ValueError('Invalid ordinary route channel size')
    words = HEADER.unpack_from(raw)
    length = words[7]
    route = raw[ROUTE_OFFSET:WORLD_OFFSET]
    world = raw[WORLD_OFFSET:WORLD_OFFSET + length]
    if (words[:7] != (0x31524f4d, 1, SIZE, slot, 1, ticket, ticket) or
            words[8:14] != (*identity, event[29], event[14]) or any(words[19:]) or
            not search.WORLD.size <= length <= SIZE - WORLD_OFFSET or fnv(world) != words[14]):
        raise ValueError('Mismatched ordinary route channel identity or payload')
    committed_tick, committed_goal, (pool, cells) = order
    magic, obj, nx, ny, nz, plane, boundary, budget, mode, *rest = search.WORLD.unpack_from(world)
    sizes = rest[6:]
    if ((magic, nx, ny, nz, plane, mode) != (b'MNMWLD01', 100, 100, 25, 10000, 1) or
            obj != pool + slot * 0xE4B or not committed_tick <= event[29] <= tick or
            tuple(goal) != committed_goal or rest[:3] != goal or rest[5] != cells or
            not 0 <= boundary <= nz or budget != event[14] or
            sizes != [400, 100, 3000000, sizes[3], 0xD07, 0x198, 0x5C9] or
            not 0 < sizes[3] <= 4096 * 0x164 or sizes[3] % 0x164 or len(world) != search.WORLD.size + sum(sizes)):
        raise ValueError('Ordinary route World disagrees with accepted player order')
    actor_at = search.WORLD.size + sum(sizes[:4])
    if (struct.unpack_from('<I', world, actor_at)[0] != slot or
            struct.unpack_from('<3I', world, actor_at + 8) != event[26:29]):
        raise ValueError('Ordinary route actor or start differs')
    return words, route, world


def verify(events, live, replies, binaries):
    slot = struct.unpack_from('<I', events, 16)[0]
    orders = search.accepted_orders(live, slot)
    traces, closed = read_events(events, slot)
    delivered = []
    fallback = []
    if set(traces) != set(replies):
        raise ValueError('Every observed request needs its own retained reply')
    for ticket, trace in traces.items():
        first = next(iter(trace.values()))
        order = orders.get(first[3:7])
        if not order:
            raise ValueError('Ordinary route response without an accepted Move')
        words, route, world = read_reply(replies[ticket], first, order)
        with tempfile.NamedTemporaryFile(prefix='mnm-ordinary-route-', suffix='.bin') as saved:
            saved.write(world)
            saved.flush()
            outputs = [search.run_json(binary, saved.name) for binary in binaries]
        replay = outputs[0]
        if any(other != replay for other in outputs[1:]):
            raise ValueError('Independent reconstruction builds disagree')
        goal = first[9:12]
        start = first[26:29]
        budget = first[14]
        if not 1 <= budget <= 53 or min(first[12:14]) != budget:
            raise ValueError('Ordinary caller did not supply its declared initial budget')
        common = dict(ticket=ticket, slot=slot, epoch=first[3], generation=first[4],
                      order=first[5], submission=first[6], tick=first[29],
                      goal=goal, start=start, budget=budget)
        if tuple(trace) == (4,):
            spent = first[12] - first[15]
            if (first[18] == 1 and words[15:19] == (0, 0, 0, 0) and
                    0 < spent == first[13] - first[16] <= budget and
                    spent == replay['expansions']):
                fallback.append(dict(**common, sequence=first[1], debit=spent,
                                     original_cache=first[22], replay_stop=replay['stop']))
            continue
        if tuple(trace) != (1, 2, 3):
            raise ValueError('Native route did not complete the offer, copy and motion sequence')
        offered, copied, moved = trace.values()
        if any(row[2:8] != offered[2:8] or row[9:15] != offered[9:15] or
               row[17:21] != offered[17:21] or row[26:30] != offered[26:30]
               for row in (copied, moved)):
            raise ValueError('Native route identity changed before observation')
        count = offered[20]
        remaining = words[16]
        if (not 1 <= count <= 16 or words[15] != 1 or not 0 < remaining < budget or
                (remaining, 0, fnv(route)) != offered[17:20] or words[18] != offered[19] or
                replay['stop'] != 'target_bound' or replay['budget_remaining'] != remaining or
                bytes.fromhex(replay['snapshot_hex']) != route or
                struct.unpack_from('<5I', route) != (*goal, 0, count)):
            raise ValueError('Native route differs from a complete recovered route')
        path = [struct.unpack_from('<3I', route, 20 + 28 * i) for i in range(count)]
        spent = budget - remaining
        if (path[-1] != goal or offered[15:17] != offered[12:14] or
                (offered[12] - copied[15], offered[13] - copied[16]) != (spent, spent) or
                copied[21:23] != (1, 0) or moved[23:26] not in path or
                moved[23:26] == start or not offered[8] == copied[8] <= moved[8]):
            raise ValueError('Native route did not debit, mark, copy and move through the original caller')
        delivered.append(dict(**common, sequence=moved[1], move_tick=moved[8], debit=spent,
                              path=path, observed_cell=moved[23:26], copied_bytes=ROUTE_BYTES,
                              marker=copied[21], cache=copied[22]))
    if not delivered or not any(row['sequence'] > delivered[0]['sequence'] for row in fallback):
        raise ValueError('Missing a native route consumed in gameplay followed by original fallback')
    return dict(delivered=delivered, original_fallback=fallback, graceful_event_footer=closed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('events', type=Path)
    parser.add_argument('orders', type=Path)
    parser.add_argument('recovered', type=Path, nargs='+')
    parser.add_argument('--replies', type=Path, nargs='+', required=True)
    args = parser.parse_args()
    try:
        replies = {}
        for path in args.replies:
            raw = path.read_bytes()
            replies[HEADER.unpack_from(raw)[5]] = raw
        result = verify(args.events.read_bytes(), args.orders.read_bytes(), replies,
                        [binary.resolve(strict=True) for binary in args.recovered])
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, f'{error}\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()
