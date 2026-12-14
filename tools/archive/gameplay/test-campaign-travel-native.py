#!/usr/bin/env python3
"""Bounded native-only legacy Celtic starting-flag and physical mission entry check."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import tempfile
import time
from coverage_evidence import write_report
from native_only_contract import configure
from native_prefix_template import clone
from rendering_menu_accessibility import HostInput,AccessibleMenus
ROOT=Path(__file__).resolve().parents[1]
def sha(p):
    with Path(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def module(name):
    spec=importlib.util.spec_from_file_location('native_start_'+name.replace('-','_'),ROOT/'tools'/name)
    m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m
def require(ok,message):
    if not ok:raise ValueError(message)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['binary','prefix-template','legacy-save','original-root']:p.add_argument('--'+name,required=True,type=Path)
    p.add_argument('--report',required=True);a=p.parse_args()
    parent=ROOT/'working/tests/campaign-travel-native';parent.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=parent));print(out,flush=True)
    result=dict(schema=1,success=False,scope=__doc__,output=str(out),natural_victory=False,normal_quit_validated=False,original_pixel_equivalence=False,
                sources={n:sha(ROOT/n) for n in ['tools/test-campaign-travel-native.py','tools/rendering_menu_accessibility.py','tools/run-native-owned.py','tools/native_only_contract.py','tools/native_prefix_template.py']},
                host_binary=dict(path=str(a.binary.resolve()),sha256=sha(a.binary)),legacy_input=dict(path=str(a.legacy_save.resolve()),sha256=sha(a.legacy_save)))
    child=hs=ls=physical=access=None;env=None
    subprocess.run([a.original_root/'tools/original-manifest.sh','verify'],check=True)
    try:
        host=out/'host';owner=out/'owner';host.mkdir();owner.mkdir();launcher=module('run-native-owned.py')
        hs,hr,_=launcher.start_display(host,allow_glx=True);ls,lr,cookie=launcher.start_display(owner)
        env=configure({k:v for k,v in os.environ.items() if not k.startswith(('MNM_','WINE'))},['--skip-movies','--no-native-music'])
        env.update(DISPLAY=hr['display'],XAUTHORITY=hr['authority'],MNM_NATIVE_OUTPUT_OWNER=str(owner/'owner.json'),MNM_LEGACY_DISPLAY=lr['display'],MNM_LEGACY_XCOOKIE=cookie.hex(),
                   MNM_MENU_GAME_SOURCE=str(module('check_inputs.py').paths(ROOT)['game']),MNM_MENU_DIRECTPLAY_DX6='1',MNM_CACHE_ADAPTERS='1',MNM_VERIFY_ORIGINALS='0',MNM_VERIFY_ASSETS='0',
                   MNM_TERRAIN_LIGHTING='native',MNM_AUTO_LAUNCH='1',QT_QPA_PLATFORM='xcb',QT_LINUX_ACCESSIBILITY_ALWAYS_ON='1',QT_ACCESSIBILITY='1',LP_NUM_THREADS='4',QT_SCALE_FACTOR='1',WINEDEBUG='-all',
                   XDG_CONFIG_HOME=str(out/'config'),MNM_WORKING_STORAGE_POLICY=str(a.original_root/'working/storage-policy-local.json'))
        for flag in ('MNM_PANEL_TAKEOVER','MNM_PIXEL_TAKEOVER','MNM_JPEG_TAKEOVER','MNM_MINIMAP_TAKEOVER','MNM_COLOUR_RECT_TAKEOVER','MNM_RASTER_TAKEOVER'):env[flag]='1'
        env.update(MNM_NATIVE_CPU_GUARD='3',MNM_PUBLIC_RESIDENT_WORLD='1',MNM_OTHER_PIXEL_PRODUCERS='1',MNM_NATIVE_PIXEL_NO_FORWARD='1',MNM_RTS_CONTROLS='selection')
        # A linked source checkout shares immutable media with the main owner.
        # Only the DirectPlay archive root changes; all staged/runtime sources
        # still come from this task checkout.
        bootstrap=out/'python-bootstrap';bootstrap.mkdir()
        code='import directplay_dx6_launch\nfrom pathlib import Path\ndirectplay_dx6_launch.REPO=Path('+repr(str(a.original_root.resolve()))+')\n'
        (bootstrap/'sitecustomize.py').write_text(code)
        env['PYTHONPATH']=str(bootstrap)+os.pathsep+str(ROOT/'tools')
        result['immutable_media_bootstrap_sha256']=sha(bootstrap/'sitecustomize.py')
        prefix=out/'wineprefix';result['prefix']=clone(a.prefix_template,prefix,env);env['MNM_OWNED_WINE_PREFIX']=str(prefix)
        store=out/'save-store';store.mkdir();shutil.copy2(a.legacy_save,store/'Ben.sav');env['MNM_MENU_SAVE_STORE']=str(store)
        from menu_save_store import BUILD
        (store/'store.json').write_text(json.dumps(dict(schema=1,build=BUILD,initial_files={}))+'\n')
        os.environ.update(DISPLAY=hr['display'],XAUTHORITY=hr['authority'])
        with (out/'qt.log').open('w') as log:
            child=subprocess.Popen([str(a.binary.resolve()),'--repo',str(ROOT),'--renderer','opengl','--live-menus','--native-commands','--resident-world','--native-only','--skip-movies','--no-native-music'],env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True,cwd=ROOT)
            physical=HostInput();access=AccessibleMenus(child.pid);session=None;states=[];actions=[]
            def state():
                nonlocal session
                if session is None:
                    sessions=list((owner/'sessions').glob('*.json'))
                    if len(sessions)==1:session=Path(json.loads(sessions[0].read_bytes())['session'])
                if session is None or not (session/'channel.bin').exists():return None
                f=session/'channel.bin';raw=f.read_bytes();again=f.read_bytes()[:160]
                if len(raw)!=589824 or raw[:8]!=b'MNMMCM23' or raw[:160]!=again:return None
                words=struct.unpack_from('<8I',raw,128)
                if not words[0] or words[0]&1:return None
                return dict(sequence=words[0],generation=words[1],screen=words[2],ready=bool(words[3]),ack=words[4],status=words[5],thread=words[6])
            def wait(predicate,timeout=60):
                deadline=time.monotonic()+timeout
                while time.monotonic()<deadline:
                    require(child.poll() is None,'Native host exited early')
                    value=state()
                    if value and predicate(value):states.append(value);return value
                    time.sleep(.1)
                result['launch_log']=access.launch_log()
                capture('native-deadline')
                raise ValueError('Native starting-region deadline; last state '+str(state()))
            def nodes():
                try:return access.nodes()
                except Exception as e:
                    if 'No such object path' not in str(e):raise
                    time.sleep(.1);return access.nodes()
            def target(suffix):
                deadline=time.monotonic()+8
                while time.monotonic()<deadline:
                    desktop=access.a.get_desktop(0)
                    for i in range(desktop.get_child_count()):
                        app=desktop.get_child_at_index(i)
                        if app and app.get_process_id()==child.pid:app.clear_cache()
                    found=[(n,v) for n,v in nodes() if v.get('accessible_id','').endswith('.'+suffix) and (suffix!='loadGameList' or v['role']=='list')]
                    require(len(found)<=1,'Ambiguous native target: '+suffix)
                    if found:return found[0]
                    time.sleep(.1)
                result['last_accessible_nodes']=[v for n,v in nodes()];capture('missing-target')
                raise ValueError('Native target missing: '+suffix)
            def click(suffix):
                _,v=target(suffix);require(v['enabled'],'Disabled native target: '+suffix);actions.append(dict(target=suffix,physical=physical.click(v['rect'])))
            def capture(name):
                path=out/(name+'.png');subprocess.run(['import','-window',str(physical.window),str(path)],env=env,check=True,timeout=10)
                result.setdefault('screenshots',[]).append(dict(path=str(path),sha256=sha(path)))
            wait(lambda s:s['screen']==3 and s['ready']);physical.activate();click('mainMenuAction1')
            loaded=wait(lambda s:s['screen']==12 and s['ready']);click('loadGameList');physical.key(0xff50);click('loadGameLoad')
            # Default V17 preserves the original map UI and reports screen0;
            # the semantic Realm lane is an independently opt-in V19 contract.
            wait(lambda s:s['screen']==0 and s['generation']>loaded['generation']);viewport,_=target('nativeGameViewport');require(viewport.get_component_iface().grab_focus(),'Viewport focus refused')
            actions.append(dict(key='Page Up',physical=physical.key(0xff55)))
            arrival=lambda:session/'game/Save/Realm arrival 1.sav'
            wait(lambda s:arrival().exists());time.sleep(1)
            _,v=target('nativeGameViewport');x,y,w,h=v['rect'];scale=min(w/800,h/600);left=x+(w-800*scale)/2;top=y+(h-600*scale)/2
            point=[int(left+585*scale),int(top+401*scale),1,1]
            physical.xt.XTestFakeMotionEvent(physical.display,-1,point[0],point[1],0);physical.x.XFlush(physical.display);time.sleep(.8);capture('celtic-start-hover')
            actions.append(dict(target='original Celtic region1 hit-map point',physical=physical.click(point)))
            def region_ready(s):
                if s['screen']==18 and s['ready']:return True
                path=session/'events.bin'
                if not path.exists():return False
                raw=path.read_bytes();raw=raw[:16+(len(raw)-16)//64*64]
                return any(row[1]==9 and row[3]==18 and row[6]==1 and not row[7] and not row[8] and not row[14] for row in struct.iter_unpack('<16I',raw[16:]))
            wait(region_ready);time.sleep(.5);capture('celtic-region-entry')
            enter=[v for n,v in nodes() if (v.get('accessible_id') or '').endswith('.regionEntryEnter') and v['enabled']]
            if enter:click('regionEntryEnter')
            else:actions.append(dict(key='original Region Enter',physical=physical.key(0xff0d)))
            def playable(s):
                report=session/'resident-world-report.json'
                return report.exists() and int(json.loads(report.read_bytes()).get('completed','0'))>=2
            wait(playable,timeout=45);capture('celtic-world')
            result.update(session=str(session),states=states,actions=actions,playable_native_world=json.loads((session/'resident-world-report.json').read_bytes()),arrival_sha256=sha(arrival()))
            metadata=json.loads((session/'manifest.json').read_bytes());require(metadata['native_draw'] and metadata['native_render'] and metadata['native_only_policy'],'Native route was not admitted')
            result['menu_adapter']=dict(sha256=sha(session/'game/MnmMenu.dll'),build=json.loads((session/'bridge-build.json').read_bytes()))
            result['sources'].update(result['menu_adapter']['build']['compiled_sources'])
            result['legacy_input_unchanged']=sha(a.legacy_save)==result['legacy_input']['sha256'];require(result['legacy_input_unchanged'],'Original Ben changed')
            result['sources_stable']=all(sha(ROOT/n)==h for n,h in result['sources'].items());result['success']=result['sources_stable']
    except Exception as e:
        result['error']=str(e)
        if access is not None:
            try:result['last_accessible_nodes']=[v for n,v in access.nodes()];result['launch_log']=access.launch_log()
            except Exception as observation:result['failure_observation_error']=str(observation)
    finally:
        if child is not None and child.poll() is None:
            os.killpg(child.pid,signal.SIGTERM)
            try:child.wait(timeout=10)
            except subprocess.TimeoutExpired:os.killpg(child.pid,signal.SIGKILL);child.wait()
        if env and env.get('MNM_OWNED_WINE_PREFIX'):
            wineenv=dict(env,WINEPREFIX=env['MNM_OWNED_WINE_PREFIX']);subprocess.run(['wineserver','-k'],env=wineenv,check=False,timeout=10);subprocess.run(['wineserver','-w'],env=wineenv,check=True,timeout=15)
        if physical:physical.close()
        for server in (ls,hs):
            if server is not None:server.terminate();server.wait(timeout=10)
        after=subprocess.run([a.original_root/'tools/original-manifest.sh','verify'],check=False,capture_output=True);result['original_manifest_after']=after.returncode==0;result['success'] &= after.returncode==0
    digest=write_report(ROOT,a.report,(json.dumps(result,indent=2)+'\n').encode());print(json.dumps(dict(success=result['success'],sha256=digest,error=result.get('error'))));return 0 if result['success'] else 1
if __name__=='__main__':raise SystemExit(main())
