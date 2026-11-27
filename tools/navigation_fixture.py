"""Authored ordinary-input route contracts and completed movement qualification."""
import hashlib
import json
import math
from pathlib import Path


def load(path):
    data=json.loads(Path(path).read_bytes())
    if not isinstance(data,dict)or data.get('schema')!=1:raise ValueError('Unsupported navigation fixture')
    if not isinstance(data.get('seed_sha256'),dict)or set(data['seed_sha256'])!={'sav','mnm','mnt'}:raise ValueError('Require three exact save identities')
    for digest in data['seed_sha256'].values():
        if not isinstance(digest,str)or len(digest)!=64 or any(c not in '0123456789abcdef'for c in digest):raise ValueError('Invalid save digest')
    for name,lo,hi in [('group',1,9),('camera_rotations',0,3),('population',2,256),('leg_seconds',1,5)]:
        if type(data.get(name))is not int or not lo<=data[name]<=hi:raise ValueError('Invalid bounded fixture field: '+name)
    warmup = data.get('warmup_seconds', 1)
    if type(warmup) is not int or not 1 <= warmup <= 30:
        raise ValueError('Invalid bounded fixture field: warmup_seconds')
    if type(data.get('focus_group'))is not bool:raise ValueError('Require explicit camera focus policy')
    actors=data.get('actors')
    if not isinstance(actors,list)or not 2<=len(actors)<=32 or any(type(v)is not int or not 0<=v<256 for v in actors)or len(set(actors))!=len(actors):raise ValueError('Invalid fixture cohort')
    if data['population']<len(actors):raise ValueError('Fixture population cannot be smaller than cohort')
    points=data.get('points')
    if not isinstance(points,list)or len(points)!=2:raise ValueError('Require two calibrated endpoints')
    for p in points:
        if not isinstance(p,dict)or set(p)-{'ground'}!= {'pixel','goals'} or not isinstance(p['pixel'],list)or len(p['pixel'])!=2 or any(type(v)is not int for v in p['pixel'])or not 0<=p['pixel'][0]<1100 or not 40<=p['pixel'][1]<828:raise ValueError('Invalid calibrated viewport point')
        if 'ground' in p:
            ground = p['ground']
            if not isinstance(ground, list) or len(ground) != 3 or any(type(v) is not int or not 0 <= v < 256 for v in ground):
                raise ValueError('Invalid calibrated original ground pick')
        if not isinstance(p['goals'],dict)or set(p['goals'])!={str(v)for v in actors}:raise ValueError('Endpoint must bind each actor goal')
        for goal in p['goals'].values():
            if not isinstance(goal,list)or len(goal)!=3 or any(type(v)is not int or not 0<=v<256 for v in goal):raise ValueError('Invalid original goal')
    if any(points[0]['goals'][str(v)]==points[1]['goals'][str(v)]for v in actors):raise ValueError('Endpoints must move every cohort actor')
    return data


def verify_seed(fixture,save):
    save=Path(save)
    for key,suffix in [('sav',''),('mnm','.mnm'),('mnt','.mnt')]:
        if hashlib.sha256(Path(str(save)+suffix).read_bytes()).hexdigest()!=fixture['seed_sha256'][key]:raise ValueError('Fixture save/companion identity differs')


def legs(fixture,seconds):
    if type(seconds)is not int or not 10<=seconds<=300:raise ValueError('Invalid measurement duration')
    # A fixed even input count across arms. Actual marker duration is measured.
    count=max(8,2*math.ceil(seconds/(2*(fixture['leg_seconds']+1))))
    return [fixture['points'][i%2]['pixel']for i in range(count)]


def qualify(fixture,trace,summary,tick_window,expected_legs=None):
    """Tracking alone cannot prove repeated movement or stable population."""
    gaps=[];details={};start,end=tick_window;span=(end-start)%2**32
    if not 0<span<2**31:raise ValueError('Invalid measured World-counter window')
    measured=[r for r in trace['rows']if (r['tick']-start)%2**32<=span]
    if {r['slot']for r in measured if r['kind']=='plan'}!=set(fixture['actors']):gaps.append('Measured plan cohort differs from fixture')
    if not trace['completed']or trace['capped']:gaps.append('Incomplete or capped movement trace')
    if summary['population_unavailable']or summary['minimum_population']!=fixture['population']or summary['maximum_population']!=fixture['population']:gaps.append('Population was not sampled at the fixed fixture size')
    if summary['tracked_cohort_samples'][str(len(fixture['actors']))]<100 or summary['tracked_tick_fraction']<.25:gaps.append('Insufficient sustained cohort tracking')
    for slot in fixture['actors']:
        rows=[r for r in measured if r['slot']==slot]
        plans=[r for r in rows if r['kind']=='plan'];samples=[r for r in rows if r['kind']=='sample']
        goals=[p['goals'][str(slot)]for p in fixture['points']]
        counts=[sum(r['original_goal']==goal for r in plans)for goal in goals]
        positions={tuple(r['fine_position'])for r in samples}
        details[str(slot)]=dict(endpoint_plans=counts,distinct_fine_positions=len(positions),moved_samples=sum(r['outcome']=='moved'for r in samples),arrived_samples=sum(r['outcome']=='arrived'for r in samples))
        if min(counts)<3:gaps.append(f'Actor{slot}: repeated original commands at both endpoints not observed')
        if expected_legs is not None and counts!=[expected_legs//2]*2:gaps.append(f'Actor{slot}: move command count differs from controller')
        if any(r['original_goal']not in goals for r in plans):gaps.append(f'Actor{slot}: original goal differs from calibration')
        if any(r['outcome']not in ('unchanged','spread')for r in plans):gaps.append(f'Actor{slot}: allocation refused in the movement fixture')
        if len({(r['session'],r['generation'],r['owner'])for r in rows})!=1:gaps.append(f'Actor{slot}: lifetime/owner changed')
        if len(positions)<4 or details[str(slot)]['moved_samples']<4:gaps.append(f'Actor{slot}: sustained movement not observed')
    return dict(fixture_qualified=not gaps,coverage_gaps=gaps,actors=details,scope='Completed exact original-goal and fine-position observations plus sampled fixed population and active tracking. Open shuttle only; no continuous occupancy, yielding benefit, simultaneous-group or army-scale proof.')
