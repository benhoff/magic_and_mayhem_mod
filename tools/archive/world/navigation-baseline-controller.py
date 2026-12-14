#!/usr/bin/env python3
"""Reload the same fixture within one process for off/on/on/off stage controls."""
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
import os


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True);p.add_argument('--seconds',type=int,default=40);p.add_argument('--fixture',type=Path,default=ROOT/'tests/fixtures/navigation-active-route.json');a=p.parse_args()
    database=a.output/'control.sqlite3'
    def state():
        with sqlite3.connect(database)as c:return {k:json.loads(v)for k,v in c.execute('SELECT key,value FROM state')}
    def mark(key,value):
        with sqlite3.connect(database)as c:
            c.execute('CREATE TABLE IF NOT EXISTS scenario(key TEXT PRIMARY KEY,value TEXT)')
            c.execute('INSERT OR REPLACE INTO scenario VALUES(?,?)',(key,json.dumps(value)))
    def wait(test,seconds):
        until=time.monotonic()+seconds
        while time.monotonic()<until:
            d=state()
            if test(d):return d
            if d.get('complete'):raise ValueError('Probe completed before controller')
            time.sleep(.1)
        raise ValueError('Controller state deadline')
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
    def host_state():
        # Read-only host context, not a mapping of Windows thread IDs to CPUs.
        values={}
        for path in [Path('/proc/loadavg'),Path('/proc/pressure/cpu'),*Path('/sys/devices/system/cpu').glob('cpu[0-9]*/cpufreq/scaling_cur_freq'),*Path('/sys/class/thermal').glob('thermal_zone*/temp')]:
            try:values[str(path)]=path.read_text()[:4096]
            except OSError:pass
        return values
    def prepare(fixture,previous):
        def ready(d):
            try:
                current=tick();return current[1]>0 and(previous is None or current[0]!=previous)
            except(OSError,ValueError):return False
        wait(ready,90);send('click',x=550,y=400)
        before=tick();send('wait',seconds=1)
        if tick()!=before:key(32)
        before=tick();send('wait',seconds=1)
        if tick()!=before:raise ValueError('Cannot pause saved baseline')
        key(48+fixture['group'])
        if fixture['focus_group']:key(65473)
        for _ in range(fixture['camera_rotations']):key(44)
        send('wait',seconds=1);key(32);send('wait',seconds=1)
    status=1
    try:
        fixture=load(a.fixture);verify_seed(fixture,a.output/'saves/navigation.sav');route=legs(fixture,a.seconds)
        wait(lambda d:d.get('menu',[0]*4)[2:4]==[3,1],180)
        send('click',x=550,y=540);send('wait',seconds=2);key(65293)
        windows=[];sampling=False;previous_epoch=None
        for index,active in enumerate([False,True,True,False]):
            if index:
                key(65307);wait(lambda d:d.get('menu',[0]*4)[2]==17,20)
                send('click',x=550,y=300);wait(lambda d:d.get('menu',[0]*4)[2]==12,20)
                key(65293)
            verify_seed(fixture,a.output/'saves/navigation.sav')
            prepare(fixture,previous_epoch)
            if sampling!=active:key(65481);sampling=active
            initial=tick()
            if previous_epoch is not None and initial[0]==previous_epoch:raise ValueError('Reload did not establish a fresh epoch')
            previous_epoch=initial[0];before_host=host_state();key(65480);started=time.monotonic_ns();samples=[]
            for point in route:
                key(48+fixture['group']);send('click',x=point[0],y=point[1],button=3,settle_ms=100);send('wait',seconds=fixture['leg_seconds'])
                samples.append(dict(point=point,tick=tick(),host_ns=time.monotonic_ns(),host=host_state()))
            send('wait',seconds=1);key(65480);final=tick()
            if final[0]!=initial[0]or final[1]<=initial[1]:raise ValueError('Baseline window epoch changed or stalled')
            windows.append(dict(index=index,stages_active=active,initial=initial,final=final,start_ns=started,end_ns=time.monotonic_ns(),host_before=before_host,host_after=host_state(),samples=samples))
            mark('windows',windows)
        mark('complete',True);status=0
    except Exception as e:mark('error',str(e))
    finally:
        try:send('finish')
        except Exception:pass
    return status

if __name__=='__main__':raise SystemExit(main())
