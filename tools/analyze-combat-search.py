#!/usr/bin/env python3
"""Join original lower search stops and frozen worlds; replay captured sequences."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile
from combat_search import decode_search,search_cases,MAX_EVENTS,MAX_WORLDS
from combat_decisions import decode_decisions,analyze_decisions
from coverage_evidence import read_json,read_bytes,write_report
from coverage_claims import behavior_contract,required_sources,scenario_contract
ROOT=Path(__file__).resolve().parents[1]

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for n in ('events','worlds','trace','decisions','replay','controls','case','producer','report'):p.add_argument('--'+n,type=Path,required=True)
    a=p.parse_args();target=(ROOT/a.report).resolve()
    if target.exists()or not target.is_relative_to(ROOT/'research/runtime'):p.error('Fresh research report required')
    sha=lambda raw:hashlib.sha256(raw).hexdigest();r=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes());bs=[b for b in r['behaviors']if b['id']in('NP.combat-search-diagnostics','HOST.combat-native-capture','NP.combat-route-decisions')];bmap={b['id']:b for b in bs};builds={b['id']:b for b in r['builds']}
    sources={n:sha((ROOT/n).read_bytes())for n in sorted(set().union(*(required_sources(b)for b in bs)))}
    report=dict(schema=1,success=False,sources=sources,claims=[],original_game_executed=False,simulation_writes=False,scope='Actual bounded lower-search stop observations and captured MNMWLD01 replay with explicit full-route/field matches or mismatches. No new original-function mapping, whole-engine equivalence, timing or inferred temporary-blockage/retry policy.')
    def retain(label,data):
        ref=target.with_name(target.stem+'-'+label+'.bin');return dict(record=ref.relative_to(ROOT).as_posix(),sha256=write_report(ROOT,ref,data),bytes=len(data))
    try:
        if a.events.stat().st_size>MAX_EVENTS or a.worlds.stat().st_size>MAX_WORLDS:raise ValueError('Search input bounds')
        events=a.events.read_bytes();worlds=a.worlds.read_bytes();trace=a.trace.read_bytes();decisions=a.decisions.read_bytes();d=decode_search(events,worlds,trace);old=analyze_decisions(decode_decisions(decisions,trace));cases=search_cases(d)
        controls=read_json(a.controls,root=ROOT);case=read_json(a.case,root=ROOT);producer=read_json(a.producer,root=ROOT)
        if not controls.get('success')or not controls.get('sources_stable')or controls['artifacts']['normal-route-replay']['sha256']!=sha(a.replay.read_bytes()):raise ValueError('Replay control binding')
        if any(controls['sources'].get(n)!=sources[n]for n in required_sources(bmap['NP.combat-search-diagnostics'])):raise ValueError('Current controls source drift')
        for name,v in [('case',case),('producer',producer)]:
            if not v.get('success')or not v.get('sources_stable')or any(v['sources'].get(n)!=sources[n]for n in required_sources(bmap['HOST.combat-native-capture'])):raise ValueError(name+' acquisition source drift/failure')
        if not producer.get('original_game_executed')or not producer.get('original_unchanged')or not producer.get('search_requested')or producer.get('search_slot')!=d['slot']or producer.get('simulation_writes')is not False:raise ValueError('Unqualified original search acquisition')
        if producer.get('original_sha256')!='40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'or(ROOT/case['producer_record']).resolve()!=a.producer.resolve()or not case['case']['qualified']or len(d['trace']['frames'])!=512:raise ValueError('Search case/producer/build binding')
        attacks=[v for v in case['actions']if v.get('kind')=='click'and v.get('value',{}).get('button')==3]
        if len(attacks)!=1 or not case.get('hover_witness'):raise ValueError('Search physical attack witness')
        for name,raw in [('combat-search.bin',events),('combat-search-world.bin',worlds),('combat-trace.bin',trace),('combat-decisions.bin',decisions)]:
            matches=[v for k,v in producer['artifacts'].items()if k.endswith('/'+name)]
            if len(matches)!=1 or matches[0]['sha256']!=sha(raw)or read_bytes(ROOT/matches[0]['record'],root=ROOT)!=raw:raise ValueError('Search producer artifact join: '+name)
        witnesses=[w for w in old['failed_request_reset_witnesses']if w['slot']==d['slot']and w['observed_idle']and w['post_target_alive']]
        linked=[c for c in cases if any(w['post_sequence']==c['post_sequence']and w['requested']==c['request']for w in witnesses)]
        if not linked:raise ValueError('No lower request0 joined to captured reset/idle with living enemy')
        report['cases']=cases;report['linked_idle_cases']=linked;report['coverage']={k:d[k]for k in ('covered_post_sequences','unobserved_post_sequences','footer')};report['inputs']={n:retain(n,v)for n,v in [('events',events),('worlds',worlds),('trace',trace),('decisions',decisions),('replay',a.replay.read_bytes())]}
        report['provenance']={n:dict(record=str(path.resolve().relative_to(ROOT)),sha256=sha(read_bytes(path,root=ROOT)))for n,path in [('controls',a.controls),('case',a.case),('producer',a.producer)]}
        entries={e['call']:e for e in d['events']if e['kind']==3};ends={e['call']:e for e in d['events']if e['kind']==4};stops={e['call']:e for e in d['events']if e['kind']==11};segments=[]
        for w in d['worlds']:
            e=entries[w['call']]
            if not segments or(e['context']['flag']==0 and e['serial']!=entries[segments[-1][-1]['call']]['serial']+1):segments.append([])
            segments[-1].append(w)
        report['replay_segments']=[];report['comparisons']=[]
        with tempfile.TemporaryDirectory(prefix='combat-search-replay-',dir=ROOT/'working')as folder:
            folder=Path(folder)
            for segment_id,segment in enumerate(segments):
                rows=[]
                for w in segment:
                    e=entries[w['call']];path=folder/(str(w['call'])+'.bin');path.write_bytes(worlds[w['offset']:w['offset']+w['bytes']]);rows.append(str(e['context_token'])+' '+str(e['context']['flag'])+' "'+str(path).replace('\\','\\\\').replace('"','\\"')+'"\n')
                index=folder/('segment-'+str(segment_id));index.write_text(''.join(rows));v=subprocess.run([str(a.replay.resolve()),'--sequence',str(index)],capture_output=True,timeout=180);output=retain('replay-segment-'+str(segment_id),v.stdout+v.stderr);item=dict(segment=segment_id,calls=[w['call']for w in segment],returncode=v.returncode,output=output);report['replay_segments'].append(item)
                if v.returncode:raise ValueError('Native frozen replay refused; negative output retained')
                results=[json.loads(line)for line in v.stdout.splitlines()]
                if len(results)!=len(segment):raise ValueError('Native replay call count')
                tainted=False
                for w,native in zip(segment,results):
                    e=entries[w['call']];end=ends[w['call']];stop=stops[w['call']];comparison=dict(call=w['call'],original_stop=stop['stop'],native=native,status='inconclusive')
                    if e['context']['flag']:tainted=False
                    if native['status']=='replayed':
                        observed=dict(budget_remaining=end['budget'],flag=end['context']['flag'],best_heuristic=end['context']['best_heuristic'],best_node=end['context']['best_node'],best_priority=end['context']['best_priority'],stop=stop['stop'])
                        differences=[key for key,value in observed.items()if native.get(key)!=value];snapshot=bytes.fromhex(end['context_hex'])[:0x20c];actual=bytes.fromhex(native['snapshot_hex']);comparison['route_byte_differences']=[i for i,(x,y)in enumerate(zip(actual,snapshot))if x!=y];comparison['field_differences']=differences
                        match=not differences and actual==snapshot;comparison['status']='inconclusive'if tainted else 'match'if match else 'mismatch';tainted|=not match
                    else:comparison['reason']=native.get('reason');tainted=True
                    report['comparisons'].append(comparison)
        report['events']=d['events'];report['worlds']=d['worlds'];report['limitations']=['Original stop checkpoint proves queue-empty/target-bound/budget-exit only; the lower movement rejection still needs its actual geometry interpretation.','No continuation state is invented: missing initial call or intervening unobserved search invalidates that replay segment.','Original lifetime/order identity, dynamic peer departure and temporary blockage remain unproven unless separately observed.','Full route/field matches are limited to captured inputs and the declared native providers; no broad original equivalence or gameplay policy.']
        for b in bs:
            sid={'NP.combat-search-diagnostics':'combat.search-diagnostics-live','NP.combat-route-decisions':'combat.route-decisions-live','HOST.combat-native-capture':'combat.native-large-single-enemy'}[b['id']];s=next(s for s in r['scenarios']if s['id']==sid)
            if producer['component_contracts'].get(b['id'])!=behavior_contract(b,builds):raise ValueError('Search producer contract mismatch')
            report['claims'].append(dict(behavior=b['id'],contract_sha256=behavior_contract(b,builds),scenarios={sid:scenario_contract(s)}))
        report['success']=True
    except (OSError,ValueError,KeyError,subprocess.SubprocessError)as e:report['error']=str(e)
    finally:
        report['sources_stable']=all(sha((ROOT/n).read_bytes())==h for n,h in sources.items());report['success'] &= report['sources_stable'];write_report(ROOT,target,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],error=report.get('error'),linked_cases=report.get('linked_idle_cases'),comparisons=[dict(call=c['call'],status=c['status'])for c in report.get('comparisons',[])])))
    return 0 if report['success']else 1
if __name__=='__main__':raise SystemExit(main())
