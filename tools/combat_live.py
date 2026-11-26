"""Strict completed MNMLIV01/MNMCLW01 observation admission; never sends orders."""
import hashlib
import json
import struct
from combat_trace import FIELDS, SIGNED, signed

MAX_EVENTS=128+8192*512
MAX_WORLDS=128+64*1024*1024


def fnv(data):
    h=2166136261
    for b in data:h=((h^b)*16777619)&0xffffffff
    return h


def words(data):return struct.unpack('<'+str(len(data)//4)+'I',data)


def decode_live(data,world_data):
    if not 128<=len(data)<=MAX_EVENTS or not 128<=len(world_data)<=MAX_WORLDS:raise ValueError('Live file bounds')
    h=words(data[:64]);slot=h[5]
    if h!=(0x4c4d4e4d,0x31305649,1,128,8192,slot,0x40209ca7,0,0,0,0,0,0,0,0,0)or slot>=256:raise ValueError('Live header')
    if words(world_data[:64])!=(0x434d4e4d,0x3130574c,1,16,16,32*1024*1024,0x40209ca7,slot,64*1024*1024,0,0,0,0,0,0,0):raise ValueError('Live world header')
    footer=words(data[-64:])
    if footer[0]!=3 or footer[3]not in(1,2)or any(footer[4:8])or any(footer[10:])or footer[8]>16 or footer[9]>64*1024*1024 or (len(data)-128)%512:raise ValueError('Live failed/incomplete footer')
    records=[];thread=None;epoch=0;world=0;serial=0;generations={};order_by_actor={};inputs=0
    for at in range(64,len(data)-64,512):
        raw=data[at:at+512];r=words(raw)
        if r[0]!=1 or r[1]!=len(records)+1 or r[4]not in(1,2,3,4,5,6,8)or r[5]>=256 or not r[6]or not r[7]or not r[8]or not r[10]or not r[21]or fnv(raw[:-4])!=r[127]:raise ValueError('Live record identity/checksum')
        if any(r[30:32])or r[115]or any(r[120:127])or r[12]>3 or r[113]>1 or r[119]>3:raise ValueError('Live reserved fields')
        if thread is None:thread=r[10]
        if r[10]!=thread or r[7]<epoch or r[7]>epoch+1:raise ValueError('Live thread/epoch continuity')
        if r[7]!=epoch:generations={};order_by_actor={};epoch=r[7]
        if r[6]<generations.get(r[5],0)or r[11]<order_by_actor.get(r[5],0):raise ValueError('Live lifetime/order regressed')
        generations[r[5]]=r[6];order_by_actor[r[5]]=r[11]
        if r[12]==1:
            if not 1<=r[13]<=256 or not r[14]or not r[11]:raise ValueError('Live attack identity')
        elif r[13]or r[14]:raise ValueError('Live nonattack target')
        if r[4]in(4,5,6):
            expected={4:1,5:2,6:3}[r[4]]
            if r[11]!=serial+1 or r[12]!=expected:raise ValueError('Live committed order serial/kind')
            serial=r[11]
        elif r[11]>serial:raise ValueError('Live order lacks commit witness')
        if r[4]in(2,8)and(r[12]or r[15]):raise ValueError('Live lifecycle cancellation')
        if r[4]==3 and not r[15]:raise ValueError('Live submission lacks pending fence')
        if r[4]==1:
            if r[5]!=slot or r[2]!=world+1 or r[19]!=r[2]or r[114]>512 or any(r[117:120]):raise ValueError('Live frame sequence')
            world=r[2]
        elif r[2]!=world or any(r[96:117]):raise ValueError('Live event/frame separation')
        if r[4]!=3 and any(r[117:120]):raise ValueError('Live producer metadata on non-submission')
        actor={k:signed(v)if k in SIGNED else v for k,v in zip(FIELDS,r[32:96])}
        if r[113]:
            if r[4]!=1 or r[12]!=1 or r[15]or r[20]!=r[23]or r[23]>=8 or r[116]or r[96]!=r[13]-1 or r[96]==slot or not r[99]or signed(r[100])<=0:raise ValueError('Live eligible order/target')
            if actor['slot']!=slot or actor['type']!=17 or actor['owner']!=r[23]or not actor['active']or actor['health']<=0 or actor['behavior']not in(1,3)or actor['profile']!=r[29]:raise ValueError('Live eligible actor')
            if r[98]>=8 or r[98]==r[23]or not 1<=r[101]<=2 or not 1<=r[102]<=5 or r[109]or r[110]or not r[111]:raise ValueError('Live eligible target profile')
            # Keep strict unsupported-motion/form admission in the consumer too.
            if any(r[i]for i in(66,67,82,85,86,87))or r[84]>3:raise ValueError('Live unsupported actor motion/form')
        elif any(r[96:114])or r[116]:raise ValueError('Live ineligible snapshot payload')
        if r[112]:
            inputs+=1
            if r[112]!=inputs:raise ValueError('Live world input sequence')
        records.append(dict(sequence=r[1],world=r[2],tick=r[3],kind=r[4],slot=r[5],generation=r[6],epoch=r[7],rts_session=r[8],reset=r[9],order=r[11],intent=r[12],target=r[13]-1 if r[13]else None,target_generation=r[14],pending=r[15],eligible=bool(r[113]),world_index=r[112],main_sequence=r[114],actor=actor,target_sample=list(r[96:112]),raw=list(r)))
    if not records or footer[1]!=len(records)or footer[2]!=world or footer[8]!=inputs:raise ValueError('Live completion counts')
    worlds=[];at=64;total=0
    witnesses={e['sequence']:e for e in records if e['world_index']}
    while at<len(world_data)-64:
        if at+64>len(world_data)-64:raise ValueError('Live world prefix truncated')
        q=words(world_data[at:at+64]);size=q[1]
        if q[0]!=1 or not 156<=size<=32*1024*1024 or at+size>len(world_data)-64 or q[11]!=size-64 or any(q[12:])or len(worlds)>=16:raise ValueError('Live world packet bounds')
        body=world_data[at+64:at+size];e=witnesses.get(q[3])
        if not e or e['world_index']!=len(worlds)+1 or not e['eligible']or q[2:9]!=(e['world'],e['sequence'],e['generation'],e['order'],e['target_generation'],e['epoch'],e['world'])or q[9]!=4096 or fnv(body)!=q[10]:raise ValueError('Live world witness/checksum')
        _world(body,e)
        worlds.append(dict(sequence=e['sequence'],offset=at+64,bytes=len(body),sha256=hashlib.sha256(body).hexdigest()))
        at+=size;total+=size
    if at!=len(world_data)-64 or words(world_data[-64:])!=footer or total!=footer[9]or len(worlds)!=inputs:raise ValueError('Live world completion')
    return dict(slot=slot,records=records,worlds=worlds,footer=list(footer),scope='Observed native epochs/reset/activation/committed-order witnesses. No universal original lifetime identity or movement replacement claim.')


def _world(body,e):
    if len(body)<92 or body[:8]!=b'MNMWLD01':raise ValueError('Live frozen world format')
    w=words(body[8:92]);x,y,z=w[1:4];sizes=w[14:]
    if not 4<=x<=256 or not 4<=y<=256 or not 1<=z<=32 or x*y*z>262144 or w[4]!=x*y or w[5]>z or w[6]!=4096:raise ValueError('Live bounded world domain')
    if sizes!=(y*4,z*4,x*y*z*12,sizes[3],0xd07,0x198,0x5c9)or not sizes[3]or sizes[3]%0x164 or sizes[3]//0x164>4096 or 92+sum(sizes)!=len(body):raise ValueError('Live world blocks')
    if words(body[92:92+sizes[0]])!=tuple(i*x for i in range(y))or words(body[92+sizes[0]:92+sizes[0]+sizes[1]])!=tuple(i*x*y for i in range(z)):raise ValueError('Live world canonical layout')
    r=e['raw'];t=e['target_sample']
    if (w[0],w[13])!=(r[21]+r[5]*0xe4b,r[22])or tuple(w[7:11])!=(*t[7:10],1):raise ValueError('Live world map/request binding')
    offset=92+sum(sizes[:4]);obj=body[offset:offset+sizes[4]];profile=body[offset+sizes[4]:offset+sizes[4]+sizes[5]]
    fields=[('slot',0),('active',4),('type',0xa8),('profile',0xac),('owner',0x174),('health',0xe4),('behavior',0x5ec),('x',8),('y',12),('z',16),('fine_z',0x1c)]
    for name,off in fields:
        if words(obj[off:off+4])[0]!=(e['actor'][name]&0xffffffff):raise ValueError('Live world actor projection')
    if words(profile[8:16])!=(e['actor']['width'],e['actor']['height']):raise ValueError('Live world footprint')


def timeline(decoded,world_data,output):
    """Normalize verified inputs for the native consumer; output is temporary.

    Hash every frozen byte plus full source/target/context bindings. A changed
    snapshot always advances the semantic revision. No current-map promise is
    inferred for intervening frames with no frozen world input.
    """
    output.mkdir(parents=True,exist_ok=False);by_seq={w['sequence']:w for w in decoded['worlds']}
    lines=['MNM_COMBAT_SHADOW_1'];environment=0;previous=None;active=False
    for e in decoded['records']:
        if e['sequence']in by_seq:
            w=by_seq[e['sequence']];body=world_data[w['offset']:w['offset']+w['bytes']]
            r=e['raw'];binding=[e['epoch'],e['generation'],e['order'],e['target_generation'],*r[20:30],*r[32:112]]
            fingerprint=hashlib.sha256(body+json.dumps(binding,separators=(',',':')).encode()).hexdigest()
            if fingerprint!=previous or not active:environment+=1
            previous=fingerprint;active=True
            path=(output/('world-'+str(e['world_index'])+'.bin')).resolve();path.write_bytes(body)
            t=e['target_sample'];values=[e['epoch'],environment,e['generation'],e['order'],e['target'],e['target_generation'],*t[7:10],*t[5:7],t[12],4096,0]
            lines.append('S '+str(e['sequence'])+' '+' '.join(map(str,values))+' '+json.dumps(str(path)))
        elif e['kind']==1 or e['kind']in(2,3,4,5,6,8):
            # Every unsampled frame loses its current-world certificate; every
            # lifecycle/order event fences the last certificate conservatively.
            lines.append('C '+str(e['sequence']));active=False
    target=output/'timeline.txt';target.write_text('\n'.join(lines)+'\n');return target
