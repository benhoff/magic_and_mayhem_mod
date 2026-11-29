#!/usr/bin/env python3
"""Drive the calibrated ordinary route after a verified campaign save load."""
import argparse
import json
import os
from pathlib import Path
import sqlite3
import struct
import time

from navigation_fixture import load, verify_seed, legs


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--seconds', type=int, required=True)
    p.add_argument('--fixture', type=Path)
    p.add_argument('--call-stages', action='store_true')
    p.add_argument('--capture-only', action='store_true')
    p.add_argument('--minimap-terrain', choices=('compare', 'timing', 'compose-timing', 'compose-compare', 'compose-default'))
    arms=p.add_mutually_exclusive_group()
    arms.add_argument('--reply-wake-abba', action='store_true')
    arms.add_argument('--pacer-deadline-abba', nargs='?', const='compare', choices=('compare','reverse'))
    arms.add_argument('--pacer-load', action='store_true')
    arms.add_argument('--world-state-load', action='store_true')
    args = p.parse_args()
    if not (args.pacer_load or args.world_state_load) and args.fixture is None:
        p.error('A verified ordinary route fixture is required')
    database = args.output/'control.sqlite3'

    def state():
        with sqlite3.connect(database) as connection:
            return {key: json.loads(value) for key, value in connection.execute('SELECT key,value FROM state')}

    def record(key, value):
        with sqlite3.connect(database) as connection:
            connection.execute('CREATE TABLE IF NOT EXISTS scenario(key TEXT PRIMARY KEY,value TEXT)')
            connection.execute('INSERT OR REPLACE INTO scenario VALUES(?,?)', (key, json.dumps(value)))

    def wait(predicate, timeout):
        until = time.monotonic() + timeout
        while time.monotonic() < until:
            values = state()
            ready = predicate(values)
            if ready:
                return ready
            if values.get('complete'):
                break
            time.sleep(.1)
        raise ValueError('Private campaign state deadline')

    def send(kind, **body):
        with sqlite3.connect(database) as connection:
            request = connection.execute('INSERT INTO commands(kind,payload) VALUES(?,?)',
                                         (kind, json.dumps(body))).lastrowid
        until = time.monotonic()+15
        while time.monotonic() < until:
            with sqlite3.connect(database) as connection:
                result = connection.execute('SELECT done,result FROM commands WHERE id=?',
                                            (request,)).fetchone()
            if result and result[0]:
                return json.loads(result[1])
            time.sleep(.05)
        raise ValueError('Private input acknowledgement deadline')

    def world(values):
        if not values.get('session'):
            return None
        path = Path(values['session'])/'channel.bin.gameplay'
        try:
            raw = path.read_bytes()
            if raw != path.read_bytes() or len(raw) != 32:
                return None
        except OSError:
            return None
        words = struct.unpack('<8I', raw)
        if words[:4] == (0x474d4e4d, 0x31535046, 1, 32) and not words[4]&1 and words[7] == 1:
            return words[5:7]
        return None

    def minimap(values):
        session = values.get('session')
        if session is None:
            return None
        try:
            with (Path(session)/'minimap-terrain.bin').open('rb') as source:
                raw = source.read(100)
        except FileNotFoundError:
            return None
        if len(raw) != 100 or raw[:8] not in (b'MNMMAP01', b'MNMMAP02', b'MNMMAP03', b'MNMMAP04'):
            raise ValueError('Invalid minimap channel')
        words = struct.unpack('<25I', raw)
        if words[5] and words[5] == words[6] and words[7] == 1:
            if raw[:8] in (b'MNMMAP02', b'MNMMAP03', b'MNMMAP04') and not words[24]:
                return None
            return dict(sequence=words[5], orientation=words[12], background=words[18],
                        center=words[10:12], origin=words[13:15], grid=words[8:10])
        return None

    try:
        if not (args.pacer_load or args.world_state_load):
            fixture = load(args.fixture)
            verify_seed(fixture, args.output/'saves/navigation.sav')
            route = legs(fixture, args.seconds)
        wait(lambda values: values.get('menu', [0]*4)[2:4] == [3, 1],
             250 if args.minimap_terrain else 150)
        send('click', x=550, y=540)
        send('wait', seconds=2)
        send('key', keysym=65293)
        wait(lambda values: (world(values) or (0, 0))[1] > 0, 50)
        send('click', x=550, y=400)
        first = world(state())
        if not first:
            raise ValueError('Missing first stable World counter')
        wait(lambda values: (current := world(values)) and current[0] == first[0]
             and current[1] > first[1], 10)
        if args.pacer_load:
            wait(lambda values: (current := world(values)) and current[0] == first[0]
                 and current[1] >= first[1]+120, 30)
            record('dense_load', world(state()))
            return 0
        if args.world_state_load:
            send('key', keysym=65481)
            send('key', keysym=65480)
            start = world(state())
            if not start:
                raise ValueError('Dense caller-state opening missing')
            wait(lambda values: (current := world(values)) and current[0] == start[0]
                 and current[1] >= start[1]+256, 120)
            send('key', keysym=65480)
            record('dense_load', dict(start=start, end=world(state())))
            return 0
        if args.capture_only:
            send('wait', seconds=1)
            record('loaded', world(state()))
            return 0
        send('key', keysym=48+fixture['group'])
        if fixture['focus_group']:
            send('key', keysym=65473)
        send('wait', seconds=2)
        if args.call_stages:
            send('key', keysym=65481)
        abba = args.reply_wake_abba or args.pacer_deadline_abba
        modes = (0, 1, 1, 0) if abba else (None,)
        if args.pacer_deadline_abba == 'reverse':
            modes = (1, 0, 0, 1)
        if abba:
            route = route[:2 if args.pacer_deadline_abba else 4]
        if args.pacer_deadline_abba:
            from pacer_deadline import FILE, counters
        for epoch, mode in enumerate(modes):
            if args.reply_wake_abba:
                session = Path(state()['session'])
                path = session/'world-continuous.bin.reply-wake-v1'/'notify'
                with path.open('r+b', buffering=0) as transport:
                    if transport.read(8) != b'MNMACK01' or os.fstat(transport.fileno()).st_size != 16:
                        raise ValueError('Invalid shared World reply wake sidecar')
                    if os.pwrite(transport.fileno(), struct.pack('<I', mode), 8) != 4:
                        raise ValueError('Incomplete reply mode update')
                send('wait', seconds=1)
            elif args.pacer_deadline_abba:
                path = Path(state()['session'])/FILE
                with path.open('r+b', buffering=0) as control:
                    counters(control.read())
                    if os.pwrite(control.fileno(), struct.pack('<I', mode), 16) != 4:
                        raise ValueError('Incomplete pacer mode update')
                send('wait', seconds=1)
                before = counters(path.read_bytes())
            send('key', keysym=65480)
            first = world(state())
            for x, y in route:
                send('key', keysym=48+fixture['group'])
                send('click', x=x, y=y, button=3, settle_ms=100)
                send('wait', seconds=fixture['leg_seconds'])
            send('key', keysym=65480)
            final = world(state())
            if not first or not final or final[0] != first[0] or final[1] <= first[1]:
                raise ValueError('The saved World stopped advancing')
            key = 'measurement' if mode is None else f'wake_epoch_{epoch}'
            result = {'fixture': fixture['id'], 'start': first, 'end': final,
                      'mode': mode, 'route': route}
            if args.pacer_deadline_abba:
                key = f'pacer_epoch_{epoch}'
                result.update(counters_before=before, counters_after=counters(path.read_bytes()))
            record(key,result)
        if args.minimap_terrain in ('compare', 'compose-compare', 'compose-default'):
            rotations = [wait(minimap, 10)]
            if args.minimap_terrain == 'compose-compare':
                send('capture')
            for _ in range(4):
                send('key', keysym=46)
                previous = rotations[-1]
                rotations.append(wait(lambda values: (current := minimap(values))
                                      and current['sequence'] > previous['sequence']
                                      and current['orientation'] != previous['orientation'] and current, 10))
            record('minimap_rotations', rotations)
            if {step['orientation'] for step in rotations} != {0, 1, 2, 3}:
                raise ValueError('Did not observe all four requested rotations')
            before = rotations[-1]
            if args.minimap_terrain != 'compare':
                # This point is inside the right side of the saved route's
                # minimap diamond in the private Workshop window.
                point = (975, 132)
                send('click', x=point[0], y=point[1])
                moved = wait(lambda values: (current := minimap(values))
                             and current['sequence'] > before['sequence']
                             and current['background'] == before['background']
                             and current['orientation'] == before['orientation']
                             and current['center'] != before['center'] and current, 10)
                record('minimap_click', dict(point=point, before=before, after=moved))
                before = moved
            send('key', keysym=65307)
            wait(lambda values: values.get('menu', [0]*4)[2:4] == [17, 1], 15)
            send('key', keysym=32)
            wait(lambda values: values.get('menu', [0]*4)[2:4] == [12, 1], 15)
            send('key', keysym=65364)
            send('key', keysym=65293)
            after = wait(lambda values: (current := minimap(values))
                         and current['background'] > before['background'] and current, 30)
            send('wait', seconds=2)
            record('minimap_reload', dict(before=before, after=after))
        return 0
    except (OSError, ValueError, sqlite3.Error) as error:
        record('error', str(error))
        return 1
    finally:
        try:
            send('finish')
        except (OSError, ValueError, sqlite3.Error):
            pass


if __name__ == '__main__':
    raise SystemExit(main())
