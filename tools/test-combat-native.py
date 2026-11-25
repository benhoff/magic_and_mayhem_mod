#!/usr/bin/env python3
"""Source-bound native combat launch/discovery controls; no original execution."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
from coverage_claims import behavior_contract,required_sources,scenario_contract
from coverage_evidence import write_report

ROOT=Path(__file__).resolve().parents[1]
IDS=('NP.combat-movement-observation','HOST.combat-native-capture')
SCENARIOS=('combat.movement-observation-fixture','combat.native-capture-controls')
def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True);p.add_argument('--report',type=Path,required=True)
    a=p.parse_args();out=a.output.resolve();target=(ROOT/a.report).resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or target.exists() or not target.is_relative_to(ROOT/'research/runtime'):p.error('Fresh owned output and research report required')
    r=json.loads((ROOT/'research/runtime/coverage/register.json').read_text());bs=[next(b for b in r['behaviors'] if b['id']==ident) for ident in IDS]
    scenarios=[next(s for s in r['scenarios'] if s['id']==ident) for ident in SCENARIOS]
    sources={name:sha(ROOT/name) for name in sorted(set().union(*(required_sources(b) for b in bs)))}
    report=dict(schema=1,success=False,sources=sources,commands=[],original_game_executed=False,live_playtest=False,
                scope='Actual Qt session staging and headless launch policy, synthetic collector and discovery/qualification controls, strict prefix/completion separation and PE32 observer build. No live capture, simulation change or shadow allocation proof.',
                claims=[dict(behavior=b['id'],contract_sha256=behavior_contract(b,{v['id']:v for v in r['builds']}),
                             scenarios={s['id']:scenario_contract(s) for s in scenarios if b['id'] in s['behaviors']})for b in bs])
    out.mkdir(parents=True)
    def run(label,args,env=None):
        result=subprocess.run(list(map(str,args)),cwd=ROOT,env=env,capture_output=True,timeout=300)
        data=result.stdout+result.stderr;(out/(label+'.log')).write_bytes(data)
        report['commands'].append(dict(label=label,command=list(map(str,args)),returncode=result.returncode))
        if result.returncode:raise ValueError(label+': '+data.decode(errors='replace')[-3500:])
        return result.stdout
    try:
        for label,flags in [('normal',['-O2']),('sanitized',['-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer'])]:
            binary=out/label;trace=out/(label+'.bin')
            run(label+'-build',['clang','-std=c11','-Wall','-Wextra','-Werror',*flags,ROOT/'tests/combat-observe-test.c','-o',binary])
            env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
            run(label+'-collector',[binary,trace],env)
        if (out/'normal.bin').read_bytes()!=(out/'sanitized.bin').read_bytes():raise ValueError('Collector bytes differ under sanitizers')
        env=dict(os.environ,MNM_TEST_COMBAT_TRACE=str(out/'normal.bin'),QT_QPA_PLATFORM='offscreen',PYTHONDONTWRITEBYTECODE='1',PYTHONPATH=str(ROOT/'tools'))
        for label,name in [('trace','tests/test-combat-trace.py'),('driver','tests/test-combat-capture-driver.py'),('original-profile','tests/original-gameplay-launch-test.py')]:
            run(label,[sys.executable,'-B',ROOT/name],env)
        flags=shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','Qt6Core'],text=True))
        run('qt-policy-build',['clang++','-std=c++17','-Wall','-Wextra','-Werror','-Iapps/qt-shell','tests/combat-trace-launch-test.cpp','-o',out/'qt-policy',*flags])
        run('qt-policy',[out/'qt-policy'],env)
        run('qt-session-build',['cmake','--build','working/build/qt-shell','--target','menu-startup-resources-test','--parallel','3'])
        run('qt-session',['working/build/qt-shell/menu-startup-resources-test'],env)
        spec=importlib.util.spec_from_file_location('menu_build',ROOT/'tools/build-menu-observer.py');m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
        dll=m.build(out/'pe32');report['observer_sha256']=sha(dll)
        compiled=json.loads((out/'pe32/manifest.json').read_text())['compiled_sources']
        if any(sources.get(n)!=h for n,h in compiled.items()):raise ValueError('Undeclared compiled observer source')
        report['compiled_observer_sources']=compiled;report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError) as error:report['error']=str(error)
    finally:
        report['sources_stable']=all(sha(ROOT/n)==h for n,h in sources.items());report['success'] &= report['sources_stable']
        report['artifacts']={}
        for path in sorted(out.iterdir()):
            if path.suffix not in ('.log','.bin'):continue
            name=target.with_name(target.stem+'-'+path.name);data=path.read_bytes();digest=write_report(ROOT,name,data)
            report['artifacts'][path.name]=dict(record=str(name.relative_to(ROOT)),sha256=digest,bytes=len(data))
        write_report(ROOT,target,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],error=report.get('error'),report=str(target))))
    return 0 if report['success'] else 1
if __name__=='__main__':raise SystemExit(main())
