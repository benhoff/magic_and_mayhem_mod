#!/usr/bin/env python3
"""Two confirmed native Campaign restarts, optionally after a named mid-mission Load.

Uses a private X display, disposable installation and prefix. Report bytes are
retained in SQLite; the bounded live inputs stay in their owned run directory.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import tempfile
import time

from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def assess(run,reference=None):
    flow = json.loads((run / 'flow.json').read_bytes())
    if not flow['success'] or flow['restarts'] != 2:
        raise ValueError('Incomplete restart flow: ' + flow.get('error', ''))
    experiment = Path(flow['experiment'])
    spec = importlib.util.spec_from_file_location('menu_events', ROOT / 'tools/test-menu-observer.py')
    decoder = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(decoder)
    rows = decoder.decode((experiment / 'events.bin').read_bytes())
    captured = [r for r in rows if r['event'] == 32]
    loads = [r for r in rows if r['event'] == 35]
    loaded=flow.get('loaded_save',False)
    fresh_process=flow.get('loaded_from_main',False)
    if len(captured) != (2 if fresh_process else 3 if loaded else 1) or len(loads) != (3 if loaded else 2):
        raise ValueError('Missing unique initial checkpoint or repeated original loads')
    restarts=loads[-2:]
    if any(r['argument'] != 0 for r in restarts):
        raise ValueError('Original World clock was not reset to the checkpoint')
    rebuilt=[r for r in rows if r['event']==36]
    if loaded and (len(rebuilt)!=1 or [r['result'] for r in captured]!=([2,1] if fresh_process else [1,2,1]) or not loads[0]['argument']):
        raise ValueError('Loaded mid-mission restart did not regenerate exactly once')
    if not loaded and (rebuilt or any(r['result']!=1 for r in restarts)):
        raise ValueError('Exact checkpoint Restart unexpectedly regenerated')
    actions = [(r['menu_id'], r['argument']) for r in rows if r['event'] == 3]
    expected=([(3,1),(12,0)] if fresh_process else [(3,0),(18,65538),(18,0)]+([(17,1),(13,0),(17,0),(12,0)] if loaded else []))+[(17,0),(17,0)]
    if actions != expected:
        raise ValueError('Unexpected callback dispatches: ' + str(actions))
    raw = (experiment / 'channel.bin').read_bytes()
    if raw[:16] != b'MNMMCM23' + struct.pack('<II', 23, 589824):
        raise ValueError('Missing V23 restart channel')
    if struct.unpack_from('<I', raw, 144)[0] != (4 if fresh_process else 9 if loaded else 5):
        raise ValueError('Wrong once-only restart acknowledgement count')
    from campaign_checkpoint import decode, compare
    snapshots=decode((experiment/'checkpoint-events.bin').read_bytes())
    expected_screens=[12,13,12,13,12] if fresh_process else [13,13,12,13,12,13,12] if loaded else [13,12,12]
    if [s['screen'] for s in snapshots]!=expected_screens:
        raise ValueError('Expected checkpoint creation and two Load snapshots')
    # Include the first regenerated boundary before its new start is captured.
    initial=decode(reference.read_bytes())[0] if reference else snapshots[0]
    # Snapshot.tick is the diagnostic host GetTickCount, not the World clock.
    comparisons=[compare(initial,s) for s in (snapshots[-3],snapshots[-1])] if loaded else [compare(initial,s) for s in snapshots[1:]]
    if len(comparisons)!=2:raise ValueError('Missing two mission-start Load boundaries')
    if not all(c['verified'] for c in comparisons):
        raise ValueError('Checkpoint creature HP/mana/positions did not restore: '+str(comparisons))
    checkpoint = experiment / 'game/Save/__mnm_restart/level.sav'
    return dict(flow=flow, creature_restoration=comparisons, checkpoint=dict(path=str(checkpoint), sha256=sha(checkpoint)),
                original_clock=0, load_clocks=[r['argument'] for r in loads],rebuilt=rebuilt,
                callback_trace=actions, events=rows,
                artifacts={str(p): sha(p) for p in [run/'flow.json', run/'shell.log',
                           experiment/'events.bin', experiment/'channel.bin', experiment/'bridge-build.json']})


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--shell', type=Path, default=ROOT/'working/build/qt-shell/mnm-qt-shell')
    p.add_argument('--report', required=True, help='New SQLite-backed research/runtime report')
    p.add_argument('--validate-run', type=Path)
    p.add_argument('--prefix-template', type=Path, help='Stopped, hash-verified admitted DirectPlay prefix')
    p.add_argument('--load-before-restart',action='store_true',help='Save mid-mission, Load that named save, then restart twice')
    p.add_argument('--start-save',type=Path,help='Start a fresh process by loading this retained mid-mission save')
    p.add_argument('--reference-checkpoints',type=Path,help='Retained initial original snapshot for --start-save')
    p.add_argument('--storage-policy',type=Path,help='Workstation policy for nested environment copies')
    p.add_argument('--wine-debug',default='-all',help='Bounded diagnostic Wine channels')
    p.add_argument('--fault-trace',action='store_true',help='Capture one bounded original mission fault context')
    a = p.parse_args()
    if bool(a.start_save)!=bool(a.reference_checkpoints):p.error('--start-save and --reference-checkpoints are required together')
    if a.storage_policy:os.environ['MNM_WORKING_STORAGE_POLICY']=str(a.storage_policy.resolve())
    if not a.report.startswith('research/runtime/') or (ROOT/a.report).exists():
        p.error('A new research report path is required')
    parent = ROOT/'working/tests/campaign-restart';parent.mkdir(parents=True,exist_ok=True)
    run = a.validate_run or Path(tempfile.mkdtemp(prefix='run-',dir=parent))
    print(run,flush=True)
    sources = ['tools/test-campaign-restart.py','apps/qt-shell/campaign_restart_test.cpp',
               'tools/menu-storage-input.py','tools/campaign_storage.py','tools/input_wire.py',
               'apps/qt-shell/mini_menu_widget.cpp','apps/qt-shell/mini_menu_widget.hpp',
               'apps/qt-shell/live_mini_menu_controller.cpp','apps/qt-shell/live_mini_menu_controller.hpp',
               'apps/qt-shell/live_menu_session.cpp','apps/qt-shell/live_menu_session.hpp',
               'apps/qt-shell/menu_bridge.cpp','apps/qt-shell/menu_bridge.hpp',
               'apps/qt-shell/main.cpp','apps/qt-shell/CMakeLists.txt','tests/menu-campaign-restart-test.cpp']
    report = dict(schema=1,success=False,kind='campaign_restart_live',run_directory=str(run),
                  sources={name:sha(ROOT/name) for name in sources},
                  scope='Celtic Adept entry, optional original named mid-mission Save/Load, then No/Yes twice, original World clock reset, selected initial creature fields and fresh resident presentation. Loaded saves regenerate once with original initialization, then restore its checkpoint. Bounded termination; progressed maps, full world/RNG/AI/script/pixel equivalence and normal exit remain separate.')
    if a.start_save:
        report['retained_inputs']={str(p.resolve()):sha(p) for p in [a.start_save,a.reference_checkpoints]}
    server = shell = None
    try:
        if not a.validate_run:
            subprocess.run([str(ROOT/'tools/original-manifest.sh'),'verify'],check=True)
            with (run/'display').open('w+') as display,(run/'xvfb.log').open('w') as log:
                server=subprocess.Popen(['Xvfb','-displayfd',str(display.fileno()),'-screen','0','1280x1024x24','-nolisten','tcp'],pass_fds=(display.fileno(),),stdout=log,stderr=subprocess.STDOUT)
                deadline=time.monotonic()+10
                while time.monotonic()<deadline:
                    display.seek(0);number=display.read().strip()
                    if number:break
                    if server.poll() is not None:raise ValueError('Private X display failed')
                    time.sleep(.1)
                else:raise ValueError('Private X display deadline')
                env=dict(os.environ,DISPLAY=':'+number,QT_QPA_PLATFORM='xcb',WINEDEBUG=a.wine_debug,
                         XDG_CONFIG_HOME=str(run/'config'),MNM_CAMPAIGN_RESTART_TEST='1',
                         MNM_RESTART_TEST_REPORT=str(run/'flow.json'),MNM_VERIFY_ORIGINALS='0',
                         LIBGL_ALWAYS_SOFTWARE='1',MNM_CACHE_ADAPTERS='1',LP_NUM_THREADS='4',
                         MNM_RESTART_TEST_LOAD='1' if a.load_before_restart else '0')
                env['MNM_MENU_SAVE_STORE']=str(run/'save-store')
                if a.fault_trace:env['MNM_MENU_RESTART_FAULT_TRACE']='Z:'+str(run/'restart-fault.bin').replace('/','\\')
                if a.start_save:
                    import shutil
                    store=run/'save-store';store.mkdir()
                    shutil.copy2(a.start_save,store/'restart-load-fixture.sav')
                    (store/'store.json').write_text(json.dumps(dict(schema=1,build='40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168',initial_files={}))+'\n')
                    env['MNM_RESTART_TEST_FROM_MAIN']='1'
                env.pop('WAYLAND_DISPLAY',None)
                if a.prefix_template:
                    from native_prefix_template import clone
                    report['prefix_template']=clone(a.prefix_template,run/'wineprefix',env)
                with (run/'shell.log').open('w') as output:
                    shell=subprocess.Popen([str(a.shell.resolve()),'--repo',str(ROOT),'--live-menus',
                        '--native-commands','--resident-world','--skip-movies','--legacy-audio','--legacy-media','--no-native-music',
                        '--live-menu-test',str(run/'flow.json')],cwd=ROOT,env=env,stdout=output,stderr=subprocess.STDOUT,start_new_session=True)
                    if shell.wait(timeout=190):raise ValueError('Live restart flow failed; inspect '+str(run/'shell.log'))
        report.update(assess(run,a.reference_checkpoints));report['success']=True
        if a.start_save:
            named=Path(report['flow']['experiment'])/'game/Save/restart-load-fixture.sav'
            report['named_save_unchanged']=sha(named)==sha(a.start_save)
            if not report['named_save_unchanged']:raise ValueError('Restart changed its named save input')
        metadata=json.loads((Path(report['flow']['experiment'])/'bridge-build.json').read_bytes())
        report['sources'].update(metadata['compiled_sources'])
    except Exception as error:
        report['error']=str(error)
    finally:
        if (run/'restart-fault.bin').is_file() and (run/'restart-fault.bin').stat().st_size:
            report['fault_context']=list(struct.unpack('<96I',(run/'restart-fault.bin').read_bytes()))
        if shell is not None and shell.poll() is None:
            os.killpg(shell.pid,signal.SIGTERM)
            try:shell.wait(timeout=5)
            except subprocess.TimeoutExpired:os.killpg(shell.pid,signal.SIGKILL);shell.wait()
        if server is not None:
            server.terminate()
            try:server.wait(timeout=5)
            except subprocess.TimeoutExpired:server.kill();server.wait()
        if not a.validate_run:
            verified=subprocess.run([str(ROOT/'tools/original-manifest.sh'),'verify'],capture_output=True,text=True)
            report['original_manifest_after']=verified.returncode==0
            if verified.returncode:report['success']=False;report['manifest_error']=verified.stdout[-2000:]+verified.stderr[-2000:]
        if (run/'flow.json').is_file():
            flow=json.loads((run/'flow.json').read_bytes())
            report.setdefault('flow',flow)
            metadata=Path(flow['experiment'])/'bridge-build.json'
            if metadata.is_file():report['sources'].update(json.loads(metadata.read_bytes())['compiled_sources'])
        report['sources_stable']=all(sha(ROOT/name)==digest for name,digest in report['sources'].items())
        report['retained_inputs_stable']=all(sha(Path(name))==digest for name,digest in report.get('retained_inputs',{}).items())
        report['success'] &= report['sources_stable'] and report['retained_inputs_stable']
        digest=write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode())
        print(json.dumps(dict(success=report['success'],error=report.get('error'),report=a.report,sha256=digest)),flush=True)
    return 0 if report['success'] else 1


if __name__=='__main__':raise SystemExit(main())
