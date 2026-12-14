#!/usr/bin/env python3
"""Bind reopened Celtic starting access to exact-source controls and physical entry."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess
from coverage_claims import behavior_contract,required_sources,scenario_contract
from coverage_evidence import Reader,write_report
ROOT=Path(__file__).resolve().parents[1]
CPP=['tools/inspect-campaign-travel.cpp','assets/packed_container.cpp','assets/save_loader.cpp','assets/asset_file.cpp','assets/path_resolver.cpp']
HEADERS=['assets/persistence.hpp','assets/persistence_internal.hpp','assets/asset_file.hpp','assets/path_resolver.hpp']
def sha(p):
    with Path(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def require(ok,message):
    if not ok:raise ValueError(message)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['adapter','live','native','flag-visual-review','report']:p.add_argument('--'+name,required=True)
    a=p.parse_args();r=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    b=next(b for b in r['behaviors'] if b['id']=='NP.campaign-realm-travel');s=next(s for s in r['scenarios'] if s['id']=='native.campaign-reopened-start')
    sources={name:sha(ROOT/name) for name in required_sources(b)|set(s['tests'])|set(CPP+HEADERS)}
    result=dict(schema=1,success=False,scope=__doc__,sources=sources,natural_victory=False,normal_quit_validated=False,original_pixel_equivalence=False,
                no_authored_ownership_or_rewards=True,claims=[dict(behavior=b['id'],contract_sha256=behavior_contract(b,{x['id']:x for x in r['builds']}),scenarios={s['id']:scenario_contract(s)})],inputs={})
    try:
        with Reader(ROOT) as reader:
            proofs={name:reader.json(getattr(a,name)) for name in ['adapter','live','native']}
            for name,proof in proofs.items():
                require(proof.get('success') and proof.get('sources_stable'),name+' failed or drifted')
                result['inputs'][name]=dict(record=getattr(a,name),sha256=reader.digest(getattr(a,name)))
                for path,digest in proof['sources'].items():
                    require(sha(ROOT/path)==digest,'Source drift: '+path)
                    require(path not in result['sources'] or result['sources'][path]==digest,'Mixed source versions')
                    result['sources'][path]=digest
            require(proofs['adapter']['travel_admission_bytes']==95 and proofs['adapter']['starting_access_gate_cases']==29184,'Missing gate/admission controls')
            require(proofs['live']['travel_proof']==[8,703,0,1,1,0,0,0] and proofs['live']['playable_world_clock']>=20 and proofs['live']['fixture_simulation_inputs'] is False,'Unchanged starting state did not enter World1')
            require(proofs['live']['legacy_input_unchanged'] and proofs['native']['legacy_input_unchanged'],'Original Ben changed')
            require(int(proofs['native']['playable_native_world']['completed'])>=2,'No presented native World')
            for field in ['error','native_fallback']:
                require(not proofs['native']['playable_native_world'].get(field),'Native World refusal: '+field)
            require(a.flag_visual_review.strip(),'Concrete flag visual review required')
            result['flag_visual_review']=a.flag_visual_review
            result['visual_scope']='Bounded manual starting-flag/hover/Region review of retained screenshots; no pixel-equivalence claim.'
            out=ROOT/'working/build/start-review';out.mkdir(parents=True,exist_ok=True);binary=out/'inspect'
            flags=shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','Qt6Core'],text=True))
            command=['clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror',*[str(ROOT/n) for n in CPP],*flags,'-o',str(binary)]
            with (out/'build.log').open('w') as log:subprocess.run(command,check=True,stdout=log,stderr=subprocess.STDOUT)
            result['inspector']=dict(command=command,sha256=sha(binary))
            def inspect(path):
                path=Path(path);digest=sha(path);data=json.loads(subprocess.check_output([str(binary),str(path)]));require(sha(path)==digest,'Save changed while inspected');return dict(path=str(path),sha256=digest,decoded=data)
            live=Path(proofs['live']['experiment'])/'game/Save'
            before=inspect(live/'travel-before.sav');first=inspect(live/'travel-celtic-first.sav');native=inspect(Path(proofs['native']['session'])/'game/Save/Realm arrival 1.sav')
            result['saves']=dict(before=before,first=first,native=native)
            for destination in [first,native]:
                x,y=before['decoded'],destination['decoded'];require(y['realm']=='Celtic' and y['player_location']==1 and y['player_destination']==1,'Wrong reopened starting location')
                for key in ['wizards','controller_sha256','globals_sha256','counters']:
                    if key=='wizards':require(x[key][0]==y[key][0],'Complete current primary changed')
                    else:require(x[key]==y[key],'Current character/loadout/global changed: '+key)
                require(y['experience']==8 and y['ingredients']==703 and all(v!=0 for v in y['region_owners'][1:10]),'Starting territory or rewards were granted')
            require(first['decoded']['realm_progress_sha256']==native['decoded']['realm_progress_sha256'],'Original/native starting map state differs')
            result['accounting_only_sources']=sorted(set(sources)-set().union(*(set(v['sources']) for v in proofs.values()))-set(CPP+HEADERS)-{'tools/review-campaign-start.py'})
            result['remaining_limits']='Only current Celtic region1 is opened while no visible territory is owned. No historical conquest reconstruction, remote-map unlock, natural victory, complete crash matrix, original-function equivalence or whole performance/history promotion. Unchanged legacy review helpers are source-accounted, not freshly executed.'
            result['sources_stable']=all(sha(ROOT/n)==digest for n,digest in result['sources'].items());require(result['sources_stable'],'Acceptance source drift');result['success']=True
    except Exception as e:result['error']=str(e)
    digest=write_report(ROOT,a.report,(json.dumps(result,indent=2)+'\n').encode());print(json.dumps(dict(success=result['success'],sha256=digest,error=result.get('error'))));return 0 if result['success'] else 1
if __name__=='__main__':raise SystemExit(main())
