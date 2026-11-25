"""Scenario discovery for physical native RTS capture; never simulation writes.

Streaming prefixes guide input only. They cannot validate a completed capture,
establish actor lifetimes or provide terrain/reach/approach verdicts.
"""
import struct
from combat_trace import decode, observed_identity, point, signed

CONTEXT_HEADER = struct.pack('<16I',0x434d4e4d,0x31305843,1,128,0x40209ca7,512,*([0]*10))

def fnv(data):
    value=2166136261
    for byte in data:value=((value^byte)*16777619)&0xffffffff
    return value

def discovery(frame_data,context_data,*,complete=False):
    frames=decode(frame_data,complete=complete)
    if context_data[:64]!=CONTEXT_HEADER or len(context_data)>64+513*128:
        raise ValueError('Invalid combat context envelope')
    records=[];closed=False
    usable=64+(len(context_data)-64)//128*128
    for offset in range(64,usable,128):
        r=struct.unpack_from('<32I',context_data,offset)
        if r[0]==0xffffffff:
            if offset+128!=len(context_data) or r[1]!=len(records) or r[3] not in (1,2) or any(r[4:]):
                raise ValueError('Invalid combat context completion')
            if (r[3]==1)!=(len(records)==512) or records and r[2]!=records[-1]['epoch']:
                raise ValueError('Combat context completion identity differs')
            closed=True;break
        if (r[0]!=len(records)+1 or not r[1] or r[3]>=8 or not r[12] or r[13]>256
                or r[14]&~255 or r[15]!=1 or r[30] or fnv(context_data[offset:offset+124])!=r[31]):
            raise ValueError('Invalid combat context record')
        if records and (r[1]<records[-1]['epoch'] or r[12]!=records[-1]['thread']):
            raise ValueError('Combat context owner/epoch changed')
        selected=[slot for slot in range(256) if r[4+slot//32]&(1<<(slot%32))]
        records.append(dict(sequence=r[0],epoch=r[1],tick=r[2],owner=r[3],selected=selected,
                            thread=r[12],actor_count=r[13],hostile_owners=[i for i in range(8) if r[14]&(1<<i)],
                            cursor=tuple(map(signed,r[16:18])),ground=tuple(map(signed,r[18:21])),
                            viewport=tuple(map(signed,r[21:25])),camera=tuple(map(signed,r[25:29])),mode=r[29]))
    if complete and (not closed or len(records)!=len(frames['frames'])):
        raise ValueError('Incomplete/mismatched combat context')
    snapshots=[]
    for f,c in zip(frames['frames'],records):
        if ((f['sequence'],f['epoch'],f['tick'],f['thread'],len(f['actors']))!=
                (c['sequence'],c['epoch'],c['tick'],c['thread'],c['actor_count'])
                or any(slot not in f['actors'] for slot in c['selected'])):
            raise ValueError('Discovery/context snapshot identity differs')
        snapshots.append(dict(f,context=c))
    return dict(complete=bool(closed and frames['complete']),snapshots=snapshots)

def distance(a,b,dimensions):
    def delta(k):
        d=abs(a[k]-b[k]);return min(d,dimensions[0 if k=='x' else 1]-d)
    return delta('x')**2+delta('y')**2+4*(a['z']-b['z'])**2

def ground_large(actor):
    return (actor['health']>0 and actor['width']==2 and 1<=actor['height']<=5
            and actor['type'] not in (0,22,27) and actor['behavior']!=14
            # +44 is a movement parameter (ordinary observed profiles include
            # values1 and3), not a Boolean flight flag or legality certificate.
            and not any(actor[key] for key in ('type_3c','object_104','object_723')))

def choose_scenario(snapshots,*,minimum=2,maximum=8):
    if not 2<=minimum<=maximum<=32:raise ValueError('Invalid capture cohort bound')
    if len(snapshots)<3:raise ValueError('Need three coherent discovery samples')
    recent=snapshots[-3:];current=recent[-1];owner=current['context']['owner']
    if any(f['epoch']!=current['epoch'] or f['context']['owner']!=owner for f in recent):
        raise ValueError('Discovery session/owner changed')
    actors=current['actors'];groups={}
    for actor in actors.values():
        if actor['owner']==owner and ground_large(actor):groups.setdefault(actor['type'],[]).append(actor)
    candidates=[]
    for group in groups.values():
        # Ctrl+T selects the whole admitted type; never silently trim that group.
        if not minimum<=len(group)<=maximum:continue
        all_type=[a for a in actors.values() if a['owner']==owner and a['health']>0 and a['type']==group[0]['type']]
        if len(all_type)!=len(group):continue
        for enemy in actors.values():
            if enemy['owner'] not in current['context']['hostile_owners'] or enemy['owner']==owner or enemy['health']<=0:
                continue
            if not 1<=enemy['width']<=2 or not 1<=enemy['height']<=5:continue
            if not all((old:=f['actors'].get(enemy['slot'])) and observed_identity(old)==observed_identity(enemy)
                       and point(old)==point(enemy) and point(old,'fine_')==point(enemy,'fine_') and not old['motion'] for f in recent):
                continue
            if not all((old:=f['actors'].get(a['slot'])) and observed_identity(old)==observed_identity(a)
                       and old['health']>0 for f in recent for a in group):continue
            focus=min(group,key=lambda a:(distance(a,enemy,current['dimensions']),a['slot']))
            score=distance(focus,enemy,current['dimensions'])
            candidates.append((score,-len(group),enemy['slot'],focus['type'],group,enemy,focus['slot']))
    if not candidates:raise ValueError('No stable hostile target and supported large-unit type cohort')
    _,_,_,actor_type,group,target,focus=min(candidates,key=lambda entry:entry[:4])
    return dict(owner=owner,epoch=current['epoch'],type=actor_type,slots=sorted(a['slot'] for a in group),
                target=target['slot'],target_identity=observed_identity(target),target_position=point(target),
                dimensions=current['dimensions'],focus_slot=focus,initially_stationary_samples=3)

def selected_group(snapshot,scenario):
    context=snapshot['context']
    if snapshot['epoch']!=scenario['epoch'] or context['owner']!=scenario['owner']:
        raise ValueError('Capture session/owner changed')
    selected=context['selected']
    if selected!=scenario['slots']:return False
    return all((a:=snapshot['actors'].get(slot)) and a['owner']==scenario['owner']
               and a['type']==scenario['type'] and ground_large(a) for slot in selected)

def captured_case(trace,scenario):
    if not trace.get('complete') or not trace.get('footer'):raise ValueError('Complete attack trace required')
    counts=dict(cohort_frames=0,stationary_target_frames=0,maximum_attackers=0)
    last_target=None
    for frame in trace['frames']:
        target=frame['actors'].get(scenario['target'])
        if not target or tuple(scenario['target_identity'])!=observed_identity(target):continue
        attackers=[a for slot in scenario['slots'] if (a:=frame['actors'].get(slot)) and ground_large(a)
                   and a['owner']==scenario['owner'] and a['type']==scenario['type']
                   and a['behavior']==3 and a['target']==target['slot'] and a['target_relation']==0]
        counts['maximum_attackers']=max(counts['maximum_attackers'],len(attackers))
        if len(attackers)>=2:
            counts['cohort_frames']+=1
            if last_target and not target['motion'] and point(target)==point(last_target) and point(target,'fine_')==point(last_target,'fine_'):
                counts['stationary_target_frames']+=1
        last_target=target
    counts['qualified']=counts['cohort_frames']>=10 and counts['stationary_target_frames']>=10
    counts['identity_limit']='Observed slot/profile continuity only; no authoritative lifetime/order serial'
    return counts
