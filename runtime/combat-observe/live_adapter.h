#include "live_identity.h"
#include "../../protocols/include/mnm/rts_identity_v1.h"
#include "live_sites.h"
static MnmLiveIdentity combat_live_identity;
static HANDLE combat_live_file,combat_live_world_file;
static unsigned combat_live_slot,combat_live_world,combat_live_total,combat_live_count,combat_live_installed;
static unsigned combat_live_error,combat_live_overflow,combat_live_foreign,combat_live_thread;
static unsigned combat_live_rows[128][128],combat_live_rts[MNM_RTS_IDENTITY_WORDS];
static unsigned char* combat_live_buffer;
static unsigned combat_live_used,combat_live_inputs,combat_live_payload,combat_live_previous_order;
static unsigned combat_live_bindings[256][6];
static unsigned combat_live_route_tracking;
static unsigned combat_live_ordinary_tracking,combat_live_player_moves[256];
static void (*combat_live_attack_record)(unsigned,unsigned,unsigned);
static void (*combat_live_attack_accepted)(void);
typedef unsigned (WIN *CombatRtsIdentity)(unsigned*,unsigned);
static CombatRtsIdentity combat_live_peer;
static unsigned combat_live_hash(const void* data,unsigned bytes){const unsigned char* p=data;unsigned h=2166136261u;for(unsigned i=0;i<bytes;++i)h=(h^p[i])*16777619u;return h;}
static int combat_live_sync(void){
    if(!combat_live_peer){void* module=GetModuleHandleA("MnmRtsControls.dll");if(module)combat_live_peer=(CombatRtsIdentity)GetProcAddress(module,"RtsIdentityObservationV1");}
    if(!combat_live_peer||combat_live_peer(combat_live_rts,MNM_RTS_IDENTITY_BYTES)!=MNM_RTS_IDENTITY_BYTES){
        /* Missing bootstrap data is allowed. A gap after observation starts
         * destroys continuity: no later frame may revive its old intent. */
        if(combat_live_identity.epoch){++combat_live_error;combat_live_identity.failed=1;}
        return 0;
    }
    const unsigned* r=combat_live_rts;
    if(r[0]!=MNM_RTS_IDENTITY_MAGIC0||r[1]!=MNM_RTS_IDENTITY_MAGIC1||r[2]!=1||r[3]!=MNM_RTS_IDENTITY_BYTES||r[4]!=1||!r[5]||!r[7]||!r[9]||r[9]>256||r[10]>r[9]){++combat_live_error;return 0;}
    for(unsigned i=11;i<16;++i)if(r[i]){++combat_live_error;return 0;}
    const unsigned tid=GetCurrentThreadId();if(!combat_live_thread)combat_live_thread=tid;
    if(tid!=combat_live_thread||(r[6]&&r[6]!=tid)){++combat_live_foreign;return 0;}
    mnm_live_sync(&combat_live_identity,r[5],r[7],r[8],r+16);return !combat_live_identity.failed;
}
#include "move_shadow.h"

static int combat_live_slot_at(unsigned address,unsigned* slot){
    unsigned pool=combat_live_rts[7],capacity=combat_live_rts[9];
    if(address<pool||(address-pool)%0xe4b)return 0;unsigned n=(address-pool)/0xe4b;
    if(n>=capacity||!readable((void*)address,0xe4b)||get((void*)address)!=n)return 0;*slot=n;return 1;
}
static unsigned* combat_live_row(unsigned kind,unsigned slot){
    if(!combat_live_file)return 0;
    if(combat_live_count>=128||combat_live_total>=8192){++combat_live_overflow;return 0;}
    unsigned* r=combat_live_rows[combat_live_count++];for(unsigned i=0;i<128;++i)r[i]=0;
    const MnmLiveActor* a=combat_live_identity.actors+slot;
    r[0]=1;r[1]=++combat_live_total;r[2]=combat_live_world;r[3]=combat_live_rts[8];r[4]=kind;r[5]=slot;
    r[6]=a->generation;r[7]=combat_live_identity.epoch;r[8]=combat_live_identity.rts_session;r[9]=a->reset;
    r[10]=GetCurrentThreadId();r[11]=a->order;r[12]=a->kind;r[13]=a->kind==1?a->target+1:0;
    r[14]=a->target_generation;r[15]=a->pending;for(unsigned i=0;i<3;++i)r[16+i]=a->xyz[i];
    r[19]=combat_live_world;r[21]=combat_live_identity.pool;r[22]=get((void*)0x6c54dc);r[23]=get((void*)0x644520);
    if(slot<combat_live_rts[9]&&mnm_combat_actor(combat_trace_read,0,combat_live_rts[7],slot,r+32)>0){
        r[20]=r[34];r[24]=r[36];r[25]=r[35];r[26]=r[46];r[27]=r[47];r[28]=r[48];r[29]=r[37];
    }
    return r;
}
static void combat_live_seal(unsigned* r){if(r)r[127]=combat_live_hash(r,127*4);}
static void combat_live_xyz(const unsigned char* command,unsigned xyz[3]){
    for(unsigned i=0;i<3;++i)
        xyz[i]=(unsigned)(int)(short)(command[13+i*2]|(unsigned)command[14+i*2]<<8);
}

static void combat_live_command(const unsigned char* c,int player_stream){
    unsigned op=0,size=0,mode=0,slot=256,target=0,xyz[3]={0,0,0};
    if(readable(c,12)){op=get(c+4);size=get(c+8);}
    if(size>=13&&size<=21&&readable(c,size)){
        slot=c[12];
        if(op==7&&size==14){mode=1;target=c[13];}
        if((op==5||op==12)&&size==21){mode=2;combat_live_xyz(c,xyz);}
        if(op==10&&size==19){mode=3;combat_live_xyz(c,xyz);}
    }
    move_shadow_map();
    mnm_live_submit(&combat_live_identity,slot,mode,target,xyz);
    if(slot<256&&combat_live_ordinary_tracking)
        combat_live_player_moves[slot]=player_stream&&mode==2?combat_live_identity.submitted:0;
    move_shadow_submit(slot,mode,player_stream);
    if(player_stream&&combat_live_attack_record)combat_live_attack_record(mode,slot,target);
    unsigned* r=combat_live_row(3,slot<256?slot:combat_live_slot);
    if(r){r[117]=op;r[118]=size;r[119]=mode;combat_live_seal(r);}
}

static int combat_live_shared_submit(void){
    char flag[2];
    return GetEnvironmentVariableA(MNM_COMBAT_CROWD_ENV,flag,sizeof(flag))==1&&(flag[0]=='1'||flag[0]=='2')?
        flag[0]-'0':0;
}

void WIN MenuCombatOrderObserveV1(const void* manager,const void* raw,const void* queued){
    if(manager!=(void*)0x6a2898||!combat_live_installed||
       (!combat_live_file&&!combat_live_route_tracking&&!combat_live_ordinary_tracking))return;
    const unsigned error=GetLastError();
    if(combat_live_sync()){
        const unsigned char* before=raw;
        const unsigned char* after=queued;
        if(!after)combat_live_command(before,1);
        else if(readable(before,21)&&readable(after,21)&&get(before+4)==5&&get(before+8)==21&&
                equal(before,after,13)&&equal(before+19,after+19,2)){
            unsigned old[3],goal[3];
            combat_live_xyz(before,old);
            combat_live_xyz(after,goal);
            mnm_live_rewrite_move(&combat_live_identity,before[12],old,goal);
        }
    }
    SetLastError(error);
}

void WIN MenuCombatYieldMoveV1(const void* queued){
    if(!combat_live_installed||(!combat_live_file&&!combat_live_route_tracking&&!combat_live_ordinary_tracking))return;
    const unsigned error=GetLastError();
    const unsigned char* c=queued;
    if(readable(c,21)&&get(c+4)==5&&get(c+8)==21&&combat_live_sync())
        combat_live_command(c,0);
    SetLastError(error);
}

void combat_live_observe(unsigned kind,const unsigned* regs){
    if(!combat_live_file&&!combat_live_route_tracking&&!combat_live_ordinary_tracking)return;const unsigned error=GetLastError();
    if(!combat_live_sync()){SetLastError(error);return;}
    move_shadow_map();
    unsigned slot=0,xyz[3]={0,0,0},target=0;unsigned* r=0;
    if(kind==3){
        if(regs[6]!=0x6a2898){SetLastError(error);return;}
        unsigned pointer=0;if(!combat_trace_read(0,regs[3]+8,&pointer,4)){++combat_live_error;SetLastError(error);return;}
        combat_live_command((const unsigned char*)pointer,1);
    }else{
        const unsigned address=kind==8?regs[6]:regs[1];
        if(!combat_live_slot_at(address,&slot)){++combat_live_error;SetLastError(error);return;}
        if(kind==2)mnm_live_birth(&combat_live_identity,slot);
        else if(kind==8)mnm_live_death(&combat_live_identity,slot);
        else if(kind==4){if(!combat_live_slot_at(regs[0],&target)){++combat_live_error;SetLastError(error);return;}mnm_live_commit(&combat_live_identity,slot,1,target,0);}
        else if(kind==5||kind==6){for(unsigned i=0;i<3;++i)xyz[i]=get((void*)(address+0x96b+i*4));mnm_live_commit(&combat_live_identity,slot,kind==5?2:3,0,xyz);}
        else ++combat_live_error;
        move_shadow_commit(slot,address,kind);
        if(kind==4||kind==5||kind==6){unsigned* b=combat_live_bindings[slot];
            b[0]=get((void*)(address+0x174));b[1]=get((void*)(address+0xac));b[2]=get((void*)(address+0xa8));
            if(kind==4){const unsigned p=combat_live_identity.pool+target*0xe4b;b[3]=get((void*)(p+0x174));b[4]=get((void*)(p+0xac));b[5]=get((void*)(p+0xa8));}
        }
        if(kind==4&&combat_live_attack_accepted)combat_live_attack_accepted();
        r=combat_live_row(kind,slot);
    }
    combat_live_seal(r);SetLastError(error);
}
static void combat_live_close(unsigned reason){
    move_shadow_close();
    unsigned f[16]={3,combat_live_total,combat_live_world,reason,combat_live_error|combat_live_identity.failed,
        combat_live_overflow,combat_live_foreign,0,combat_live_inputs,combat_live_payload,0,0,0,0,0,0};
    if(combat_live_file){if(combat_live_count&&!combat_discovery_write(&combat_live_file,combat_live_rows[0],combat_live_count*128))f[7]=1;
        combat_discovery_write(&combat_live_file,f,16);if(combat_live_file)CloseHandle(combat_live_file);combat_live_file=0;}
    if(combat_live_world_file){combat_discovery_write(&combat_live_world_file,f,16);if(combat_live_world_file)CloseHandle(combat_live_world_file);combat_live_world_file=0;}
    combat_live_count=0;
}
static int combat_live_open(void){
    char path[2048];unsigned n=GetEnvironmentVariableA("MNM_COMBAT_LIVE",path,sizeof(path));if(!n)return 1;if(n>=sizeof(path))return 0;
    char selected[16];unsigned len=GetEnvironmentVariableA("MNM_COMBAT_LIVE_SLOT",selected,sizeof(selected)),slot=0;
    if(!len||len>=sizeof(selected))return 0;for(unsigned i=0;i<len;++i){if(selected[i]<'0'||selected[i]>'9')return 0;slot=slot*10+selected[i]-'0';if(slot>=256)return 0;}combat_live_slot=slot;
    for(unsigned i=0;i<8;++i){if(i==6&&combat_live_shared_submit())continue;const MnmLiveSite* s=combat_live_sites+i;if(!readable((void*)s->address,s->length)||!equal((void*)s->address,s->bytes,s->length))return 0;}
    combat_live_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);if(combat_live_file==(HANDLE)-1){combat_live_file=0;return 0;}
    n=GetEnvironmentVariableA("MNM_COMBAT_LIVE_WORLD",path,sizeof(path));if(!n||n>=sizeof(path))goto fail;
    combat_live_world_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);if(combat_live_world_file==(HANDLE)-1){combat_live_world_file=0;goto fail;}
    combat_live_buffer=VirtualAlloc(0,MNM_SEARCH_WORLD_LIMIT,0x3000,4);if(!combat_live_buffer)goto fail;
    const unsigned h[16]={0x4c4d4e4d,0x31305649,1,128,8192,slot,0x40209ca7,0,0,0,0,0,0,0,0,0};
    const unsigned w[16]={0x434d4e4d,0x3130574c,1,16,16,32u*1024u*1024u,0x40209ca7,slot,64u*1024u*1024u,0,0,0,0,0,0,0};
    if(!combat_discovery_write(&combat_live_file,h,16)||!combat_discovery_write(&combat_live_world_file,w,16))goto fail;
    n=GetEnvironmentVariableA("MNM_ORDINARY_MOVE_TRACE",path,sizeof(path));
    if(n&&(n>=sizeof(path)||!move_shadow_open(path)))goto fail;
    return 1;
fail:++combat_live_error;combat_live_close(3);return 0;
}
/* Publish after DLL initialization, on the first verified World thread. The RTS
 * adapter must finish its original-byte command guard before we own that site.
 * No pre-World intent/lifecycle observation is claimed. Recheck every site now. */
static int combat_live_install(void){
    const int shared=combat_live_shared_submit();
    if(shared){
        typedef unsigned (WIN *SubmitOwner)(void);
        void* peer=GetModuleHandleA("MnmRtsControls.dll");
        SubmitOwner owner=peer?(SubmitOwner)GetProcAddress(peer,MNM_COMBAT_SUBMIT_OWNER):0;
        if(!owner||!owner())goto fail;
    }
    for(unsigned i=0;i<8;++i){
        if(i==6&&shared)continue;
        const MnmLiveSite* s=combat_live_sites+i;
        if(!readable((void*)s->address,s->length)||!equal((void*)s->address,s->bytes,s->length))goto fail;
    }
    const unsigned pages[]={0x506000,0x50a000,0x50c000,0x50f000,0x537000};unsigned old[5],restore,acquired=0;int ok=1;
    const unsigned page_count=shared?4:5;
    for(;acquired<page_count;++acquired)if(!VirtualProtect((void*)pages[acquired],4096,0x40,old+acquired)){ok=0;break;}
    if(ok){for(unsigned i=0;i<8;++i){if(i==6&&shared)continue;const MnmLiveSite* s=combat_live_sites+i;*(u8*)s->address=i==1?0xe8:0xe9;put((void*)(s->address+1),s->target-s->address-5);for(unsigned j=5;j<s->length;++j)*(u8*)(s->address+j)=0x90;}
        for(unsigned i=0;i<page_count;++i)if(!FlushInstructionCache(GetCurrentProcess(),(void*)pages[i],4096))ok=0;
        if(!ok){for(unsigned i=0;i<8;++i)if(i!=6||!shared)copy((void*)combat_live_sites[i].address,combat_live_sites[i].bytes,combat_live_sites[i].length);for(unsigned i=0;i<page_count;++i)FlushInstructionCache(GetCurrentProcess(),(void*)pages[i],4096);}
    }
    while(acquired){--acquired;if(!VirtualProtect((void*)pages[acquired],4096,old[acquired],&restore))ok=0;}
    if(!ok)goto fail;combat_live_installed=1;return 1;
fail:++combat_live_error;combat_live_close(3);return 0;
}
static void combat_live_sample(unsigned main_sequence){
    if(!combat_live_file)return;const unsigned error=GetLastError();
    if(!combat_live_sync()){move_shadow_boundary();SetLastError(error);return;}
    if(!combat_live_installed&&!combat_live_install()){SetLastError(error);return;}
    ++combat_live_world;
    unsigned* r=combat_live_row(1,combat_live_slot);if(!r)goto flush;
    r[114]=main_sequence;
    unsigned* binding=combat_live_bindings[combat_live_slot];
    /* A pending submission precedes its committed actor/profile binding.
     * Sampling it must preserve its serial until the original commit. */
    if(!r[35]||(int)r[36]<=0||r[34]!=r[23]||
       (r[12]&&!r[15]&&(r[34]!=binding[0]||r[37]!=binding[1]||r[33]!=binding[2]))){
        mnm_live_cancel(combat_live_identity.actors+combat_live_slot);r[12]=r[13]=r[14]=r[15]=0;
    }
    move_shadow_map();
    move_shadow_sample(r+32,r[23]);
    if(mnm_live_attack(&combat_live_identity,combat_live_slot)){
        unsigned t[64],target=combat_live_identity.actors[combat_live_slot].target;
        unsigned char relation=255;
        if(target>=combat_live_rts[9]||mnm_combat_actor(combat_trace_read,0,combat_live_rts[7],target,t)<=0||
           !t[3]||(int)t[4]<=0||t[2]!=binding[3]||t[5]!=binding[4]||t[1]!=binding[5]||t[2]>=8||r[34]>=8||
           !combat_trace_read(0,0x643a80+r[34]*340+0x18+t[2],&relation,1)||relation){
            mnm_live_cancel(combat_live_identity.actors+combat_live_slot);r[12]=r[13]=r[14]=r[15]=0;
        }
    }
    if(mnm_live_attack(&combat_live_identity,combat_live_slot)&&r[35]&&(int)r[36]>0&&r[33]==17&&
       (r[46]==3||r[46]==1)&&!r[66]&&!r[67]&&!r[82]&&!r[85]&&!r[86]&&!r[87]&&r[84]<=3&&combat_live_identity.actors[combat_live_slot].target<combat_live_rts[9]){
        unsigned t[64],target=combat_live_identity.actors[combat_live_slot].target;
        if(mnm_combat_actor(combat_trace_read,0,combat_live_rts[7],target,t)>0&&t[3]&&(int)t[4]>0&&
           t[2]<8&&r[34]<8&&t[2]!=r[34]&&t[2]==binding[3]&&t[5]==binding[4]&&t[1]==binding[5]&&!t[34]&&!t[35]&&!t[50]&&!t[53]&&!t[54]&&!t[55]&&t[52]<=3){
            unsigned char relation=255;if(combat_trace_read(0,0x643a80+r[34]*340+0x18+t[2],&relation,1)&&!relation){
                const unsigned fields[]={0,1,2,3,4,6,7,8,9,10,11,12,13,34,35,5};
                for(unsigned i=0;i<16;++i)r[96+i]=t[fields[i]];r[113]=1;r[116]=relation;
                const MnmLiveActor* a=combat_live_identity.actors+combat_live_slot;
                if(combat_live_inputs<16&&(combat_live_world%16==0||a->order!=combat_live_previous_order||main_sequence==79)){
                    unsigned args[6]={combat_live_rts[7]+combat_live_slot*0xe4b,t[8],t[9],t[10],1,0};unsigned* h=(unsigned*)combat_live_buffer;unsigned char* body=(unsigned char*)(h+16);
                    unsigned bytes=mnm_search_world(combat_trace_read,0,combat_live_rts[7]+combat_live_slot*0xe4b,args,4096,body,MNM_SEARCH_WORLD_LIMIT-64);
                    unsigned after[64];
                    if(!combat_live_sync()||combat_live_identity.epoch!=r[7]||combat_live_identity.actors[combat_live_slot].generation!=r[6]||combat_live_identity.actors[combat_live_slot].order!=r[11]||combat_live_identity.actors[target].generation!=r[14]||
                       get((void*)0x644520)!=r[23]||mnm_combat_actor(combat_trace_read,0,combat_live_rts[7],target,after)<=0||!equal(after,t,sizeof(t))||
                       mnm_combat_actor(combat_trace_read,0,combat_live_rts[7],combat_live_slot,after)<=0||!equal(after,r+32,sizeof(after)))bytes=0;
                    if(!bytes||combat_live_payload+bytes+64>64u*1024u*1024u)++combat_live_error;
                    else{for(unsigned i=0;i<16;++i)h[i]=0;h[0]=1;h[1]=bytes+64;h[2]=combat_live_world;h[3]=r[1];h[4]=r[6];h[5]=r[11];h[6]=r[14];h[7]=r[7];h[8]=r[19];h[9]=4096;h[10]=combat_live_hash(body,bytes);h[11]=bytes;
                        r[112]=++combat_live_inputs;combat_live_used=bytes+64;combat_live_payload+=bytes+64;combat_live_previous_order=a->order;
                    }
                }
            }
        }
    }
    combat_live_seal(r);
flush:
    if(combat_live_count&&!combat_discovery_write(&combat_live_file,combat_live_rows[0],combat_live_count*128))++combat_live_error;
    combat_live_count=0;
    if(combat_live_used){unsigned wrote=0;if(!WriteFile(combat_live_world_file,combat_live_buffer,combat_live_used,&wrote,0)||wrote!=combat_live_used)++combat_live_error;combat_live_used=0;}
    if(combat_live_error||combat_live_overflow||combat_live_foreign||combat_live_identity.failed||combat_live_world>=4096)combat_live_close(3);
    SetLastError(error);
}
