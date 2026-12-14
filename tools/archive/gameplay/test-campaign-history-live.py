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
    p.add_argument('--prefix-template',type=Path)
    p.add_argument('--fresh-prefix',action='store_true',help='Own a fresh Wine prefix without supplied DirectPlay')
    p.add_argument('--prefix-owned',type=Path,help='Reuse this stopped prefix owned by this task')
    p.add_argument('--inputs-checkout',required=True,type=Path)
    p.add_argument('--restore-store',type=Path,help='Read-only prior fixture store for a fresh-process Load check')
    p.add_argument('--legacy-save',type=Path,help='Read-only legacy-save inventory/checklist check, without authored mission input')
    p.add_argument('--travel',action='store_true',help='Physical realm round trips, explicit test-only character/map progress inputs')
    p.add_argument('--travel-start',action='store_true',help='Return unchanged Ben to Celtic and physically enter its first region without granting ownership')
    p.add_argument('--report',required=True)
    a=p.parse_args()
    if not a.fresh_prefix and not a.prefix_template:p.error('--prefix-template or --fresh-prefix required')
    if a.legacy_save and a.restore_store:p.error('Choose legacy-save or restore-store')
    if a.travel_start and not (a.travel and a.legacy_save):p.error('--travel-start requires --travel --legacy-save')
    parent=ROOT/'working/tests/campaign-history-live';parent.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=parent));print(out,flush=True)
    report=dict(schema=1,success=False,scope=__doc__,output=str(out),fixture_simulation_inputs=True,natural_victory=False)
    env={k:v for k,v in os.environ.items() if not k.startswith('MNM_')}
    env.update(WINEDEBUG='-all',MNM_VERIFY_ORIGINALS='0',MNM_REUSE_ENVIRONMENTS='0',MNM_RTS_CONTROLS='0',
               MNM_MENU_SAVE_STORE=str(out/'save-store'),MNM_WORKING_STORAGE_POLICY=str(a.original_root/'working/storage-policy-local.json'))
    server=child=None
    if a.travel:
        env['MNM_TRAVEL_LIVE_TEST']='1'
        report['scope']='Physical Page Up/Page Down realm travel and fresh-process restoration. Explicit test-only +1 XP, Belladonna, Celtic region2 ownership and opponent XP321 inputs; no natural conquest/victory or historical Celtic state recovery.'
    if a.travel_start:
        env['MNM_TRAVEL_START_TEST']='1'
        report.update(scope='Physical return from unchanged Ben to Celtic, starting flag presentation and first mission entry without authored ownership, XP or inventory inputs; original rendering, no natural victory or native-pixel equivalence.',fixture_simulation_inputs=False)
    subprocess.run([a.original_root/'tools/original-manifest.sh','verify'],check=True)
    try:
        if a.legacy_save:
            from campaign_ingredients import inspect,catalog as ingredient_catalog
            legacy,inspection_sources=inspect(a.legacy_save,ROOT/'working/build/campaign-ingredients')
            report['legacy_input']=dict(path=str(a.legacy_save.resolve()),sha256=sha(a.legacy_save),inspection=legacy)
            report['ingredient_catalog']=ingredient_catalog(a.original_root/'working/game-nocd')
            store=out/'save-store';store.mkdir();shutil.copy2(a.legacy_save,store/'live-result.sav')
            from menu_save_store import BUILD
            (store/'store.json').write_text(json.dumps(dict(schema=1,build=BUILD,initial_files={}))+'\n')
            env.update(MNM_HISTORY_LEGACY_TEST='1',MNM_HISTORY_EXPECTED_XP=str(legacy['experience_balance']),MNM_HISTORY_EXPECTED_MASK=str(legacy['ingredient_mask']))
            if not a.travel:
                report['fixture_simulation_inputs']=False
                report['scope']='Original named Load of unchanged Ben.sav; current inventory and all installed script checklists compared with the offline reader; physical mouse hover of Thessaly captured. No authored gameplay/outcome inputs, save modification, historical XP reconstruction or native pixel equivalence.'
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
        if not a.legacy_save and not a.travel:script.write_text('[EVENT_1]\nValid=True\nEventType=EXPERIENCE\nTimeElapsed=20\nExperienceText=Fixture first award\nExperiencePoints=100\nExperienceType=CHARACTER\nExperienceCharacter=Cornelius\nItemGained=2\n\n[EVENT_2]\nValid=True\nEventType=EXPERIENCE\nTimeElapsed=2000\nExperienceText=Fixture later ingredient\nExperiencePoints=0\nExperienceType=CHARACTER\nExperienceCharacter=Cornelius\nItemGained=3\n')
        report['script_fixture_sha256']=sha(script)
        (prepared/'manifest.json').write_text(json.dumps(metadata,indent=2)+'\n')
        raw=bytearray(589824);raw[:16]=b'MNMMCM23'+struct.pack('<II',23,len(raw));struct.pack_into('<3I',raw,16,2,1,1);struct.pack_into('<I',raw,524288,13)
        (prepared/'channel.bin').write_bytes(raw)
        report['sources']=json.loads((build/'manifest.json').read_bytes())['compiled_sources']
        for name in ['tools/test-campaign-history-live.py','tools/build-menu-observer.py','tools/menu_save_store.py']:
            report['sources'][name]=sha(ROOT/name)
        if a.legacy_save:
            report['sources'].update(inspection_sources);report['sources']['tools/campaign_ingredients.py']=sha(ROOT/'tools/campaign_ingredients.py')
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
            owner=dict(root=str(ROOT),prefix=str(prefix),directplay=False)
            if a.prefix_owned:
                if not prefix.is_relative_to(ROOT/'working/tests/campaign-history-live'):raise ValueError('Reused prefix is outside task ownership')
                if a.fresh_prefix:
                    if json.loads((prefix/'.mnm-history-fixture.json').read_bytes())!=owner:raise ValueError('Reused fixture prefix ownership changed')
                else:
                    from directplay_dx6_launch import check_prefix,prefix_identity
                    check_prefix(prefix)
                    if json.loads((prefix/'.mnm-directplay-dx6.json').read_bytes())!=prefix_identity(prefix):raise ValueError('Reused prefix ownership changed')
                subprocess.run(['wineserver','-w'],env=dict(env,WINEPREFIX=str(prefix)),check=True,timeout=5)
                report['prefix']=dict(path=str(prefix),stopped=True,reused=True)
            elif a.fresh_prefix:
                prefix.mkdir();(prefix/'.mnm-history-fixture.json').write_text(json.dumps(owner)+'\n');report['prefix']=dict(path=str(prefix),fresh=True,directplay=False)
            else:report['prefix']=clone(a.prefix_template,prefix,env)
            env.update(WINEPREFIX=str(prefix),WINEDLLOVERRIDES='winedbg.exe=d')
            with (out/'game.log').open('w') as log:
                child=subprocess.Popen(['python3',str(ROOT/'tools/run-menu-observer.py'),str(prepared),'--menu-channel',str(prepared/'channel.bin'),'--prefix',str(prefix)],env=env,cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
                x=c.CDLL('libX11.so.6');xt=c.CDLL('libXtst.so.6')
                x.XOpenDisplay.argtypes=[c.c_char_p];x.XOpenDisplay.restype=c.c_void_p;x.XFlush.argtypes=x.XCloseDisplay.argtypes=[c.c_void_p]
                xt.XTestFakeMotionEvent.argtypes=[c.c_void_p,c.c_int,c.c_int,c.c_int,c.c_ulong];xt.XTestFakeButtonEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
                xt.XTestFakeKeyEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
                x.XKeysymToKeycode.argtypes=[c.c_void_p,c.c_ulong];x.XKeysymToKeycode.restype=c.c_uint
                display_handle=x.XOpenDisplay(env['DISPLAY'].encode());dismissed=0;last_click=0
                legacy_motion=None
                last_travel_request=0;report['physical_travel_keys']=[]
                travel_world_clicked=False
                if not display_handle:raise ValueError('Private input display unavailable')
                with (prepared/'channel.bin').open('r+b') as channel,mmap.mmap(channel.fileno(),0) as wire:
                    deadline=time.monotonic()+160;heartbeat=1
                    while child.poll() is None and time.monotonic()<deadline:
                        heartbeat+=1;struct.pack_into('<I',wire,16,heartbeat*2+1)
                        struct.pack_into('<I',wire,24,heartbeat);struct.pack_into('<I',wire,16,heartbeat*2+2)
                        legacy_path=prepared/'game/legacy-ingredients.bin'
                        request=prepared/'game/travel-request.bin'
                        world_point=prepared/'game/travel-world-point.bin'
                        if a.travel and not travel_world_clicked and world_point.exists() and world_point.stat().st_size==8:
                            point=struct.unpack('<2I',world_point.read_bytes());xt.XTestFakeMotionEvent(display_handle,-1,*point,0)
                            if a.travel_start:
                                x.XFlush(display_handle);time.sleep(1)
                                screenshot=out/'travel-start-map.png'
                                subprocess.run(['import','-window','root',str(screenshot)],env=env,check=True,timeout=10)
                                report['travel_start_screenshot']=dict(path=str(screenshot),sha256=sha(screenshot))
                            for down in (1,0):
                                xt.XTestFakeButtonEvent(display_handle,1,down,0);x.XFlush(display_handle);time.sleep(.05)
                            travel_world_clicked=True;report['physical_world_click']=list(point)
                        if a.travel and request.exists() and request.stat().st_size==8:
                            sequence,keysym=struct.unpack('<2I',request.read_bytes())
                            if sequence!=last_travel_request:
                                if sequence==2:
                                    screenshot=out/'travel-map.png'
                                    subprocess.run(['import','-window','root',str(screenshot)],env=env,check=True,timeout=10)
                                    report['travel_screenshot']=dict(path=str(screenshot),sha256=sha(screenshot))
                                code=x.XKeysymToKeycode(display_handle,keysym)
                                if not code:raise ValueError('Travel key is absent from the private keymap')
                                for down in (1,0):
                                    xt.XTestFakeKeyEvent(display_handle,code,down,0);x.XFlush(display_handle);time.sleep(.05)
                                last_travel_request=sequence;report['physical_travel_keys'].append(dict(sequence=sequence,keysym=keysym,keycode=code))
                        if a.legacy_save and not a.travel and legacy_path.exists() and legacy_path.stat().st_size==122*4:
                            if legacy_motion is None:
                                point=struct.unpack('<122I',legacy_path.read_bytes())[118:122]
                                xt.XTestFakeMotionEvent(display_handle,-1,point[0],point[1],0);x.XFlush(display_handle);legacy_motion=time.monotonic()
                            elif time.monotonic()-legacy_motion>=1 and not (prepared/'game/legacy-hover-observed').exists():
                                screenshot=out/'legacy-hover.png'
                                subprocess.run(['import','-window','root',str(screenshot)],env=env,check=True,timeout=10)
                                report['legacy_hover']=dict(point=list(point),path=str(screenshot),sha256=sha(screenshot))
                                (prepared/'game/legacy-hover-observed').write_bytes(b'1')
                        trace=prepared/'game/history-live.bin'
                        if trace.exists() and time.monotonic()-last_click>.8:
                            data=trace.read_bytes();stage=struct.unpack_from('<I',data,len(data)-60)[0] if len(data)>=64 else 0
                            # Same bounded physical first-Realm tutorial dismissal
                            # used by the existing outcome acceptance driver.
                            if stage in ((4,7,9,10,11,12,13,14,15,16) if a.travel else (4,7,9)) and struct.unpack_from('<I',wire,136)[0]==0 and dismissed<12:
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
        if a.travel:
            proof=prepared/'game/travel-proof.bin'
            report['travel_proof']=list(struct.unpack('<8I',proof.read_bytes()))
            expected=[8,703,0,1,1,0,0,0] if a.travel_start else [9,959,0,1,1,0,0,0]
            if report['travel_proof']!=expected:raise ValueError('Travel did not retain bounded character/realm state')
            if len(report['physical_travel_keys'])!=(1 if a.travel_start else 4 if a.legacy_save else 2):raise ValueError('Missing physical travel keys')
            if a.legacy_save:
                report['playable_world_clock']=struct.unpack('<I',(prepared/'game/travel-world-playable').read_bytes())[0]
                if report['playable_world_clock']<20 or not travel_world_clicked:raise ValueError('Returned Celtic map did not start a playable World')
            report['legacy_input_unchanged']=not a.legacy_save or sha(a.legacy_save)==report['legacy_input']['sha256']
            if not report['legacy_input_unchanged']:raise ValueError('Legacy input changed')
        elif a.legacy_save:
            words=struct.unpack('<122I',(prepared/'game/legacy-ingredients.bin').read_bytes())
            if words[:2]!=(legacy['experience_balance'],legacy['ingredient_mask']):raise ValueError('Native Load and offline inventory differ')
            for row in report['ingredient_catalog']['maps']:
                at=4+(('Celtic','Greek','Medieval').index(row['realm'])*19+row['region']-1)*2
                if words[at:at+2]!=(row['mask'],int(row['known'])):raise ValueError('Runtime/offline catalog differ: '+row['realm']+'/'+str(row['region']))
            tooltip=(prepared/'game/tooltip-legacy.txt').read_text(encoding='cp1252')
            if 'Experience earned: not recorded' not in tooltip or 'Not yet owned: Belladonna' not in tooltip:raise ValueError('Legacy ingredient hover missing')
            report.update(legacy_native=list(words[:4]),legacy_tooltip=tooltip,all_installed_catalogs_match=True,legacy_input_unchanged=sha(a.legacy_save)==report['legacy_input']['sha256'])
            if not report['legacy_input_unchanged']:raise ValueError('Legacy input changed')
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
