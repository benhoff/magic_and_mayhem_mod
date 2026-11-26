#!/usr/bin/env python3
"""Source-bound identity, installer, ABI, wire and native shadow controls."""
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

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('output','report'):p.add_argument('--'+name,type=Path,required=True)
    a=p.parse_args();out=a.output.resolve();target=(ROOT/a.report).resolve()
    if out.exists()or target.exists()or not out.is_relative_to(ROOT/'working')or not target.is_relative_to(ROOT/'research/runtime'):p.error('Fresh owned output/report required')
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    bs=[b for b in register['behaviors']if b['id']in('NP.combat-live-shadow','NP.combat-snapshot-approach')]
    scenario=next(s for s in register['scenarios']if s['id']=='combat.live-shadow-controls')
    sha=lambda path:hashlib.sha256(path.read_bytes()).hexdigest()
    sources={n:sha(ROOT/n)for n in sorted(set().union(*(required_sources(b)for b in bs)))}
    report=dict(schema=1,success=False,sources=sources,commands=[],original_game_executed=False,simulation_writes=False,
        scope='Synthetic lifecycle/reset/reuse/accepted-order fences, actual i386 hook ABI and installer failures/readonly callbacks, readonly RTS getter, strict paired-wire corruption and native complete-route shadow replay. Normal and ASan/UBSan native controls. No original execution, universal lifecycle coverage or movement replacement.',
        claims=[dict(behavior=b['id'],contract_sha256=behavior_contract(b,{v['id']:v for v in register['builds']}),scenarios={scenario['id']:scenario_contract(scenario)})for b in bs])
    out.mkdir(parents=True)
    def run(label,args,env=None):
        command=list(map(str,args));v=subprocess.run(command,cwd=ROOT,env=env,capture_output=True,timeout=300)
        (out/(label+'.log')).write_bytes(v.stdout+v.stderr);report['commands'].append(dict(label=label,command=command,returncode=v.returncode))
        if v.returncode:raise ValueError(label+': '+(v.stdout+v.stderr).decode(errors='replace')[-3000:])
    def module(name,path):
        spec=importlib.util.spec_from_file_location(name,ROOT/path);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m
    try:
        for label,flags in [('normal',['-O2']),('sanitized',['-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer'])]:
            environment=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
            run(label+'-identity-build',['clang','-std=c11','-Wall','-Wextra','-Werror',*flags,'tests/combat-live-identity-test.c','-o',out/(label+'-identity')])
            run(label+'-identity',[out/(label+'-identity')],environment)
            build=out/label
            run(label+'-configure',['cmake','-S','apps/combat-approach-replay','-B',build,'-DCMAKE_CXX_COMPILER=clang++','-DCMAKE_BUILD_TYPE=Release','-DBUILD_TESTING=ON','-DCMAKE_CXX_FLAGS='+' '.join(flags)])
            run(label+'-build',['cmake','--build',build,'--parallel','3'])
            run(label+'-fixtures',['ctest','--test-dir',build,'--output-on-failure'],environment)
            run(label+'-wire-shadow',[sys.executable,'-B','tests/test-combat-live.py'],dict(environment,MNM_LIVE_SHADOW=str(build/'combat-live-shadow-replay')))
        menu=module('live_menu','tools/build-menu-observer.py').build(out/'pe32-menu')
        rts=module('live_rts','tools/build-rts-controls.py').build(out/'pe32-rts')
        compiled=json.loads((menu.parent/'manifest.json').read_bytes())['compiled_sources']
        compiled.update(json.loads((rts.parent/'manifest.json').read_bytes())['sources'])
        common=['clang','--target=i386-linux-gnu','-O2','-ffreestanding','-fno-builtin','-fno-stack-protector','-fno-pie','-mno-sse','-mno-mmx','-nostdlib','-static','-fuse-ld=lld','-Wl,-e,_start,--image-base=0x10000000']
        fixtures=[('abi',['tests/combat-live-abi.c','tests/combat-live-abi.S','runtime/combat-observe/live_entry.S']),
            ('install',['-ffunction-sections','-Wl,--gc-sections','-Wall','-Wextra','-Werror','-Wno-unused-function','tests/combat-live-install-test.c']),
            ('rts',['-DMNM_RTS_FREESTANDING32','-std=c11','-fdeclspec','-Wno-ignored-attributes','-Wno-unused-function','-I'+str(rts.parent),'tests/rts-controls-bridge-test.c','game/input/rts_controls.c','game/navigation/crowd_navigation.c','game/navigation/idle_yield.c'])]
        for label,src in fixtures:
            binary=out/label;run(label+'-build',common+src+['-o',binary]);script=out/(label+'.sh');status=out/(label+'.exit')
            script.write_text('FEXInterpreter '+shlex.quote(str(binary))+' > '+shlex.quote(str(out/(label+'-fex.log')))+' 2>&1\nstatus=$?\nprintf "%s\\n" "$status" > '+shlex.quote(str(status))+'\nexit "$status"\n')
            run(label+'-muvm',['muvm','--','/bin/bash',script])
            if status.read_text().strip()!='0':raise ValueError(label+' FEX status')
        for depfile in out.rglob('*.o.d'):
            for word in shlex.split(depfile.read_text().replace(chr(92)+chr(10),' ')):
                path=Path(word);path=(path if path.is_absolute()else depfile.parent/path).resolve()
                if path.is_file()and path.is_relative_to(ROOT)and not path.is_relative_to(ROOT/'working'):compiled[path.relative_to(ROOT).as_posix()]=sha(path)
        if any(sources.get(n)!=h for n,h in compiled.items()):raise ValueError('Undeclared compiled source: '+str([n for n,h in compiled.items()if sources.get(n)!=h]))
        report['compiled_sources']=compiled;report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError)as e:report['error']=str(e)
    finally:
        report['sources_stable']=all(sha(ROOT/n)==h for n,h in sources.items());report['success'] &= report['sources_stable'];report['artifacts']={}
        artifacts=[p for p in out.iterdir()if p.is_file()]+[out/k/n for k in ('normal','sanitized')for n in ('combat-live-shadow-replay','combat-snapshot-approach-test')]+[menu if 'menu'in locals()else out/'missing',rts if 'rts'in locals()else out/'missing']
        for path in artifacts:
            if not path.is_file():continue
            raw=path.read_bytes();name=path.relative_to(out).as_posix().replace('/','-');ref=target.with_name(target.stem+'-'+name+'.bin');digest=write_report(ROOT,ref,raw);report['artifacts'][name]=dict(record=ref.relative_to(ROOT).as_posix(),sha256=digest,bytes=len(raw))
        write_report(ROOT,target,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],error=report.get('error'),report=str(target))))
    return 0 if report['success']else 1
if __name__=='__main__':raise SystemExit(main())
