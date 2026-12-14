"""Strict paired original CALL-site decisions; no gameplay policy or timing claim."""
import hashlib
import struct
from combat_trace import decode,FIELDS,SIGNED,signed,observed_identity
HEADER=struct.pack('<16I',0x434d4e4d,0x31305244,1,128,16384,1024,0x40209ca7,0x51a038,0x51a3fb,0x5128a0,0x50ab30,0x51a03d,0x51a400,0x51a042,0x51a571,0)
MAX_BYTES=128+16384*512


def checksum(words):
    digest=2166136261
    for byte in struct.pack('<127I',*words[:127]):digest=((digest^byte)*16777619)&0xffffffff
    return digest


def decode_decisions(data,trace_data):
    trace=decode(trace_data)
    if len(data)>MAX_BYTES or data[:64]!=HEADER:raise ValueError('Decision header/bound')
    packets={};at=64
    for frame in trace['frames']:
        h=struct.unpack_from('<16I',trace_data,at);packets[h[1]]=h;at+=h[15]*4
    offset=64;sequence=0;world=0;events=[];world_events=[];world_key=None;stack=[];pairs={};largest_pair=0;last_tick=None;covered_posts=[]
    while offset+64<=len(data):
        tag=struct.unpack_from('<I',data,offset)[0]
        if tag==3:
            f=struct.unpack_from('<16I',data,offset)
            if (offset+64!=len(data) or f[1]!=sequence or f[2]!=world or f[3]!=trace['footer']['reason']
                    or any(f[4:8]) or any(f[9:]) or world_key is not None or stack):raise ValueError('Failed/incomplete decision footer')
            return dict(events=events,worlds=world,covered_post_sequences=covered_posts,unobserved_post_sequences=[n for n in range(2,len(trace['frames'])+1)if n not in covered_posts],footer=dict(reason=f[3],skipped=f[8]),trace=trace,sha256=hashlib.sha256(data).hexdigest())
        if offset+512>len(data) or sequence>=16384:raise ValueError('Decision record truncation/bound')
        r=struct.unpack_from('<128I',data,offset);offset+=512;sequence+=1
        if r[0]not in(1,2) or r[1]!=sequence or checksum(r)!=r[127] or not r[2]or r[2]>1024 or r[31]!=1:raise ValueError('Decision record identity/checksum')
        if r[15]not in packets or r[14]>=8 or not 1<=r[13]<=256:raise ValueError('Decision prior frame/owner')
        prior=packets[r[15]]
        if (r[9],r[10],r[11],r[12],r[13],*r[25:28])!=(prior[5],prior[2],prior[6],prior[7],prior[8],*prior[10:13]) or r[3]<prior[3]:raise ValueError('Decision prior snapshot binding')
        key=(r[2],r[3],r[9],r[10],r[11],r[12],r[13],r[14],r[15],*r[25:28])
        if world_key is None:
            if r[2]!=world+1:raise ValueError('Decision World sequence')
            world_key=key;last_tick=r[3]
        if key!=world_key or r[4]<last_tick:raise ValueError('Decision World/thread/tick discontinuity')
        last_tick=r[4]
        if r[0]==2:
            if stack or r[6]!=len(world_events) or any(r[7:9]) or any(r[16:25]) or any(r[28:31]) or any(r[32:127]):raise ValueError('Decision World end')
            if r[5]:
                if r[5]!=r[15]+1 or r[5]not in packets:raise ValueError('Decision post frame sequence')
                if r[5]in covered_posts:raise ValueError('Decision duplicate post frame')
                covered_posts.append(r[5])
                post=packets[r[5]]
                if (r[4],r[9],r[10],r[11],r[12],r[13],*r[25:28])!=(post[3],post[5],post[2],post[6],post[7],post[8],*post[10:13]):raise ValueError('Decision post snapshot binding')
            for event in world_events:event['post_sequence']=r[5]
            events.extend(world_events);world_events=[];world=r[2];world_key=None;continue
        kind=r[5]
        if kind not in(1,2,3,4) or r[8]!=(0x51a038 if kind<=2 else 0x51a3fb) or r[17]>=r[13] or r[16]!=r[11]+r[17]*0xe4b or r[18]>=r[13]:raise ValueError('Decision site/actor')
        actor={k:signed(v)if k in SIGNED else v for k,v in zip(FIELDS,r[32:96])}
        if actor['slot']!=r[17] or not actor['active'] or not actor['profile'] or actor['next_valid']!=int(0<actor['route_count']<=16 and actor['route_cursor']<actor['route_count']):raise ValueError('Decision actor row')
        if r[28:31]!=r[96:99] or r[112]not in(0,1):raise ValueError('Decision context projection')
        event=dict(sequence=r[1],world=r[2],before_tick=r[3],tick=r[4],kind=kind,pair=r[6],parent=r[7],site=r[8],epoch=r[10],slot=r[17],target=r[18],result=r[19],arguments=[signed(v) for v in r[20:23]]+list(r[23:25]),actor=actor,
                   shared=dict(active=r[96],global_budget=signed(r[97]),request_budget=signed(r[98]),destination=[signed(v)for v in r[99:102]],mode=r[102],origin=[signed(v)for v in r[104:107]]),
                   marker=r[108],block_722=r[109],marker_69c=r[110],target_visible=bool(r[111]),target_state=dict(valid=bool(r[112]),type=r[113],owner=r[114],health=signed(r[115]),position=[signed(v)for v in r[116:119]],profile=r[119],motion=r[120],command_mode=r[121]),region_pending=r[124],scratch_route_count=r[125],use_regions=r[126])
        if kind in(1,3):
            if not r[6]or r[6]<=largest_pair or r[6]in pairs or len(stack)>=16 or r[19]:raise ValueError('Decision call entry/order')
            largest_pair=r[6];stack.append(event);pairs[r[6]]=[event]
            if actor['type']!=17 or actor['owner']!=r[14] or actor['behavior']!=3 or actor['health']<=0 or not r[112]or signed(r[115])<=0 or r[114]>=8 or not r[119]or r[114]==r[14]:raise ValueError('Decision scoped entry')
            if actor['target']!=r[18]:raise ValueError('Decision entry target binding')
            if kind==1 and (r[7]or r[23]not in(0,1)or r[24]!=1):raise ValueError('Decision request arguments')
            if kind==3 and r[7]:
                parent=pairs.get(r[7])
                if not parent or len(parent)!=2 or parent[0]['kind']!=1 or parent[0]['world']!=r[2]or parent[0]['slot']!=r[17]:raise ValueError('Decision reset parent')
        else:
            if not stack:raise ValueError('Decision unmatched return')
            entry=stack.pop()
            if (entry['pair'],entry['kind']+1,entry['slot'],entry['target'],entry['parent'])!=(r[6],kind,r[17],r[18],r[7])or observed_identity(entry['actor'])!=observed_identity(actor)or entry['arguments']!=event['arguments']:raise ValueError('Decision return binding')
            if kind==2 and r[19]not in(0,1,2):raise ValueError('Decision unknown request result')
            pairs[r[6]].append(event)
        world_events.append(event)
    raise ValueError('Decision missing complete footer')


def analyze_decisions(decoded):
    events=decoded['events'];pairs={}
    for e in events:pairs.setdefault(e['pair'],[]).append(e)
    witnesses=[];outcomes={str(k):0 for k in(0,1,2)}
    for pair in pairs.values():
        if pair[0]['kind']==1:outcomes[str(pair[1]['result'])]+=1
        if pair[0]['kind']!=3 or not pair[0]['parent']:continue
        reset_before,reset_after=pair;request=pairs[reset_before['parent']];before,after=request
        if after['result']!=0 or not reset_after['post_sequence']:continue
        # The guarded original branch goes directly from result!=1/2 to this
        # reset site. Require adjacent observation records and exact identities.
        if after['sequence']+1!=reset_before['sequence']or before['target']!=reset_after['target']or observed_identity(before['actor'])!=observed_identity(reset_after['actor']):continue
        if any(not e['target_state']['valid']or e['target_state']['health']<=0 for e in(before,after,reset_before,reset_after)):continue
        target_signatures={(e['target_state']['type'],e['target_state']['owner'],e['target_state']['profile'])for e in(before,after,reset_before,reset_after)}
        if len(target_signatures)!=1 or any(e['actor']['target']!=before['target']for e in(before,after,reset_before,reset_after)):continue
        post=decoded['trace']['frames'][reset_after['post_sequence']-1];actor=post['actors'].get(reset_after['slot'])
        if not actor or observed_identity(actor)!=observed_identity(before['actor']):continue
        post_target=post['actors'].get(before['target']);post_target_alive=bool(post_target and post_target['health']>0)
        witnesses.append(dict(slot=before['slot'],target=before['target'],world=before['world'],post_sequence=reset_after['post_sequence'],requested=before['arguments'],request_result=0,
                              request_before=before,request_after=after,reset_before=reset_before,reset_after=reset_after,post_actor=actor,
                              observed_idle=reset_after['actor']['behavior']==1 and actor['behavior']==1,post_target_alive=post_target_alive,
                              failure_reason='unproven: return0 and request budgets/counts do not identify the lower search rejection or temporary contention'))
    return dict(request_outcomes=outcomes,reset_calls=sum(p[0]['kind']==3 for p in pairs.values()),failed_request_reset_witnesses=witnesses,
                limitations=['CALL-site forwarding and its exact observed return/reset sequence are bounded evidence, not whole-engine equivalence.','No authoritative lifetime/order identity beyond the synchronous pointer/profile invocation.','No temporary-blockage diagnosis, route-search cause, retry policy, timing or movement improvement is inferred.'])
