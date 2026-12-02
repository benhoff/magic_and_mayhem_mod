#!/usr/bin/env python3
"""Drive a calibrated saved route with sustained ordinary movement input."""
import argparse
import json
from pathlib import Path
import sqlite3
import struct
import time
import sys
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from navigation_fixture import load,verify_seed,legs


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True);p.add_argument('--seconds',type=int,default=40);p.add_argument('--fixture',type=Path,default=ROOT/'tests/fixtures/navigation-active-route.json');p.add_argument('--production-cadence',action='store_true');p.add_argument('--route-legs',type=int,choices=(2,4,6,8));p.add_argument('--hostile-observation', action='store_true')
    p.add_argument('--summon-quick-battle', action='store_true')
    p.add_argument('--summon-observation', action='store_true',
                   help='Observe a loaded battle with no player-issued orders')
    p.add_argument('--kind13-observation', action='store_true',
                   help='Replay the saved movement fixture while observing kind 13 candidates')
    a=p.parse_args()
    database=a.output/'control.sqlite3'
    def state():
        with sqlite3.connect(database)as c:return {k:json.loads(v)for k,v in c.execute('SELECT key,value FROM state')}
    def mark(key,value):
        with sqlite3.connect(database)as c:
            c.execute('CREATE TABLE IF NOT EXISTS scenario(key TEXT PRIMARY KEY,value TEXT)')
            c.execute('INSERT OR REPLACE INTO scenario VALUES(?,?)',(key,json.dumps(value)))
    def wait(test,seconds,phase):
        until=time.monotonic()+seconds
        while time.monotonic()<until:
            d=state()
            if test(d):return d
            if d.get('complete'):raise ValueError('Probe completed before controller')
            time.sleep(.1)
        raise ValueError('Controller deadline waiting for '+phase)
    def send(kind,**body):
        with sqlite3.connect(database)as c:ident=c.execute('INSERT INTO commands(kind,payload)VALUES(?,?)',(kind,json.dumps(body))).lastrowid
        until=time.monotonic()+15
        while time.monotonic()<until:
            with sqlite3.connect(database)as c:r=c.execute('SELECT done,result FROM commands WHERE id=?',(ident,)).fetchone()
            if r and r[0]:return json.loads(r[1])
            time.sleep(.05)
        raise ValueError('Input acknowledgement deadline')
    def key(code):return send('key',keysym=code)
    def tick():
        path=Path(state()['session'])/'channel.bin.gameplay'
        for _ in range(100):
            raw=path.read_bytes();again=path.read_bytes()
            if raw==again and len(raw)==32:
                w=struct.unpack('<8I',raw)
                if w[:4]==(0x474d4e4d,0x31535046,1,32)and not w[4]&1 and w[7]==1:return list(w[5:7])
            time.sleep(.01)
        raise ValueError('Unstable gameplay counter')
    status=1
    try:
        if a.kind13_observation or not (a.hostile_observation or a.summon_observation):
            fixture=load(a.fixture);verify_seed(fixture,a.output/'saves/navigation.sav');route=legs(fixture,a.seconds)[:a.route_legs]
        if not a.summon_quick_battle:
            wait(lambda d:d.get('menu',[0]*4)[2:4]==[3,1],180,'Main Menu')
            send('click',x=550,y=540)
            wait(lambda d:d.get('menu',[0]*4)[2:4]==[12,1],40,'ready Load menu')
            key(65293)
        def world_ready(d):
            if not d.get('session'):
                return False
            try:return tick()[1]>0
            except (OSError,ValueError):return False
        wait(world_ready,240 if a.summon_quick_battle else 120,'advancing World counter')
        if not a.summon_quick_battle:
            send('click',x=550,y=400)
        if a.summon_observation or (a.hostile_observation and not a.kind13_observation):
            def has_griffin(data):
                return any(actor['active'] and actor['health'] > 0 and
                           actor['owner'] == 4 and actor['type'] == 4
                           for actor in data.get('actors', ()))
            if a.hostile_observation:
                wait(has_griffin, 20, 'living hostile Griffin')
            before = tick()[1]
            send('wait', seconds=1)
            if tick()[1] == before:
                key(32)
            first = tick()[1]
            for elapsed in range(0, a.seconds, 5):
                send('wait', seconds=min(5, a.seconds - elapsed))
            last = tick()[1]
            if last - first < 100:
                raise ValueError('Hostile observation requires at least 100 advancing ticks')
            mark('hostile_observation', dict(first=first, last=last, updates=last-first))
            return 0
        mark('fixture',fixture)
        before=tick();send('wait',seconds=1)
        if tick()!=before:
            key(32)
            send('wait',seconds=1)  # Allow the guest to apply pause before checking the counter.
        before=tick();send('wait',seconds=1)
        if tick()!=before:raise ValueError('Cannot pause fixture preparation')
        mode = state()['activation']['rts_controls_mode']
        key(48+fixture['group'])
        if fixture['focus_group']:
            key(118 if mode == 'selection' else 65473)
        for _ in range(fixture['camera_rotations']):key(44)
        send('wait',seconds=1);key(32)
        if state().get('activation', {}).get('navigation_performance_stages', False):
            key(65481)  # F12 enables byte-guarded call-body sampling.
        warmup_seconds = fixture.get('warmup_seconds', 1)
        for elapsed in range(0, warmup_seconds, 5):
            send('wait', seconds=min(5, warmup_seconds - elapsed))
        if a.production_cadence:
            from campaign_gameplay import read_rows
            from navigation_production import await_arrivals, picker_prefix
            session = Path(state()['session'])
            gameplay = session / 'gameplay-events.bin'
            first_gameplay_sequence = len(read_rows(gameplay))
            targets = {tuple(point['pixel']): point for point in fixture['points']}
        start = {} if a.production_cadence or a.kind13_observation else key(65480)
        initial=tick();start_ns=time.monotonic_ns();samples=[]
        # Alternate calibrated endpoints; fixed even command count in every arm.
        for point in route:
            if mode != 'selection':
                key(48+fixture['group'])
            if a.production_cadence:
                target = targets[tuple(point)]
                move = send('ground-move', x=point[0], y=point[1], ground=target['ground'])
            else:
                send('click',x=point[0],y=point[1],button=3,settle_ms=100)
            send('wait',seconds=fixture['leg_seconds'])
            if a.production_cadence:
                await_arrivals(gameplay, target['goals'], move['ground_hover']['gameplay_sequence'],
                               during_leg=mode == 'selection')
            samples.append(dict(point=point,tick=tick(),host_ns=time.monotonic_ns()))
        send('wait',seconds=1)
        if a.production_cadence:
            worlds = [row for row in picker_prefix(session/'input-admission.bin') if row['kind'] == 1]
            if not worlds:
                raise ValueError('No original World observation before timing ended')
            mark('last_original_world', worlds[-1]['world_counter'])
        end = {} if a.production_cadence or a.kind13_observation else key(65480)
        final=tick();end_ns=time.monotonic_ns()
        if initial[0]!=final[0]or final[1]<=initial[1]:raise ValueError('Simulation epoch changed or counter did not advance')
        if a.kind13_observation:
            updates = final[1] - initial[1]
            if updates < 100:
                raise ValueError('Kind 13 observation requires at least 100 advancing ticks')
            mark('hostile_observation', dict(first=initial[1], last=final[1], updates=updates))
        mark('measurement',dict(start_clock_ms=start.get('game_clock_ms'),end_clock_ms=end.get('game_clock_ms'),initial=initial,final=final,start_ns=start_ns,end_ns=end_ns,samples=samples,advancing_hz=(final[1]-initial[1])*1e9/(end_ns-start_ns)))
        if a.production_cadence:
            mark('gameplay_window', [first_gameplay_sequence, len(read_rows(gameplay))])
        mark('complete',True);status=0
    except Exception as e:mark('error',str(e))
    finally:
        try:send('finish')
        except Exception:pass
    return status

if __name__=='__main__':raise SystemExit(main())
