#!/usr/bin/env python3
"""Source-bound synthetic frozen combat geometry controls. No original execution."""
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
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--output',type=Path,required=True);parser.add_argument('--report',type=Path,required=True);a=parser.parse_args()
    out=a.output.resolve();target=(ROOT/a.report).resolve()
    if out.exists() or target.exists() or not out.is_relative_to(ROOT/'working') or not target.is_relative_to(ROOT/'research/runtime'):parser.error('Fresh owned output and research report required')
    r=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes());behavior=next(b for b in r['behaviors']if b['id']=='NP.combat-geometry-replay');scenario=next(s for s in r['scenarios']if s['id']=='combat.geometry-replay');sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest();sources={n:sha(ROOT/n)for n in sorted(required_sources(behavior))}
    report=dict(schema=1,success=False,sources=sources,commands=[],original_game_executed=False,live_playtest=False,claims=[dict(behavior=behavior['id'],contract_sha256=behavior_contract(behavior,{b['id']:b for b in r['builds']}),scenarios={scenario['id']:scenario_contract(scenario)})],scope='Synthetic normal/sanitized memory collector, strict paired geometry/parser, actual recovered providers/allocator, positive route certificates, bounded failure, full-footprint obstruction and opt-in launcher controls. No original verdict comparison or live movement.')
    out.mkdir(parents=True)
    def run(label,args,env=None):
        result=subprocess.run(list(map(str,args)),cwd=ROOT,env=env,capture_output=True,timeout=240);data=result.stdout+result.stderr;(out/(label+'.log')).write_bytes(data);report['commands'].append(dict(label=label,command=list(map(str,args)),returncode=result.returncode))
        if result.returncode:raise ValueError(label+': '+data.decode(errors='replace')[-3000:])
    try:
        for label,flags in [('normal','-O2'),('sanitized','-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer')]:
            run(label+'-collector-build',['clang','-std=c11','-Wall','-Wextra','-Werror',*shlex.split(flags),'tests/combat-geometry-capture-test.c','-o',out/(label+'-collector')])
            env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1',PYTHONDONTWRITEBYTECODE='1')
            run(label+'-collector',[out/(label+'-collector'),out/(label+'-trace.bin'),out/(label+'-geometry.bin')],env)
            build=out/label
            run(label+'-configure',['cmake','-S','apps/combat-geometry-replay','-B',build,'-DCMAKE_CXX_COMPILER=clang++','-DCMAKE_BUILD_TYPE=Release','-DCMAKE_CXX_FLAGS='+flags])
            run(label+'-build',['cmake','--build',build,'--parallel','3'])
            env.update(MNM_GEOMETRY_TRACE=str(out/(label+'-trace.bin')),MNM_GEOMETRY_INPUT=str(out/(label+'-geometry.bin')),MNM_GEOMETRY_REPLAY=str(build/'combat-geometry-replay'))
            run(label+'-controls',[sys.executable,'-B','tests/test-combat-geometry.py'],env)
            compiled={}
            for depfile in build.rglob('*.o.d'):
                for word in shlex.split(depfile.read_text().replace(chr(92)+chr(10),' ')):
                    p=Path(word);p=(p if p.is_absolute()else depfile.parent/p).resolve()
                    if p.is_file()and p.is_relative_to(ROOT)and not p.is_relative_to(ROOT/'working'):compiled[p.relative_to(ROOT).as_posix()]=sha(p)
            if not compiled or any(sources.get(n)!=h for n,h in compiled.items()):raise ValueError('Undeclared compiled geometry source')
            report[label+'_compiled_sources']=compiled
        for kind in ('trace','geometry'):
            if (out/('normal-'+kind+'.bin')).read_bytes()!=(out/('sanitized-'+kind+'.bin')).read_bytes():raise ValueError('Sanitized fixture differs')
        report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError) as error:report['error']=str(error)
    finally:
        report['sources_stable']=all(sha(ROOT/n)==h for n,h in sources.items());report['success'] &= report['sources_stable'];report['artifacts']={}
        paths=[p for p in out.iterdir()if p.suffix in ('.bin','.log')]+[out/(label+'-collector')for label in ('normal','sanitized')]+[out/label/'combat-geometry-replay'for label in ('normal','sanitized')]
        for path in sorted(paths):
            if not path.is_file():continue
            relative=path.relative_to(out).as_posix()
            ref=target.with_name(target.stem+'-'+relative.replace('/','-')+'.bin');raw=path.read_bytes();digest=write_report(ROOT,ref,raw);report['artifacts'][relative]=dict(record=ref.relative_to(ROOT).as_posix(),sha256=digest,bytes=len(raw))
        write_report(ROOT,target,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],error=report.get('error'),report=str(target))))
    return 0 if report['success']else 1
if __name__=='__main__':raise SystemExit(main())
