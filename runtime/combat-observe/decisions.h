/* Bounded observer-owned state. This header never writes engine memory. */
#ifndef MNM_COMBAT_DECISIONS_H
#define MNM_COMBAT_DECISIONS_H
#define MNM_DECISION_WORDS 128u
#define MNM_DECISION_BUFFER 256u
#define MNM_DECISION_RECORDS 16384u
#define MNM_DECISION_DEPTH 16u
#define MNM_DECISION_REQUEST_SITE 0x51a038u
#define MNM_DECISION_RESET_SITE 0x51a3fbu
typedef struct {
    unsigned kind,eligible,pair,parent,object,slot,target,profile,args[5];
} MnmDecisionCall;
typedef struct {
    unsigned phase,thread,world,before_tick,epoch,pool,cells,capacity,dimensions[3],owner,frame_before;
    unsigned count,total,call_id,depth,over_depth,overflow,errors,foreign,skipped;
    unsigned last_request[256],last_world[256];
    MnmDecisionCall stack[MNM_DECISION_DEPTH];
    unsigned records[MNM_DECISION_BUFFER][MNM_DECISION_WORDS];
} MnmDecisionState;
static unsigned mnm_decision_hash(const unsigned* row){
    unsigned hash=2166136261u;
    for(unsigned i=0;i<127;++i)for(unsigned j=0;j<4;++j)hash=(hash^((row[i]>>(j*8))&255))*16777619u;
    return hash;
}
static int mnm_decision_globals(MnmDecisionState* s,MnmCombatRead read,void* context,unsigned* globals){
    if(!mnm_combat_globals(read,context,globals)||globals[0]!=s->pool||globals[1]!=s->capacity||globals[2]!=s->cells)return 0;
    for(unsigned i=0;i<3;++i)if(globals[4+i]!=s->dimensions[i])return 0;
    return 1;
}
static unsigned* mnm_decision_row(MnmDecisionState* s){
    if(s->count>=MNM_DECISION_BUFFER||s->total>=MNM_DECISION_RECORDS){++s->overflow;return 0;}
    unsigned* r=s->records[s->count++];for(unsigned i=0;i<MNM_DECISION_WORDS;++i)r[i]=0;
    r[1]=++s->total;r[2]=s->world;r[3]=s->before_tick;r[9]=s->thread;r[10]=s->epoch;
    r[11]=s->pool;r[12]=s->cells;r[13]=s->capacity;r[14]=s->owner;r[15]=s->frame_before;
    for(unsigned i=0;i<3;++i)r[25+i]=s->dimensions[i];
    return r;
}
static int mnm_decision_event(MnmDecisionState* s,MnmCombatRead read,void* context,
                             unsigned kind,const MnmDecisionCall* call,unsigned result){
    unsigned globals[8],actor[64],target[64];
    if(!mnm_decision_globals(s,read,context,globals)||
       mnm_combat_actor(read,context,s->pool,call->slot,actor)!=1||actor[5]!=call->profile){++s->errors;return 0;}
    unsigned* r=mnm_decision_row(s);if(!r)return 0;
    r[0]=1;r[4]=globals[3];r[5]=kind;r[6]=call->pair;r[7]=call->parent;
    r[8]=kind<=2?MNM_DECISION_REQUEST_SITE:MNM_DECISION_RESET_SITE;
    r[16]=call->object;r[17]=call->slot;r[18]=call->target;r[19]=result;r[31]=1;
    for(unsigned i=0;i<5;++i)r[20+i]=call->args[i];
    for(unsigned i=0;i<64;++i)r[32+i]=actor[i];
    if(!read(context,0x6df184,r+96,48)||
       !mnm_combat_word(read,context,call->object+0xb8b,r+108)||
       !mnm_combat_word(read,context,call->object+0x69c,r+110)||
       !mnm_combat_word(read,context,call->object+0xd03,r+124)||
       !mnm_combat_word(read,context,0x6c4be0,r+125)||
       !mnm_combat_word(read,context,0x6e1f3c,r+126)){++s->errors;return 0;}
    unsigned char block722;if(!read(context,call->object+0x722,&block722,1)){++s->errors;return 0;}r[109]=block722;
    r[28]=r[96];r[29]=r[97];r[30]=r[98];
    if(call->target<s->capacity&&mnm_combat_actor(read,context,s->pool,call->target,target)==1){
        if(!mnm_combat_word(read,context,s->pool+call->target*0xe4b+0x24+s->owner*4,r+111)){++s->errors;return 0;}
        r[112]=1;r[113]=target[1];r[114]=target[2];r[115]=target[4];
        for(unsigned i=0;i<3;++i)r[116+i]=target[8+i];
        r[119]=target[5];r[120]=target[34];r[121]=target[35];r[122]=target[25];r[123]=target[24];
    }
    unsigned after[8];if(!mnm_decision_globals(s,read,context,after)||after[3]!=globals[3]){++s->errors;return 0;}
    r[127]=mnm_decision_hash(r);return 1;
}
/* Called only within one guarded World invocation, with the true entry/return
 * register image. Every callback has a balanced context, including filtered calls. */
static void mnm_decision_observe(MnmDecisionState* s,MnmCombatRead read,void* context,
                                unsigned thread,unsigned kind,const unsigned* registers){
    if(!s->phase)return;
    if(thread!=s->thread){__sync_fetch_and_add(&s->foreign,1);return;}
    if(kind==1||kind==3){
        if(s->over_depth||s->depth>=MNM_DECISION_DEPTH){++s->over_depth;++s->errors;return;}
        MnmDecisionCall* c=s->stack+s->depth++;for(unsigned i=0;i<sizeof(*c)/4;++i)((unsigned*)c)[i]=0;
        c->kind=kind;c->pair=++s->call_id;c->object=registers[6];
        if(c->object<s->pool||(c->object-s->pool)%0xe4b)return;
        c->slot=(c->object-s->pool)/0xe4b;if(c->slot>=s->capacity)return;
        unsigned a[64],t[64],g[8];
        if(!mnm_decision_globals(s,read,context,g)||mnm_combat_actor(read,context,s->pool,c->slot,a)!=1){++s->errors;return;}
        if(a[1]!=17||a[2]!=s->owner||a[14]!=3||(int)a[4]<=0||a[6]<1||a[6]>2||a[7]<1||a[7]>5||a[50]||a[52]>3||a[53]||a[54]||a[55]){++s->skipped;return;}
        c->target=a[17];c->profile=a[5];
        if(c->target>=s->capacity||mnm_combat_actor(read,context,s->pool,c->target,t)!=1||t[2]>=8||t[2]==s->owner||(int)t[4]<=0){++s->skipped;return;}
        unsigned char relation;if(!read(context,0x643a80+s->owner*340+0x18+t[2],&relation,1)){++s->errors;return;}
        if(relation){++s->skipped;return;}
        if(kind==1){
            const unsigned sp=registers[3]+4;
            if(sp<registers[3]||!read(context,sp+4,c->args,20)){++s->errors;return;}
        }else if(s->last_world[c->slot]==s->world)c->parent=s->last_request[c->slot];
        c->eligible=1;mnm_decision_event(s,read,context,kind,c,0);
    }else if(kind==2||kind==4){
        if(s->over_depth){--s->over_depth;return;}
        if(!s->depth){++s->errors;return;}
        MnmDecisionCall* c=s->stack+--s->depth;
        if(c->kind+1!=kind){++s->errors;return;}
        if(c->eligible){
            if(mnm_decision_event(s,read,context,kind,c,registers[7])&&kind==2){s->last_request[c->slot]=c->pair;s->last_world[c->slot]=s->world;}
        }
    }else ++s->errors;
}
static int mnm_decision_begin(MnmDecisionState* s,MnmCombatRead read,void* context,
                              unsigned thread,unsigned epoch,unsigned frame_before){
    if(s->phase||s->depth||s->over_depth||s->count||s->world>=1024){++s->errors;return 0;}
    unsigned g[8],owner;
    if(!epoch||!thread||!mnm_combat_globals(read,context,g)||!mnm_combat_word(read,context,0x644520,&owner)||owner>=8){++s->errors;return 0;}
    s->thread=thread;s->epoch=epoch;s->frame_before=frame_before;s->before_tick=g[3];s->owner=owner;
    s->pool=g[0];s->capacity=g[1];s->cells=g[2];for(unsigned i=0;i<3;++i)s->dimensions[i]=g[4+i];
    ++s->world;s->phase=1;return 1;
}
static int mnm_decision_end(MnmDecisionState* s,MnmCombatRead read,void* context,unsigned post_sequence){
    if(!s->phase)return 0;s->phase=0;
    if(s->depth||s->over_depth){++s->errors;return 0;}
    unsigned g[8];if(!mnm_decision_globals(s,read,context,g)){++s->errors;return 0;}
    unsigned* r=mnm_decision_row(s);if(!r)return 0;
    r[0]=2;r[4]=g[3];r[5]=post_sequence;r[6]=s->count-1;r[31]=1;r[127]=mnm_decision_hash(r);return 1;
}
#endif
