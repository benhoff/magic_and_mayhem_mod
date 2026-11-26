"""Coarse boundary CPU/wall attribution and within-session observer controls."""
from math import fsum

from navigation_performance import markers,summarize,distribution


def cpu(row):return row[8]+(row[9]<<32)+row[10]+(row[11]<<32)
def clock(row):return row[4]+(row[5]<<32)


def stages(trace,rows,warmup=20):
    bodies=trace.get('version',0)>=3
    expected=[6,7,10,8,11]if bodies else[6,7,8]
    names=['accepted_to_ani','ani_to_queue','queue_call','queue_return_to_pacer','pacer_call','pacer_return_to_accepted']if bodies else['accepted_to_ani','ani_to_queue','queue_to_pacer','pacer_to_accepted']
    points=[i for i,r in enumerate(rows)if r[1]==3];parts={name:dict(cpu=[],wall=[])for name in names};excluded=0;complete=0
    for ia,ib in zip(points,points[1:]):
        a,b=rows[ia],rows[ib]
        if not a[21]&b[21]&16 or (b[2]-a[2])%2**32!=1 or (b[20]-a[20])%2**32!=1:excluded+=1;continue
        selected=[r for r in rows[ia+1:ib]if r[1]in (6,7,8,10,11)]
        if [r[1]for r in selected]!=expected or any(r[21]&48!=48 for r in [a,b,*selected])or any((r[2],r[20])!=(b[2],a[20])for r in selected):excluded+=1;continue
        if warmup:warmup-=1;continue
        chain=[a,*selected,b];complete+=1
        for name,x,y in zip(parts,chain,chain[1:]):
            parts[name]['cpu'].append((cpu(y)-cpu(x))/10000)
            parts[name]['wall'].append((clock(y)-clock(x))*1000/trace['frequency'])
    totals={name:dict(mean_cpu_ms=sum(p['cpu'])/complete if complete else None,wall_ms=distribution(p['wall']))for name,p in parts.items()}
    return dict(complete_updates=complete,excluded_updates=excluded,parts=totals,call_bodies_separated=bodies,
        scope='Disjoint boundary-to-boundary engine-thread CPU and wall spans include observer bookkeeping and all nested original/native work. Version3 queue_call and pacer_call end at the original caller continuation before replaying its MOV; original callee return PCs remain intact. CPU quantization precludes individual-call CPU tail claims. Not exclusive function self time or independent simulation CPU.')


def active_window(trace, population=None, warmup=20):
    """Read one marker pair with continuous v3 call-body sampling."""
    if trace['version'] != 3:
        raise ValueError('Require version3 call-body profile')
    measurement = markers(trace)
    rows = trace['rows']
    start, end = [index for index, row in enumerate(rows) if row[1] == 5]
    toggles = [index for index, row in enumerate(rows) if row[1] == 9]
    window = rows[start:end + 1]
    if len(toggles) != 1 or toggles[0] >= start or any(row[21] & 48 != 48 for row in window):
        raise ValueError('Require one sampling activation before the active marker window')
    if population is not None and any(row[19] != population for row in window):
        raise ValueError('Sampled World population changed in the call-body window')
    partition = stages(trace, window, warmup)
    spans = partition['parts']
    outside_cpu = None
    if partition['complete_updates']:
        outside_cpu = fsum(span['mean_cpu_ms'] for name, span in spans.items() if name != 'pacer_call')
    return dict(measurement=measurement, stages=partition, mean_outside_pacer_cpu_ms=outside_cpu)


def analyze(trace):
    if trace.get('version')not in(2,3):raise ValueError('Require the explicit version2/3 stage profile')
    rows=trace['rows'];points=[i for i,r in enumerate(rows)if r[1]==5]
    if len(points)<4 or len(points)%2:raise ValueError('Require paired repeated-window markers')
    windows=[]
    for ia,ib in zip(points[::2],points[1::2]):
        subset=rows[ia:ib+1];active=bool(subset[0][21]&32)
        if any(bool(r[21]&32)!=active or r[1]==9 for r in subset):raise ValueError('Stage mode changed within a measurement window')
        if any(r[19]!=12 for r in subset if r[21]&16):raise ValueError('Baseline population changed within marker window')
        view=dict(trace,rows=subset);measurement=markers(view)
        summary=summarize(view,min_updates=500,clock_window=measurement['clock_window'])
        if summary['minimum_population']!=12 or summary['maximum_population']!=12:raise ValueError('Baseline fixture population changed')
        windows.append(dict(stages_active=active,measurement=measurement,summary=summary,stages=stages(trace,subset)if active else None))
    if [w['stages_active']for w in windows]!=[False,True,True,False]:raise ValueError('Require off/on/on/off recording controls')
    controls=[w['measurement']for w in windows if not w['stages_active']]
    hz=[c['advancing_hz']for c in controls];cpus=[c['engine_thread_cpu_ms_per_update']for c in controls]
    stable=max(hz)/min(hz)<=1.02 and max(cpus)-min(cpus)<=.5
    active=[w for w in windows if w['stages_active']]
    overhead=dict(cadence_pass=min(w['measurement']['advancing_hz']for w in active)>=max(hz)/1.02,cpu_pass=max(w['measurement']['engine_thread_cpu_ms_per_update']for w in active)<=min(cpus)+.5)
    qualified=stable and all(overhead.values())and all(w['stages']['complete_updates']>=100 for w in active)
    return dict(windows=windows,controls_consistent=stable,control_cadence_ratio=max(hz)/min(hz),control_cpu_range_ms=max(cpus)-min(cpus),stage_observer_budget=overhead,
        baseline_stable=stable and all(overhead.values())and all(w['measurement']['advancing_hz']>=19 and w['summary']['sufficient_updates']for w in windows),
        source_attribution_qualified=qualified,
        body_attribution_qualified=trace['version']==3 and qualified and all(w['stages']['excluded_updates']==0 for w in active),
        performance_pass=False,large_scale_verified=False,
        scope='Same-process repeated saved-input baseline observation. Controls retain installed inactive call thunks and the common navigation timer; not uninstrumented cost. No causal engine fix, exclusive function profile, statistical confidence or scale promotion.')
