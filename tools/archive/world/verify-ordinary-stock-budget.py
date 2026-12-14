#!/usr/bin/env python3
"""Verify resumed ordinary Move delivery, arrival and fallback at the stock budget."""
import argparse
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import tempfile

from combat_live import fnv


def local(name):
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), Path(__file__).with_name(name+'.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


resume = local('verify-ordinary-resumed-delivery')
exporter = local('export-menu-support')
STOCK = bytes.fromhex('c7 87 30 02 00 00 35 00 00 00')
SCHEDULER = 0x52A78F


def verify_executable(executable, manifest, route_version=2):
    offset = exporter.image_offset(executable, SCHEDULER, len(STOCK))
    if (manifest.get('ordinary_route_budget_fixture') or
            hashlib.sha256(executable).hexdigest() != manifest['staged_sha256'] or
            executable[offset:offset+len(STOCK)] != STOCK or
            manifest.get('ordinary_route', {}).get('version') != route_version):
        raise ValueError('Expected the hash-verified stock scheduler and requested route mode')
    return offset


def declined_reply(raw, event, accepted):
    if len(raw) != resume.SIZE:
        raise ValueError('Invalid declined share size')
    h = resume.HEADER.unpack_from(raw)
    ticket, slot = event[2], event[7]
    budget, predecessor = event[14], event[30]
    length = h[7]
    world = raw[resume.WORLD_OFFSET:resume.WORLD_OFFSET+length]
    if (h[:7] != (0x31524f4d,2,resume.SIZE,slot,1,ticket,ticket) or
            h[8:14] != (*event[3:7],event[29],budget) or
            h[15:23] != (0,0,0,0,0,predecessor,0,0) or any(h[23:]) or
            not 1 <= budget == min(event[12:14]) <= 53 or
            not resume.continuation.search.WORLD.size <= length <= resume.SIZE-resume.WORLD_OFFSET or
            fnv(world) != h[14]):
        raise ValueError('Declined reply does not match the original cached Move')
    goal, start, obj, cells = resume.continuation.world_identity(world,slot,budget)
    resume.continuation.bind_order(dict(tick=event[29],goal=goal,object=obj,cells=cells,
                                        key=(event[3],slot,*event[4:7])),accepted)
    if goal != event[9:12] or start != event[26:29]:
        raise ValueError('Declined reply changed original actor start or goal')
    return world


def fallback(events, live, replies, binaries):
    slot,traces,_ = resume.groups(events)
    accepted = resume.continuation.search.accepted_orders(live,slot)
    results = []
    for trace in traces.values():
        row = trace.get(resume.FALLBACK)
        if row is None or row[18] != 1 or not row[30]:
            continue
        chain = [row]
        while chain[-1][30]:
            cache = traces.get(chain[-1][30],{})
            if tuple(cache) != (resume.CACHED,):
                raise ValueError('Original fallback lacks a verified exhausted predecessor')
            chain.append(cache[resume.CACHED])
        chain.reverse()
        if any(r[2] not in replies for r in chain):
            raise ValueError('Every original fallback slice requires a retained worker reply')
        if any(r[3:8] != row[3:8] or r[9:12] != row[9:12] or r[26:29] != row[26:29] for r in chain):
            raise ValueError('A fallback chain changed the accepted actor or request')
        if any(b[30] != a[2] or b[29] <= a[29] or b[13] != a[16] for a,b in zip(chain,chain[1:])):
            raise ValueError('A fallback chain changed its request budget or update identity')
        order = accepted.get(row[3:7])
        if order is None:
            raise ValueError('A fallback chain lacks an accepted original Move')
        partial = []
        for r in chain[:-1]:
            expected = resume.reply(replies[r[2]],r,order,2)
            if (r[15:19] != (0,r[13]-r[14],0,5) or r[22] != 1 or
                    r[12] != r[14] or r[13] <= r[14] or expected['debit'] != r[14]):
                raise ValueError('Stock caller did not retain the checked exhausted cache')
            partial.append(expected)
        world = declined_reply(replies[row[2]],row,order)
        original_debit = row[12]-row[15]
        if (not 0 <= original_debit < row[14] or row[13]-row[16] != original_debit or
                row[17] or any(row[19:21]) or row[22]):
            raise ValueError('Stock fallback did not clear the completed search cache')
        for binary in binaries:
            with tempfile.TemporaryDirectory(prefix='mnm-stock-path-') as temporary:
                with resume.continuation.native_replay(binary,Path(temporary)) as replay:
                    for case in partial:
                        native = replay(case)
                        if native.get('status') != 'replayed' or any(
                                native.get(key) != expected for key,expected in case['expected'].items()):
                            raise ValueError('Reconstructed exhausted slice differs from the live cache')
                    result = replay(dict(init=0,world=world))
                    if (result.get('status') != 'replayed' or result.get('stop') != 'queue_empty' or
                            result.get('flag') != 1 or result.get('expansions') != original_debit or
                            result.get('budget_remaining') != row[14]-original_debit):
                        raise ValueError('Declined queue exhaustion disagrees with original fallback debit')
        results.append(dict(tickets=[r[2] for r in chain], ticks=[r[29] for r in chain],
                            order=row[5],slot=slot,start=row[26:29],goal=row[9:12],
                            slice_budgets=[r[14] for r in chain],
                            original_debits=[case['debit'] for case in partial]+[original_debit]))
    if not any(case['slice_budgets'][0] == 53 for case in results):
        raise ValueError('No original fallback after a full stock-budget search slice')
    return results


def motion(live, slot, identity, start, goal, ready):
    search = resume.continuation.search
    commit, accepted_goal, _ = search.accepted_orders(live,slot)[identity]
    if goal != accepted_goal or ready < commit:
        raise ValueError('Motion must follow the accepted original Move')
    epoch, generation, order, _ = identity
    first = None
    for offset in range(64,len(live)-511,512):
        row = search.LIVE_ROW.unpack_from(live,offset)
        if (row[4:8] != (1,slot,generation,epoch) or row[11] != order or
                row[15] or row[3] < ready):
            continue
        cell = row[40:43]
        if first is None and cell != start:
            first = row[3], cell
        if first and cell == goal:
            return dict(order=order,commit_tick=commit,route_ready_tick=ready,first_tick=first[0],
                        first_cell=first[1],arrival_tick=row[3],ticks_to_first_cell=first[0]-commit,
                        ticks_to_arrival=row[3]-commit)
    raise ValueError('No same-order movement and arrival in the original World')


def delivery(events, live, replies, binaries):
    result = resume.verify(events,live,replies,binaries)
    _, traces, _ = resume.groups(events)
    for route in result['routes']:
        first, last = route['tickets'][0], route['tickets'][-1]
        original = traces[first][resume.CACHED]
        copied = traces[last][resume.COPIED]
        budgets = [traces[ticket][resume.CACHED][14] for ticket in route['tickets'][:-1]] + [copied[14]]
        if 53 not in budgets or any(b > 53 for b in budgets) or original[12] != budgets[0]:
            raise ValueError('Resumed delivery lacks the full stock World budget')
        if any(next_tick != tick+1 for tick,next_tick in zip(route['ticks'],route['ticks'][1:])):
            raise ValueError('The verified stock-budget slices must be on consecutive World ticks')
        observed = motion(live,route['slot'],copied[3:7],route['start'],route['goal'],copied[29])
        if observed['first_cell'] != route['observed_cell']:
            raise ValueError('First World position differs from the native route consumption event')
        scratch = replies[last][resume.ROUTE_OFFSET:resume.WORLD_OFFSET]
        route.update(slice_budgets=budgets,motion=observed,
                     returned_route_sha256=hashlib.sha256(scratch).hexdigest())
    return result


def original_comparison(baseline, native, binaries):
    verify_executable((baseline/'game/Chaos.exe').read_bytes(),
                      json.loads((baseline/'manifest.json').read_bytes()),route_version=None)
    continuation = resume.continuation
    tape = continuation.SearchTape(io.BytesIO((baseline/'ordinary-search.bin').read_bytes()))
    rows = {row['sequence']:row for row in tape.poll()}
    if not rows or tape.stream.read(1):
        raise ValueError('Incomplete original search record')
    live = (baseline/'combat-live.bin').read_bytes()
    orders = continuation.search.accepted_orders(live,tape.slot)
    results = []
    for route in native['routes']:
        for last in rows.values():
            if (route['slot'] != tape.slot or route['goal'] != last['goal'] or
                    route['start'] != last['start'] or last['expect']['stop'] != 'target_bound'):
                continue
            chain = [last]
            while chain[-1]['predecessor']:
                chain.append(rows[chain[-1]['predecessor']])
            chain.reverse()
            identity = continuation.order_key(last)
            for binary in binaries:
                with tempfile.TemporaryDirectory(prefix='mnm-stock-original-') as temporary:
                    state = continuation.Continuation()
                    with continuation.native_replay(binary,Path(temporary)) as replay:
                        for call in chain:
                            continuation.bind_order(call,orders[identity])
                            output = state.step(call,replay)
                            if continuation.order_key(call) != identity or not output.get('matched'):
                                raise ValueError('Original search slice differs from reconstructed replay')
            scratch = bytes.fromhex(last['expect']['snapshot_hex'])
            debits = [call['expect']['expansions'] for call in chain]
            budgets = [call['expect']['budget_remaining']+debit for call,debit in zip(chain,debits)]
            observed = motion(live,tape.slot,identity,last['start'],last['goal'],last['tick'])
            digest = hashlib.sha256(scratch).hexdigest()
            results.append(dict(start=last['start'],goal=last['goal'],slot=tape.slot,
                                slice_budgets=budgets,debits=debits,motion=observed,
                                returned_route_sha256=digest,
                                full_route_scratch_match=digest==route['returned_route_sha256'],
                                slice_budgets_match=budgets==route['slice_budgets'], original_footer=tape.completed))
    return results


def verify(executable, manifest, events, live, replies, binaries, baseline=None):
    offset = verify_executable(executable,manifest)
    native = delivery(events,live,replies,binaries)
    result = dict(stock_scheduler=dict(address=SCHEDULER,offset=offset,instruction=STOCK.hex(),budget=53),
                  delivery=native,fallback_chains=fallback(events,live,replies,binaries),
                  time_domain='original World ticks')
    if baseline is not None:
        result['original_comparison'] = original_comparison(baseline,native,binaries)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('session', type=Path)
    parser.add_argument('replay', type=Path, nargs='+')
    parser.add_argument('--replies', type=Path, nargs='+', required=True)
    parser.add_argument('--baseline', type=Path, help='Original-search-only session for the same campaign workload')
    args = parser.parse_args()
    paths = args.session
    try:
        replies = {}
        for path in args.replies:
            raw = path.read_bytes()
            ticket = resume.HEADER.unpack_from(raw)[5]
            if ticket in replies:
                raise ValueError('Repeated shared reply ticket')
            replies[ticket] = raw
        result = verify((paths/'game/Chaos.exe').read_bytes(),json.loads((paths/'manifest.json').read_bytes()),
                        (paths/'ordinary-route-events.bin').read_bytes(),(paths/'combat-live.bin').read_bytes(),
                        replies,[p.resolve(strict=True) for p in args.replay],args.baseline)
    except (OSError,ValueError,KeyError,struct.error) as error:
        parser.exit(1,f'{error}\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()
