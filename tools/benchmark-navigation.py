#!/usr/bin/env python3
"""Benchmark optimized native policy batches on host and actual i386 execution."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import platform
import shlex
import subprocess
import sys
from coverage_evidence import write_report
from navigation_performance import distribution
ROOT=Path(__file__).resolve().parents[1]

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True);p.add_argument('--report',type=Path,required=True);p.add_argument('--batch-budget-ms',type=float,default=1)
    a=p.parse_args();out=a.output.resolve()
    if out.exists()or not out.is_relative_to(ROOT/'working')or (ROOT/a.report).exists()or not math.isfinite(a.batch_budget_ms)or a.batch_budget_ms<=0:p.error('Fresh owned output/report and positive finite budget required')
    out.mkdir(parents=True);paths=['tests/navigation-scale-benchmark.c','tests/rts-controls-freestanding32.h','game/navigation/crowd_navigation.c','game/navigation/crowd_navigation.h','game/navigation/idle_yield.c','game/navigation/idle_yield.h','tools/benchmark-navigation.py','tools/navigation_performance.py']
    sources={n:hashlib.sha256((ROOT/n).read_bytes()).hexdigest()for n in paths};commands=[];runs={};artifacts={}
    def execute(label,command,guest=False):
        if guest and platform.machine()=='aarch64':
            script=out/(label+'.sh');guest_log=out/(label+'-guest.log');script.write_text('#!/usr/bin/env bash\nset -eu\nexec > '+shlex.quote(str(guest_log))+' 2>&1\nexec '+shlex.join(['FEXInterpreter',*list(map(str,command))])+'\n');script.chmod(0o700);command=['muvm','--','/bin/bash',str(script)]
        r=subprocess.run(list(map(str,command)),stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=180)
        commands.append(dict(label=label,argv=list(map(str,command)),returncode=r.returncode))
        for channel,raw in [('stdout',r.stdout),('stderr',r.stderr)]:
            key=a.report.as_posix().removesuffix('.json')+'-'+label+'-'+channel+'.bin';artifacts[label+'-'+channel]=dict(record=key,sha256=write_report(ROOT,key,raw))
        raw=guest_log.read_bytes() if guest and platform.machine()=='aarch64' and guest_log.exists() else r.stdout
        if guest and platform.machine()=='aarch64':
            key=a.report.as_posix().removesuffix('.json')+'-'+label+'-guest.bin';artifacts[label+'-guest']=dict(record=key,sha256=write_report(ROOT,key,raw))
        if r.returncode:raise ValueError(label+': '+(r.stderr+raw).decode(errors='replace'))
        return raw
    try:
        files=[ROOT/'tests/navigation-scale-benchmark.c',ROOT/'game/navigation/crowd_navigation.c',ROOT/'game/navigation/idle_yield.c']
        for name,flags in [('native',[]),('i386',['--target=i386-linux-gnu','-DMNM_RTS_FREESTANDING32','-Wno-unused-function','-ffreestanding','-fno-builtin','-fno-stack-protector','-fno-pie','-nostdlib','-static','-fuse-ld=lld','-Wl,-e,_start,--image-base=0x10000000'])]:
            execute(name+'-build',['clang','-O2','-std=c11','-Wall','-Wextra','-Werror',*flags,*files,'-o',out/name])
            raw=execute(name,[out/name],guest=name=='i386');r=json.loads(raw)
            if len(r['cases'])!=60 or r['rounds']!=64 or not r['checksum']:raise ValueError('Incomplete kernel matrix')
            for case in r['cases']:
                if len(case['batch_ns'])!=64 or case['max_probes']>512 or sum(case['plan_results'])!=64*case['kernel_groups']:raise ValueError('Kernel workload bounds')
                case['batch_ms']=distribution([n/1e6 for n in case.pop('batch_ns')[8:]])
                case['model_budget_met']=case['batch_ms']['p99']<=a.batch_budget_ms
            runs[name]=r;key=a.report.as_posix().removesuffix('.json')+'-'+name+'.bin';artifacts[name]=dict(record=key,sha256=write_report(ROOT,key,(out/name).read_bytes()))
        if runs['native']['checksum']!=runs['i386']['checksum']:raise ValueError('Cross-architecture workload mismatch')
        success=True
    except (ValueError,subprocess.SubprocessError,OSError)as e:success=False;error=str(e)
    result=dict(schema=1,success=success,error=None if success else error,sources=sources,sources_stable=all(hashlib.sha256((ROOT/n).read_bytes()).hexdigest()==h for n,h in sources.items()),claims=[],commands=commands,runs=runs,artifacts=artifacts,machine=platform.machine(),compiler=subprocess.check_output(['clang','--version'],text=True),model_batch_budget_ms=a.batch_budget_ms,simulation_performance_verified=False,large_scale_verified=False,scope='Optimized native and i386/FEX Linux policy kernels with authored snapshots and synthetic constant-cost geometry. Batches model all groups; actual adapter tracks only the most recent group. No Wine API, original routing, whole-engine CPU, observer-overhead or live army-scale proof. First8 rounds excluded;56 measured rounds are a smoke distribution, not a stable p99 estimate.')
    write_report(ROOT,a.report,(json.dumps(result,indent=2)+'\n').encode());print(json.dumps(dict(success=success,error=result['error'],worst_batch_ms={k:max(c['batch_ms']['maximum']for c in v['cases'])for k,v in runs.items()})))
    return not success

if __name__=='__main__':raise SystemExit(main())
