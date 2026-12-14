#!/usr/bin/env python3
"""Run matched private original/spread/yield trials with an observer control."""
import argparse
import hashlib
import json
import os
import math
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
from coverage_evidence import Reader,write_report
from navigation_baseline import active_window
from navigation_performance import decode,summarize,compare,markers
from navigation_fixture import load as load_fixture,verify_seed,qualify
from crowd_navigation_trace import inspect as inspect_movement
ROOT=Path(__file__).resolve().parents[1]

def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()

def validate_policy(policy):
    if policy.get('schema')!=1:raise ValueError('Unsupported budget policy')
    for name in ('navigation_body_p99_ms','mouse_callback_p99_ms','added_mean_engine_thread_cpu_ms','mean_interval_ratio','observer_interval_ratio','observer_cpu_ms','minimum_advancing_hz'):
        if type(policy.get(name))not in (int,float)or not math.isfinite(policy[name])or policy[name]<=0:raise ValueError('Invalid positive finite budget: '+name)
    for name,minimum in [('minimum_updates',1),('warmup_updates',0),('cpu_window_updates',1),('minimum_tracked_samples',1)]:
        if type(policy.get(name))is not int or not minimum<=policy[name]<=32768:raise ValueError('Invalid bounded sample count: '+name)
    fraction=policy.get('minimum_tracked_fraction')
    if type(fraction)not in (int,float)or not 0<fraction<=1:raise ValueError('Invalid tracked fraction')
    for name,lo,hi in [('populations',1,256),('group_sizes',2,32),('simultaneous_groups',1,128)]:
        values=policy.get(name)
        if not isinstance(values,list)or not values or any(type(v)is not int or not lo<=v<=hi for v in values)or len(set(values))!=len(values):raise ValueError('Invalid scale matrix: '+name)
    if not isinstance(policy.get('required_scenarios'),list)or not policy['required_scenarios']or any(not isinstance(v,str)or not v for v in policy['required_scenarios']):raise ValueError('Invalid scenario matrix')
    if 'added_mean_outside_pacer_cpu_ms' in policy:
        budget=policy['added_mean_outside_pacer_cpu_ms']
        if type(budget) not in (int,float) or not math.isfinite(budget) or budget<=0:
            raise ValueError('Invalid positive finite outside-pacer CPU budget')

def control_quality(controls,policy):
    """Matched inputs cannot compensate for a materially drifting baseline."""
    if len(controls)<2:return dict(sufficient_controls=False,consistent=False,throughput_pass=False)
    hz=[c['advancing_hz']for c in controls];cpu=[c['engine_thread_cpu_ms_per_update']for c in controls]
    ratio=max(hz)/min(hz);spread=max(cpu)-min(cpu)
    return dict(sufficient_controls=True,consistent=ratio<=policy['observer_interval_ratio']and spread<=policy['observer_cpu_ms'],throughput_pass=min(hz)>=policy['minimum_advancing_hz'],cadence_ratio=ratio,engine_thread_cpu_range_ms=spread,minimum_advancing_hz=min(hz))

def prune_prefix(out,report,db):
    """Remove only this stopped private clone after exact configuration custody."""
    prefix=out/'prefix'
    if not prefix.exists():return
    if prefix.is_symlink()or Path(report['prefix_clone']['target'])!=prefix:raise ValueError('Prefix ownership mismatch')
    from experiment_environment import _idle
    _idle(prefix,'wineprefix')
    with sqlite3.connect(out/'control.sqlite3')as c:
        row=c.execute("SELECT value FROM state WHERE key='complete'").fetchone()
        if not row or not json.loads(row[0]):raise ValueError('Probe still active')
    known={v['sha256']:v for v in report['artifacts'].values()};configuration={}
    with Reader(ROOT)as reader:
        for name in ('.mnm-directplay-dx6.json','system.reg','user.reg','userdef.reg'):
            path=prefix/name
            if not path.is_file():continue
            digest=sha(path)
            if digest not in known or hashlib.sha256(reader.read_bytes(known[digest]['record'])).hexdigest()!=digest:raise ValueError('Unretained final prefix configuration')
            configuration[name]=known[digest]
        for name,a in report['template_configurations'].items():
            if hashlib.sha256(reader.read_bytes(a['record'])).hexdigest()!=report['prefix_clone']['source_fingerprints'][name]:raise ValueError('Template custody mismatch')
    inventory=[];allocated=0
    for parent,dirs,files in os.walk(prefix,followlinks=False):
        for name in dirs+files:
            p=Path(parent)/name;s=p.lstat();allocated+=s.st_blocks*512
            inventory.append(dict(path=str(p.relative_to(prefix)),size=s.st_size,allocated=s.st_blocks*512,mode=s.st_mode,symlink=os.readlink(p)if p.is_symlink()else None))
    plan=dict(owner='navigation-scale-20261125',prefix=str(prefix),configuration=configuration,source_configuration=report['template_configurations'],inventory=inventory,allocated_bytes=allocated,decision='Remove the stopped owned copy only. Unique final/source configurations, saves, actual host/PE/DLLs, timings, control/GP traces and failures remain in verified SQLite custody. Shared template and original media remain untouched; no evidence expiry or recovery migration.')
    def record(kind,value):
        raw=(json.dumps(value,sort_keys=True)+'\n').encode();digest=hashlib.sha256(raw).hexdigest();db.execute('INSERT INTO cleanup VALUES(?,?,?)',(kind,digest,raw));db.commit();return digest
    digest=record('plan',plan);_idle(prefix,'wineprefix');shutil.rmtree(prefix);record('result',dict(plan_sha256=digest,removed=not prefix.exists(),reclaimed_allocated_bytes=allocated))

def artifact(report,suffix,reader):
    matches=[a for path,a in report['artifacts'].items()if path.endswith('/'+suffix)]
    if len(matches)!=1:raise ValueError('Missing or ambiguous artifact '+suffix)
    a=matches[0];raw=reader.read_bytes(a['record'])
    if hashlib.sha256(raw).hexdigest()!=a['sha256']:raise ValueError('Artifact hash mismatch')
    return raw,a

def matched_inputs(inputs, stage_profile):
    """Separate the one diagnostic input from the shared gameplay route."""
    toggles = [i for i, item in enumerate(inputs) if item == ('key', {'keysym': 65481})]
    if not stage_profile:
        return inputs
    starts = [i for i, item in enumerate(inputs) if item == ('key', {'keysym': 65480})]
    if len(toggles) != 1 or len(starts) != 2 or toggles[0] >= starts[0]:
        raise ValueError('Require a single stage toggle before the two measurement markers')
    return [item for i, item in enumerate(inputs) if i != toggles[0]]


def outside_pacer_budget(evaluation, block, policy):
    """Require a complete matched partition before comparing CPU costs."""
    budget = policy['added_mean_outside_pacer_cpu_ms']
    evaluation['budgets']['added_mean_outside_pacer_cpu_ms'] = budget
    costs = {}
    for trial in block:
        arm = trial['arm']
        timing = trial['call_body_timing']
        partition = timing['stages']
        if (partition['excluded_updates'] or partition['complete_updates'] < policy['minimum_updates']
                or timing['mean_outside_pacer_cpu_ms'] is None):
            evaluation['coverage_gaps'].append(arm + ': incomplete call-body partition')
        else:
            costs[arm] = timing['mean_outside_pacer_cpu_ms']
    deltas = {arm: value - costs['original'] for arm, value in costs.items()
              if arm != 'original' and 'original' in costs}
    evaluation['outside_pacer_cpu_delta_ms'] = deltas
    for arm, delta in deltas.items():
        if delta > budget:
            evaluation['failures'].append(arm + ': added CPU outside the primary pacer budget')


def analyze(records,policy,population,group_size,groups,fixture=None,*,call_bodies=False):
    trials=[];controls=[];bindings=[]
    with Reader(ROOT)as reader:
        for case in records:
            r=reader.json(case['record']);raw,_=artifact(r,'control-retained.sqlite3',reader);db=sqlite3.connect(':memory:');db.deserialize(raw)
            scenario={k:json.loads(v)for k,v in db.execute('SELECT key,value FROM scenario')};inputs=[(kind,json.loads(body))for kind,body in db.execute('SELECT kind,payload FROM commands ORDER BY id')];db.close()
            if not scenario.get('complete')or 'measurement'not in scenario or not r['success']:raise ValueError('Incomplete live case '+case['record'])
            stage_profile=call_bodies and case['arm']!='observer-off'
            key=dict(seed={k:a['sha256']for k,a in r['seed'].items()},sources=r['sources'],host=r['host_binary']['sha256'],config=artifact(r,'rts-controls.json',reader)[1]['sha256'],dll=artifact(r,'MnmRtsControls.dll',reader)[1]['sha256'],controller=artifact(r,'controller.py',reader)[1]['sha256'],inputs=matched_inputs(inputs,stage_profile),template=r['prefix_clone']['source_fingerprints'])
            if fixture is not None:
                fixture_raw,fixture_item=artifact(r,'controller-fixture.json',reader)
                if json.loads(fixture_raw)!=fixture:raise ValueError('Captured route contract differs from requested fixture')
                key['fixture_sha256']=fixture_item['sha256']
            bindings.append(key)
            data,_=artifact(r,'navigation-performance.bin',reader);trace=decode(data);measurement=markers(trace)
            if fixture is not None and any(row[19]!=fixture['population']for row in trace['rows']if row[1]==5):raise ValueError('Observer endpoint population differs from fixture')
            if case['arm']=='observer-off':
                if trace['flags']!=4:raise ValueError('Observer control installed update hooks')
                controls.append(measurement);continue
            flags={'original':0,'spread':1,'yield':3}[case['arm']] | (8 if stage_profile else 0)
            if trace['flags']!=flags:raise ValueError('Actual profile activation differs')
            timing=active_window(trace,population,policy['warmup_updates']) if stage_profile else None
            s=summarize(trace,min_updates=policy['minimum_updates'],warmup=policy['warmup_updates'],cpu_window=policy['cpu_window_updates'],clock_window=measurement['clock_window'])
            qualification=None
            if fixture is not None and case['arm']!='original':
                movement,_=artifact(r,'crowd-navigation.bin',reader);window=tuple(row[2]for row in trace['rows']if row[1]==5)
                qualification=qualify(fixture,inspect_movement(movement),s,window,len(scenario['measurement']['samples']))
            trials.append(dict(arm=case['arm'],summary=s,fixture=qualification,advancing_hz=measurement['advancing_hz'],record=case['record'],call_body_timing=timing))
    if not bindings or any(k!=bindings[0]for k in bindings[1:]):raise ValueError('Save/source/host/config/DLL/controller/template A/B identities differ')
    evaluations=[];quality=control_quality(controls,policy)
    for i in range(0,len(trials),3):
        block=trials[i:i+3]
        if len(block)!=3:raise ValueError('Incomplete three-arm repeat')
        arms={r['arm']:r['summary']for r in block}
        e=compare(arms,population,group_size,groups,policy['navigation_body_p99_ms'],policy['added_mean_engine_thread_cpu_ms'],policy['mean_interval_ratio'],policy['mouse_callback_p99_ms'],policy['minimum_tracked_samples'],policy['minimum_tracked_fraction'])
        if call_bodies:outside_pacer_budget(e,block,policy)
        for t in block:
            if fixture is not None:
                if t['summary']['minimum_population']!=fixture['population']or t['summary']['maximum_population']!=fixture['population']:e['coverage_gaps'].append(t['arm']+': fixed fixture population changed')
                if t['fixture']and not t['fixture']['fixture_qualified']:e['coverage_gaps'].extend(t['arm']+': '+gap for gap in t['fixture']['coverage_gaps'])
            if t['advancing_hz']<policy['minimum_advancing_hz']:e['failures'].append(t['arm']+': minimum simulation throughput')
        if not quality['sufficient_controls']:e['coverage_gaps'].append('Require at least two observer controls')
        elif not quality['consistent']:e['failures'].append('Observer controls drift beyond cadence/CPU budgets; navigation cost attribution unavailable')
        if quality['sufficient_controls']and not quality['throughput_pass']:e['failures'].append('Observer control below minimum simulation throughput')
        profiled=[r['advancing_hz']for r in block if r['arm']=='original']
        if not controls:e['coverage_gaps'].append('Missing unprofiled observer control')
        elif max(c['advancing_hz']for c in controls)/min(profiled)>policy['observer_interval_ratio']:e['failures'].append('Profiler cadence overhead control')
        if controls:
            baseline_cpu=min(c['engine_thread_cpu_ms_per_update']for c in controls)
            profiled_cpu=[r['summary']['engine_thread_cpu_ms_per_update_in_blocks']for r in block if r['arm']=='original']
            if profiled_cpu[0] and profiled_cpu[0]['mean']-baseline_cpu>policy['observer_cpu_ms']:e['failures'].append('Profiler engine-thread CPU overhead control')
        e['performance_pass']=not e['failures']and not e['coverage_gaps'];evaluations.append(e)
    return dict(trials=trials,evaluations=evaluations,observer_control_hz=controls,observer_control_quality=quality,matched_bindings=True,
        performance_pass=bool(evaluations)and all(v['performance_pass']for v in evaluations),
        large_scale_verified=False,gameplay_success_verified=False,
        pending_scale_matrix=dict(populations=policy['populations'],group_sizes=policy['group_sizes'],simultaneous_groups=policy['simultaneous_groups']),
        statistical_confidence_established=False,pending_scenarios=policy['required_scenarios'],scope='Bounded matched fixture performance only. Passing this requested workload does not qualify unobserved larger populations/groups, simultaneous-group coverage, opposing traffic or actual recovery. Input-only controls estimate aggregate observer cadence/CPU overhead; they retain two diagnostic input markers and do not establish completely uninstrumented cost. CPU blocks include all engine-thread work and observer overhead; no isolated simulation p99 claim.')

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--main-root',type=Path,required=True);p.add_argument('--output',type=Path,required=True);p.add_argument('--report',type=Path,required=True);p.add_argument('--seed-save',type=Path,required=True);p.add_argument('--shell',type=Path,required=True);p.add_argument('--controller',type=Path,default=ROOT/'tools/navigation-scale-controller.py');p.add_argument('--policy',type=Path,default=ROOT/'tests/fixtures/navigation-performance-policy.json');p.add_argument('--seconds',type=int,default=40);p.add_argument('--repeats',type=int,default=2);p.add_argument('--population',type=int,default=16);p.add_argument('--group-size',type=int,default=2);p.add_argument('--groups',type=int,default=1);p.add_argument('--fixture',type=Path,help='Exact calibrated route contract; defaults to the bundled active route with the default controller')
    p.add_argument('--call-bodies',action='store_true',help='Also measure and budget CPU outside the primary pacer')
    a=p.parse_args();out=a.output.resolve()
    if out.exists()or not out.is_relative_to(ROOT/'working')or(ROOT/a.report).exists()or not 1<=a.repeats<=4 or not 10<=a.seconds<=300:p.error('Fresh owned output/report and bounded duration/repeats required')
    policy=json.loads(a.policy.read_bytes())
    try:validate_policy(policy)
    except ValueError as e:p.error(str(e))
    if a.call_bodies and 'added_mean_outside_pacer_cpu_ms' not in policy:
        p.error('Call-body comparison requires an explicit outside-pacer CPU budget')
    if not 1<=a.population<=256 or not 2<=a.group_size<=32 or not 1<=a.groups<=128:p.error('Invalid requested workload')
    if a.fixture is None and a.controller.resolve()==ROOT/'tools/navigation-scale-controller.py':a.fixture=ROOT/'tests/fixtures/navigation-active-route.json'
    if a.fixture is not None and(a.fixture.is_symlink()or not a.fixture.resolve().is_relative_to(ROOT)):p.error('Fixture must belong to the owned checkout')
    try:
        fixture=load_fixture(a.fixture)if a.fixture else None
        if fixture is not None:verify_seed(fixture,a.seed_save)
    except(ValueError,OSError)as e:p.error(str(e))
    if fixture is not None and(a.population,a.group_size,a.groups)!=(fixture['population'],len(fixture['actors']),1):p.error('Requested workload differs from the calibrated fixture; supply a matching fixture/controller')
    out.mkdir(parents=True);db=sqlite3.connect(out/'cleanup.sqlite3');db.execute('CREATE TABLE cleanup(kind TEXT,sha256 TEXT,payload BLOB)')
    paths=['tools/navigation_fixture.py','tools/run-navigation-scale.py','tools/navigation-scale-controller.py','tools/navigation_performance.py','tools/navigation_baseline.py','tools/test-crowd-navigation-live.py','tests/fixtures/navigation-performance-policy.json'];sources={n:sha(ROOT/n)for n in paths}
    if a.fixture is not None:
        sources[str(a.fixture.resolve().relative_to(ROOT))]=sha(a.fixture)
    records=[];success=False;result={}
    arms=['observer-off']
    for i in range(a.repeats):arms.extend(['original','spread','yield']if i%2==0 else ['yield','spread','original'])
    arms.append('observer-off')
    try:
        refused=[]
        for index,arm in enumerate(arms):
            case_out=out/f'case-{index:02}-{arm}';case_report=Path(a.report.as_posix().removesuffix('.json')+f'-case-{index:02}-{arm}.json')
            command=[sys.executable,'-B',str(ROOT/'tools/test-crowd-navigation-live.py'),'--main-root',str(a.main_root.resolve()),'--output',str(case_out),'--report',str(case_report),'--seconds','600','--measure-seconds',str(a.seconds),'--seed-save',str(a.seed_save.resolve()),'--shell',str(a.shell.resolve()),'--controller',str(a.controller.resolve()),'--arm','original'if arm=='observer-off'else arm]
            if a.fixture is not None:command+=['--controller-fixture',str(a.fixture.resolve())]
            if arm=='observer-off':
                command.append('--profile-control')
            else:
                command.append('--profile-stage-window' if a.call_bodies else '--profile')
            print('Starting',index,arm,flush=True)
            with(out/f'case-{index:02}.log').open('wb')as f:done=subprocess.run(command,stdout=f,stderr=subprocess.STDOUT,timeout=660)
            with Reader(ROOT)as reader:r=reader.json(case_report)
            records.append(dict(arm=arm,record=case_report.as_posix(),sha256=hashlib.sha256(__import__('coverage_evidence').read_bytes(case_report,root=ROOT)).hexdigest()))
            measurement = r.get('measurement')
            if measurement and 'advancing_hz' in measurement:
                rate = measurement['advancing_hz']
                floor = policy['minimum_advancing_hz']
                status = 'met' if rate >= floor else 'missed'
                print(f'{arm}: {rate:.3f} advancing World updates/s ({status} {floor:g} minimum)', flush=True)
            print('Completed',index,arm,'observation_success',r['success'],r.get('performance_error'),flush=True)
            prune_prefix(case_out,r,db)
            if done.returncode or not r['success']:
                refused.append(case_report.as_posix())
                if not a.call_bodies:
                    break
        if refused:
            raise ValueError('Cases refused; raw failures retained: '+', '.join(refused))
        result=analyze(records,policy,a.population,a.group_size,a.groups,fixture,call_bodies=a.call_bodies);success=True
    except (ValueError,KeyError,OSError,subprocess.SubprocessError,sqlite3.Error)as e:result['error']=str(e)
    finally:
        stable=all(sha(ROOT/n)==h for n,h in sources.items())
        result.update(schema=1,success=success,sources=sources,sources_stable=stable,performance_pass=success and stable and result.get('performance_pass',False),claims=[],records=records,policy=policy,fixture=fixture,call_bodies=a.call_bodies,large_scale_verified=False,gameplay_success_verified=False)
        cleanup=db.serialize();record=a.report.as_posix().removesuffix('.json')+'-cleanup.bin';result['cleanup']=dict(record=record,sha256=write_report(ROOT,record,cleanup));db.close()
        write_report(ROOT,a.report,(json.dumps(result,indent=2)+'\n').encode());print(json.dumps({k:result.get(k)for k in ['success','error','performance_pass','large_scale_verified']}),flush=True)
    return 1 if not success else 0 if result.get('performance_pass')and result['sources_stable']else 2

if __name__=='__main__':raise SystemExit(main())
