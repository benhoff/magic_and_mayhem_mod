#!/usr/bin/env python3
"""Join read-only legacy checklist proof with exact-source replay regression."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
from campaign_ingredients import ROOT,sha
from coverage_claims import behavior_contract,required_sources,scenario_contract
from coverage_evidence import Reader,write_report

BID='NP.legacy-ingredient-checklist'
SID='native.legacy-ingredient-checklist'

def require(ok,message):
    if not ok:raise ValueError(message)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ['inspection','legacy','replay','report']:parser.add_argument('--'+name,required=True)
    args=parser.parse_args()
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior=next(b for b in register['behaviors'] if b['id']==BID)
    scenario=next(s for s in register['scenarios'] if s['id']==SID)
    result=dict(schema=1,success=False,scope=__doc__,sources={},inputs={},natural_victory=False)
    try:
        with Reader(ROOT) as reader:
            inputs={name:reader.json(getattr(args,name)) for name in ['inspection','legacy','replay']}
            for name,value in inputs.items():
                require(value.get('success') and value.get('sources_stable'),name+' failed or changed sources')
                result['inputs'][name]=dict(record=getattr(args,name),sha256=reader.digest(getattr(args,name)))
                for path,digest in value['sources'].items():
                    require(path not in result['sources'] or result['sources'][path]==digest,'Different tested sources: '+path)
                    require(sha(ROOT/path)==digest,'Current source differs from execution: '+path)
                    result['sources'][path]=digest
            inspection=inputs['inspection'];legacy=inputs['legacy']
            require(inspection['inputs_stable'] and not inspection['save_modified'] and not inspection['historical_xp_backfilled'],'Inspection rewrote or inferred legacy history')
            require(legacy['legacy_input_unchanged'] and not legacy['fixture_simulation_inputs'] and legacy['original_manifest_after'],'Legacy run changed inputs or used authored gameplay')
            require(legacy['script_before_sha256']==legacy['script_fixture_sha256'],'Legacy script was replaced')
            require(inspection['save_input']=={k:legacy['legacy_input'][k] for k in ['path','sha256']},'Different save inputs')
            saved=inspection['save'];require(saved==legacy['legacy_input']['inspection'],'Offline inspections disagree')
            require(saved['realm']=='Greek' and saved['experience_balance']==8 and saved['ingredient_mask']==703 and saved['ingredient_ids']==[0,1,2,3,4,5,7,9],'Unexpected Ben inventory')
            require(legacy['legacy_native'][:3]==[8,703,1] and legacy['all_installed_catalogs_match'],'Original Load/catalog mismatch')
            require(sha(Path(inspection['save_input']['path']))==inspection['save_input']['sha256'],'Ben source changed')
            require('Experience earned: not recorded' in legacy['legacy_tooltip'] and 'Not yet owned: Belladonna' in legacy['legacy_tooltip'] and 'Replay unavailable' in legacy['legacy_tooltip'],'Legacy physical hover mismatch')
            maps=inspection['catalog']['maps'];require(len(maps)==37,'Incomplete installed catalog')
            require(all(row['known'] and not(row['placement_mask']&~row['mask']) for row in maps),'Incomplete script/placement coverage')
            project=lambda rows:[(r['realm'],r['region'],r['known'],r['mask'],r['placement_mask']) for r in rows]
            require(project(maps)==project(legacy['ingredient_catalog']['maps']),'Offline/native catalog inputs disagree')
            result['all_celtic_listed_ingredients_owned']=all(not(row['mask']&~saved['ingredient_mask']) for row in maps if row['realm']=='Celtic')
            result['artifacts']={}
            for item in [inspection['html'],legacy['legacy_hover']]:
                require(sha(Path(item['path']))==item['sha256'],'Changed HTML/screenshot')
                result['artifacts'][item['path']]=item['sha256']
            for path,digest in inspection['catalog']['inputs'].items():require(sha(Path(path))==digest,'Catalog input changed: '+path)
            before=sha(ROOT/'tests/test-campaign-ingredients.py')
            controls=subprocess.run([sys.executable,'-B',str(ROOT/'tests/test-campaign-ingredients.py')],text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=30)
            result['offline_controls']=dict(exit_code=controls.returncode,output=controls.stdout)
            require(not controls.returncode and before==sha(ROOT/'tests/test-campaign-ingredients.py'),'Offline controls failed or changed')
            result['sources']['tests/test-campaign-ingredients.py']=before
            result['sources']['tools/review-campaign-ingredients.py']=sha(Path(__file__))
            require(required_sources(behavior)<=set(result['sources']),'Incomplete legacy behavior source closure')
            require(all(sha(ROOT/path)==digest for path,digest in result['sources'].items()),'Sources changed during review')
            result.update(success=True,sources_stable=True,claims=[dict(behavior=BID,contract_sha256=behavior_contract(behavior,{b['id']:b for b in register['builds']}),scenarios={SID:scenario_contract(scenario)})],
                          original_game_executed_by_inputs=True,save_unchanged=True,historical_results_invented=False,
                          legacy_tooltip=legacy['legacy_tooltip'],maps_checked=len(maps),
                          limits='Current ownership, not historical pickups/completion. No cross-realm travel, missing-XP/start reconstruction, arbitrary custom-script exhaustiveness, natural victory or native pixel equivalence. Replay regression retains authored score/outcome limitations. Historical applicability archive mismatch is not repaired or reused as current proof.')
    except (OSError,ValueError,subprocess.SubprocessError) as error:result['error']=str(error)
    digest=write_report(ROOT,args.report,(json.dumps(result,indent=2)+'\n').encode())
    print(json.dumps(dict(success=result['success'],sha256=digest,error=result.get('error'))))
    return 0 if result['success'] else 1

if __name__=='__main__':raise SystemExit(main())
