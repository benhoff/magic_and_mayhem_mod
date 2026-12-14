#!/usr/bin/env python3
"""Replay guarded original Move slices as they arrive in an owned campaign."""
import argparse
from contextlib import contextmanager
import importlib.util
import json
import math
import os
from pathlib import Path
import select
import struct
import subprocess
import tempfile
import time

from combat_live import fnv

def local_tool(name):
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), Path(__file__).with_name(name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module

search = local_tool('compare-ordinary-search')
moves = local_tool('observe-live-move-shadow')
MAX_CALLS = 16
MAX_BYTES = 56 * 1024 * 1024
RECEIVER = 0x6C4BD0
CALLER = 0x5131B8


class SearchTape:
    def __init__(self, stream):
        self.stream = stream
        self.slot = None
        self.sequence = 0
        self.total = 0
        self.completed = False

    def poll(self):
        if self.completed:
            if self.stream.read(1):
                raise ValueError('Data after the cached search footer')
            return
        if self.slot is None:
            raw = self.stream.read(64)
            if len(raw) < 64:
                self.stream.seek(0)
                return
            magic, version, count, route, cap, slot, build, *reserved = search.HEADER.unpack(raw)
            if ((magic, version, count, route, cap, build) != (b'MNMOMS02', 2, 24, 524, MAX_CALLS, 0x40209CA7)
                    or slot >= 256 or any(reserved)):
                raise ValueError('Invalid cached search sequence header')
            self.slot = slot
        while True:
            at = self.stream.tell()
            raw = self.stream.read(search.RECORD.size)
            if len(raw) < search.RECORD.size:
                if len(raw) == 64 and struct.unpack_from('<I', raw)[0] == 0:
                    footer = struct.unpack('<16I', raw)
                    if footer[1] != self.sequence or footer[2] not in (1, 2) or any(footer[3:]):
                        raise ValueError('Invalid cached search sequence completion')
                    self.completed = True
                else:
                    self.stream.seek(at)
                return
            (size, sequence, epoch, slot, generation, order, submission, tick, caller, receiver,
             init, budget, remaining, stop, flag, best, length, world_hash, route_hash,
             heuristic, priority, predecessor, zero, checksum) = search.RECORD.unpack(raw)
            if (slot != self.slot or sequence != self.sequence + 1 or sequence > MAX_CALLS or
                    not all((epoch, generation, order, submission, tick)) or (caller, receiver) != (CALLER, RECEIVER) or
                    (init, bool(predecessor)) not in ((1, False), (0, True)) or predecessor >= sequence or
                    not 0 <= remaining <= budget <= 4096 or not budget or stop not in search.STOPS or
                    flag != (stop != 1) or (stop == 1 and remaining) or zero or checksum != fnv(raw[:-4]) or
                    size != search.RECORD.size + 524 + length or length < search.WORLD.size or
                    size > search.MAX_PACKET or self.total + size > MAX_BYTES):
                raise ValueError('Invalid cached search sequence record')
            route = self.stream.read(524)
            world = self.stream.read(length)
            if len(route) != 524 or len(world) != length:
                self.stream.seek(at)
                return
            if fnv(route) != route_hash or fnv(world) != world_hash:
                raise ValueError('Cached search route or World checksum')
            world_meta = world_identity(world, slot, budget)
            goal, start, object_token, cells = world_meta
            waypoints = struct.unpack_from('<I', route, 16)[0]
            if struct.unpack_from('<3i', route) != goal or waypoints > 16:
                raise ValueError('Invalid cached route scratch')
            self.sequence = sequence
            self.total += size
            yield dict(sequence=sequence, key=(epoch, slot, generation, order, submission), tick=tick,
                       init=init, predecessor=predecessor, world=world, goal=goal, start=start,
                       object=object_token, cells=cells, expect=dict(stop=search.STOPS[stop],
                       budget_remaining=remaining, expansions=budget-remaining, flag=flag,
                       best_node=best, best_heuristic=heuristic, best_priority=struct.unpack('<i',
                       struct.pack('<I', priority))[0], snapshot_hex=route.hex()))


def world_identity(world, slot, budget):
    magic, obj, nx, ny, nz, plane, boundary, actual, mode, x, y, z, _, slope, cells, *sizes = search.WORLD.unpack_from(world)
    if (magic != b'MNMWLD01' or mode != 1 or actual != budget or not math.isfinite(slope) or
            not 4 <= nx <= 256 or not 4 <= ny <= 256 or not 1 <= nz <= 32 or
            plane != nx * ny or not 0 <= boundary <= nz or not cells or
            sizes != [ny*4, nz*4, plane*nz*12, sizes[3], 0xD07, 0x198, 0x5C9] or
            not 0 < sizes[3] <= 4096*0x164 or sizes[3] % 0x164 or len(world) != search.WORLD.size + sum(sizes)):
        raise ValueError('Cached search World selectors')
    at = search.WORLD.size + sum(sizes[:4])
    start = struct.unpack_from('<3i', world, at + 8)
    if (struct.unpack_from('<I', world, at)[0] != slot or
            not all(0 <= a < nx and 0 <= b < ny and 0 <= c < nz for a,b,c in (start,(x,y,z)))):
        raise ValueError('Cached search geometry or actor slot')
    return (x,y,z), start, obj, cells


def sealed_live(path, slot):
    with path.open('rb') as source:
        raw = source.read(128 + 8192 * search.LIVE_ROW.size + 1)
    if len(raw) > 128 + 8192 * search.LIVE_ROW.size:
        raise ValueError('Cached search live identity exceeds its limit')
    end = 64 + max(0, (len(raw)-64)//search.LIVE_ROW.size)*search.LIVE_ROW.size
    return search.accepted_orders(raw[:end], slot)


def order_key(call):
    epoch, _, generation, order, submission = call['key']
    return epoch, generation, order, submission


def bind_order(call, accept):
    tick, goal, (pool, cells) = accept
    if (tick > call['tick'] or goal != call['goal'] or
            call['object'] != pool + call['key'][1]*0xE4B or cells != call['cells']):
        raise ValueError('Cached search entry disagrees with accepted ordinary Move')


@contextmanager
def native_replay(binary, directory):
    pipe = directory/'slices'
    os.mkfifo(pipe)
    world = directory/'world.bin'
    with os.fdopen(os.open(pipe, os.O_RDWR | os.O_CLOEXEC), 'w', buffering=1) as commands:
        worker = subprocess.Popen(['stdbuf', '-oL', str(binary), '--sequence', str(pipe)],
                                  stdout=subprocess.PIPE, text=True)
        try:
            def slice_(call):
                world.write_bytes(call['world'])
                commands.write(f'{RECEIVER} {call["init"]} {json.dumps(str(world))}\n')
                worker_out = worker.stdout
                if not select.select([worker_out], [], [], 5)[0]:
                    raise TimeoutError('Owned reconstruction did not finish its slice')
                line = worker_out.readline()
                if not line:
                    raise ValueError('Owned reconstruction exited during a slice')
                return json.loads(line)
            yield slice_
            commands.close()
            if worker.wait(timeout=5):
                raise ValueError('Owned reconstruction exited unsuccessfully')
        finally:
            if worker.poll() is None:
                worker.kill()
                worker.wait()
            worker.stdout.close()
            pipe.unlink()


class Continuation:
    """One retained pending request. Capture order/lifetime bindings govern output."""
    def __init__(self):
        self.pending = None
        self.last = None
        self.retired = set()
        self.shadow = None

    def step(self, call, replay):
        key = call['key']
        if key[1:4] in self.retired:
            return dict(event='refused', key=key, sequence=call['sequence'], reason='retired')
        if call['init']:
            self.last = None
            self.pending = None
        elif (self.pending != key or self.last is None or
              call['predecessor'] != self.last['sequence'] or call['tick'] < self.last['tick'] or
              any(call[k] != self.last[k] for k in ('start', 'goal', 'object', 'cells'))):
            return dict(event='refused', key=key, sequence=call['sequence'], reason='missing_current_predecessor')
        native = replay(call)
        matched = native.get('status') == 'replayed' and all(native.get(k) == v for k,v in call['expect'].items())
        self.last = call if matched else None
        self.pending = key if matched and native['stop'] == 'budget_exhausted' else None
        return dict(event='slice', key=key, tick=call['tick'], sequence=call['sequence'], init=call['init'],
                    predecessor=call['predecessor'], start=call['start'], goal=call['goal'], matched=matched,
                    native={k:native.get(k) for k in call['expect'] if k!='snapshot_hex'})

    def fence(self, kind, key, tick):
        if kind == moves.CAPTURE:
            self.shadow = key[1:]
            return None
        if kind == moves.REJECTED:
            return None
        actor_key = self.shadow
        if kind in (1, 7) and self.pending is not None:
            actor_key = self.pending[1:4]
        if actor_key is not None and (kind in (1, 7) or key[1:] == actor_key):
            self.shadow = None
            self.retired.add(actor_key)
            pending = self.pending is not None and self.pending[1:4] == actor_key
            if pending:
                self.pending = self.last = None
            return dict(event='retired', key=actor_key, tick=tick, reason=moves.CAUSES[kind],
                        discarded_pending=pending)
        return None


def follow(paths, binary, deadline, directory):
    search_path, live_path, shadow_path = paths
    while not all(p.is_file() and p.stat().st_size >= 64 for p in paths):
        if time.monotonic() >= deadline:
            raise TimeoutError('Original Move observation streams did not open')
        time.sleep(.05)
    with search_path.open('rb') as stream, shadow_path.open('rb') as states, native_replay(binary,directory) as replay:
        tape = SearchTape(stream)
        shadow = moves.MoveTrace(states)
        state = Continuation()
        queued = []
        lifecycle = []
        while time.monotonic() < deadline:
            queued.extend(tape.poll())
            lifecycle.extend(shadow.poll())
            if queued:
                orders = sealed_live(live_path,tape.slot)
            while queued and order_key(queued[0]) in orders:
                call = queued.pop(0)
                order = call['key'][3]
                bind_order(call, orders[order_key(call)])
                # Order reversals from reload are retired by the shadow epoch,
                # regardless of the original simulation clock resetting.
                while lifecycle and (lifecycle[0][0]==moves.CAPTURE or lifecycle[0][2]<call['tick']):
                    kind,key,at,_,_ = lifecycle.pop(0)
                    if kind==moves.CAPTURE and key[3]>order:
                        lifecycle.insert(0,(kind,key,at,None,None))
                        break
                    if event:=state.fence(kind,key,at):
                        yield event
                yield state.step(call,replay)
            if not queued:
                for kind,key,at,_,_ in lifecycle:
                    if event:=state.fence(kind,key,at):
                        yield event
                lifecycle.clear()
            if tape.completed and shadow.closed:
                if queued:
                    raise ValueError('Cached search entry has no accepted order in the sealed stream')
                yield dict(event='closed', calls=tape.sequence)
                return
            time.sleep(.025)
    raise TimeoutError('Original Move traces did not finish before the deadline')


def compare(search_path, live_path, binary, directory, allow_sealed_prefix=False):
    """Recheck a sealed acquisition without depending on observer polling cadence."""
    with search_path.open('rb') as stream, native_replay(binary, directory) as replay:
        tape = SearchTape(stream)
        state = Continuation()
        orders = None
        for call in tape.poll():
            if orders is None:
                orders = sealed_live(live_path, tape.slot)
            accept = orders.get(order_key(call))
            if accept is None:
                raise ValueError('Cached search entry lacks its accepted order')
            bind_order(call, accept)
            yield state.step(call, replay)
        if not tape.sequence or stream.read(1) or (not tape.completed and not allow_sealed_prefix):
            raise ValueError('No complete original cached search acquisition')
        yield dict(event='closed' if tape.completed else 'sealed_prefix', calls=tape.sequence)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('search', type=Path)
    parser.add_argument('identity', type=Path)
    parser.add_argument('moves', type=Path)
    parser.add_argument('route_replay', type=Path)
    parser.add_argument('--compare-only', action='store_true', help='Compare a sealed acquisition without polling live fences')
    parser.add_argument('--allow-sealed-prefix', action='store_true', help='Accept complete packets through EOF when a private capture stopped before its footer')
    parser.add_argument('--seconds', type=int, default=120, choices=range(1,901), metavar='1..900')
    args = parser.parse_args()
    if args.allow_sealed_prefix and not args.compare_only:
        parser.error('--allow-sealed-prefix requires --compare-only')
    try:
        with tempfile.TemporaryDirectory(prefix='mnm-route-continuation-') as directory:
            binary = args.route_replay.resolve(strict=True)
            if args.compare_only:
                results = compare(args.search, args.identity, binary, Path(directory), args.allow_sealed_prefix)
            else:
                results = follow((args.search,args.identity,args.moves),binary,time.monotonic()+args.seconds,Path(directory))
            for row in results:
                print(json.dumps(row),flush=True)
    except (OSError, ValueError, TimeoutError, subprocess.SubprocessError, struct.error) as error:
        parser.exit(1,f'{error}\n')


if __name__ == '__main__':
    main()
