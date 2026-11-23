#!/usr/bin/env python3
"""Original engine Save/Load and replay integration with explicit fixture inputs.

An isolated mission script supplies XP100 and an ingredient; test-only outcome
flags request the original victory path. A replay score input is increased by50.
No natural combat/victory, vanilla balance or full-state equivalence is claimed.
"""
import argparse
import ctypes as c
import hashlib
import importlib.util
import json
import mmap
import os
from pathlib import Path
import shutil
import signal
import sqlite3
import struct
import subprocess
import tempfile
import time
from coverage_evidence import write_report

ROOT=Path(__file__).resolve().parents[1]
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def module(name,path):
    spec=importlib.util.spec_from_file_location(name,ROOT/path);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--original-root',required=True,type=Path)
    p.add_argument('--prefix-template',required=True,type=Path)
    p.add_argument('--prefix-owned',type=Path,help='Reuse this stopped prefix owned by this task')
    p.add_argument('--inputs-checkout',required=True,type=Path)
    p.add_argument('--restore-store',type=Path,help='Read-only prior fixture store for a fresh-process Load check')
    p.add_argument('--report',required=True)
    a=p.parse_args()
    parent=ROOT/'working/tests/campaign-history-live';parent.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=parent));print(out,flush=True)
    report=dict(schema=1,success=False,scope=__doc__,output=str(out),fixture_simulation_inputs=True,natural_victory=False)
    env={k:v for k,v in os.environ.items() if not k.startswith('MNM_')}
    env.update(WINEDEBUG='-all',MNM_VERIFY_ORIGINALS='0',MNM_REUSE_ENVIRONMENTS='0',MNM_RTS_CONTROLS='0',
               MNM_MENU_SAVE_STORE=str(out/'save-store'),MNM_WORKING_STORAGE_POLICY=str(a.original_root/'working/storage-policy-local.json'))
    server=child=None
    subprocess.run([a.original_root/'tools/original-manifest.sh','verify'],check=True)
    try:
        if a.restore_store:
            shutil.copytree(a.restore_store,out/'save-store',symlinks=False)
            env['MNM_HISTORY_LIVE_RESTORE']='1'
        # A small local catalog points at the already verified shared inputs.
        catalog=ROOT/'working/check-inputs.sqlite3'
        with sqlite3.connect((a.inputs_checkout/'working/check-inputs.sqlite3').resolve().as_uri()+'?mode=ro',uri=True) as source,sqlite3.connect(catalog) as target:source.backup(target)
        from check_inputs import paths
        game_source=paths(ROOT)['game']
        manifests=ROOT/'working/manifests';manifests.mkdir(exist_ok=True)
        for name in ['game-nocd.tsv']:shutil.copy2(a.original_root/'working/manifests'/name,manifests/name)
        # Supplied immutable DirectX6 inputs are read through the original owner.
        import directplay_dx6_launch
        directplay_dx6_launch.REPO=a.original_root.resolve()
        os.environ.update({k:v for k,v in env.items() if k.startswith('MNM_')})
        prepared=module('history_live_prepare','tools/prepare-menu-observer.py').prepare(actions=True,campaign_observe=True,source_game=game_source,persistent=True)
        report['experiment']=str(prepared)
        build=out/'build';module('history_live_build','tools/build-menu-observer.py').build(build,history_live_test=True)
        shutil.copy2(build/'MnmMenu.dll',prepared/'game/MnmMenu.dll')
        metadata=json.loads((prepared/'manifest.json').read_bytes());metadata['dll_sha256']=sha(prepared/'game/MnmMenu.dll')
        script=prepared/'game/Realms/Celtic/CelticScript1.CFG'
        report['script_before_sha256']=sha(script)
        script.write_text('[EVENT_1]\nValid=True\nEventType=EXPERIENCE\nTimeElapsed=20\nExperienceText=Fixture first award\nExperiencePoints=100\nExperienceType=CHARACTER\nExperienceCharacter=Cornelius\nItemGained=2\n\n[EVENT_2]\nValid=True\nEventType=EXPERIENCE\nTimeElapsed=2000\nExperienceText=Fixture later ingredient\nExperiencePoints=0\nExperienceType=CHARACTER\nExperienceCharacter=Cornelius\nItemGained=3\n')
        report['script_fixture_sha256']=sha(script)
        (prepared/'manifest.json').write_text(json.dumps(metadata,indent=2)+'\n')
        raw=bytearray(589824);raw[:16]=b'MNMMCM23'+struct.pack('<II',23,len(raw));struct.pack_into('<3I',raw,16,2,1,1);struct.pack_into('<I',raw,524288,13)
        (prepared/'channel.bin').write_bytes(raw)
        report['sources']=json.loads((build/'manifest.json').read_bytes())['compiled_sources']
        for name in ['tools/test-campaign-history-live.py','tools/build-menu-observer.py','tools/menu_save_store.py']:
            report['sources'][name]=sha(ROOT/name)
        with (out/'display').open('w+') as display,(out/'xvfb.log').open('w') as log:
            server=subprocess.Popen(['Xvfb','-displayfd',str(display.fileno()),'-screen','0','1280x1024x24','-nolisten','tcp'],pass_fds=(display.fileno(),),stdout=log,stderr=subprocess.STDOUT)
            deadline=time.monotonic()+10
            while time.monotonic()<deadline:
                display.seek(0);number=display.read().strip()
                if number:break
                time.sleep(.1)
            else:raise ValueError('Private X display deadline')
            env['DISPLAY']=':'+number;env.pop('WAYLAND_DISPLAY',None)
            from native_prefix_template import clone
            prefix=a.prefix_owned.resolve() if a.prefix_owned else out/'wineprefix'
            if a.prefix_owned:
                if not prefix.is_relative_to(ROOT/'working/tests/campaign-history-live'):raise ValueError('Reused prefix is outside task ownership')
                from directplay_dx6_launch import check_prefix,prefix_identity
                check_prefix(prefix)
                if json.loads((prefix/'.mnm-directplay-dx6.json').read_bytes())!=prefix_identity(prefix):raise ValueError('Reused prefix ownership changed')
                subprocess.run(['wineserver','-w'],env=dict(env,WINEPREFIX=str(prefix)),check=True,timeout=5)
                report['prefix']=dict(path=str(prefix),stopped=True,reused=True)
            else:report['prefix']=clone(a.prefix_template,prefix,env)
            env.update(WINEPREFIX=str(prefix),WINEDLLOVERRIDES='winedbg.exe=d')
            with (out/'game.log').open('w') as log:
                child=subprocess.Popen(['python3',str(ROOT/'tools/run-menu-observer.py'),str(prepared),'--menu-channel',str(prepared/'channel.bin'),'--prefix',str(prefix)],env=env,cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
                x=c.CDLL('libX11.so.6');xt=c.CDLL('libXtst.so.6')
                x.XOpenDisplay.argtypes=[c.c_char_p];x.XOpenDisplay.restype=c.c_void_p;x.XFlush.argtypes=x.XCloseDisplay.argtypes=[c.c_void_p]
                xt.XTestFakeMotionEvent.argtypes=[c.c_void_p,c.c_int,c.c_int,c.c_int,c.c_ulong];xt.XTestFakeButtonEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
                display_handle=x.XOpenDisplay(env['DISPLAY'].encode());dismissed=0;last_click=0
                if not display_handle:raise ValueError('Private input display unavailable')
                with (prepared/'channel.bin').open('r+b') as channel,mmap.mmap(channel.fileno(),0) as wire:
                    deadline=time.monotonic()+160;heartbeat=1
                    while child.poll() is None and time.monotonic()<deadline:
                        heartbeat+=1;struct.pack_into('<I',wire,16,heartbeat*2+1)
                        struct.pack_into('<I',wire,24,heartbeat);struct.pack_into('<I',wire,16,heartbeat*2+2)
                        trace=prepared/'game/history-live.bin'
                        if trace.exists() and time.monotonic()-last_click>.8:
                            data=trace.read_bytes();stage=struct.unpack_from('<I',data,len(data)-60)[0] if len(data)>=64 else 0
                            # Same bounded physical first-Realm tutorial dismissal
                            # used by the existing outcome acceptance driver.
                            if stage in (4,7,9) and struct.unpack_from('<I',wire,136)[0]==0 and dismissed<12:
                                xt.XTestFakeMotionEvent(display_handle,-1,400,300,0)
                                for down in (1,0):
                                    xt.XTestFakeButtonEvent(display_handle,1,down,0);x.XFlush(display_handle);time.sleep(.1)
                                x.XFlush(display_handle);dismissed+=1;last_click=time.monotonic()
                        time.sleep(.1)
                    report['exit_code']=child.wait(timeout=1)
                report['tutorial_dismissals']=dismissed;x.XCloseDisplay(display_handle)
        trace=prepared/'game/history-live.bin'
        report['trace']=[list(row) for row in struct.iter_unpack('<16I',trace.read_bytes())] if trace.exists() else []
        report['artifacts']={str(v):sha(v) for v in [trace,prepared/'events.bin',prepared/'campaign.bin',prepared/'game/tooltip-first.txt',out/'game.log'] if v.is_file()}
        if report['exit_code'] or not report['trace'] or report['trace'][-1][0]!=7:raise ValueError('Original-engine fixture failed; inspect trace and game.log')
        report['save_outputs']={v.relative_to(prepared/'game/Save').as_posix():sha(v) for v in (prepared/'game/Save').rglob('*') if v.is_file()}
        report['sources_stable']=all(sha(ROOT/name)==digest for name,digest in report['sources'].items())
        report['success']=report['sources_stable']
    except Exception as error:report['error']=str(error)
    finally:
        if child is not None and child.poll() is None:
            os.killpg(child.pid,signal.SIGTERM)
            try:child.wait(timeout=5)
            except subprocess.TimeoutExpired:os.killpg(child.pid,signal.SIGKILL);child.wait()
        if env.get('WINEPREFIX'):
            subprocess.run(['wineserver','-k'],env=env,check=False,timeout=10)
            subprocess.run(['wineserver','-w'],env=env,check=True,timeout=15)
        if server is not None:server.terminate();server.wait(timeout=5)
        if report.get('experiment'):
            trace=Path(report['experiment'])/'game/history-live.bin'
            if trace.exists():report['trace']=[list(row) for row in struct.iter_unpack('<16I',trace.read_bytes())]
        after=subprocess.run([a.original_root/'tools/original-manifest.sh','verify'],check=False,capture_output=True)
        report['original_manifest_after']=after.returncode==0;report['success'] &= after.returncode==0
        digest=write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode())
        print(json.dumps(dict(success=report['success'],error=report.get('error'),sha256=digest)),flush=True)
    return 0 if report['success'] else 1
if __name__=='__main__':raise SystemExit(main())
