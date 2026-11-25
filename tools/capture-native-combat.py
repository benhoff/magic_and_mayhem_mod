#!/usr/bin/env python3
"""Drive one owned native combat session through ordinary input and verify its trace.

Run test-combat-capture-session.py first. This consumer uses only that private
session's SQLite input queue and read-only observations; it never writes game
memory, terrain, health, mana, actor positions or command-channel buffers.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sqlite3
import struct
import time
from combat_capture_driver import discovery,choose_scenario,selected_group,captured_case
from combat_trace import read_trace,analyze
from coverage_evidence import write_report,read_json

ROOT=Path(__file__).resolve().parents[1]

class PrivateInput:
    def __init__(self,output):
        self.output=output
        self.db=sqlite3.connect(output/'control.sqlite3',timeout=10)
        self.actions=[]

    def state(self):
        return {key:json.loads(value) for key,value in self.db.execute('SELECT key,value FROM state')}

    def send(self,kind,**value):
        ident=self.db.execute('INSERT INTO commands(kind,payload) VALUES(?,?)',(kind,json.dumps(value))).lastrowid
        self.db.commit();deadline=time.monotonic()+12
        while time.monotonic()<deadline:
            row=self.db.execute('SELECT done,result FROM commands WHERE id=?',(ident,)).fetchone()
            if row and row[0]:
                self.actions.append(dict(id=ident,kind=kind,value=value));return
            if self.state().get('complete'):raise RuntimeError('Private session stopped before input completion')
            time.sleep(.05)
        raise RuntimeError('Private input was not acknowledged')

    def key(self,sym,modifiers=0):self.send('key',keysym=sym,modifiers=modifiers)

def wait_for(function,seconds,message):
    end=time.monotonic()+seconds;last=None
    while time.monotonic()<end:
        try:
            value=function()
            if value:return value
        except (FileNotFoundError,ValueError,sqlite3.OperationalError) as error:last=str(error)
        time.sleep(.1)
    raise RuntimeError(message+((': '+last) if last else ''))

def native_input(session):
    path=session/'render-input.bin';data=path.read_bytes()
    if len(data)!=1088 or data[:8]!=b'MNMINK01':raise ValueError('Native input observation envelope')
    h=struct.unpack_from('<10I',data)
    after=struct.unpack_from('<I',path.read_bytes(),16)[0]
    if h[4]&1 or h[4]!=after or not h[5] or not 1<=h[8]<=2048 or not 1<=h[9]<=2048:
        raise ValueError('Native input observation is inactive/torn')
    return dict(sequence=h[4],x=h[6],y=h[7],width=h[8],height=h[9])

def hover(session,slot,logical):
    path=session/'channel.bin.hover';data=path.read_bytes()
    if len(data)!=64:raise ValueError('Hover extent')
    r=struct.unpack('<16I',data)
    if r[:4]!=(0x484d4e4d,0x3152564f,1,64):raise ValueError('Hover header')
    if r[4]&1 or r[4]!=struct.unpack_from('<I',path.read_bytes(),16)[0]:return None
    if r[5] and r[7]==slot+1 and all(abs(a-b)<=1 for a,b in zip(r[10:12],logical)):
        return dict(sequence=r[4],epoch=r[6],slot=slot,type=r[8],owner=r[9],point=list(r[10:12]))
    return None

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--session-output',required=True,type=Path)
    p.add_argument('--report',required=True,type=Path)
    p.add_argument('--world-ready',action='store_true',help='Attach to an already loaded private World')
    a=p.parse_args();out=a.session_output.resolve();report_path=(ROOT/a.report).resolve()
    if not out.is_relative_to(ROOT/'working') or not (out/'control.sqlite3').is_file():p.error('Require an owned capture-session directory')
    if report_path.exists() or not report_path.is_relative_to(ROOT/'research/runtime'):p.error('Require a fresh research/runtime report')
    inputs=PrivateInput(out);session=None;case=None
    report=dict(schema=1,success=False,simulation_writes=False,shadow_allocation_executed=False,
                scope='Ordinary native RTS input and strict observed large-unit single-enemy capture qualification; no causal, route legality, timing, lifetime or movement improvement claim')
    def snapshots():
        return discovery((session/'combat-discovery.bin').read_bytes(),(session/'combat-context.bin').read_bytes())['snapshots']
    def latest():
        values=snapshots()
        return values[-1] if values else None
    try:
        state=wait_for(lambda:(s if (s:=inputs.state()).get('session') and s.get('window') else None),90,'Private native session not ready')
        session=Path(state['session']).resolve()
        if not session.is_relative_to(ROOT/'working'):raise ValueError('Foreign session path')
        report['session']=str(session)
        if not a.world_ready:
            wait_for(lambda:(s if len(s:=inputs.state().get('menu',[]))>=4 and s[2]==3 and s[3] else None),90,'Native Main menu not ready')
            # Default1100x850 public window, authored800x600 menu canvas. This is
            # a test UI coordinate; subsequent gameplay coordinates are calibrated.
            inputs.send('click',x=550,y=540)
            wait_for(lambda:(s if len(s:=inputs.state().get('menu',[]))>=4 and s[2]==12 and s[3] else None),20,'Native Load menu did not open')
            inputs.key(0xff50) # Home selects the first imported save through Qt.
            time.sleep(.4);inputs.key(0xff0d)
        wait_for(lambda:len(snapshots())>=3,90,'No coherent loaded-World discovery')
        case=wait_for(lambda:choose_scenario(snapshots()),15,'No stable supported capture scenario');report['scenario']=case
        # Actual observed owner, not an assumed player index. Verify the public
        # wizard shortcut against that owner before selecting combat units.
        inputs.key(0xffbe)
        wait_for(lambda:(f if (f:=latest()) and f['context']['selected'] and all(
            f['actors'][slot]['owner']==case['owner'] and f['actors'][slot]['type']==0
            for slot in f['context']['selected']) else None),8,'Wizard selection did not confirm discovered owner')
        for _ in range(32):
            inputs.key(0xffc0) # F3: next ungrouped creature, ordinary RTS shortcut.
            time.sleep(.55);f=latest()
            if f and f['context']['selected']==[case['focus_slot']]:break
        else:raise RuntimeError('No ordinary ungrouped shortcut selection for discovered large type')
        inputs.key(0xffc1) # F4: focus the observed group member nearest the enemy.
        time.sleep(.6)
        inputs.key(ord('t'),4) # Ctrl+T: existing same-type selection; keep camera.
        wait_for(lambda:(f if (f:=latest()) and selected_group(f,case) else None),8,'Whole large-type selection differs from observed case')
        # Calibrate physical Qt client coordinates against the native input wire.
        def sample(px,py):
            inputs.send('point',x=px,y=py)
            time.sleep(.15)
            return wait_for(lambda:native_input(session),3,'No active native input coordinates')
        c=sample(550,400);h=sample(630,400);v=sample(550,480)
        if h['x']==c['x'] or v['y']==c['y']:raise ValueError('No invertible native input coordinate calibration')
        sx,sy=80/(h['x']-c['x']),80/(v['y']-c['y'])
        if not .25<=sx<=4 or not .25<=sy<=4 or abs(sx-sy)>.1:raise ValueError('Unsupported native viewport scale')
        ox,oy=550-sx*c['x'],400-sy*c['y'];width,height=c['width'],c['height']
        report['viewport_calibration']=dict(scale=[sx,sy],origin=[ox,oy],extent=[width,height])
        def point_at(x,y,button=None):
            if not 0<=x<width or not 0<=y<height:raise ValueError('Input outside observed native frame')
            inputs.send('click' if button else 'point',x=round(ox+sx*x),y=round(oy+sy*y),**({'button':button} if button else {}))
        anchor=(width//2,height//2-30)
        def predicted():
            point_at(*anchor);f=wait_for(lambda:(f if (f:=latest()) and f['context']['cursor']==anchor else None),4,'Original cursor did not observe calibration point')
            target=f['actors'].get(case['target'])
            if not target or tuple(case['target_identity'])!=tuple(target[k] for k in ('slot','type','owner','profile','width','height','form')):raise ValueError('Observed target identity changed')
            ground=f['context']['ground'];delta=[]
            for k,axis in enumerate(('x','y')):
                d=target[axis]-ground[k];size=f['dimensions'][k]
                if d>size/2:d-=size
                if d<-size/2:d+=size
                delta.append(d)
            dx,dy=delta;dz=target['z']-ground[2]
            return anchor[0]+32*(dx-dy),anchor[1]+16*(dx+dy-dz)
        for _ in range(30):
            px,py=predicted()
            if 64<=px<width-160 and 80<=py<height-120:break
            inputs.key(0xff51 if px<64 else 0xff53 if px>=width-160 else 0xff52 if py<80 else 0xff54)
            time.sleep(.2)
        else:raise RuntimeError('Stationary enemy could not be brought inside the observed viewport')
        witness=None;aim=None
        for dy in (-32,-48,-16,0,-64,16):
            for dx in (0,-16,16,-32,32,-48,48):
                q=(round(px+dx),round(py+dy))
                if not 16<=q[0]<width-100 or not 32<=q[1]<height-90:continue
                point_at(*q);time.sleep(.12)
                witness=hover(session,case['target'],q)
                if witness:aim=q;break
            if witness:break
        if not witness:raise RuntimeError('No exact original hover witness for the requested enemy; attack not issued')
        f=latest()
        if not selected_group(f,case):raise RuntimeError('Group changed before attack input')
        report['hover_witness']=witness;report['attack_input_point']=aim
        point_at(*aim,button=3) # Exactly one ordinary attack request.
        trace=wait_for(lambda:read_trace(session/'combat-trace.bin'),100,'No complete bounded combat trace')
        report['case']=captured_case(trace,case);report['analysis']=analyze(trace)
        if not report['case']['qualified']:raise RuntimeError('Completed trace does not establish the requested large-unit stationary-target case')
        report['success']=True
    except (OSError,ValueError,RuntimeError,sqlite3.Error) as error:report['error']=str(error)
    finally:
        report['actions']=inputs.actions
        try:inputs.send('capture');inputs.send('finish')
        except (RuntimeError,sqlite3.Error):pass
        try:
            final=wait_for(lambda:inputs.state().get('complete'),45,'Private session cleanup did not complete')
            producer_path=(ROOT/final['report']).resolve()
            report['producer_record']=str(producer_path.relative_to(ROOT));producer=read_json(producer_path)
            report['sources']=producer['sources']
            report['sources_stable']=producer.get('sources_stable',False)
            report['success'] &= bool(producer.get('original_unchanged') and producer.get('sources_stable'))
        except (OSError,ValueError,RuntimeError) as error:report['cleanup_error']=str(error);report['success']=False
        report['driver_sha256']=hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
        write_report(ROOT,report_path,(json.dumps(report,indent=2)+'\n').encode());inputs.db.close()
    print(json.dumps({k:report.get(k) for k in ('success','error','case','producer_record')}))
    return 0 if report['success'] else 1

if __name__=='__main__':raise SystemExit(main())
