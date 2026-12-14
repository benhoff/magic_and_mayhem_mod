#!/usr/bin/env python3
"""Join completed decision/combat captures and replay observed result dispatch."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from combat_decisions import decode_decisions,analyze_decisions,MAX_BYTES
from combat_trace import MAX_BYTES as TRACE_LIMIT
from coverage_claims import behavior_contract,required_sources,scenario_contract
from coverage_evidence import read_bytes,read_json,write_report
ROOT=Path(__file__).resolve().parents[1]


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('decisions','trace','replay','controls','case','producer','report'):p.add_argument('--'+name,type=Path,required=True)
    a=p.parse_args();target=(ROOT/a.report).resolve()
    if target.exists()or not target.is_relative_to(ROOT/'research/runtime'):p.error('Fresh research report required')
    sha=lambda raw:hashlib.sha256(raw).hexdigest()
    r=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes());bs=[b for b in r['behaviors']if b['id']in('NP.combat-route-decisions','HOST.combat-native-capture')]
    sources={n:sha((ROOT/n).read_bytes())for n in sorted(set().union(*(required_sources(b)for b in bs)))}
    # Acquisition pins the complete host/observer closure. Offline decoder,
    # analyzer and dispatch-test changes instead need fresh retained-data
    # analysis and controls; they do not require recollecting unchanged bytes.
    capture_sources=required_sources(next(b for b in bs if b['id']=='HOST.combat-native-capture'))
    report=dict(schema=1,success=False,sources=sources,claims=[],original_game_executed=False,live_playtest=False,simulation_writes=False,
        scope='Retained live CALL-site request result/reset sequence, with supplied-service replay of recovered result dispatch only. Original execution belongs to the linked private producer. No original route-search/reset-body equivalence, temporary-blockage diagnosis, retry or movement improvement.')
    def retain(label,raw):
        ref=target.with_name(target.stem+'-'+label+'.bin');digest=write_report(ROOT,ref,raw);return dict(record=ref.relative_to(ROOT).as_posix(),sha256=digest,bytes=len(raw))
    try:
        if a.decisions.stat().st_size>MAX_BYTES or a.trace.stat().st_size>TRACE_LIMIT:raise ValueError('Input extent')
        decision=a.decisions.read_bytes();trace=a.trace.read_bytes();binary=a.replay.read_bytes();decoded=decode_decisions(decision,trace);analysis=analyze_decisions(decoded)
        controls=read_json(a.controls,root=ROOT);case=read_json(a.case,root=ROOT);producer=read_json(a.producer,root=ROOT)
        if not controls.get('success')or not controls.get('sources_stable')or controls['artifacts']['normal-replay']['sha256']!=sha(binary):raise ValueError('Replay is not the source-bound tested executable')
        needed=required_sources(next(b for b in bs if b['id']=='NP.combat-route-decisions'))
        if any(controls['sources'].get(n)!=sources[n]for n in needed):raise ValueError('Controls source drift')
        for name,value in [('case',case),('producer',producer)]:
            if not value.get('success')or not value.get('sources_stable'):raise ValueError(name+' not successful/stable')
            if any(value['sources'].get(n)!=sources[n]for n in capture_sources):raise ValueError(name+' acquisition source drift')
        if not producer.get('original_game_executed')or not producer.get('original_unchanged')or not producer.get('decisions_requested')or producer.get('simulation_writes')is not False:raise ValueError('Unqualified original acquisition')
        if producer.get('original_sha256')!='40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168':raise ValueError('Wrong original build')
        if (ROOT/case['producer_record']).resolve()!=a.producer.resolve()or not case['case']['qualified']or len(decoded['trace']['frames'])!=512:raise ValueError('Case/producer/completion mismatch')
        attacks=[v for v in case['actions']if v.get('kind')=='click'and v.get('value',{}).get('button')==3]
        # The driver retains each input with its payload; require its qualified
        # original-hover witness and the single physical attack action.
        if not case.get('hover_witness')or len(attacks)!=1:raise ValueError('Expected one witnessed physical attack')
        for name,raw in [('combat-decisions.bin',decision),('combat-trace.bin',trace)]:
            matches=[v for k,v in producer['artifacts'].items()if k.endswith('/'+name)]
            if len(matches)!=1 or matches[0]['sha256']!=sha(raw)or read_bytes(ROOT/matches[0]['record'],root=ROOT)!=raw:raise ValueError('Producer artifact join failed: '+name)
        report['provenance']={name:dict(record=str(path.resolve().relative_to(ROOT)),sha256=sha(read_bytes(path,root=ROOT)))for name,path in [('controls',a.controls),('case',a.case),('producer',a.producer)]}
        report['inputs']={name:retain(name,raw)for name,raw in [('trace',trace),('decisions',decision),('replay',binary)]}
        report['coverage']={k:decoded[k]for k in ('worlds','covered_post_sequences','unobserved_post_sequences','footer')};report['analysis']=analysis;report['replays']=[]
        for witness in analysis['failed_request_reset_witnesses']:
            e=witness['request_before'];item=dict(slot=witness['slot'],world=witness['world'],post_sequence=witness['post_sequence'],success=False)
            if e['actor']['route_phase']not in(1,2)or e['actor']['cooldown']not in(0,1)or e['marker']:
                item['refused']='Captured entry outside supplied-service dispatch admission'
            else:
                command=[str(a.replay.resolve()),'0',str(e['actor']['route_phase']),str(e['actor']['cooldown']),*map(str,e['arguments'][:3]),str(e['marker'])]
                v=subprocess.run(command,capture_output=True,timeout=30);item.update(command=command,returncode=v.returncode,output=retain('replay-'+str(e['pair']),v.stdout+v.stderr))
                if v.returncode:raise ValueError('Captured dispatch regression failed')
                item.update(success=True,result=json.loads(v.stdout))
            report['replays'].append(item)
        if not any(w['observed_idle']and w['post_target_alive']for w in analysis['failed_request_reset_witnesses'])or not any(v['success']for v in report['replays']):raise ValueError('No qualified observed idle witness and captured regression')
        builds={v['id']:v for v in r['builds']}
        for b in bs:
            sid='combat.route-decisions-live'if b['id']=='NP.combat-route-decisions'else 'combat.native-large-single-enemy'
            s=next(s for s in r['scenarios']if s['id']==sid)
            if b['id']=='HOST.combat-native-capture'and producer['component_contracts'].get(b['id'])!=behavior_contract(b,builds):raise ValueError('Producer acquisition contract mismatch')
            report['claims'].append(dict(behavior=b['id'],contract_sha256=behavior_contract(b,builds),scenarios={sid:scenario_contract(s)}))
        report['success']=True
    except (OSError,ValueError,KeyError,subprocess.SubprocessError)as e:report['error']=str(e)
    finally:
        report['sources_stable']=all(sha((ROOT/n).read_bytes())==h for n,h in sources.items());report['success'] &= report['sources_stable']
        write_report(ROOT,target,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],error=report.get('error'),outcomes=report.get('analysis',{}).get('request_outcomes'),witnesses=len(report.get('analysis',{}).get('failed_request_reset_witnesses',[])),report=str(target))))
    return 0 if report['success']else 1
if __name__=='__main__':raise SystemExit(main())
