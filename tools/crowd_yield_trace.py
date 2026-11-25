#!/usr/bin/env python3
"""Strict completed idle-yield trace decoder. An append is not movement proof."""
from collections import Counter
import struct


def inspect(data):
    if len(data)<32 or data[:8]!=b'MNMYELD1':
        raise ValueError('Invalid or unfinished idle yield trace')
    version,size=struct.unpack_from('<II',data,8)
    if version not in (1,2) or size!=128:raise ValueError('Invalid idle yield trace version')
    magic,count,reserved=struct.unpack_from('<8sII',data,len(data)-16)
    if magic!=b'MNMEND01' or reserved or count>64 or len(data)!=32+count*128:
        raise ValueError('Invalid or unfinished idle yield footer')
    events=Counter();rows=[];names={1:'appended',2:'publication_failed',3:'no_space'}
    for i,row in enumerate(struct.iter_unpack('<32I',data[16:-16]),1):
        if (row[0]!=i or row[1]not in names or not row[3] or not row[4] or
            row[5]>=256 or row[6]>=256 or row[5]==row[6] or not row[7] or
            not 1<=row[9]<=2 or row[16]>24 or row[17]>=80 or row[18]not in(1,2)or
            not 1<=row[19]<=5 or any(row[23 if version==1 else 24:])):
            raise ValueError('Invalid idle yield row identity or bounds')
        events[names[row[1]]]+=1
        rows.append(dict(event=names[row[1]],tick=row[2],session=row[3],order=row[4],
            mover=row[5],blocker=row[6],generation=row[7],intent=row[8],attempts=row[9],
            previous=list(row[10:13]),goal=list(row[13:16]),probes=row[16],owner=row[17],
            width=row[18],height=row[19],fine=list(row[20:23])))
        if version==2:rows[-1]['clock_ms']=row[23]
    return dict(version=version,events=dict(events),rows=rows,movement_completion_claim=False)
