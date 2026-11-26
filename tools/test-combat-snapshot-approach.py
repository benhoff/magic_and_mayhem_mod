#!/usr/bin/env python3
"""Source-bound frozen-map combat approach controls and retained-case evaluation."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report, read_json, read_bytes
from combat_trace import decode
ROOT = Path(__file__).resolve().parents[1]

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('output','report','parent-root'):p.add_argument('--'+name,type=Path,required=True)
    a=p.parse_args();out=a.output.resolve();target=(ROOT/a.report).resolve();parent=a.parent_root.resolve()
    if out.exists() or target.exists() or not out.is_relative_to(ROOT/'working') or not target.is_relative_to(ROOT/'research/runtime'):p.error('Fresh owned output/report required')
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes());s=next(s for s in register['scenarios']if s['id']=='combat.snapshot-approach');bs=[b for b in register['behaviors']if b['id']in s['behaviors']]
    sha=lambda data:hashlib.sha256(data).hexdigest();sources={n:sha((ROOT/n).read_bytes())for n in sorted(set().union(*(required_sources(b)for b in bs)))}
    report=dict(schema=1,success=False,sources=sources,commands=[],original_game_executed=False,simulation_writes=False,
        claims=[dict(behavior=b['id'],contract_sha256=behavior_contract(b,{v['id']:v for v in register['builds']}),scenarios={s['id']:scenario_contract(s)})for b in bs],
        scope='Native BFS over recovered frozen movement/occupancy and melee reach, bounded resumable work and explicit cross-layer allocation. Authored stair/obstruction controls and a retained original-input case; no original verdict equivalence, dynamic travel or live improvement.')
    out.mkdir(parents=True)
    def retain(label,raw):
        ref=target.with_name(target.stem+'-'+label+'.bin');return dict(record=ref.relative_to(ROOT).as_posix(),sha256=write_report(ROOT,ref,raw),bytes=len(raw))
    def run(label,args,env=None):
        command=list(map(str,args));v=subprocess.run(command,cwd=ROOT,env=env,capture_output=True,timeout=240)
        (out/(label+'.log')).write_bytes(v.stdout+v.stderr);report['commands'].append(dict(label=label,command=command,returncode=v.returncode))
        if v.returncode:raise ValueError(label+': '+(v.stdout+v.stderr).decode(errors='replace')[-3000:])
        return v.stdout
    try:
        proof_path=parent/'research/runtime/combat-search-combined-analysis01-20261125.json';raw_proof=read_bytes(proof_path,root=parent);proof=json.loads(raw_proof)
        if not proof['success']or not all(c['status']=='match'for c in proof['comparisons']):raise ValueError('Unqualified retained parent')
        w=next(w for w in proof['worlds']if w['call']==18)
        whole=read_bytes(parent/proof['inputs']['worlds']['record'],root=parent)
        trace_bytes=read_bytes(parent/proof['inputs']['trace']['record'],root=parent)
        if sha(whole)!=proof['inputs']['worlds']['sha256']or sha(trace_bytes)!=proof['inputs']['trace']['sha256']:raise ValueError('Retained parent input hash')
        packet=whole[w['offset']:w['offset']+w['bytes']]
        if sha(packet)!=w['sha256']:raise ValueError('Retained search packet hash')
        trace=decode(trace_bytes);frames={f['sequence']:f for f in trace['frames']}
        before,after=frames[78]['actors'][2],frames[79]['actors'][2]
        keys=('slot','type','owner','profile','width','height','x','y','z','fine_x','fine_y','fine_z')
        if any(before[k]!=after[k]for k in keys)or any(t['motion']or t['command_mode']or not t['active']or t['health']<=0 or t['type_3c']or t['object_104']or t['object_723']or t['type_44']>3 for t in (before,after)):raise ValueError('Stationary target bracket unavailable')
        if frames[78]['actors'][5]['target_relation']!=0:raise ValueError('Target hostility bracket')
        world=out/'retained-world.bin';world.write_bytes(packet)
        report['retained_inputs']=dict(world=retain('retained-world',packet),trace=retain('retained-trace',trace_bytes),parent=retain('retained-parent',raw_proof),parent_world=w,
            target_before=before,target_after=after,bracket_sequences=[78,79],identity_scope='Evaluation-local generation/order tokens only; observed bracket is not authoritative lifetime or full-World target atomicity.')
        args=[2,before['x'],before['y'],before['z'],before['width'],before['height'],before['fine_z']]
        report['results']={}
        for label,flags in [('normal','-O2'),('sanitized','-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer')]:
            build=out/label
            run(label+'-configure',['cmake','-S','apps/combat-approach-replay','-B',build,'-DCMAKE_CXX_COMPILER=clang++','-DCMAKE_BUILD_TYPE=Release','-DCMAKE_CXX_FLAGS='+flags])
            run(label+'-build',['cmake','--build',build,'--parallel','3'])
            compiled={}
            for dep in build.rglob('*.o.d'):
                for word in shlex.split(dep.read_text().replace(chr(92)+chr(10),' ')):
                    path=Path(word);path=(path if path.is_absolute()else dep.parent/path).resolve()
                    if path.is_file()and path.is_relative_to(ROOT)and not path.is_relative_to(ROOT/'working'):compiled[path.relative_to(ROOT).as_posix()]=sha(path.read_bytes())
            if not compiled or any(sources.get(n)!=h for n,h in compiled.items()):raise ValueError('Undeclared compiled provider dependency')
            report[label+'_compiled_sources']=compiled
            env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
            run(label+'-ctest',['ctest','--test-dir',build,'--output-on-failure'],env)
            fixture=json.loads(run(label+'-fixtures',[build/'combat-snapshot-approach-test'],env));cases={}
            for budget in (0,1,4096):
                case=json.loads(run(label+'-retained-'+str(budget),[build/'combat-approach-replay',world,*args,budget],env));cases[str(budget)]=case
                if case['work']>budget or not case['success']or case['destination']is not None:raise ValueError('Retained route accounting')
                if case['phase']!=('blocked'if budget==4096 else'planning'):raise ValueError('Retained stop classification')
            report['results'][label]=dict(fixtures=fixture,retained=cases)
        if report['results']['normal']!=report['results']['sanitized']:raise ValueError('Sanitized results differ')
        report['success']=True
    except (OSError,ValueError,KeyError,subprocess.SubprocessError)as error:report['error']=str(error)
    finally:
        report['sources_stable']=all(sha((ROOT/n).read_bytes())==h for n,h in sources.items());report['success'] &= report['sources_stable'];report['artifacts']={}
        paths=list(out.glob('*.log'))+[out/m/n for m in ('normal','sanitized')for n in ('combat-approach-replay','combat-snapshot-approach-test')]
        for path in sorted(paths):
            if path.is_file():report['artifacts'][path.relative_to(out).as_posix()]=retain(path.relative_to(out).as_posix().replace('/','-'),path.read_bytes())
        write_report(ROOT,target,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],error=report.get('error'),fixtures=report.get('results',{}).get('normal',{}).get('fixtures'))));return 0 if report['success']else 1
if __name__=='__main__':raise SystemExit(main())
