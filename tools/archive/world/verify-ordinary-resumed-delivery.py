#!/usr/bin/env python3
"""Verify an original cached budget stop followed by resumed native delivery."""
import argparse
import importlib.util
import json
from pathlib import Path
import struct
import tempfile

from combat_live import fnv
from ordinary_route_launch import HEADER, SIZE

SPEC = importlib.util.spec_from_file_location(
    'continuation', Path(__file__).with_name('observe-ordinary-continuation.py'))
continuation = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(continuation)

EVENT = struct.Struct('<32I')
REPLIES = 24
OFFERED, COPIED, MOVED, FALLBACK, MISMATCH, CLOSED, CACHED = range(1, 8)
ROUTE_OFFSET = HEADER.size
WORLD_OFFSET = ROUTE_OFFSET + 524


def groups(data):
    if len(data) < 64:
        raise ValueError('Missing resumed route event header')
    slot = struct.unpack_from('<I', data, 16)[0]
    expected = struct.pack('<8s14I', b'MNMORD02', 2, 32, slot, 32, 0x40209CA7, *([0]*9))
    if slot >= 256 or data[:64] != expected:
        raise ValueError('Invalid resumed route header')
    rows = {}
    pos = 64
    sequence = 0
    while len(data)-pos >= EVENT.size:
        raw = data[pos:pos+EVENT.size]
        row = EVENT.unpack(raw)
        kind, ordinal, ticket = row[:3]
        sequence += 1
        trace = rows.setdefault(ticket, {})
        if (sequence > 128 or ordinal != sequence or not 1 <= ticket <= REPLIES or
                row[7] != slot or kind not in (CACHED, OFFERED, COPIED, MOVED, FALLBACK) or
                kind in trace or fnv(raw[:-4]) != row[31] or row[30] >= ticket):
            raise ValueError('Invalid resumed route event')
        trace[kind] = row
        pos += EVENT.size
    tail = data[pos:]
    if tail and tail != struct.pack('<16I', CLOSED, sequence, 0, *([0]*13)):
        raise ValueError('Incomplete or failed resumed route trace')
    return slot, rows, bool(tail)


def reply(raw, event, accepted, state):
    if len(raw) != SIZE:
        raise ValueError('Invalid shared route snapshot size')
    h = HEADER.unpack_from(raw)
    ticket = event[2]
    slot = event[7]
    predecessor = event[30]
    init = int(not predecessor)
    budget = event[14]
    length = h[7]
    scratch = raw[ROUTE_OFFSET:WORLD_OFFSET]
    world = raw[WORLD_OFFSET:WORLD_OFFSET+length]
    if (h[:7] != (0x31524f4d,2,SIZE,slot,1,ticket,ticket) or
            h[8:14] != (*event[3:7],event[29],budget) or
            h[19:21] != (init,predecessor) or any(h[23:]) or
            not 1 <= budget == min(event[12:14]) <= 53 or
            not continuation.search.WORLD.size <= length <= SIZE-WORLD_OFFSET or
            fnv(world) != h[14] or fnv(scratch) != h[18] or
            (h[15],h[16],h[18]) != (state,event[17],event[19])):
        raise ValueError('Route reply or cached predecessor differs from the event')
    goal,start,obj,cells = continuation.world_identity(world,slot,budget)
    continuation.bind_order(dict(tick=event[29],goal=goal,object=obj,cells=cells,
                                 key=(event[3],slot,*event[4:7])),accepted)
    if goal != event[9:12] or start != event[26:29] or h[21] >= 250000:
        raise ValueError('Route reply differs from the original actor or destination')
    fields = struct.unpack_from('<5I',scratch)
    count = event[20]
    if fields != (*goal,0,count) or count > 16:
        raise ValueError('Invalid resumed route scratch')
    debit = budget-h[16]
    expected = dict(stop='budget_exhausted' if state==2 else 'target_bound', flag=state==1,
                    expansions=debit,budget_remaining=h[16],best_node=cells+12*h[21],
                    best_priority=struct.unpack_from('<i',raw,17*4)[0],best_heuristic=h[22],
                    snapshot_hex=scratch.hex())
    path = [struct.unpack_from('<3I',scratch,20+28*i) for i in range(count)]
    return dict(init=init,world=world,expected=expected,path=path,debit=debit)


def verify(events, live, replies, binaries):
    slot, traces, closed = groups(events)
    orders = continuation.search.accepted_orders(live,slot)
    results = []
    for ticket, trace in traces.items():
        if ticket not in replies or tuple(trace) != (OFFERED,COPIED,MOVED):
            continue
        offered,copied,moved = trace.values()
        if not offered[30]:
            continue
        cached_rows = []
        predecessor = offered[30]
        while predecessor:
            old = traces.get(predecessor,{})
            if tuple(old) != (CACHED,) or predecessor not in replies:
                raise ValueError('The delivered continuation lacks a checked original cache')
            row = old[CACHED]
            cached_rows.insert(0,row)
            predecessor = row[30]
        chain = [*cached_rows,offered]
        order = orders.get(offered[3:7])
        if not order or any(r[3:8] != offered[3:8] or r[9:12] != offered[9:12] or
                            r[26:29] != offered[26:29] for r in chain + [copied,moved]):
            raise ValueError('Cached or delivered route changed accepted identity')
        if any(a[29] >= b[29] or b[30] != a[2] or a[16] != b[13]
               for a,b in zip(chain,chain[1:])):
            raise ValueError('Original request cache or World tick chain disagrees')
        replay_inputs = []
        for row in cached_rows:
            p = reply(replies[row[2]],row,order,2)
            if (row[15:19] != (0,row[13]-row[14],0,5) or row[22] != 1 or
                    row[12] != row[14] or row[13] <= row[14] or p['debit'] != row[14]):
                raise ValueError('The original exhausted slice did not cache its expected work')
            replay_inputs.append(p)
        p = reply(replies[ticket],offered,order,1)
        replay_inputs.append(p)
        if (not 0 < p['debit'] < offered[14] or not p['path'] or p['path'][-1] != offered[9:12] or
                offered[15:17] != offered[12:14] or copied[21:23] != (1,0) or
                (offered[12]-copied[15],offered[13]-copied[16]) != (p['debit'],p['debit']) or
                any(r[17:21] != offered[17:21] or r[30] != offered[30] for r in (copied,moved)) or
                moved[23:26] == offered[26:29] or moved[23:26] not in p['path']):
            raise ValueError('Original caller did not copy, debit and consume resumed scratch')
        for binary in binaries:
            with tempfile.TemporaryDirectory(prefix='mnm-resumed-route-') as tmp:
                with continuation.native_replay(binary,Path(tmp)) as replay:
                    for case in replay_inputs:
                        output = replay(case)
                        if output.get('status') != 'replayed' or any(output.get(k) != v for k,v in case['expected'].items()):
                            raise ValueError('Owned sequence replay disagrees with the captured reply')
        results.append(dict(tickets=[r[2] for r in chain],ticks=[r[29] for r in chain],
                            debits=[r['debit'] for r in replay_inputs],slot=slot,order=offered[5],
                            start=offered[26:29],goal=offered[9:12],path=p['path'],
                            observed_cell=moved[23:26],copy_bytes=524))
    if not results:
        raise ValueError('No resumed native route was consumed in the original game')
    return dict(routes=results,footer=closed,original_fallbacks=sum(FALLBACK in t for t in traces.values()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('events',type=Path)
    parser.add_argument('orders',type=Path)
    parser.add_argument('replay',type=Path,nargs='+')
    parser.add_argument('--replies',type=Path,nargs='+',required=True)
    args = parser.parse_args()
    try:
        replies = {}
        for path in args.replies:
            raw = path.read_bytes()
            ticket = HEADER.unpack_from(raw)[5]
            if ticket in replies:
                raise ValueError('Repeated shared reply ticket')
            replies[ticket] = raw
        result = verify(args.events.read_bytes(),args.orders.read_bytes(),replies,
                        [binary.resolve(strict=True) for binary in args.replay])
    except (OSError,ValueError,struct.error) as error:
        parser.exit(1,f'{error}\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()
