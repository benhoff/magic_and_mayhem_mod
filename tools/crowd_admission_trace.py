#!/usr/bin/env python3
"""Bounded input admission diagnostics; partial reads grant no completed proof."""
from collections import Counter
import struct
STAGES={1:'input_modifiers',2:'world_thread',3:'picking_class',4:'pointer_viewport',
        5:'actor_snapshot',6:'map',7:'command_buffer',8:'actor_profile',9:'cohort_size',
        10:'begin_admitted',11:'append_refused',12:'plan_invalid',13:'plan_published'}

def inspect(data,complete=True):
    if len(data)<16 or data[:16]!=struct.pack('<8sII',b'MNMCADM1',1,64):
        raise ValueError('Invalid admission trace header')
    end=len(data);finished=False
    if end>=32 and data[-16:-8]==b'MNMEND01':
        _,count,reserved=struct.unpack_from('<8sII',data,end-16);end-=16
        if reserved or count*64!=end-16:raise ValueError('Invalid admission footer')
        finished=True
    if complete and not finished:raise ValueError('Unfinished admission trace')
    if (end-16)%64 or end>16+64*64:raise ValueError('Partial or excessive admission rows')
    rows=[];stages=Counter()
    for i,r in enumerate(struct.iter_unpack('<16I',data[16:end]),1):
        if r[0]!=i or r[1]not in STAGES or r[11]>32 or (r[12]!=0xffffffff and r[12]>=256):
            raise ValueError('Invalid admission row')
        stages[STAGES[r[1]]]+=1
        rows.append(dict(stage=STAGES[r[1]],tick=r[2],mask=r[3],dimensions=list(r[4:7]),
            layer_limit=r[7],plane=r[8],picking=r[9],input_mode=r[10],cohort_count=r[11],
            slot=r[12],profile_3c=r[13],profile_44=r[14],height=r[15]))
    return dict(completed=finished,stages=dict(stages),rows=rows,gameplay_benefit_claim=False)
