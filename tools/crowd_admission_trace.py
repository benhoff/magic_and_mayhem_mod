#!/usr/bin/env python3
"""Bounded input admission diagnostics; partial reads grant no completed proof."""
from collections import Counter
import struct
STAGES={1:'input_modifiers',2:'world_thread',3:'picking_class',4:'pointer_viewport',
        5:'actor_snapshot',6:'map',7:'command_buffer',8:'actor_profile',9:'cohort_size',
        10:'begin_admitted',11:'append_refused',12:'plan_invalid',13:'plan_published'}

def inspect(data,complete=True):
    if len(data)<16 or data[:8]!=b'MNMCADM1':
        raise ValueError('Invalid admission trace header')
    version,size=struct.unpack_from('<II',data,8)
    if (version,size) not in ((1,64),(2,128)):raise ValueError('Invalid admission trace version')
    end=len(data);finished=False
    if end>=32 and data[-16:-8]==b'MNMEND01':
        _,count,reserved=struct.unpack_from('<8sII',data,end-16);end-=16
        if reserved or count*size!=end-16:raise ValueError('Invalid admission footer')
        finished=True
    if complete and not finished:raise ValueError('Unfinished admission trace')
    if (end-16)%size or end>16+64*size:raise ValueError('Partial or excessive admission rows')
    rows=[];stages=Counter()
    for i,r in enumerate(struct.iter_unpack('<16I' if version==1 else '<32I',data[16:end]),1):
        if r[0]!=i or r[1]not in STAGES or r[11]>32 or (r[12]!=0xffffffff and r[12]>=256):
            raise ValueError('Invalid admission row')
        stages[STAGES[r[1]]]+=1
        rows.append(dict(stage=STAGES[r[1]],tick=r[2],mask=r[3],dimensions=list(r[4:7]),
            layer_limit=r[7],plane=r[8],picking=r[9],input_mode=r[10],cohort_count=r[11],
            slot=r[12],profile_3c=r[13],profile_44=r[14],height=r[15]))
        if version==2:
            if any(r[30:]) or (r[1]!=12 and any(r[16:])):raise ValueError('Reserved admission detail fields')
            if r[1]==12 and r[12]!=0xffffffff:
                rows[-1]['rejected_actor']=dict(anchor=list(r[16:19]),position=list(r[19:22]),
                    raw_goal=list(r[22:25]),width=r[25],height=r[26],generation=r[27],session=r[28],order=r[29])
            elif any(r[16:]):raise ValueError('Admission details without an actor')
    return dict(version=version,completed=finished,stages=dict(stages),rows=rows,gameplay_benefit_claim=False)
