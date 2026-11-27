/* Included by the guarded controls bridge. All original addresses stay here;
 * game/navigation is an independent native policy over numeric snapshots. */
#include "../../game/navigation/crowd_navigation.h"
#include "../../protocols/include/mnm/rts_identity_v1.h"
typedef struct {
    u32 node, header, write, used, commands, size, cursor, table;
} CrowdBuffer;
typedef struct {
    CrowdBuffer before;
    MnmCrowdRequest request;
    u32 pool, owner, cells, terrain, profiles[MNM_CROWD_MAX_ACTORS];
    u8 parameters[MNM_CROWD_MAX_ACTORS][22];
} CrowdFrame;
typedef void (WIN *CrowdCombatOrderObserver)(const void*,const void*,const void*);
typedef void (WIN *CrowdCombatYieldObserver)(const void*);
static CrowdCombatOrderObserver crowd_combat_observer;
static CrowdCombatYieldObserver crowd_combat_yield_observer;
static u32 crowd_combat_handoff;
static u32 yield_enabled,hold_enabled;
static u32 crowd_enabled,crowd_order,crowd_trace_started,crowd_records,crowd_last_sample;
static u32 crowd_stream_input,crowd_flushed;
static HANDLE crowd_file;
static MnmCrowdRequest crowd_last_request;
static MnmCrowdPlan crowd_last_plan;
static MnmCrowdProgress crowd_progress[MNM_CROWD_MAX_ACTORS];
static u32 crowd_tracking,crowd_last_owner,crowd_in_tick,crowd_last_cells,crowd_last_terrain;
static u32 crowd_last_profiles[MNM_CROWD_MAX_ACTORS];
#define CROWD_WORDS 48u
static u32 crowd_rows[4096][CROWD_WORDS];
#include "performance.h"
#include "tick.h"
#include "admission.h"

static MnmCrowdCell crowd_cell(const u8* p) {
    MnmCrowdCell q={(int)get(p),(int)get(p+4),(int)get(p+8)};return q;
}
static int crowd_equal(MnmCrowdCell a,MnmCrowdCell b) {
    return a.x==b.x&&a.y==b.y&&a.z==b.z;
}
static int crowd_buffer(CrowdBuffer* out) {
    u8* m=(void*)0x6a2898;
    if(!readable(m,0x38)||!get(m+0x34))return 0;
    u32 capacity=get(m+0x28),cursor=get(m+0x30),table=get(m+0x24);
    if(!capacity||capacity>65536||cursor>capacity||!table)return 0;
    u32 offset=((cursor?cursor:capacity)-1)*21;
    if(table+offset<table||!readable((void*)(table+offset),21))return 0;
    u8* n=(void*)(table+offset);u32 h=get(n),size=get(n+4),write=get(n+8),used=get(n+12);
    if(size<20||size>1048576||used<20||used>size||h+size<h||write!=h+used||
       !readable((void*)h,20))return 0;
    if(get((void*)(h+16))>(used-20)/12)return 0;
    *out=(CrowdBuffer){(u32)n,h,write,used,get((void*)(h+16)),size,cursor,table};return 1;
}
static int crowd_writable(u32 at,u32 size) {
    struct {void* base;void* allocation;u32 protection,size,state,protect,type;} info;
    u32 end=at+size;if(!at||end<at)return 0;
    while(at<end) {
        if(!VirtualQuery((void*)at,&info,sizeof(info))||info.state!=0x1000||
           (info.protect&0x101)||!(info.protect&0xcc))return 0;
        u32 next=(u32)info.base+info.size;if(next<=at)return 0;at=next;
    }return 1;
}
static int crowd_map(MnmCrowdCell* d) {
    if(!readable((void*)0x6c5490,0x68b2))return 0;
    *d=crowd_cell((void*)0x6c5494);
    if(d->x<4||d->x>256||d->y<4||d->y>256||d->z<2||d->z>32||
       get((void*)0x5e1780)!=(u32)d->z||get((void*)0x6c54a0)!=(u32)(d->x*d->y))return 0;
    for(int y=0;y<d->y;++y)if(get((void*)(0x6cb942+y*4))!=(u32)(y*d->x))return 0;
    for(int z=0;z<d->z;++z)if(get((void*)(0x6cb8c2+z*4))!=(u32)(z*d->x*d->y))return 0;
    return readable((void*)get((void*)0x6c54dc),(u32)(d->x*d->y*d->z)*12)&&
           readable((void*)get((void*)0x65660c),356);
}
static int crowd_profile(u8* actor,u8* parameters) {
    u8* t=(void*)get(actor+0xac);
    if(!readable(t,0x48)||get(t+8)<1||get(t+8)>2||get(t+12)<1||get(t+12)>5||
       get(t+0x3c)||get(t+0x44)>3||get(actor+0x104)||actor[0x723]||get(actor+0x5ec)==14)return 0;
    for(u32 k=0;k<22;++k)parameters[k]=0;
    put(parameters,get(t+12));put(parameters+4,get(t+8));put(parameters+12,get(t+0x44));put(parameters+17,get(actor+0xa8));return 1;
}
static int crowd_configure(void) {
    char active[2];crowd_enabled=yield_enabled=hold_enabled=0;
    u32 n=GetEnvironmentVariableA(MNM_COMBAT_CROWD_ENV,active,sizeof(active));
    if(n&&(n!=1||(active[0]!='1'&&active[0]!='2')))return 0;
    crowd_combat_handoff=n?active[0]-'0':0;
    n=GetEnvironmentVariableA("MNM_CROWD_NAVIGATION_ACTIVE",active,sizeof(active));
    if(!n)return 1;
    if(n!=1||active[0]!='1')return 0;
    const struct {u32 at;u8 bytes[8];} guards[]={
        {0x4f4900,{0x53,0x56,0x57,0x8b,0x7c,0x24,0x1c,0x8b}},
        {0x4f4ba0,{0x83,0xec,0x2c,0x83,0xc8,0xff,0x53,0x8b}},
        {0x4f47d0,{0x56,0x8b,0x74,0x24,0x18,0x57,0x8b,0x7c}}
    };
    for(u32 i=0;i<sizeof(guards)/sizeof(*guards);++i)if(!same(guards[i].at,guards[i].bytes,8))return 0;
    const u8 tick_bytes[]={0xa3,0x30,0x48,0x6c,0};
    if(!same(0x46b496,tick_bytes,5))return 0;
    u32 a,b,c,d;__asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1));
    if(!(d&(1u<<25)))return 0; /* SSE register/MXCSR preservation in the tick bridge. */
    crowd_enabled=1;
    n=GetEnvironmentVariableA("MNM_CROWD_YIELD_ACTIVE",active,sizeof(active));
    if(n&&(n!=1||active[0]!='1'))return 0;
    yield_enabled=n==1;
    if(crowd_combat_handoff==1&&yield_enabled)return 0;
    n=GetEnvironmentVariableA("MNM_CROWD_HOLD_ACTIVE",active,sizeof(active));
    if(n&&(n!=1||active[0]!='1'||!(d&(1u<<24))))return 0;
    hold_enabled=n==1;
    n=GetEnvironmentVariableA("MNM_CROWD_TRACE_INPUT",active,sizeof(active));
    if(n&&(n!=1||(active[0]!='0'&&active[0]!='1')))return 0;
    crowd_stream_input=n&&active[0]=='1';return 1;
}
/* Scan at most 20 original footprint cells and certify a unique live token. */
static void crowd_occupants(u32* row,u32 slot,MnmCrowdCell q,MnmCrowdCell d,u32 width,u32 height) {
    row[32]=3;row[37]=UINT32_MAX;
    if(q.z+(int)height>d.z)return;
    u32 cells=get((void*)0x6c54dc),found=UINT32_MAX;
    for(u32 z=0;z<height;++z)for(u32 y=0;y<width;++y)for(u32 x=0;x<width;++x) {
        int cx=(q.x+(int)x)%d.x,cy=(q.y+(int)y)%d.y,cz=q.z+(int)z;
        u8* cell=(void*)(cells+12*(cx+cy*d.x+cz*d.x*d.y));
        u32 token=cell[4]|(u32)cell[5]<<8;
        if(!(cell[10]&3)||token==65535||token==slot)continue;
        if(token>=snapshot.count||!snapshot.actors[token].active||snapshot.actors[token].health<=0)return;
        if(found!=UINT32_MAX&&found!=token){row[32]=6;return;}
        u8* peer=(void*)(get((void*)0x6def58)+token*0xe4b);u8 pp[22];
        if(!crowd_profile(peer,pp)||!generations[token]||snapshot.actors[token].owner>=80)return;
        MnmCrowdCell at=crowd_cell(peer+8);
        /* The reusable allocator treats malformed footprints as conflicting.
         * That fail-closed answer is not a positive occupancy certificate. */
        if(at.x<0||at.x>=d.x||at.y<0||at.y>=d.y||at.z<0||at.z>=d.z||
           at.z+(int)get(pp)>d.z||
           !mnm_crowd_overlap((MnmCrowdCell){cx,cy,cz},1,1,at,get(pp+4),get(pp),d))return;
        found=token;
    }
    if(found==UINT32_MAX){row[32]=4;return;}
    const MnmRtsActor* a=snapshot.actors+found;
    u8* peer=(void*)(get((void*)0x6def58)+found*0xe4b);u8 pp[22];
    if(!crowd_profile(peer,pp))return;
    row[32]=5;row[37]=found;row[38]=a->generation;row[39]=a->owner;
    row[40]=a->idle;row[41]=get(peer+0x5ec);copy(row+42,peer+8,12);
    row[45]=get(pp+4);row[46]=get(pp);
}
/* At most20 footprint cells per actor. These are observed route-point
 * occupancy conflicts, not inferred deadlock or permission to move a peer. */
static void crowd_contact(u32* row,u8* actor,u32 slot) {
    row[32]=3;row[37]=UINT32_MAX;
    u32 cursor=get(actor+0x977),count=get(actor+0x97b);row[33]=cursor;
    if(!count){row[32]=1;return;}
    if(count>16||cursor>=count)return;
    MnmCrowdCell q=crowd_cell(actor+0x97f+cursor*28),d;
    copy(row+34,&q,12);
    if(!crowd_map(&d)||!crowd_equal(d,crowd_last_request.dimensions)||
       q.x<0||q.x>=d.x||q.y<0||q.y>=d.y||q.z<0||q.z>=d.z)return;
    MnmCrowdCell from=crowd_cell(actor+8);
    if(from.x<0||from.x>=d.x||from.y<0||from.y>=d.y||from.z<0||from.z>=d.z)return;
    int dx=q.x-from.x,dy=q.y-from.y;if(dx<0)dx=-dx;if(dy<0)dy=-dy;
    if(dx>d.x-dx)dx=d.x-dx;if(dy>d.y-dy)dy=d.y-dy;
    if(dx>1||dy>1||q.z!=from.z||(!dx&&!dy)){row[32]=2;return;}
    u8 parameters[22];if(!crowd_profile(actor,parameters))return;
    crowd_occupants(row,slot,q,d,get(parameters+4),get(parameters));
}
#include "hold.h"
#include "yield.h"
/* The file header is opened on the input path. Tick observations only append to
 * bounded DLL memory. Normal detach writes the buffered rows; crashes may lose
 * them and never establish a complete trace. Opt-in input streaming publishes
 * prefixes only on the input path; the normal footer remains mandatory. */
static int crowd_flush(void) {
    if(!crowd_file)return 0;
    u32 bytes=(crowd_records-crowd_flushed)*sizeof(*crowd_rows),wrote=0;
    if(bytes&&(!WriteFile(crowd_file,crowd_rows+crowd_flushed,bytes,&wrote,0)||wrote!=bytes)){
        CloseHandle(crowd_file);crowd_file=0;return 0;
    }
    crowd_flushed=crowd_records;return 1;
}
static void crowd_close(void) {
    hold_close();yield_close();crowd_admission_close();
    if(!crowd_file)return;
    u32 wrote=0;
    if(crowd_flush()){
        const u32 end[4]={0x454d4e4d,0x3230444e,crowd_records,0}; /* MNMEND02 */
        WriteFile(crowd_file,end,sizeof(end),&wrote,0);
    }
    if(crowd_file)CloseHandle(crowd_file);crowd_file=0;
}
static void crowd_log(u32 kind,u32 index,u32 outcome) {
    if(!crowd_enabled||crowd_records==4096)return;
    if(!crowd_trace_started) {
        crowd_trace_started=1;char path[2048];u32 n=GetEnvironmentVariableA("MNM_CROWD_NAVIGATION_TRACE",path,sizeof(path));
        if(!n||n>=sizeof(path))return;
        crowd_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
        if(crowd_file==(HANDLE)-1){crowd_file=0;return;}
        u32 header[4]={0x434d4e4d,0x31445752,2,CROWD_WORDS*4},wrote=0;
        if(!WriteFile(crowd_file,header,sizeof(header),&wrote,0)||wrote!=sizeof(header)){
            CloseHandle(crowd_file);crowd_file=0;return;}
        crowd_flushed=0;
    }
    if(!crowd_file||index>=crowd_last_request.count)return;
    const MnmCrowdActor* a=crowd_last_request.actors+index;
    u32* row=crowd_rows[crowd_records];for(u32 i=0;i<CROWD_WORDS;++i)row[i]=0;
    row[0]=++crowd_records;row[1]=kind;row[2]=get((void*)0x6c4830);
    row[3]=crowd_last_request.session;row[4]=crowd_last_request.order;row[5]=a->slot;row[6]=a->generation;
    row[7]=crowd_last_owner;copy(row+8,&a->original_goal,12);copy(row+11,&crowd_last_plan.goals[index],12);
    row[23]=outcome;row[24]=crowd_last_plan.probes;row[25]=crowd_last_plan.changed;
    row[26]=a->width;row[27]=a->height;row[31]=kind==2?(crowd_in_tick?1:2):0;row[37]=UINT32_MAX;
    if(kind==1||outcome!=MNM_CROWD_IDENTITY_CHANGED) {
        u32 pool=get((void*)0x6def58),count=get((void*)0x6df180);
        if(a->slot<count&&count<=256&&readable((void*)(pool+a->slot*0xe4b),0xe4b)) {
            u8* p=(void*)(pool+a->slot*0xe4b);copy(row+14,p+8,12);copy(row+17,p+20,12);
            copy(row+20,p+0x96b,12);row[28]=get(p+0x97b);row[29]=get(p+0x5ec);
            if(kind==2&&outcome==MNM_CROWD_QUIET)crowd_contact(row,p,a->slot);
        }
    }
    row[30]=crowd_progress[index].last_progress_tick;
}
static void crowd_forget(void) {
    yield_state.watching=0;
    if(!crowd_tracking)return;
    for(u32 i=0;i<crowd_last_request.count;++i)if(crowd_progress[i].order) {
        crowd_log(2,i,MNM_CROWD_IDENTITY_CHANGED);crowd_progress[i].order=0;
    }
    crowd_tracking=0;
}
static void crowd_sample(void) {
    if(!crowd_enabled||(!crowd_tracking&&(!hold_enabled||!hold_pending))||
       !owner_thread||owner_thread!=GetCurrentThreadId())return;
    u32 tick=get((void*)0x6c4830);
    if(!crowd_tracking&&!hold_due(tick))return;
    if(!world()||!capture()){crowd_forget();return;}
    u32 pool=get((void*)0x6def58);
    hold_sample(pool,tick);
    if(!crowd_tracking)return;
    if(session!=crowd_last_request.session||snapshot.owner!=crowd_last_owner||
       get((void*)0x6c54dc)!=crowd_last_cells||get((void*)0x65660c)!=crowd_last_terrain){
        crowd_forget();return;
    }
    if(tick>=crowd_last_sample&&tick-crowd_last_sample<5)return;
    crowd_last_sample=tick;
    u32 yield_seen=0;
    int watch_holds=yield_enabled&&hold_has_arrivals(),approach_map_checked=0;
    MnmCrowdCell approach_dimensions;
    for(u32 i=0;i<crowd_last_request.count;++i)if(crowd_progress[i].order) {
        u32 slot=crowd_last_request.actors[i].slot,result=MNM_CROWD_IDENTITY_CHANGED;
        if(slot<snapshot.count&&snapshot.actors[slot].active&&snapshot.actors[slot].health>0&&
           snapshot.actors[slot].owner==snapshot.owner) {
            u8* p=(void*)(pool+slot*0xe4b);
            u8 parameters[22];
            if(get(p+0xac)!=crowd_last_profiles[i]||!crowd_profile(p,parameters)||
               get(parameters)!=crowd_last_request.actors[i].height||
               get(parameters+4)!=crowd_last_request.actors[i].width){
                crowd_log(2,i,result);crowd_progress[i].order=0;continue;
            }
            result=mnm_crowd_observe(crowd_progress+i,session,generations[slot],tick,
                crowd_cell(p+20),crowd_cell(p+8),crowd_cell(p+0x96b));
        }
        if(yield_enabled&&!yield_seen&&(result==MNM_CROWD_MOVED||result==MNM_CROWD_QUIET)){
            u8* p=(void*)(pool+slot*0xe4b);
            if(watch_holds)yield_seen=yield_held_approach(i,p,&approach_dimensions,&approach_map_checked);
            if(!yield_seen&&result==MNM_CROWD_QUIET){
                u32 contact[CROWD_WORDS];yield_zero(contact,sizeof(contact));
                crowd_contact(contact,p,slot);yield_seen=yield_consider(i,p,contact,0,0,0);
            }
        }
        crowd_log(2,i,result);
        if(result==MNM_CROWD_REPLACED||result==MNM_CROWD_IDENTITY_CHANGED||result==MNM_CROWD_ARRIVED)
            crowd_progress[i].order=0;
    }
    if(!yield_seen)yield_state.watching=0;
}
static void crowd_tick_observe(void) {
    u32 error=GetLastError(),start[2];
    nav_perf_world_advanced();
    int measuring=nav_perf_start(start);
    crowd_in_tick=1;crowd_sample();crowd_in_tick=0;
    if(measuring)nav_perf_record(1,start);SetLastError(error);
}
static int crowd_begin(CrowdFrame* f,u32 mask,u32 x,u32 y,u32 shift,u32 control,u32 alt) {
    if(!crowd_enabled||!(mask&4))return 0;
    f->request.count=0;
#define CROWD_BEGIN_GUARD(value,stage,slot) do{if(!(value)){crowd_admission(stage,f,mask,slot);return 0;}}while(0)
    CROWD_BEGIN_GUARD(mask==4&&!shift&&!control&&!alt,1,UINT32_MAX);
    CROWD_BEGIN_GUARD(world()&&owned_thread(),2,UINT32_MAX);
    CROWD_BEGIN_GUARD(get((void*)0x6903e8)==1&&get((void*)0x6a5134)==1,3,UINT32_MAX);
    CROWD_BEGIN_GUARD(get((void*)(0x689930+0x91))==x&&get((void*)(0x689930+0x95))==y&&viewport(x,y),4,UINT32_MAX);
    CROWD_BEGIN_GUARD(capture(),5,UINT32_MAX);
    CROWD_BEGIN_GUARD(crowd_map(&f->request.dimensions),6,UINT32_MAX);
    CROWD_BEGIN_GUARD(crowd_buffer(&f->before),7,UINT32_MAX);
    f->pool=get((void*)0x6def58);f->owner=snapshot.owner;f->request.count=0;f->request.session=session;
    f->cells=get((void*)0x6c54dc);f->terrain=get((void*)0x65660c);
    for(u32 i=0;i<snapshot.count;++i) {
        const MnmRtsActor* a=snapshot.actors+i;
        if(!a->active||!a->selected)continue;
        u32 n=f->request.count;
        CROWD_BEGIN_GUARD(n<MNM_CROWD_MAX_ACTORS&&a->health>0&&a->owner==snapshot.owner,8,i);
        u8* p=(void*)(f->pool+i*0xe4b);
        CROWD_BEGIN_GUARD(crowd_profile(p,f->parameters[n]),8,i);
        f->profiles[n]=get(p+0xac);
        f->request.actors[n]=(MnmCrowdActor){i,generations[i],get(f->parameters[n]+4),
            get(f->parameters[n]),crowd_cell(p+8),{0,0,0}};
        ++f->request.count;
    }
    CROWD_BEGIN_GUARD(f->request.count>=2,9,UINT32_MAX);
    crowd_admission(10,f,mask,UINT32_MAX);
#undef CROWD_BEGIN_GUARD
    return 1;
}
static int crowd_admit(void* context,uint32_t index,MnmCrowdCell q) {
    CrowdFrame* f=context;u8* params=f->parameters[index];
    typedef u32 (THIS *Legal)(void*,int,int,int,const void*);
    typedef u32 (THIS *Occupancy)(void*,int,int,int,u32,const void*);
    typedef u32 (THIS *Line)(void*,int,int,int,int,int,int,const void*);
    if(nav_perf_file)++nav_perf_calls[0];
    if(!((Legal)0x4f4900)((void*)0x6c5490,q.x,q.y,q.z,params))return 0;
    if(nav_perf_file)++nav_perf_calls[1];
    if(!((Occupancy)0x4f47d0)((void*)0x6c5490,q.x,q.y,q.z,f->request.actors[index].slot,params))return 0;
    MnmCrowdCell from=f->request.actors[index].original_goal;
    if(crowd_equal(from,q))return 1;
    if(nav_perf_file)++nav_perf_calls[2];
    return ((Line)0x4f4ba0)((void*)0x6c5490,from.x,from.y,from.z,q.x,q.y,q.z,params);
}
static void crowd_finish(CrowdFrame* f) {
    CrowdBuffer after;u32 count=f->request.count,bytes=count*21;
    if(!world()||!owned_thread()||!capture()||session!=f->request.session||snapshot.owner!=f->owner||
       get((void*)0x6def58)!=f->pool||!crowd_buffer(&after)||after.node!=f->before.node||
       after.header!=f->before.header||after.size!=f->before.size||after.cursor!=f->before.cursor||
       after.table!=f->before.table||after.used-f->before.used!=bytes||
       after.commands-f->before.commands!=count||after.write-f->before.write!=bytes||
       !crowd_writable(f->before.write,bytes)){crowd_admission(11,f,4,UINT32_MAX);return;}
    u8 original[MNM_CROWD_MAX_ACTORS*21];copy(original,(void*)f->before.write,bytes);
    u8 seen[MNM_CROWD_MAX_ACTORS]={0};u32 offsets[MNM_CROWD_MAX_ACTORS];
    for(u32 n=0;n<count;++n) {
        const u8* command=original+n*21;
        if(get(command+4)!=5||get(command+8)!=21||command[19]||command[20])return;
        u32 i=0;while(i<count&&f->request.actors[i].slot!=command[12])++i;
        if(i==count||seen[i])return;
        seen[i]=1;offsets[i]=n*21;
        f->request.actors[i].original_goal=(MnmCrowdCell){command[13]|command[14]<<8,
            command[15]|command[16]<<8,command[17]|command[18]<<8};
    }
    f->request.anchor=f->request.actors[0].original_goal;
    if(!++crowd_order)++crowd_order;f->request.order=crowd_order;
    MnmCrowdPlan plan;u32 result=mnm_crowd_plan(&f->request,crowd_admit,f,&plan);
    if(result==MNM_CROWD_INVALID){
        for(u32 i=0;i<count;++i)crowd_admission(12,f,4,f->request.actors[i].slot);
        return;
    }
    /* Recheck the complete append and live identities before the first write. */
    CrowdBuffer current;MnmCrowdCell dimensions;
    if(!crowd_buffer(&current)||current.node!=after.node||current.header!=after.header||
       current.write!=after.write||current.used!=after.used||current.commands!=after.commands||
       current.size!=after.size||current.cursor!=after.cursor||current.table!=after.table||
       !crowd_map(&dimensions)||!crowd_equal(dimensions,f->request.dimensions)||
       get((void*)0x6c54dc)!=f->cells||get((void*)0x65660c)!=f->terrain||
       get((void*)0x6def58)!=f->pool||get((void*)0x644520)!=f->owner||session!=f->request.session)return;
    for(u32 n=0;n<bytes;++n)if(*(u8*)(f->before.write+n)!=original[n])return;
    for(u32 i=0;i<count;++i) {
        u32 slot=f->request.actors[i].slot;u8* p=(void*)(f->pool+slot*0xe4b);u8 parameters[22];
        if(slot>=snapshot.count||generations[slot]!=f->request.actors[i].generation||
           !get(p+4)||(int)get(p+0xe4)<=0||get(p+0x174)!=f->owner||!get(p+0x68)||
           !crowd_equal(crowd_cell(p+8),f->request.actors[i].position)||
           get(p+0xac)!=f->profiles[i]||!crowd_profile(p,parameters))return;
        for(u32 j=0;j<22;++j)if(parameters[j]!=f->parameters[i][j])return;
    }
    if(result==MNM_CROWD_SPREAD)for(u32 i=0;i<count;++i) {
        u8* command=(void*)(f->before.write+offsets[i]);MnmCrowdCell p=plan.goals[i];
        command[13]=(u8)p.x;command[14]=(u8)(p.x>>8);command[15]=(u8)p.y;
        command[16]=(u8)(p.y>>8);command[17]=(u8)p.z;command[18]=(u8)(p.z>>8);
        if(crowd_combat_observer&&!crowd_equal(p,f->request.actors[i].original_goal))
            crowd_combat_observer((void*)0x6a2898,original+offsets[i],command);
    }
    copy(&crowd_last_request,&f->request,sizeof(f->request));copy(&crowd_last_plan,&plan,sizeof(plan));
    crowd_tracking=1;crowd_last_owner=f->owner;crowd_last_cells=f->cells;crowd_last_terrain=f->terrain;
    copy(crowd_last_profiles,f->profiles,sizeof(f->profiles));u32 tick=get((void*)0x6c4830);
    crowd_last_sample=tick;crowd_admission(13,f,4,UINT32_MAX);yield_open();
    for(u32 i=0;i<count;++i) {
        u8* p=(void*)(f->pool+f->request.actors[i].slot*0xe4b);
        mnm_crowd_track(crowd_progress+i,session,f->request.actors[i].generation,crowd_order,tick,
            crowd_cell(p+20),plan.goals[i]);crowd_log(1,i,result);
        hold_arm(f,i,plan.goals[i],tick);
    }
    if(crowd_stream_input)crowd_flush();
}
