#!/usr/bin/env python3
"""Join exact-source campaign history controls and bounded original-engine fixtures."""
import argparse
import hashlib
import json
from pathlib import Path
from coverage_claims import behavior_contract,required_sources,scenario_contract
from coverage_evidence import Reader,write_report
ROOT=Path(__file__).resolve().parents[1]
BID='NP.campaign-history-replay'
SID='native.campaign-history-replay-storage'
def require(ok,message):
    if not ok:raise ValueError(message)
def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['adapter','restart','live','restore','report']:p.add_argument('--'+name,required=True)
    a=p.parse_args();register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior=next(b for b in register['behaviors'] if b['id']==BID)
    scenario=next(s for s in register['scenarios'] if s['id']==SID)
    result=dict(schema=1,success=False,new_execution=False,scope=__doc__,sources={},inputs={})
    with Reader(ROOT) as reader:
        inputs={name:reader.json(getattr(a,name)) for name in ['adapter','restart','live','restore']}
        for name,value in inputs.items():
            require(value.get('success') and value.get('sources_stable'),name+' failed or changed sources')
            result['inputs'][name]=dict(record=getattr(a,name),sha256=reader.digest(getattr(a,name)))
            for path,digest in value['sources'].items():
                require(path not in result['sources'] or result['sources'][path]==digest,'Different tested sources: '+path)
                require(sha(ROOT/path)==digest,'Current source differs from execution: '+path)
                result['sources'][path]=digest
        require(inputs['adapter']['save_store_tests']['exit_code']==0,'Save-store regression failed')
        for name in ['live','restore']:
            value=inputs[name];row=value['trace'][-1]
            require(value['exit_code']==0 and value['original_manifest_after'] and row[0]==7 and row[8:12]==[450,1,150,12] and row[12:15]==[0,0,0],name+' did not restore exact bounded campaign result')
        require(any(r[1]==5 and r[4]==2 and r[7]>0 and r[13]==1 for r in inputs['live']['trace']),'Replayed World did not run')
        result['sources']['tools/review-campaign-history.py']=sha(Path(__file__))
        require(required_sources(behavior)<=set(result['sources']),'Incomplete behavior source closure')
        result['tooltips']={}
        for name,filename in [('live','tooltip-first.txt'),('restore','tooltip-restored.txt')]:
            path=Path(inputs[name]['experiment'])/'game'/filename;raw=path.read_bytes()
            result['tooltips'][name]=dict(path=str(path),sha256=hashlib.sha256(raw).hexdigest(),text=raw.decode('cp1252'))
        require('100 XP' in result['tooltips']['live']['text'] and 'Missing ingredients: Tincal' in result['tooltips']['live']['text'],'Missing ingredient hover was not captured')
        require('150 XP' in result['tooltips']['restore']['text'] and 'All ingredients collected' in result['tooltips']['restore']['text'],'Restored hover did not retain completion')
        result.update(success=True,sources_stable=True,claims=[dict(behavior=BID,contract_sha256=behavior_contract(behavior,{b['id']:b for b in register['builds']}),scenarios={SID:scenario_contract(scenario)})],
                      original_game_executed_by_inputs=True,natural_victory=False,
                      limits='Authored Celtic script, explicit outcome and score inputs; original serializers, mission ticks, award, replay, return and fresh-process Load. No natural combat, all-map/difficulty, native pixel, complete saved-world, power-loss or normal Quit equivalence. Restart regeneration without a suspended World parent is synthetic-only.')
    digest=write_report(ROOT,a.report,(json.dumps(result,indent=2)+'\n').encode());print(json.dumps(dict(success=True,sha256=digest)))
if __name__=='__main__':main()
