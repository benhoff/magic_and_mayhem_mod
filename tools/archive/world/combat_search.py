"""Strict lower-search / MNMWLD01 admission; no gameplay or timing policy."""
import hashlib
import struct
from combat_trace import decode,FIELDS,SIGNED,signed
MAX_EVENTS=128+8192*1280
MAX_WORLDS=64*1024*1024+128
SITES={1:0x51a038,2:0x51a03d,3:0x54b800,4:0x54be3f,5:0x513287,6:0x51328c,7:0x512da1,8:0x512ece,9:0x512f1d,10:0x512f61,11:0x54bb95}


def fnv(data):
    h=2166136261
    for b in data:h=((h^b)*16777619)&0xffffffff
    return h


def context_fields(raw):
    if len(raw)!=0x269 or raw[0x20c]not in(0,1):raise ValueError('Search context extent/flag')
    return dict(flag=raw[0x20c],waypoint_count=struct.unpack_from('<I',raw,16)[0],best_heuristic=struct.unpack_from('<i',raw,0x211)[0],best_node=struct.unpack_from('<I',raw,0x215)[0],queue_count=struct.unpack_from('<I',raw,0x22d)[0],best_priority=struct.unpack_from('<i',raw,0x265)[0])


def decode_search(data,world_data,trace_data):
    trace=decode(trace_data)
    if not 128<=len(data)<=MAX_EVENTS or not 128<=len(world_data)<=MAX_WORLDS:raise ValueError('Search file bounds')
    h=struct.unpack_from('<16I',data);slot=h[7]
    if h!=(0x434d4e4d,0x31305253,1,320,8192,2048,0x40209ca7,slot,16,64*1024*1024,0,0,0,0,0,0)or slot>=256:raise ValueError('Search header')
    wh=struct.unpack_from('<16I',world_data)
    if wh!=(0x434d4e4d,0x31305753,1,16,16,32*1024*1024,0x40209ca7,slot,64*1024*1024,0,0,0,0,0,0,0):raise ValueError('Search world header')
    packets={};at=64
    for f in trace['frames']:
        p=struct.unpack_from('<16I',trace_data,at);packets[f['sequence']]=p;at+=p[15]*4
    events=[];outer=None;search=None;coarse=False;world=0;key=None;pending=[];last_serial=0;covered=[];footer=None;at=64;sequence=0
    while at+64<=len(data):
        tag=struct.unpack_from('<I',data,at)[0]
        if tag==3:
            footer=struct.unpack_from('<16I',data,at)
            if at+64!=len(data)or footer[1]!=sequence or footer[2]!=world or footer[3]!=trace['footer']['reason']or any(footer[4:8])or any(footer[9:])or footer[8]<last_serial or key is not None or outer or search or coarse:raise ValueError('Search failed/incomplete footer')
            break
        if at+1280>len(data):raise ValueError('Search truncated record')
        raw=data[at:at+1280];r=struct.unpack('<320I',raw);at+=1280;sequence+=1
        if r[0]not in(1,2)or r[1]!=sequence or sequence>8192 or fnv(raw[:-4])!=r[319]or not 0<r[2]<=2048:raise ValueError('Search record identity/checksum')
        current=(r[2],r[7],r[8],r[11],r[12],r[13],r[14],*r[60:64])
        if key is None:
            if r[2]!=world+1:raise ValueError('Search World sequence')
            key=current
        if current!=key or not r[7]or not r[12]or not r[13]or not 1<=r[14]<=256 or r[63]>=8 or not 4<=r[60]<=256 or not 4<=r[61]<=256 or not 1<=r[62]<=32:raise ValueError('Search World binding')
        if r[8]:
            if r[8]not in packets:raise ValueError('Search prior snapshot missing')
            p=packets[r[8]]
            if (r[7],r[11],r[12],r[13],r[14],*r[60:63])!=(p[5],p[2],p[6],p[7],p[8],*p[10:13])or r[3]<p[3]:raise ValueError('Search prior snapshot identity')
        if tag==2:
            allowed={0,1,2,3,7,8,11,12,13,14,16,17,60,61,62,63,319}
            if any(v for i,v in enumerate(r)if i not in allowed):raise ValueError('Search World reserved fields')
            if covered and r[8]<covered[-1]:raise ValueError('Search World prior regressed')
            if outer or search or coarse or r[17]!=len(pending):raise ValueError('Search unbalanced World')
            post=r[16]
            if post:
                if post!=r[8]+1 or post not in packets or post in covered:raise ValueError('Search post snapshot sequence')
                p=packets[post]
                if (r[3],r[7],r[12],r[13],r[14],*r[60:63])!=(p[3],p[5],p[6],p[7],p[8],*p[10:13]):raise ValueError('Search post snapshot identity')
                if r[8]and r[11]!=p[2]:raise ValueError('Search post epoch')
                covered.append(post)
            for e in pending:e['post_sequence']=post
            events.extend(pending);pending=[];world=r[2];key=None;continue
        kind=r[4]
        if kind not in SITES or r[6]!=SITES[kind]or r[9]!=slot or r[10]!=r[12]+slot*0xe4b or r[15]>=r[14]:raise ValueError('Search event site/actor')
        actor={k:signed(v)if k in SIGNED else v for k,v in zip(FIELDS,r[224:288])}
        if actor['slot']!=slot or actor['type']!=17 or actor['owner']!=r[63]or actor['health']<=0 or not actor['active']or not actor['profile']:raise ValueError('Search supported actor')
        ctx=raw[256:256+0x269];fields=context_fields(ctx)
        e=dict(sequence=r[1],world=r[2],tick=r[3],kind=kind,outer=r[5],site=r[6],thread=r[7],prior=r[8],slot=slot,object=r[10],epoch=r[11],pool=r[12],cells=r[13],capacity=r[14],target=r[15],arguments=list(r[16:22]),call=r[22],context_token=r[23],serial=r[24],context=fields,context_hex=ctx.hex(),actor=actor,registers=list(r[288:296]),all_search_serial=r[296],budget=signed(r[298]),world_index=r[299],checkpoint=list(r[300:304]),dimensions=list(r[60:63]),owner=r[63],result=r[295],shared=list(r[48:60]))
        if kind==1:
            if outer or not r[5]or actor['behavior']!=3 or actor['target']!=r[15]:raise ValueError('Search outer entry')
            outer=e
        elif not outer or r[5]!=outer['outer']or actor['profile']!=outer['actor']['profile']:raise ValueError('Search outer identity')
        elif kind==2:
            if search or coarse or r[295]not in(0,1,2):raise ValueError('Search outer return')
            outer=None
        elif kind==3:
            if search or r[23]!=0x6c4bd0 or r[16]!=r[10]or not r[21]or r[22]<=last_serial or r[24]!=r[22]or r[296]!=r[22]or not r[299]:raise ValueError('Search call entry')
            last_serial=r[22];search=e
        elif kind==11:
            if not search or r[22]!=search['call']or search.get('stop_seen')or r[290]!=0x6c4bd0:raise ValueError('Search termination checkpoint')
            if not fields['flag']:
                if e['budget']>0:raise ValueError('Search budget stop with positive budget')
                e['stop']='budget_exhausted'
            else:e['stop']='queue_empty'if not fields['queue_count']else'target_bound'
            search['stop_seen']=True
        elif kind==4:
            if not search or not search.get('stop_seen')or r[22]!=search['call']or e['arguments']!=search['arguments']:raise ValueError('Search call return')
            search=None
        elif kind==5:
            if coarse or search:raise ValueError('Search coarse nesting')
            coarse=True
        elif kind==6:
            if not coarse:raise ValueError('Search unmatched coarse return')
            coarse=False
        pending.append(e)
    if footer is None:raise ValueError('Search footer missing')
    calls={e['call']:e for e in events if e['kind']==3};worlds=[];at=64;total=0;wf=None
    while at+64<=len(world_data):
        q=struct.unpack_from('<16I',world_data,at)
        if q[0]==3:
            if at+64!=len(world_data)or q[1]!=len(worlds)or q[2]!=total or q[3:]!=footer[3:]:raise ValueError('Search world completion')
            wf=q;break
        if q[0]!=1 or not 156<=q[1]<=32*1024*1024 or at+q[1]>len(world_data)or len(worlds)>=16 or q[14]!=q[1]-64 or q[15]!=1:raise ValueError('Search world record bound')
        body=world_data[at+64:at+q[1]];e=calls.get(q[3])
        if not e or e['world_index']!=len(worlds)+1 or q[2:13]!=(e['world'],e['call'],e['outer'],e['tick'],e['prior'],e['context']['flag'],e['context_token'],e['object'],e['pool'],e['cells'],e['budget']&0xffffffff)or fnv(body)!=q[13]:raise ValueError('Search world call/checksum binding')
        if len(body)<92 or body[:8]!=b'MNMWLD01':raise ValueError('Search world input format')
        w=struct.unpack_from('<21I',body,8);dims=tuple(e['dimensions']);sizes=w[14:]
        if (w[0],*w[1:4],w[6],*w[7:11],w[13])!=(e['object'],*dims,e['budget']&0xffffffff,*e['arguments'][1:5],e['cells'])or w[4]!=dims[0]*dims[1]or w[5]>dims[2]:raise ValueError('Search world arguments')
        expected=(dims[1]*4,dims[2]*4,dims[0]*dims[1]*dims[2]*12,sizes[3],0xd07,0x198,0x5c9)
        if sizes!=expected or not sizes[3]or sizes[3]%0x164 or sizes[3]//0x164>4096 or 92+sum(sizes)!=len(body):raise ValueError('Search world blocks')
        rows=struct.unpack_from('<'+str(dims[1])+'I',body,92);layers=struct.unpack_from('<'+str(dims[2])+'I',body,92+sizes[0])
        if rows!=tuple(i*dims[0]for i in range(dims[1]))or layers!=tuple(i*w[4]for i in range(dims[2])):raise ValueError('Search world canonical layout')
        offset=92+sum(sizes[:4]);obj=body[offset:offset+0xd07];a=e['actor']
        for name,off in [('slot',0),('active',4),('type',0xa8),('profile',0xac),('owner',0x174),('health',0xe4),('behavior',0x5ec),('target',0x64c),('x',8),('y',12),('z',16),('route_count',0x97b),('route_cursor',0x977)]:
            if signed(struct.unpack_from('<I',obj,off)[0])!=a[name]and struct.unpack_from('<I',obj,off)[0]!=a[name]:raise ValueError('Search world actor projection')
        worlds.append(dict(call=e['call'],offset=at+64,bytes=len(body),sha256=hashlib.sha256(body).hexdigest(),header=list(w)))
        total+=q[1];at+=q[1]
    if wf is None or len(worlds)!=len(calls):raise ValueError('Search world missing inputs/footer')
    return dict(events=events,worlds=worlds,covered_post_sequences=covered,unobserved_post_sequences=[n for n in range(1,len(trace['frames'])+1)if n not in covered],footer=list(footer),trace=trace,slot=slot)


def search_cases(decoded):
    groups={}
    for e in decoded['events']:groups.setdefault(e['outer'],[]).append(e)
    out=[]
    for outer,events in groups.items():
        if events[-1]['kind']!=2:raise ValueError('Search outer completion')
        if events[-1]['result']!=0:continue
        searches=[]
        for start in [e for e in events if e['kind']==3]:
            stop=next(e for e in events if e['kind']==11 and e['call']==start['call']);end=next(e for e in events if e['kind']==4 and e['call']==start['call'])
            searches.append(dict(call=start['call'],stop=stop['stop'],budget_before=start['budget'],budget_after=end['budget'],waypoints_after=end['context']['waypoint_count'],initialization=start['context']['flag'],best_node=end['context']['best_node'],queue_count=stop['context']['queue_count']))
        out.append(dict(outer=outer,slot=decoded['slot'],post_sequence=events[-1]['post_sequence'],request=events[0]['arguments'][:5],searches=searches,checkpoints=[dict(kind=e['kind'],result=e['result'],values=e['checkpoint'])for e in events if e['kind']in(6,7,8,9,10)],failure_reason='Original stop classification only; temporary occupancy, static unreachability and alternate approach remain separate questions.'))
    return out
