#!/usr/bin/env python3
"""Bounded private new-campaign Skip control check; reports and artifacts use SQLite."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import shlex
from coverage_evidence import write_report
from coverage_claims import required_sources

ROOT = Path(__file__).resolve().parents[1]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--main-root', type=Path, required=True)
    p.add_argument('--build', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--report', type=Path, required=True)
    a = p.parse_args()
    out, main_root = a.output.resolve(), a.main_root.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or (ROOT/a.report).exists():
        p.error('Fresh owned working output and research report required')
    cache = (a.build.resolve()/'CMakeCache.txt').read_text()
    required = str(ROOT/'tests/dialogue-skip-live-test.cmake')
    configured = [line.split('=',1)[1] for line in cache.splitlines() if line.startswith('CMAKE_PROJECT_TOP_LEVEL_INCLUDES:')]
    if configured != [required]:
        p.error('Configure the probe build with -DCMAKE_PROJECT_TOP_LEVEL_INCLUDES='+required)
    out.mkdir(parents=True)
    reg = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in reg['behaviors'] if b['id'] == 'NP.campaign-dialogue-skip')
    paths = required_sources(behavior) | {'tools/test-campaign-dialogue-live.py',
        'tests/dialogue-skip-live-test.cpp', 'tests/dialogue-skip-live-test.cmake'}
    sources = {n: hashlib.sha256((ROOT/n).read_bytes()).hexdigest() for n in sorted(paths)}
    report = dict(schema=1, success=False, sources=sources, artifacts={}, original_game_executed=False,
                  scope=__doc__, original_equivalence=False, diagnostic_shutdown=True)
    prefix = out/'prefix'
    stem = a.report.as_posix().removesuffix('.json')
    try:
        subprocess.run([str(main_root/'tools/original-manifest.sh'), 'verify'], check=True,
                       stdout=subprocess.DEVNULL)
        from native_prefix_template import clone
        report['prefix_clone'] = clone(main_root/'working/worktrees/native-player-launch-20261111/working/native-player/wineprefix',
                                       prefix, os.environ.copy())
        (out/'saves').mkdir()
        launch = out/'launch.py'
        launch.write_text('''import importlib.util,os,subprocess,sys
from pathlib import Path
root=Path('''+repr(str(ROOT))+''')
os.environ['QT_QPA_PLATFORM']='xcb'
sys.path.insert(0,str(root/'tools'))
spec=importlib.util.spec_from_file_location('owned',root/'tools/run-native-owned.py')
owned=importlib.util.module_from_spec(spec);spec.loader.exec_module(owned)
original_popen=subprocess.Popen
def popen(command,*args,**kwargs):
 if str(command[0])==str(root/'tools/run-qt-shell.sh'):command=['''+repr(str(a.build.resolve()/'mnm-qt-shell'))+''',*command[1:]]
 return original_popen(command,*args,**kwargs)
subprocess.Popen=popen
os.chdir(root)
sys.argv=['owned','--native-only','--prefix','''+repr(str(prefix))+''','--output','''+repr(str(out/'owner'))+''','--',
 '--independent-world','--skip-movies','--no-native-music','--live-menu-test','''+repr(str(out/'flow.json'))+''']
raise SystemExit(owned.main())
''')
        env = {k:v for k,v in os.environ.items() if not k.startswith('MNM_')}
        env.update(QT_QPA_PLATFORM='xcb', LIBGL_ALWAYS_SOFTWARE='1',
            MNM_CAMPAIGN_SMOKE_TEST='1',
            MNM_DIALOGUE_CARD_TRACE='1', MNM_RTS_CONTROLS='selection', MNM_CROWD_NAVIGATION='1',
            MNM_CROWD_YIELD='1', MNM_GLYPH_BACKEND='takeover', MNM_CACHE_ADAPTERS='1',
            MNM_TERRAIN_LIGHTING='native', MNM_WORLD_IMAGE_REUSE='1', MNM_WORLD_FIRST_SEAL_BASELINE='1',
            MNM_MENU_DIRECTPLAY_DX6='1', MNM_MENU_SAVE_STORE=str(out/'saves'),
            MNM_PERFORMANCE_RECORDING='0', MNM_RENDER_SESSION_ARCHIVE='0', MNM_REUSE_ENVIRONMENTS='0',
            MNM_WORKING_STORAGE_POLICY=str(main_root/'working/storage-policy-local.json'),
            XDG_CONFIG_HOME=str(out/'config'))
        with tempfile.TemporaryDirectory(prefix='mnm-dialogue-') as runtime:
            entry = out/'launch.sh'
            entry.write_text('#!/bin/sh\nexec '+shlex.join([sys.executable,'-B',str(launch)])+'\n')
            entry.chmod(0o700)
            env.update(XDG_RUNTIME_DIR=runtime,QT_QPA_PLATFORM='offscreen')
            for key in ('DISPLAY','WAYLAND_DISPLAY','XAUTHORITY','DBUS_SESSION_BUS_ADDRESS'):env.pop(key,None)
            with (out/'shell.log').open('xb') as log:
                report['original_game_executed'] = True
                result = subprocess.run(['dbus-run-session','--','kwin_wayland','--virtual',
                    '--width','1280','--height','960','--xwayland','--socket','mnm-dialogue',
                    '--no-lockscreen','--no-global-shortcuts','--no-kactivities',
                    '--exit-with-session',str(entry)],
                    env=env,cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,timeout=240)
        report['returncode'] = result.returncode
        if (out/'flow.json').exists():
            report['flow'] = json.loads((out/'flow.json').read_bytes())
            experiment = Path(report['flow']['experiment'])
            report['experiment'] = str(experiment)
            for name in ['channel.bin.dialogue-trace','channel.bin.dialogue','bridge-build.json','manifest.json']:
                if (experiment/name).exists():
                    raw = (experiment/name).read_bytes()
                    report['artifacts'][name] = dict(record=stem+'-'+name+'.bin',
                        sha256=write_report(ROOT,stem+'-'+name+'.bin',raw))
        for name in ['shell.log','flow.json','opening-skip.png','after-skip.png']:
            if (out/name).exists():
                raw = (out/name).read_bytes()
                report['artifacts'][name] = dict(record=stem+'-'+name+'.bin',
                    sha256=write_report(ROOT,stem+'-'+name+'.bin',raw))
        binary = a.build.resolve()/'mnm-qt-shell'
        report['artifacts']['host'] = dict(record=stem+'-host.bin',sha256=write_report(ROOT,stem+'-host.bin',binary.read_bytes()))
        report['sources_stable'] = all(hashlib.sha256((ROOT/n).read_bytes()).hexdigest()==h for n,h in sources.items())
        outcome = json.loads((out/'owner/launch-result.json').read_bytes())
        report['native_session_outcome'] = outcome
        # forceStop is the explicitly selected end of this bounded UI probe.
        # The renderer wrapper correctly gives that no full-session credit.
        stopped = (result.returncode==1 and outcome.get('shell_exit')==0 and
                   outcome.get('error')=='Native-only shell did not complete without fallback')
        report['controlled_diagnostic_stop'] = stopped
        report['success'] = stopped and report.get('flow',{}).get('success',False) and report['sources_stable']
    except (ValueError,OSError,subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        # The private prefix alone is ours, including a failed/timed-out attempt.
        if prefix.exists():
            subprocess.run(['wineserver','-k'],env=dict(os.environ,WINEPREFIX=str(prefix)),timeout=10,check=False)
        subprocess.run([str(main_root/'tools/original-manifest.sh'),'verify'],check=True,stdout=subprocess.DEVNULL)
    digest = write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],report=str(a.report),sha256=digest)))
    return int(not report['success'])


if __name__ == '__main__':
    raise SystemExit(main())
