#!/usr/bin/env python3
"""Source-bound request/reset collector, i386 forwarding and dispatch controls."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
from coverage_claims import behavior_contract,required_sources,scenario_contract
from coverage_evidence import write_report
ROOT=Path(__file__).resolve().parents[1]


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for n in ('output','report'):p.add_argument('--'+n,type=Path,required=True)
    a=p.parse_args();out=a.output.resolve();target=(ROOT/a.report).resolve()
    if out.exists()or target.exists()or not out.is_relative_to(ROOT/'working')or not target.is_relative_to(ROOT/'research/runtime'):p.error('Fresh owned output/report required')
    r=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes());b=next(b for b in r['behaviors']if b['id']=='NP.combat-route-decisions');s=next(s for s in r['scenarios']if s['id']=='combat.route-decisions-controls')
    sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest();sources={n:sha(ROOT/n)for n in sorted(required_sources(b))}
    report=dict(schema=1,success=False,sources=sources,commands=[],original_game_executed=False,live_playtest=False,simulation_writes=False,claims=[dict(behavior=b['id'],contract_sha256=behavior_contract(b,{b['id']:b for b in r['builds']}),scenarios={s['id']:scenario_contract(s)})],scope='Synthetic collector/parser controls, normal/sanitized supplied-service recovered result dispatch, actual i386 assembly forwarding and production installer guards. No original game execution or temporary blockage diagnosis.')
    out.mkdir(parents=True)
    def run(label,args,env=None):
        command=list(map(str,args));v=subprocess.run(command,cwd=ROOT,env=env,capture_output=True,timeout=240);raw=v.stdout+v.stderr;(out/(label+'.log')).write_bytes(raw);report['commands'].append(dict(label=label,command=command,returncode=v.returncode))
        if v.returncode:raise ValueError(label+': '+raw.decode(errors='replace')[-3000:])
    try:
        compiled={}
        for source in ('tests/combat-route-outcome-replay.cpp','reconstruction/creature-ai/route_execution.cpp','tests/combat-decision-capture-test.c','tests/combat-decision-install-test.c'):
            deps=subprocess.check_output(['clang++'if source.endswith('.cpp')else'clang','-MM',source],cwd=ROOT,text=True)
            for word in shlex.split(deps.replace(chr(92)+chr(10),' ')):
                path=(ROOT/word).resolve()
                if path.is_file()and path.is_relative_to(ROOT):compiled[path.relative_to(ROOT).as_posix()]=sha(path)
        if any(sources.get(n)!=h for n,h in compiled.items()):raise ValueError('Undeclared compiled decision source')
        report['compiled_sources']=compiled
        for label,flags in [('normal','-O2'),('sanitized','-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer')]:
            run(label+'-collector-build',['clang','-std=c11','-Wall','-Wextra','-Werror',*shlex.split(flags),'tests/combat-decision-capture-test.c','-o',out/(label+'-collector')])
            env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1',PYTHONDONTWRITEBYTECODE='1')
            run(label+'-collector',[out/(label+'-collector'),out/(label+'-trace.bin'),out/(label+'-decisions.bin')],env)
            run(label+'-replay-build',['clang++','-std=c++17','-Wall','-Wextra','-Werror',*shlex.split(flags),'tests/combat-route-outcome-replay.cpp','reconstruction/creature-ai/route_execution.cpp','-o',out/(label+'-replay')])
            env.update(MNM_DECISION_TRACE=str(out/(label+'-trace.bin')),MNM_DECISION_INPUT=str(out/(label+'-decisions.bin')),MNM_DECISION_REPLAY=str(out/(label+'-replay')))
            run(label+'-controls',[sys.executable,'-B','tests/test-combat-decisions.py'],env)
        for kind in ('trace','decisions'):
            if(out/('normal-'+kind+'.bin')).read_bytes()!=(out/('sanitized-'+kind+'.bin')).read_bytes():raise ValueError('Sanitized fixture mismatch')
        common=['clang','--target=i386-linux-gnu','-O2','-ffreestanding','-fno-builtin','-fno-stack-protector','-fno-pie','-mno-sse','-mno-mmx','-nostdlib','-static','-fuse-ld=lld','-Wl,-e,_start']
        for label,src in [('abi',['tests/combat-decision-abi.c','tests/combat-decision-abi.S','runtime/combat-observe/decision_entry.S']),('install',['-ffunction-sections','-Wl,--gc-sections','-Wall','-Wextra','-Werror','-Wno-unused-function','tests/combat-decision-install-test.c'])]:
            binary=out/label;run(label+'-build',common+src+['-o',binary]);script=out/(label+'.sh');log=out/(label+'-fex.log');status=out/(label+'.exit')
            script.write_text('#!/bin/sh\nFEXInterpreter '+shlex.quote(str(binary))+' > '+shlex.quote(str(log))+' 2>&1\nresult=$?\nprintf "%s\\n" "$result" > '+shlex.quote(str(status))+'\nexit "$result"\n')
            run(label+'-muvm',['muvm','--','/bin/bash',script])
            if status.read_text().strip()!='0':raise ValueError(label+' FEX status failed')
        report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError)as e:report['error']=str(e)
    finally:
        report['sources_stable']=all(sha(ROOT/n)==h for n,h in sources.items());report['success'] &= report['sources_stable'];report['artifacts']={}
        for path in sorted(out.iterdir()):
            if not path.is_file():continue
            raw=path.read_bytes();ref=target.with_name(target.stem+'-'+path.name+'.bin');digest=write_report(ROOT,ref,raw);report['artifacts'][path.name]=dict(record=ref.relative_to(ROOT).as_posix(),sha256=digest,bytes=len(raw))
        write_report(ROOT,target,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],error=report.get('error'),report=str(target))))
    return 0 if report['success']else 1
if __name__=='__main__':raise SystemExit(main())
