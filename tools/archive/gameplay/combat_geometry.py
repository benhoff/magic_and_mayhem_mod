"""Paired frozen geometry admission. No live writes or lifetime/order inference."""
import hashlib
import struct
from combat_trace import decode, observed_identity, point

HEADER=struct.pack('<16I',0x434d4e4d,0x31304d47,1,16,8,12,0x164,0x40209ca7,64,32,*([0]*6))
SAMPLES=(1,64,78,79,80,128,256,512)
LIMIT=64*1024*1024


def decode_geometry(data, trace_data):
    trace=decode(trace_data)
    if len(data)>LIMIT or data[:64]!=HEADER:raise ValueError('Geometry header/extent')
    packets={};offset=64
    for frame in trace['frames']:
        h=struct.unpack_from('<16I',trace_data,offset)
        packets[h[1]]=(h,trace_data[offset+64:offset+64+h[9]*256])
        offset+=h[15]*4
    records=[];offset=64;previous=0
    while offset+64<=len(data):
        if struct.unpack_from('<I',data,offset)[0]==3:
            f=struct.unpack_from('<16I',data,offset)
            if (offset+64!=len(data) or f[1]!=len(records) or f[2]>8 or f[2]!=f[1]+f[4]+f[5]
                    or f[2]!=sum(n<=len(trace['frames'])for n in SAMPLES) or f[3]!=trace['footer']['reason'] or any(f[6:])):raise ValueError('Geometry completion/footer')
            return dict(records=records,trace=trace,footer=dict(reason=f[3],attempts=f[2],rejected=f[4],budget_refused=f[5]),sha256=hashlib.sha256(data).hexdigest())
        if offset+128>len(data) or len(records)>=8:raise ValueError('Geometry record count/truncation')
        h=struct.unpack_from('<32I',data,offset)
        if h[0]!=1 or not 144<=h[1]<=32*1024*1024 or offset+h[1]>len(data):raise ValueError('Geometry packet extent')
        if h[2] not in SAMPLES or h[2]<=previous or h[2] not in packets:raise ValueError('Geometry sample sequence')
        old,actors=packets[h[2]]
        if h[3:13]!=(old[2],old[3],old[5],old[6],old[7],old[8],old[9],*old[10:13]):raise ValueError('Geometry trace snapshot binding')
        if (h[13]>=8 or h[14]>=256 or h[15]!=h[10]*h[11] or h[16]>h[12] or not h[17]
                or not 1<=h[18]<=4096 or h[24]!=1 or any(h[25:])):raise ValueError('Geometry map contract')
        expected=(h[11]*4,h[12]*4,h[15]*h[12]*12,h[18]*0x164,h[9]*256)
        if h[19:24]!=expected or 144+sum(expected)!=h[1]:raise ValueError('Geometry block sizes')
        if h[7]+h[21]>0x100000000 or h[17]+h[22]>0x100000000:raise ValueError('Geometry x86 span')
        start=offset+128
        rows=struct.unpack_from('<'+str(h[11])+'I',data,start);start+=h[19]
        layers=struct.unpack_from('<'+str(h[12])+'I',data,start);start+=h[20]
        if rows!=tuple(i*h[10] for i in range(h[11])) or layers!=tuple(i*h[15] for i in range(h[12])):raise ValueError('Geometry canonical table layout')
        cells=memoryview(data)[start:start+h[21]];start+=h[21]+h[22]
        if any(struct.unpack_from('<H',cells,i)[0]>=h[18] for i in range(0,len(cells),12)):raise ValueError('Geometry terrain reference')
        if data[start:start+h[23]]!=actors:raise ValueError('Geometry actor projections differ from paired combat trace')
        end=offset+h[1]-16;digest=2166136261
        for byte in memoryview(data)[offset:end]:digest=((digest^byte)*16777619)&0xffffffff
        if struct.unpack_from('<4I',data,end)!=(2,h[2],h[1],digest):raise ValueError('Geometry checksum/trailer')
        records.append(dict(sequence=h[2],epoch=h[3],tick=h[4],owner=h[13],hostile=h[14],offset=offset,bytes=h[1],terrain_records=h[18]))
        previous=h[2];offset+=h[1]
    raise ValueError('Geometry missing complete footer')


def ground(actor):
    return (actor['width'] in (1,2) and 1<=actor['height']<=5 and not any(actor[k] for k in ('type_3c','object_104','object_723','form'))
            and actor['type_44']<=3 and actor['type']!=22)


def replay_cases(paired):
    admitted=[];refused=[];frames=paired['trace']['frames']
    for record in paired['records']:
        f=frames[record['sequence']-1]
        targets=sorted({a['target'] for a in f['actors'].values() if a['owner']==record['owner'] and a['health']>0 and a['behavior']==3 and a['target_relation']==0})
        for slot in targets:
            target=f['actors'].get(slot);previous=frames[record['sequence']-2] if record['sequence']>1 else None
            old=previous['actors'].get(slot) if previous else None
            reason=None
            if not target or target['health']<=0 or target['owner']>=8 or target['owner']==record['owner'] or not(record['hostile']&(1<<target['owner'])):reason='hostile_target_unavailable'
            elif not ground(target):reason='unsupported_target_profile'
            elif target['motion'] or target['command_mode']:reason='target_movement_active'
            elif (not old or old['health']<=0 or old['motion'] or old['command_mode'] or previous['epoch']!=f['epoch'] or observed_identity(old)!=observed_identity(target)
                  or point(old)!=point(target) or point(old,'fine_')!=point(target,'fine_')):reason='stationary_continuity_unproven'
            if reason:refused.append(dict(sequence=f['sequence'],target=slot,reason=reason))
            else:admitted.append((f['sequence'],slot))
    return admitted,refused


def attack_exits(trace,owner):
    """Transition windows are evidence of state changes, never causal reasons."""
    windows=[];frames=trace['frames']
    for index,(before,after) in enumerate(zip(frames,frames[1:]),1):
        if before['epoch']!=after['epoch']:continue
        for slot,a in after['actors'].items():
            old=before['actors'].get(slot)
            if (a['owner']!=owner or not old or observed_identity(old)!=observed_identity(a) or a['health']<=0 or old['health']<=0
                    or old['behavior']!=3 or a['behavior']==3):continue
            keys=('behavior','pending','action','target','health','motion','command_mode','cooldown','route_count','route_cursor','route_phase','route_mode','renewal','route_changed','counter_0','counter_1','counter_2','block_71c','block_71d','queued_flag','follow')
            samples=[]
            for f in frames[max(0,index-2):min(len(frames),index+3)]:
                row=f['actors'].get(slot)
                if row:samples.append(dict(sequence=f['sequence'],position=point(row),values={k:row[k] for k in keys}))
            windows.append(dict(slot=slot,sequence=after['sequence'],same_target=old['target']==a['target'],samples=samples,cause='unproven; handler/control-flow decisions were not captured'))
    return windows
