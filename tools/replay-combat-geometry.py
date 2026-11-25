#!/usr/bin/env python3
"""Validate paired complete observations and replay frozen combat positions."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
from combat_geometry import decode_geometry,replay_cases,attack_exits,LIMIT
from combat_trace import MAX_BYTES
from coverage_evidence import write_report
from coverage_claims import behavior_contract,required_sources,scenario_contract
ROOT=Path(__file__).resolve().parents[1]
BEHAVIOR='NP.combat-geometry-replay'
SCENARIO='combat.geometry-replay'


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('geometry','trace','replay','report'):parser.add_argument('--'+name,type=Path,required=True)
    parser.add_argument('--budget',type=int,default=4096)
    a=parser.parse_args();target=(ROOT/a.report).resolve()
    if target.exists() or not target.is_relative_to(ROOT/'research/runtime') or not 0<=a.budget<=4096:parser.error('Fresh research report and budget0..4096 required')
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes());behavior=next(b for b in register['behaviors']if b['id']==BEHAVIOR);scenario=next(s for s in register['scenarios']if s['id']==SCENARIO)
    sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
    sources={n:sha(ROOT/n) for n in sorted(required_sources(behavior))}
    report=dict(schema=1,success=False,sources=sources,claims=[dict(behavior=BEHAVIOR,contract_sha256=behavior_contract(behavior,{b['id']:b for b in register['builds']}),scenarios={SCENARIO:scenario_contract(scenario)})],
        original_game_executed=False,live_playtest=False,simulation_writes=False,prior_plans_used=False,search_budget_per_actor=a.budget,
        scope='Paired complete frozen inputs and independent single-snapshot stationary-ground combat allocation. Recovered movement/reach composition and bounded same-layer BFS with all peer occupancy/reservations fixed. No original verdict comparison or simultaneous travel certificate.')
    try:
        if a.geometry.stat().st_size>LIMIT or a.trace.stat().st_size>MAX_BYTES:raise ValueError('Input extent')
        geometry=a.geometry.read_bytes();trace=a.trace.read_bytes();paired=decode_geometry(geometry,trace)
        cases,refused=replay_cases(paired);report['refused']=refused;report['geometry_footer']=paired['footer'];report['snapshots']=paired['records']
        report['inputs']={}
        for name,data in [('geometry',geometry),('trace',trace)]:
            ref=target.with_name(target.stem+'-'+name+'.bin');digest=write_report(ROOT,ref,data);report['inputs'][name]=dict(record=ref.relative_to(ROOT).as_posix(),sha256=digest,bytes=len(data))
        report['replay_binary_sha256']=sha(a.replay)
        with tempfile.TemporaryDirectory(prefix='combat-geometry-',dir=ROOT/'working') as temp:
            path=Path(temp)/'frozen.bin';path.write_bytes(geometry)
            command=[str(a.replay.resolve()),str(path),str(a.budget),','.join(str(f)+':'+str(t) for f,t in cases)]
            result=subprocess.run(command,capture_output=True,timeout=120)
        if result.returncode:raise ValueError('Replay refused: '+result.stderr.decode(errors='replace'))
        replay=json.loads(result.stdout);assert replay['success']
        if [(r['sequence'],r['target'])for r in replay['cases']]!=cases:raise ValueError('Replay case binding')
        report['replay']=replay;report['attack_exits']=attack_exits(paired['trace'],paired['records'][0]['owner']) if paired['records'] else []
        report['limitations']=['Observed identity is not an allocation generation or order serial; no prior plans are carried between samples.',
            'Routes certify frozen same-layer step sequences only; rejection/budget exhaustion is unproven, not global unreachability.',
            'All peers remain occupied; moving peer current/next footprints are reserved. No yielding or planned departure is assumed.',
            'Fine positions of moving attackers are unsupported; ground, nonmoving, same-layer subsets are explicit.',
            'Target stationarity is between adjacent post-update samples; intra-update changes may be missed.',
            'State-exit windows do not expose branch reasons. No attack-state cause or live movement improvement is established.']
        report['success']=any(c['assignments'] for c in replay['cases'])
    except (OSError,ValueError,AssertionError,subprocess.SubprocessError) as error:report['error']=str(error)
    finally:
        report['sources_stable']=all(sha(ROOT/n)==h for n,h in sources.items());report['success'] &= report['sources_stable']
        write_report(ROOT,target,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],error=report.get('error'),cases=len(report.get('replay',{}).get('cases',[])),report=str(target))))
    return 0 if report['success'] else 1
if __name__=='__main__':raise SystemExit(main())
