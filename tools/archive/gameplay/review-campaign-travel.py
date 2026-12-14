#!/usr/bin/env python3
"""Verify exact-source realm travel, complete serialized characters and realm snapshots."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import struct
import subprocess
from coverage_claims import behavior_contract,required_sources,scenario_contract
from coverage_evidence import Reader,write_report

ROOT=Path(__file__).resolve().parents[1]
BID='NP.campaign-realm-travel';SID='native.campaign-realm-travel'
CPP=['tools/inspect-campaign-travel.cpp','assets/packed_container.cpp','assets/save_loader.cpp','assets/asset_file.cpp','assets/path_resolver.cpp']
HEADERS=['assets/persistence.hpp','assets/persistence_internal.hpp','assets/asset_file.hpp','assets/path_resolver.hpp']
def sha(p):
    with Path(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def require(ok,message):
    if not ok:raise ValueError(message)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['travel','reload','adapter','replay','report']:p.add_argument('--'+name,required=True)
    a=p.parse_args();result=dict(schema=1,success=False,scope=__doc__,sources={},inputs={},saves={},comparisons=[],natural_victory=False)
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior=next(b for b in register['behaviors'] if b['id']==BID);scenario=next(s for s in register['scenarios'] if s['id']==SID)
    try:
        with Reader(ROOT) as reader:
            inputs={n:reader.json(getattr(a,n)) for n in ['travel','reload','adapter','replay']}
            for name,value in inputs.items():
                require(value.get('success') and value.get('sources_stable'),name+' failed or drifted')
                result['inputs'][name]=dict(record=getattr(a,name),sha256=reader.digest(getattr(a,name)))
                for path,digest in value['sources'].items():
                    require(path not in result['sources'] or result['sources'][path]==digest,'Different tested source versions: '+path)
                    require(sha(ROOT/path)==digest,'Source drift: '+path);result['sources'][path]=digest
            current={name:sha(ROOT/name) for name in CPP+HEADERS};out=ROOT/'working/build/travel-review';out.mkdir(parents=True,exist_ok=True)
            binary=out/'inspect';manifest=out/'inputs.json'
            if not binary.exists() or not manifest.exists() or json.loads(manifest.read_bytes())!=current:
                flags=shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','Qt6Core'],text=True))
                with (out/'build.log').open('w') as log:subprocess.run(['clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror',*[str(ROOT/name) for name in CPP],*flags,'-o',str(binary)],check=True,stdout=log,stderr=subprocess.STDOUT)
                manifest.write_text(json.dumps(current,sort_keys=True)+'\n')
            result['sources'].update(current);result['inspector']=dict(path=str(binary),sha256=sha(binary))
            def inspect(path):
                path=Path(path);key=str(path)
                if key not in result['saves']:
                    digest=sha(path);data=json.loads(subprocess.check_output([str(binary),str(path)],text=True))
                    require(sha(path)==digest,'Save changed during inspection');result['saves'][key]=dict(sha256=digest,decoded=data)
                return result['saves'][key]['decoded']
            def snapshot(save,realm):
                save=Path(save);meta=save.with_suffix('.sav.mnt').read_bytes()
                require(len(meta)==192 and meta[:8]==b'MNMTRV01' and struct.unpack_from('<2I',meta,8)==(1,0x40209ca7) and meta[16:48].hex()==sha(save),'Unbound travel metadata')
                digest=meta[96+realm*32:128+realm*32].hex();path=save.parent/'__mnm_campaign'/meta[48:80].hex()/('T-'+digest+'.sav')
                require(sha(path)==digest,'Missing/changed realm snapshot');return path
            def realm_same(source,destination):
                x,y=inspect(source),inspect(destination)
                for key in ['realm','realm_progress_sha256','script_sha256','paths_sha256']:
                    require(x[key]==y[key],'Realm snapshot mismatch '+key+': '+str(destination))
                require(x['wizards'][1:]==y['wizards'][1:],'Opponent state changed: '+str(destination))
                result['comparisons'].append(dict(kind='all realm bytes except20 current-primary identity bytes, all script/path bytes and79 opponents',source=str(source),destination=str(destination),equal=True))
            def character_same(source,destination):
                x,y=inspect(source),inspect(destination)
                require(x['wizards'][0]==y['wizards'][0],'Full character record changed: '+str(destination))
                for key in ['controller_sha256','globals_sha256','counters']:require(x[key]==y[key],'Character/global state mismatch '+key)
                require(y['primary_name_hex']==y['serialized_name_hex'],'Current primary display name was not carried')
                require(x['primary_portrait']==y['primary_portrait'],'Current primary portrait was not carried')
                result['comparisons'].append(dict(kind='complete serialized primary, controller, globals and counters',source=str(source),destination=str(destination),equal=True))
            travel=inputs['travel'];reload=inputs['reload'];base=Path(travel['experiment'])/'game/Save';loaded=Path(reload['experiment'])/'game/Save'
            require(travel['travel_proof']==reload['travel_proof']==[9,959,0,1,1,0,0,0],'Wrong final travel state')
            require(travel['playable_world_clock']>=20 and len(travel['physical_travel_keys'])==4 and len(reload['physical_travel_keys'])==2,'Missing physical travel/playable input')
            require(travel['legacy_input_unchanged'] and travel['script_before_sha256']==travel['script_fixture_sha256'] and travel['original_manifest_after'] and reload['original_manifest_after'],'Legacy input/script/originals changed')
            require(sha(Path(travel['legacy_input']['path']))==travel['legacy_input']['sha256'],'Original Ben changed')
            before=base/'travel-before.sav';first=base/'travel-celtic-first.sav';progress=base/'travel-celtic-progress.sav'
            character_same(before,first);require(inspect(before)['experience']==8 and inspect(before)['ingredients']==703,'Unexpected original Ben')
            require(inspect(progress)['experience']==9 and inspect(progress)['ingredients']==959,'Missing explicit progress inputs')
            pairs=[(snapshot(first,1),base/'travel-greek-return.sav'),
                   (snapshot(base/'travel-greek-return.sav',0),base/'travel-celtic-return.sav'),
                   (snapshot(base/'travel-celtic-return.sav',1),base/'travel-natural-greek.sav'),
                   (snapshot(base/'travel-natural-greek.sav',0),base/'travel-natural-celtic.sav'),
                   (base/'live-result.sav',loaded/'travel-reloaded.sav'),
                   (snapshot(loaded/'travel-reloaded.sav',1),loaded/'travel-reloaded-greek.sav'),
                   (snapshot(loaded/'travel-reloaded-greek.sav',0),loaded/'travel-reloaded-celtic.sav')]
            for source,destination in pairs:realm_same(source,destination)
            for destination in [base/'travel-greek-return.sav',base/'travel-celtic-return.sav',base/'travel-natural-greek.sav',base/'travel-natural-celtic.sav',loaded/'travel-reloaded.sav',loaded/'travel-reloaded-greek.sav',loaded/'travel-reloaded-celtic.sav']:character_same(progress,destination)
            for name in ['travel','reload']:
                shot=inputs[name]['travel_screenshot'];require(sha(Path(shot['path']))==shot['sha256'],'Screenshot changed')
            result['sources']['tools/review-campaign-travel.py']=sha(Path(__file__))
            require(required_sources(behavior)<=set(result['sources']),'Incomplete travel source closure')
            require(all(sha(ROOT/path)==digest for path,digest in result['sources'].items()),'Source drift during acceptance')
            result.update(success=True,sources_stable=True,original_game_executed_by_inputs=True,ben_unchanged=True,
                          claims=[dict(behavior=BID,contract_sha256=behavior_contract(behavior,{b['id']:b for b in register['builds']}),scenarios={SID:scenario_contract(scenario)})],
                          limits='Native policy for standard primary0 campaign-only travel. Ben has no historical Celtic map state: first return intentionally reopens starting state. Explicit XP/inventory/ownership/opponent/exit-state inputs; physical travel and original mission ticks do not establish natural conquest/victory, all-map/Medieval, full crash recovery, concurrent external edits, native pixels or recovered-function equivalence. Original parent applicability archive mismatch remains explicit; fresh scoped execution supplies current proof.')
    except (OSError,ValueError,subprocess.SubprocessError) as error:result['error']=str(error)
    digest=write_report(ROOT,a.report,(json.dumps(result,indent=2)+'\n').encode());print(json.dumps(dict(success=result['success'],sha256=digest,error=result.get('error'))))
    return 0 if result['success'] else 1
if __name__=='__main__':raise SystemExit(main())
