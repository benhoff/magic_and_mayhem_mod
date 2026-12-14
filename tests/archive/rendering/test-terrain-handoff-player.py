#!/usr/bin/env python3
"""Exercise terrain observation through the normal Linux ARM64 Qt player."""
import argparse
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import time

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import live_terrain_handoff as handoff


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--prefix',type=Path,required=True)
    parser.add_argument('--template',type=Path)
    parser.add_argument('--mode',choices=('default','off','loss'),default='default')
    args=parser.parse_args()
    out=args.output.resolve()
    prefix=args.prefix.resolve()
    assert out.is_relative_to(ROOT/'working') and prefix.is_relative_to(ROOT/'working')
    out.mkdir()
    (out/'display').mkdir()
    owner=handoff.module('run-native-owned.py')
    campaign=handoff.module('test-native-campaign.py')
    host,display,_=owner.start_display(out/'display',allow_glx=True)
    env={key:value for key,value in os.environ.items() if not key.startswith(('MNM_','WINE'))}
    env.update(DISPLAY=display['display'],XAUTHORITY=display['authority'],XDG_CONFIG_HOME=str(out/'config'),
        WINEDEBUG='-all',QT_QPA_PLATFORM='xcb',QT_XCB_GL_INTEGRATION='xcb_glx',
        LIBGL_ALWAYS_SOFTWARE='1',LP_NUM_THREADS='4',MNM_QT_BUILD_TYPE='Release',
        MNM_LIVE_TERRAIN_CAPTURE='1',MNM_SKIP_MOVIES='1',MNM_NO_ROUTE_SCREENSHOTS='1',
        MNM_ACCEPTANCE_SKIP_INTROS='1',
        MNM_CAMPAIGN_SMOKE_TEST='1',MNM_CAMPAIGN_STORAGE='1',MNM_CAMPAIGN_RECREATE_WORLD='1',
        MNM_MENU_DISPLAY_OBSERVE='1',MNM_CAMPAIGN_NORMAL_QUIT='1',MNM_CAMPAIGN_DIFFICULTY='1',
        MNM_CAMPAIGN_STORAGE_NAME='terrain-handoff-'+args.mode,MNM_CAMPAIGN_TIMEOUT_MS='270000',
        MNM_MENU_SAVE_STORE=str(out/'user-saves'),MNM_PERFORMANCE_RECORDING='0')
    if args.mode=='off':
        env['MNM_LIVE_TERRAIN_HANDOFF']='0'
    launch=[sys.executable,'-B',ROOT/'tools/run-native-game.py','--prefix',prefix,
            '--output-owner',out/'owner']
    if args.template:
        launch+=['--prefix-template',args.template]
    launch+=['--','--skip-movies','--no-native-music','--live-menu-test',out/'flow.json']
    start=time.monotonic()
    session,first_world,process=None,None,None
    killed=False
    try:
        with (out/'shell.log').open('xb') as log:
            process=subprocess.Popen(launch,cwd=ROOT,env=env,stdout=log,stderr=subprocess.STDOUT,
                                     start_new_session=True)
            while process.poll() is None and time.monotonic()-start<320:
                sessions=list((out/'owner/sessions').glob('*.json'))
                if sessions and session is None:
                    assert len(sessions)==1
                    session=Path(json.loads(sessions[0].read_text())['session'])
                    assert session.is_relative_to(ROOT/'working/experiments/menu-observer')
                    (out/'session.txt').write_text(str(session)+'\n')
                if session is not None:
                    if first_world is None and campaign.world_ready(session):
                        first_world=time.monotonic()-start
                        (out/'flow.json.world-ready').touch(exist_ok=True)
                    channel=session/'terrain-handoff/channel.bin'
                    if args.mode=='loss' and channel.is_file() and not killed:
                        with channel.open('rb') as source:
                            header=source.read(32)
                        _,read,_,status=struct.unpack_from('<4I',header,16)
                        if read>=2 and status==1:
                            worker=session/'terrain-handoff'/handoff.WORKER
                            for proc in Path('/proc').iterdir():
                                try:
                                    if not proc.name.isdecimal() or not (proc/'exe').samefile(worker):
                                        continue
                                    os.kill(int(proc.name),signal.SIGKILL)
                                    killed=True
                                    break
                                except OSError:
                                    continue
                time.sleep(.04)
            if process.poll() is None:
                raise TimeoutError('Qt terrain save/reload exceeded its bound')
        flow=json.loads((out/'flow.json').read_text())
        assert process.returncode==0 and flow['success'], (process.returncode,flow.get('error'))
        assert session and first_world is not None and flow['reloaded_from_main']
        report=dict(success=True,mode=args.mode,session=str(session.relative_to(ROOT)),
                    first_world_seconds=first_world,total_seconds=time.monotonic()-start,flow=flow)
        if args.mode=='off':
            assert not (session/'terrain-handoff').exists()
        else:
            channel=session/'terrain-handoff/channel.bin'
            with channel.open('rb') as source:
                report['header']=list(struct.unpack_from('<4I',source.read(32),16))
            native=session/'terrain-handoff/native.log'
            report['rows']=[json.loads(line) for line in native.read_text().splitlines() if line.startswith('{')]
            if args.mode=='loss':
                assert killed and report['header'][3]==2
            else:
                assert report['header'][0]==report['header'][1] and report['header'][2:]==[1,1],report
                assert {1,2,3,7}<={row['kind'] for row in report['rows']},report
        print(json.dumps(report),flush=True)
    finally:
        if process and process.poll() is None:
            os.killpg(process.pid,signal.SIGTERM)
            try:process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid,signal.SIGKILL)
                process.wait(timeout=10)
        if prefix.is_dir():
            subprocess.run(['wineserver','-k'],env=dict(env,WINEPREFIX=str(prefix)),check=False,timeout=10)
            subprocess.run(['wineserver','-w'],env=dict(env,WINEPREFIX=str(prefix)),check=True,timeout=10)
        if host.poll() is None:
            os.killpg(host.pid,signal.SIGTERM)
            host.wait(timeout=10)


if __name__=='__main__':
    main()
