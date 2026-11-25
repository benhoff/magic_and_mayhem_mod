#!/usr/bin/env python3
"""Bounded synthetic collector, strict decoder/admission and PE32 build checks."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT=Path(__file__).resolve().parents[1]
BEHAVIOR='NP.combat-movement-observation'
SCENARIO='combat.movement-observation-fixture'

def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output',required=True,type=Path)
    parser.add_argument('--report',required=True,type=Path)
    args=parser.parse_args();out=args.output.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working'):
        parser.error('Require fresh owned working output')
    report_path=(ROOT/args.report).resolve()
    if report_path.exists() or not report_path.is_relative_to(ROOT/'research/runtime'):
        parser.error('Require fresh research/runtime report')
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior=next(b for b in register['behaviors'] if b['id']==BEHAVIOR)
    scenario=next(s for s in register['scenarios'] if s['id']==SCENARIO)
    sources={p:sha(ROOT/p) for p in sorted(required_sources(behavior))}
    report=dict(schema=1,success=False,sources=sources,commands=[],live_playtest=False,
        original_game_executed=False,shadow_allocation_executed=False,
        scope='Synthetic memory fixture, strict binary integrity/analysis/admission and actual observer PE32 build only; no live engine, large-unit reproduction, original comparison or shadow geometry proof',
        claims=[dict(behavior=BEHAVIOR,contract_sha256=behavior_contract(behavior,{b['id']:b for b in register['builds']}),
                     scenarios={SCENARIO:scenario_contract(scenario)})])
    out.mkdir(parents=True)
    def run(label,command,env=None):
        completed=subprocess.run(list(map(str,command)),cwd=ROOT,env=env,capture_output=True,timeout=120)
        data=completed.stdout+completed.stderr;(out/(label+'.log')).write_bytes(data)
        report['commands'].append(dict(label=label,command=list(map(str,command)),returncode=completed.returncode))
        if completed.returncode:raise ValueError(label+' failed: '+data.decode(errors='replace')[-6000:])
    try:
        for label,flags in [('normal',['-O2']),('sanitized',['-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer'])]:
            binary=out/label;trace=out/(label+'.bin')
            run(label+'-build',['clang','-std=c11','-Wall','-Wextra','-Werror',*flags,ROOT/'tests/combat-observe-test.c','-o',binary])
            env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
            run(label+'-fixtures',[binary,trace],env)
        if (out/'normal.bin').read_bytes()!=(out/'sanitized.bin').read_bytes():
            raise ValueError('Normal/sanitized traces differ')
        env=dict(os.environ,MNM_TEST_COMBAT_TRACE=str(out/'normal.bin'),PYTHONPATH=str(ROOT/'tools'),PYTHONDONTWRITEBYTECODE='1')
        run('decoder-and-admission',[sys.executable,'-B',ROOT/'tests/test-combat-trace.py'],env)
        run('original-profile-regression',[sys.executable,'-B',ROOT/'tests/original-gameplay-launch-test.py'],env)
        spec=importlib.util.spec_from_file_location('menu_build',ROOT/'tools/build-menu-observer.py')
        module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
        dll=module.build(out/'pe32')
        report['pe32_sha256']=sha(dll)
        report['compiled_sources']=json.loads((out/'pe32/manifest.json').read_text())['compiled_sources']
        if any(sources.get(p)!=h for p,h in report['compiled_sources'].items()):
            raise ValueError('Compiled dependency missing from declared source closure')
        from combat_trace import analyze, read_trace
        report['synthetic_analysis']=analyze(read_trace(out/'normal.bin'))
        report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError) as error:report['error']=str(error)
    finally:
        report['sources_stable']=all(sha(ROOT/p)==h for p,h in sources.items())
        report['success'] &= report['sources_stable']
        report['artifacts']={}
        for path in sorted(out.rglob('*')):
            if path.suffix in ('.log','.bin'):
                name=report_path.with_name(report_path.stem+'-'+path.relative_to(out).as_posix().replace('/','-'))
                payload=path.read_bytes();write_report(ROOT,name,payload)
                report['artifacts'][path.relative_to(out).as_posix()]=dict(record=str(name.relative_to(ROOT)),sha256=hashlib.sha256(payload).hexdigest(),bytes=len(payload))
        write_report(ROOT,report_path,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],report=str(report_path),error=report.get('error'))))
    return 0 if report['success'] else 1

if __name__=='__main__':raise SystemExit(main())
