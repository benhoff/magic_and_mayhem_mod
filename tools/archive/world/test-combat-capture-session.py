#!/usr/bin/env python3
"""Own one bounded private campaign and retain combat observations in SQLite.

The control queue accepts ordinary X11 input only on the private desktop. This
probe never edits simulation memory or a user's saves/prefix/display.
"""
import argparse
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import signal
import sqlite3
import struct
import subprocess
import sys
import time
import tempfile
import io
import tarfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from coverage_evidence import read_json, read_bytes, write_report
from coverage_claims import required_sources, behavior_contract


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stop_private_consumers(prefix, out):
    """Stop only processes with this owned prefix or display authority witness."""
    stopped=[];prefix=str(prefix.resolve());authority=str(out/'owner/Xauthority')
    for proc in Path('/proc').iterdir():
        if not proc.name.isdecimal() or int(proc.name)==os.getpid():continue
        try:
            command=(proc/'cmdline').read_bytes().replace(b'\0',b' ').decode(errors='replace')
            fields=(proc/'stat').read_text().split(') ',1)[1].split()
            if fields[0]=='Z':continue
            environment=dict(v.split(b'=',1)for v in(proc/'environ').read_bytes().split(b'\0')if b'='in v)
            owns=any(environment.get(k)==prefix.encode()for k in(b'WINEPREFIX',b'MNM_OWNED_WINE_PREFIX'))
            owns=owns or ('Xvfb'in command and authority in command)
            if not owns:
                for fd in(proc/'fd').iterdir():
                    try:owns=os.readlink(fd).startswith(prefix+'/')
                    except OSError:continue
                    if owns:break
            if not owns:continue
            stopped.append(dict(pid=int(proc.name),start=fields[19],command=command))
            os.kill(int(proc.name),signal.SIGTERM)
        except (OSError,ValueError):continue
    time.sleep(.3)
    for item in stopped:
        try:
            fields=(Path('/proc')/str(item['pid'])/'stat').read_text().split(') ',1)[1].split()
            if fields[19]==item['start'] and fields[0]!='Z':
                os.kill(item['pid'],signal.SIGKILL);item['forced']=True
        except OSError:pass
    return stopped


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--main-root', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--report', type=Path, required=True)
    p.add_argument('--search-slot',type=int,help='Capture lower search calls/worlds for one observed actor slot')
    p.add_argument('--live-slot',type=int,help='Observe accepted orders/lifecycles and bounded frozen worlds for one slot')
    p.add_argument('--ordinary-move',action='store_true',help='Capture accepted ordinary Move inputs for the live slot')
    p.add_argument('--ordinary-search',action='store_true',help='Capture the original search call for an accepted ordinary Move')
    p.add_argument('--ordinary-continuation', action='store_true', help='Capture original cached Move continuations')
    p.add_argument('--ordinary-route',action='store_true',help='Admit guarded native delivery for the live Move slot')
    p.add_argument('--ordinary-resumed-route', action='store_true', help='Enable delivery from a checked cached predecessor')
    p.add_argument('--ordinary-budget-fixture', action='store_true', help='Stage the private five-expansion scheduler fixture')
    p.add_argument('--ordinary-automatic',action='store_true',help='Use automatic routing and read-only campaign discovery')
    p.add_argument('--host-binary',type=Path,help='Use an existing Qt shell build and record its SHA-256')
    p.add_argument('--decisions',action='store_true',help='Observe bounded original combat request/reset CALL sites')
    p.add_argument('--geometry',action='store_true',help='Capture bounded frozen geometry alongside combat records')
    p.add_argument('--seconds', type=int, default=600)
    a = p.parse_args();out=a.output.resolve();main_root=a.main_root.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or not 60<=a.seconds<=900 or (ROOT/a.report).exists():
        p.error('Require fresh owned output/report and60..900 seconds')
    if a.search_slot is not None and(not a.decisions or not 0<=a.search_slot<256):p.error('Search requires decisions and slot0..255')
    if a.live_slot is not None and not 0<=a.live_slot<256:p.error('Live slot must be0..255')
    if a.ordinary_move and a.live_slot is None:p.error('Ordinary Move capture requires a live slot')
    if a.ordinary_search and (not a.ordinary_move or a.decisions):p.error('Ordinary search requires Move capture and exclusive probes')
    if a.ordinary_continuation and not a.ordinary_search:p.error('Ordinary continuation requires original search observation')
    if a.ordinary_budget_fixture and not a.ordinary_resumed_route:p.error('The budget fixture requires resumed route delivery')
    if a.ordinary_resumed_route:a.ordinary_route=True
    if a.ordinary_route and (a.live_slot is None or a.decisions or a.ordinary_move):p.error('Ordinary route delivery requires an exclusive live slot')
    if a.ordinary_automatic and (a.live_slot is not None or a.decisions or a.search_slot is not None or a.geometry):
        p.error('Automatic route discovery excludes other combat capture modes')
    out.mkdir(parents=True)
    write_report(ROOT,a.report.as_posix().removesuffix('.json')+'-driver.bin',Path(__file__).read_bytes())
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    bs=[b for b in register['behaviors']if b['id']in('HOST.combat-native-capture',)]
    if a.geometry:bs += [b for b in register['behaviors']if b['id']=='NP.combat-geometry-replay']
    if a.search_slot is not None:bs += [b for b in register['behaviors']if b['id']=='NP.combat-search-diagnostics']
    if a.decisions:bs += [b for b in register['behaviors']if b['id']=='NP.combat-route-decisions']
    if a.live_slot is not None:bs += [b for b in register['behaviors']if b['id']=='NP.combat-live-shadow']
    if a.ordinary_move:bs += [b for b in register['behaviors']if b['id']=='NP.live-ordinary-move-shadow']
    if a.ordinary_search:bs += [b for b in register['behaviors']if b['id']=='NP.live-ordinary-search-comparison']
    if a.ordinary_continuation:bs += [b for b in register['behaviors']if b['id']=='NP.live-ordinary-search-continuation']
    if a.ordinary_resumed_route:bs += [b for b in register['behaviors']if b['id']=='NP.live-ordinary-resumed-delivery']
    if a.ordinary_route:bs += [b for b in register['behaviors']if b['id']=='NP.live-ordinary-route-delivery']
    if a.ordinary_automatic:bs += [b for b in register['behaviors']if b['id']=='NP.live-ordinary-stock-budget']
    paths=set().union(*(required_sources(b)for b in bs))|{'tools/test-combat-capture-session.py'}
    sources={n:sha(ROOT/n)for n in sorted(paths)}
    # Exact hashes and retained committed source; no duplicate source archive.
    for folder in ('runtime/menu','runtime/combat-observe','protocols/include'):
        for f in (ROOT/folder).rglob('*'):
            if f.is_file() and f.suffix in ('.h','.c','.hpp','.cpp','.S'):
                sources[f.relative_to(ROOT).as_posix()]=sha(f)
    import shlex
    for depfile in (ROOT/'working/build/qt-shell').rglob('*.o.d'):
        for word in shlex.split(depfile.read_text().replace(chr(92)+chr(10),' ')):
            f=Path(word)
            if not f.is_absolute():f=(depfile.parent/f).resolve()
            if f.is_file() and f.is_relative_to(ROOT) and not f.is_relative_to(ROOT/'working'):
                sources[f.relative_to(ROOT).as_posix()]=sha(f)
    report=dict(schema=1,success=False,sources=sources,claims=[],
        ordinary_continuation=a.ordinary_continuation,ordinary_resumed_route=a.ordinary_resumed_route,ordinary_budget_fixture=a.ordinary_budget_fixture,ordinary_route=a.ordinary_route,ordinary_search=a.ordinary_search,ordinary_move=a.ordinary_move,live_slot=a.live_slot,live_requested=a.live_slot is not None,search_slot=a.search_slot,search_requested=a.search_slot is not None,decisions_requested=a.decisions,geometry_requested=a.geometry,component_contracts={b['id']:behavior_contract(b,{v['id']:v for v in register['builds']})for b in bs},
        scope=('Private ordinary Move route delivery with normal player input and opt-in writes to original search scratch and call-local budget.'
               if a.ordinary_route else 'Private native RTS combat capture with ordinary physical input. Only actual qualified records count; no simulation writes, causal, timing, full graphics or shadow allocation claim.'),
        simulation_writes=a.ordinary_route,original_game_executed=False,crowd_navigation=False,actions=[])
    db=sqlite3.connect(out/'control.sqlite3',timeout=10)
    db.executescript('CREATE TABLE commands(id INTEGER PRIMARY KEY,kind TEXT,payload TEXT,done INTEGER DEFAULT 0,result TEXT);'
                     'CREATE TABLE state(key TEXT PRIMARY KEY,value TEXT);')
    def state(k,v):db.execute('INSERT OR REPLACE INTO state VALUES(?,?)',(k,json.dumps(v)));db.commit()
    def log(**r):report['actions'].append(r);print(json.dumps(r),flush=True)
    env={k:v for k,v in os.environ.items()if not k.startswith('MNM_')}
    def interrupted(signum, unused):
        raise InterruptedError('Private probe interrupted by signal '+str(signum))
    signal.signal(signal.SIGTERM,interrupted)
    desktop=None;display=None;x=None;session=None;owned_prefix=ROOT/'working/combat-live-prefix'
    before_original=None
    try:
        result=subprocess.run([str(main_root/'tools/original-manifest.sh'),'verify'],capture_output=True,check=True)
        (out/'original-before.log').write_bytes(result.stdout+result.stderr)
        before_original=sha(main_root/'original/Arcane_Nocd/Chaos.exe')
        report['original_sha256']=before_original
        # Read-only shared inputs; only the explicitly owned aliases are created.
        original=ROOT/'original'
        if not original.exists():original.symlink_to(main_root/'original',target_is_directory=True)
        from check_inputs import provision
        provision(ROOT,{'game':main_root/'working/check-inputs/game-a1e8c2b7098d0fdfa7718323',
                        'assets':main_root/'working/check-inputs/assets-87b7f29fb7cefe007ecd3423'})
        manifests=ROOT/'working/manifests';manifests.mkdir(exist_ok=True)
        manifest=main_root/'working/manifests/game-nocd.tsv'
        (manifests/'game-nocd.tsv').write_bytes(manifest.read_bytes())
        report['game_manifest_sha256']=sha(manifest)
        from native_prefix_template import clone
        if not owned_prefix.exists():
            report['prefix_clone']=clone(main_root/'working/worktrees/native-player-launch-20261111/working/native-player/wineprefix',owned_prefix,env)
        from directplay_dx6_launch import check_prefix
        check_prefix(owned_prefix)
        save=out/'saves';save.mkdir()
        seed=read_json(main_root/'research/runtime/slow-save-presentation-20261125/drain-live-negative01.json',root=main_root)
        report['seed']={}
        for suffix,key in(('', 'save-baseline'),('.mnm','save-baseline-mnm'),('.mnt','save-baseline-mnt')):
            artifact=seed['artifacts'][key];raw=read_bytes(main_root/artifact['record'],root=main_root)
            if hashlib.sha256(raw).hexdigest()!=artifact['sha256']:raise ValueError('Save seed changed')
            target=save/('navigation.sav'+suffix)
            target.write_bytes(raw)
            report['seed'][target.name]=dict(record=artifact['record'],sha256=artifact['sha256'])
        store=save/'store.json'
        if not store.exists():store.write_text(json.dumps(dict(schema=1,build=before_original,initial_files={})))
        binary=a.host_binary.resolve(strict=True) if a.host_binary else ROOT/'working/build/qt-shell/mnm-qt-shell'
        report['host_binary']=dict(path=str(binary),sha256=sha(binary),source_build_equivalence_claim='compiled source hashes retained; no whole-game validation')
        launch=out/'launch.py'
        launch.write_text('''from pathlib import Path
import importlib.util,json,os,sqlite3,subprocess,sys
out=Path(__file__).resolve().parent
root=Path('''+repr(str(ROOT))+''')
with sqlite3.connect(out/'desktop.sqlite3')as db:
 db.execute('CREATE TABLE desktop(key TEXT PRIMARY KEY,value TEXT)')
 for k in('DISPLAY','XAUTHORITY','XDG_RUNTIME_DIR','DBUS_SESSION_BUS_ADDRESS'):
  if k in os.environ:db.execute('INSERT INTO desktop VALUES(?,?)',(k,os.environ[k]))
os.environ.update(QT_QPA_PLATFORM='xcb',MNM_AUTO_LAUNCH='1',MNM_RTS_CONTROLS='1',MNM_CROWD_NAVIGATION='0',MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_DECISIONS_ACTIVE='''+repr('1' if a.decisions else '')+''',MNM_CROWD_YIELD='0',MNM_COMBAT_GEOMETRY_ACTIVE='''+repr('1' if a.geometry else '')+''',MNM_GLYPH_BACKEND='takeover',MNM_CACHE_ADAPTERS='1',MNM_TERRAIN_LIGHTING='original',MNM_WORLD_IMAGE_REUSE='1',MNM_WORLD_FIRST_SEAL_BASELINE='1',MNM_MENU_DIRECTPLAY_DX6='1',MNM_MENU_SAVE_STORE=str(out/'saves'),MNM_CAMPAIGN_CASTING_COMBAT='1',MNM_CAMPAIGN_INPUT_ADMISSION='0',MNM_CAMPAIGN_ORDER_ADMISSION='0',MNM_PERFORMANCE_RECORDING='0',MNM_VERIFY_ORIGINALS='1',MNM_WORKING_STORAGE_POLICY='''+repr(str(main_root/'working/storage-policy-local.json'))+''')
os.environ.update(MNM_COMBAT_SEARCH_ACTIVE='''+repr('1'if a.search_slot is not None else '')+''',MNM_COMBAT_SEARCH_SLOT='''+repr(str(a.search_slot)if a.search_slot is not None else '')+''')
os.environ.update(MNM_COMBAT_LIVE_ACTIVE='''+repr('1'if a.live_slot is not None else '')+''',MNM_COMBAT_LIVE_SLOT='''+repr(str(a.live_slot)if a.live_slot is not None else '')+''')
if '''+repr(a.ordinary_move)+''':os.environ['MNM_ORDINARY_MOVE_SHADOW']='1'
if '''+repr(a.ordinary_route)+''':os.environ['MNM_ORDINARY_ROUTE']='1'
if '''+repr(a.ordinary_automatic)+''':os.environ['MNM_ORDINARY_ROUTE']='auto'
if '''+repr(a.ordinary_resumed_route)+''':os.environ['MNM_ORDINARY_ROUTE_RESUME']='1'
if '''+repr(a.ordinary_budget_fixture)+''':os.environ['MNM_ORDINARY_ROUTE_BUDGET_FIXTURE']='5'
if '''+repr(a.ordinary_search)+''':os.environ['MNM_ORDINARY_SEARCH']='1'
if '''+repr(a.ordinary_continuation)+''':os.environ['MNM_ORDINARY_CONTINUATION']='1'
if not os.environ.get('MNM_COMBAT_LIVE_ACTIVE'):os.environ.pop('MNM_COMBAT_LIVE_ACTIVE',None);os.environ.pop('MNM_COMBAT_LIVE_SLOT',None)
if not os.environ.get('MNM_COMBAT_SEARCH_ACTIVE'):os.environ.pop('MNM_COMBAT_SEARCH_ACTIVE',None);os.environ.pop('MNM_COMBAT_SEARCH_SLOT',None)
if not os.environ.get('MNM_COMBAT_DECISIONS_ACTIVE'):os.environ.pop('MNM_COMBAT_DECISIONS_ACTIVE',None)
if not os.environ.get('MNM_COMBAT_GEOMETRY_ACTIVE'):os.environ.pop('MNM_COMBAT_GEOMETRY_ACTIVE',None)
sys.path.insert(0,str(root/'tools'))
# Establish KWin's lazy public Xwayland server before allocating the separate
# legacy Xvfb server. Concurrent display-number probing can unlink its socket.
subprocess.run(['xwininfo','-root'],check=True,timeout=20,stdout=subprocess.DEVNULL)
spec=importlib.util.spec_from_file_location('owned',root/'tools/run-native-owned.py');owned=importlib.util.module_from_spec(spec);spec.loader.exec_module(owned)
original_popen=subprocess.Popen
def popen(command,*args,**kwargs):
 if str(command[0])==str(root/'tools/run-qt-shell.sh'):command=['''+repr(str(binary))+''',*command[1:]]
 if command[0]=='Xvfb' and '-displayfd' in command:
  # Explicit high displays avoid the low-number probes of parallel tests.
  from secrets import randbelow
  number=20000+randbelow(10000)
  while Path(f'/tmp/.X11-unix/X{number}').exists() or Path(f'/tmp/.X{number}-lock').exists():
   number=20000+randbelow(10000)
  command=[command[0],f':{number}',*command[1:]]
 return original_popen(command,*args,**kwargs)
subprocess.Popen=popen
sys.argv=['owned','--native-only','--prefix',str(root/'working/combat-live-prefix'),'--output',str(out/'owner'),'--','--independent-world','--skip-movies','--no-native-music']
os.chdir(root)
raise SystemExit(owned.main())
''')
        runtime=Path(tempfile.mkdtemp(prefix='mnm-combat-',dir='/tmp'));state('desktop_runtime',str(runtime))
        script=out/'launch.sh';script.write_text('#!/usr/bin/env bash\nexec '+sys.executable+' -B '+str(launch)+'\n');script.chmod(0o700)
        denv=dict(env,XDG_RUNTIME_DIR=str(runtime),XDG_CONFIG_HOME=str(out/'desktop-config'),QT_QPA_PLATFORM='offscreen')
        for k in('DISPLAY','WAYLAND_DISPLAY','XAUTHORITY','DBUS_SESSION_BUS_ADDRESS'):denv.pop(k,None)
        with (out/'desktop.log').open('xb')as f:
            desktop=subprocess.Popen(['dbus-run-session','--','kwin_wayland','--virtual','--width','1280','--height','960',
                '--xwayland','--socket','mnm-combat','--no-lockscreen','--no-global-shortcuts','--no-kactivities',
                '--exit-with-session',str(script)],env=denv,stdin=subprocess.DEVNULL,stdout=f,stderr=subprocess.STDOUT,start_new_session=True)
        state('desktop_pid',desktop.pid);state('output',str(out));log(phase='desktop-start',pid=desktop.pid)
        start=time.monotonic();last_session=None
        x=c.CDLL('libX11.so.6');xt=c.CDLL('libXtst.so.6')
        x.XOpenDisplay.argtypes=[c.c_char_p];x.XOpenDisplay.restype=c.c_void_p
        x.XFlush.argtypes=x.XCloseDisplay.argtypes=[c.c_void_p]
        x.XKeysymToKeycode.argtypes=[c.c_void_p,c.c_ulong];x.XKeysymToKeycode.restype=c.c_uint
        x.XSetInputFocus.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_ulong]
        x.XDefaultRootWindow.argtypes=[c.c_void_p];x.XDefaultRootWindow.restype=c.c_ulong
        x.XSendEvent.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_long,c.c_void_p]
        x.XTranslateCoordinates.argtypes=[c.c_void_p,c.c_ulong,c.c_ulong,c.c_int,c.c_int,c.POINTER(c.c_int),c.POINTER(c.c_int),c.POINTER(c.c_ulong)]
        xt.XTestFakeMotionEvent.argtypes=[c.c_void_p,c.c_int,c.c_int,c.c_int,c.c_ulong]
        class Event(c.Structure):
            _fields_=[('type',c.c_int),('serial',c.c_ulong),('send_event',c.c_int),('display',c.c_void_p),
                ('window',c.c_ulong),('root',c.c_ulong),('subwindow',c.c_ulong),('time',c.c_ulong),
                ('x',c.c_int),('y',c.c_int),('x_root',c.c_int),('y_root',c.c_int),('state',c.c_uint),('code',c.c_uint),('same_screen',c.c_int)]
        private={};window=None;stop_requested=False
        while time.monotonic()-start<a.seconds:
            if desktop.poll()is not None:break
            dpath=out/'desktop.sqlite3'
            if not private and dpath.exists():
                try:
                    with sqlite3.connect(dpath)as d:private=dict(d.execute('SELECT key,value FROM desktop'))
                except sqlite3.Error:pass
                if private:
                    if private.get('DISPLAY')in(None,os.environ.get('DISPLAY')):raise ValueError('Require independent private display')
                    display=x.XOpenDisplay(private['DISPLAY'].encode())
                    if not display:raise ValueError('Private X11 display unavailable')
                    state('private_display',private['DISPLAY'])
            sessions=sorted((out/'owner/sessions').glob('*.json'))
            if sessions:
                entry=json.loads(sessions[-1].read_text());session=Path(entry['session'])
                if session!=last_session:state('session',str(session));log(phase='session',session=str(session));last_session=session
                ch=session/'channel.bin'
                if ch.exists():state('menu',list(struct.unpack_from('<9I',ch.read_bytes(),128)))
                gp=session/'gameplay-events.bin'
                if gp.exists() and gp.stat().st_size>=16:
                    from campaign_gameplay import read_rows,creatures
                    observed=read_rows(gp)
                    state('actors',list(creatures(observed).values()))
                    report['original_game_executed'] |= bool(observed)
            if display:
                if window is None:
                    import re
                    tree=subprocess.check_output(['xwininfo','-root','-tree'],env=dict(env,**private),text=True)
                    matches=re.findall(r'(0x[0-9a-f]+) "Magic & Mayhem Workshop"',tree)
                    if len(matches)==1:window=int(matches[0],16);state('window',window)
                if window:
                    for ident,kind,body in db.execute('SELECT id,kind,payload FROM commands WHERE done=0 ORDER BY id').fetchall():
                        value=json.loads(body);x.XSetInputFocus(display,window,2,0);x.XFlush(display)
                        if kind in('key','click','point'):
                            if kind in('click','point'):
                                rx=c.c_int();ry=c.c_int();child=c.c_ulong()
                                x.XTranslateCoordinates(display,window,x.XDefaultRootWindow(display),int(value['x']),int(value['y']),c.byref(rx),c.byref(ry),c.byref(child))
                                motion=Event(type=6,display=display,window=window,root=x.XDefaultRootWindow(display),x=int(value['x']),y=int(value['y']),x_root=rx.value,y_root=ry.value,same_screen=1)
                                x.XSendEvent(display,window,1,64,c.byref(motion));x.XFlush(display);time.sleep(.15)
                            code=x.XKeysymToKeycode(display,int(value['keysym']))if kind=='key'else int(value.get('button',1))
                            for down in(() if kind=='point' else (1,0)):
                                event=Event(type=(2 if down else 3)if kind=='key'else(4 if down else 5),display=display,window=window,
                                    root=x.XDefaultRootWindow(display),x=int(value.get('x',0)),y=int(value.get('y',0)),
                                    x_root=rx.value if kind=='click'else 0,y_root=ry.value if kind=='click'else 0,
                                    state=int(value.get('modifiers',0))|(0 if down or kind=='key'else (256<<(code-1))),code=code,same_screen=1)
                                x.XSendEvent(display,window,1,(1 if down else 2)if kind=='key'else(4 if down else 8),c.byref(event));x.XFlush(display);time.sleep(.12)
                        elif kind=='motion':
                            xt.XTestFakeMotionEvent(display,-1,int(value['x']),int(value['y']),0);x.XFlush(display)
                        elif kind=='wait':
                            time.sleep(min(5,max(0,float(value.get('seconds',1)))))
                        elif kind=='capture':
                            time.sleep(1)
                            target=out/('capture-'+str(ident)+'.png')
                            subprocess.run(['import','-window',hex(window),str(target)],env=dict(env,**private),check=True,timeout=10)
                        elif kind=='finish':
                            state('finish_requested',True);stop_requested=True
                        else:raise ValueError('Unknown private input')
                        db.execute('UPDATE commands SET done=1,result=? WHERE id=?',(json.dumps(dict(sent=True)),ident));db.commit();log(phase='input',id=ident,kind=kind,value=value)
            if stop_requested:break
            time.sleep(.15)
        if session is None:report['error']='Private desktop exited before a game session was admitted'
        report['desktop_exit']=desktop.poll();report['session']=str(session)if session else None
    except (OSError,ValueError,subprocess.SubprocessError)as e:
        report['error']=str(e);log(phase='error',error=str(e))
    finally:
        signal.signal(signal.SIGTERM,signal.SIG_IGN)
        if display:x.XCloseDisplay(display)
        if desktop and desktop.poll()is None:
            os.killpg(desktop.pid,signal.SIGTERM)
            try:desktop.wait(timeout=15)
            except subprocess.TimeoutExpired:os.killpg(desktop.pid,signal.SIGKILL);desktop.wait(timeout=10)
        report['owned_shutdown']=stop_private_consumers(owned_prefix,out)
        if owned_prefix.exists():
            subprocess.run(['wineserver','-k'],env=dict(env,WINEPREFIX=str(owned_prefix)),timeout=10,check=False)
            subprocess.run(['wineserver','-w'],env=dict(env,WINEPREFIX=str(owned_prefix)),timeout=10,check=False)
        try:
            r=subprocess.run([str(main_root/'tools/original-manifest.sh'),'verify'],capture_output=True,check=True)
            (out/'original-after.log').write_bytes(r.stdout+r.stderr);report['original_unchanged']=before_original==sha(main_root/'original/Arcane_Nocd/Chaos.exe')
        except subprocess.SubprocessError as e:report['manifest_error']=str(e)
        report['sources_stable']=all(sha(ROOT/n)==h for n,h in sources.items())
        report['session']=str(session)if session else None;report['artifacts']={}
        if session and(session/'combat-trace.bin').exists():
            try:
                staged_rts=json.loads((session/'rts-controls-build.json').read_bytes())
                if not staged_rts.get('sources') or any(
                        sources.get(n)!=h or sha(ROOT/n)!=h
                        for n,h in staged_rts['sources'].items()):
                    raise ValueError('Staged RTS build has undeclared or changed source inputs')
                if sha(session/'game/MnmRtsControls.dll')!=staged_rts['sha256']:
                    raise ValueError('Staged RTS DLL differs from its build manifest')
                report['staged_rts_sources_bound']=True
                from combat_trace import read_trace,analyze
                trace=read_trace(session/'combat-trace.bin');report['combat_summary']=analyze(trace)
                report['success']=bool(trace['frames']) and report.get('original_unchanged',False) and report['sources_stable']
                if a.decisions:
                    from combat_decisions import decode_decisions,analyze_decisions
                    decision=decode_decisions((session/'combat-decisions.bin').read_bytes(),(session/'combat-trace.bin').read_bytes())
                    summary=analyze_decisions(decision)
                    report['decision_summary']=dict(worlds=decision['worlds'],request_outcomes=summary['request_outcomes'],reset_calls=summary['reset_calls'],witnesses=len(summary['failed_request_reset_witnesses']))
                if a.search_slot is not None:
                    from combat_search import decode_search,search_cases
                    lower=decode_search((session/'combat-search.bin').read_bytes(),(session/'combat-search-world.bin').read_bytes(),(session/'combat-trace.bin').read_bytes())
                    report['search_summary']=dict(slot=lower['slot'],world_inputs=len(lower['worlds']),failed_cases=search_cases(lower))
                if a.live_slot is not None:
                    from combat_live import decode_live
                    live=decode_live((session/'combat-live.bin').read_bytes(),(session/'combat-live-world.bin').read_bytes())
                    report['live_summary']=dict(slot=live['slot'],world_inputs=len(live['worlds']),records=len(live['records']),commits=[{k:e[k]for k in('sequence','world','kind','slot','generation','epoch','order','intent','pending')}for e in live['records']if e['kind']in(2,4,5,6,8)])
            except (OSError,ValueError) as error:report['trace_error']=str(error);report['success']=False
        db.commit()
        control_backup=sqlite3.connect(out/'control-retained.sqlite3');db.backup(control_backup);control_backup.close()
        inputs=[out/'control-retained.sqlite3']+[q for q in out.rglob('*')if q.is_file()and 'desktop-runtime'not in q.parts and q.suffix in('.log','.py','.sh','.png')]
        if session:
            inputs += [session/n for n in('combat-trace.bin','combat-decisions.bin','combat-search.bin','combat-search-world.bin','combat-live.bin','combat-live-world.bin','ordinary-move-shadow.bin','ordinary-search.bin','ordinary-route.bin','ordinary-route-events.bin','mnm-ordinary-route-worker','combat-geometry.bin','combat-discovery.bin','combat-context.bin','gameplay-events.bin','order-admission.bin','input-admission.bin','manifest.json','rts-controls-build.json','native-only-session.json')if(session/n).is_file()]
            inputs += [session/'game/MnmMenu.dll',session/'game/MnmRtsControls.dll']
            if a.ordinary_budget_fixture:inputs.append(session/'game/Chaos.exe')
        for index,path in enumerate(inputs):
            if not path.is_file():continue
            raw=path.read_bytes();name=a.report.as_posix().removesuffix('.json')+'-artifact-'+str(index)+'.bin'
            digest=write_report(ROOT,name,raw);report['artifacts'][str(path)]=dict(record=name,sha256=digest,bytes=len(raw))
        write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode());state('complete',dict(success=report['success'],error=report.get('error'),report=str(a.report)));db.close()
        print(json.dumps({k:report.get(k)for k in('success','error','session','combat_summary','trace_error')}),flush=True)
    return 0 if report['success']else 1


if __name__=='__main__':raise SystemExit(main())
