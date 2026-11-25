/* Fixed-width MNMCSR01 records. All pointers below are original-process tokens. */
#ifndef MNM_COMBAT_SEARCH_H
#define MNM_COMBAT_SEARCH_H
#define MNM_SEARCH_WORDS 320u
#define MNM_SEARCH_BUFFER 256u
#define MNM_SEARCH_RECORDS 8192u
typedef struct {unsigned eligible,id,args[6],context,budget,serial;} MnmSearchCall;
typedef struct {
    unsigned phase,world,thread,epoch,pool,cells,capacity,dims[3],owner,prior,slot;
    unsigned count,total,errors,foreign,overflow,outer_depth,outer,object,target,profile,outer_id;
    unsigned depth,serial;MnmSearchCall stack[16],coarse;
    unsigned records[MNM_SEARCH_BUFFER][MNM_SEARCH_WORDS];
} MnmSearchState;
static unsigned mnm_search_hash(const unsigned* r){unsigned h=2166136261u;for(unsigned i=0;i<319;++i)for(unsigned j=0;j<4;++j)h=(h^((r[i]>>(j*8))&255))*16777619u;return h;}
static unsigned* mnm_search_row(MnmSearchState* s,MnmCombatRead read,void* context,unsigned kind,unsigned site,const unsigned* regs,const MnmSearchCall* call){
    unsigned g[8],actor[64];if(!mnm_combat_globals(read,context,g)||g[0]!=s->pool||g[1]!=s->capacity||g[2]!=s->cells||
       g[4]!=s->dims[0]||g[5]!=s->dims[1]||g[6]!=s->dims[2]||mnm_combat_actor(read,context,s->pool,s->slot,actor)!=1||actor[5]!=s->profile){++s->errors;return 0;}
    if(s->count>=MNM_SEARCH_BUFFER||s->total>=MNM_SEARCH_RECORDS){++s->overflow;return 0;}
    unsigned* r=s->records[s->count++];for(unsigned i=0;i<320;++i)r[i]=0;
    r[0]=1;r[1]=++s->total;r[2]=s->world;r[3]=g[3];r[4]=kind;r[5]=s->outer;r[6]=site;r[7]=s->thread;r[8]=s->prior;r[9]=s->slot;r[10]=s->object;r[11]=s->epoch;r[12]=s->pool;r[13]=s->cells;r[14]=s->capacity;r[15]=s->target;
    if(call){for(unsigned i=0;i<6;++i)r[16+i]=call->args[i];r[22]=call->id;r[23]=call->context;r[24]=call->serial;
        if(call->budget&&!mnm_combat_word(read,context,call->budget,r+298)){++s->errors;return 0;}}
    if(!read(context,0x6df184,r+48,48)||!read(context,0x6c4bd0,r+64,0x269)){++s->errors;return 0;}
    for(unsigned i=0;i<3;++i)r[60+i]=g[4+i];r[63]=s->owner;
    for(unsigned i=0;i<64;++i)r[224+i]=actor[i];for(unsigned i=0;i<8;++i)r[288+i]=regs[i];r[296]=s->serial;
    if(!mnm_combat_word(read,context,s->object+0xd03,r+303)){++s->errors;return 0;}
    unsigned after[8];if(!mnm_combat_globals(read,context,after)){++s->errors;return 0;}
    for(unsigned i=0;i<8;++i)if(after[i]!=g[i]){++s->errors;return 0;}
    return r;
}
static void mnm_search_seal(unsigned* r){if(r)r[319]=mnm_search_hash(r);}
static int mnm_search_begin(MnmSearchState* s,MnmCombatRead read,void* context,unsigned thread,unsigned epoch,unsigned prior){
    if(s->phase||s->depth||s->outer_depth||s->count||s->world>=2048){++s->errors;return 0;}
    unsigned g[8],owner;if(!mnm_combat_globals(read,context,g)||!mnm_combat_word(read,context,0x644520,&owner)||owner>=8){++s->errors;return 0;}
    s->thread=thread;s->epoch=epoch;s->prior=prior;s->pool=g[0];s->cells=g[2];s->capacity=g[1];s->owner=owner;
    for(unsigned i=0;i<3;++i)s->dims[i]=g[4+i];++s->world;s->phase=1;return 1;
}
static void mnm_search_outer(MnmSearchState* s,MnmCombatRead read,void* context,unsigned thread,unsigned kind,const unsigned* regs){
    if(!s->phase||kind>2)return;if(thread!=s->thread){__sync_fetch_and_add(&s->foreign,1);return;}
    if(kind==1){
        if(s->outer_depth++){++s->errors;return;}s->outer=0;
        const unsigned object=regs[6];if(object<s->pool||(object-s->pool)%0xe4b||(object-s->pool)/0xe4b!=s->slot)return;
        unsigned a[64],t[64];if(mnm_combat_actor(read,context,s->pool,s->slot,a)!=1){++s->errors;return;}
        if(a[1]!=17||a[2]!=s->owner||a[14]!=3||(int)a[4]<=0||a[6]<1||a[6]>2||a[7]<1||a[7]>5||a[50]||a[52]>3||a[53]||a[54]||a[55])return;
        if(a[17]>=s->capacity||mnm_combat_actor(read,context,s->pool,a[17],t)!=1||t[2]>=8||t[2]==s->owner||(int)t[4]<=0)return;
        unsigned char hostile;if(!read(context,0x643a80+s->owner*340+0x18+t[2],&hostile,1)){++s->errors;return;}if(hostile)return;
        s->object=object;s->profile=a[5];s->target=a[17];s->outer=++s->outer_id;
        MnmSearchCall c={0};if(!read(context,regs[3]+8,c.args,20)){++s->errors;return;}
        mnm_search_seal(mnm_search_row(s,read,context,1,0x51a038,regs,&c));
    }else{
        if(!s->outer_depth){++s->errors;return;}--s->outer_depth;
        if(s->outer){if(s->depth||s->coarse.eligible)++s->errors;mnm_search_seal(mnm_search_row(s,read,context,2,0x51a03d,regs,0));s->outer=0;}
    }
}
static unsigned* mnm_search_probe(MnmSearchState* s,MnmCombatRead read,void* context,unsigned thread,unsigned kind,const unsigned* regs){
    if(!s->phase)return 0;if(thread!=s->thread){__sync_fetch_and_add(&s->foreign,1);return 0;}
    const unsigned sites[]={0,0,0,0x54b800,0x54be3f,0x513287,0x51328c,0x512da1,0x512ece,0x512f1d,0x512f61,0x54bb95};
    if(kind==3){
        ++s->serial;if(s->depth>=16){++s->errors;return 0;}MnmSearchCall* c=s->stack+s->depth++;for(unsigned i=0;i<sizeof(*c)/4;++i)((unsigned*)c)[i]=0;
        c->serial=s->serial;c->context=regs[6];
        if(!s->outer)return 0;
        if(!read(context,regs[3]+8,c->args,24)||c->args[0]!=s->object||c->context!=0x6c4bd0){++s->errors;return 0;}
        c->eligible=1;c->id=s->serial;c->budget=c->args[5];return mnm_search_row(s,read,context,kind,sites[kind],regs,c);
    }
    if(kind==4){
        if(!s->depth){++s->errors;return 0;}MnmSearchCall* c=s->stack+--s->depth;
        return c->eligible?mnm_search_row(s,read,context,kind,sites[kind],regs,c):0;
    }
    if(!s->outer)return 0;
    MnmSearchCall* c=0;
    if(kind==5){
        c=&s->coarse;if(c->eligible){++s->errors;return 0;}for(unsigned i=0;i<sizeof(*c)/4;++i)((unsigned*)c)[i]=0;
        c->eligible=1;if(!read(context,regs[3]+8,c->args,16)){++s->errors;return 0;}
    }else if(kind==6){c=&s->coarse;if(!c->eligible){++s->errors;return 0;}c->eligible=0;}
    else if(kind==11){if(!s->depth||!s->stack[s->depth-1].eligible||regs[2]!=0x6c4bd0){++s->errors;return 0;}c=s->stack+s->depth-1;}
    else if(kind<7||kind>10){++s->errors;return 0;}
    unsigned* r=mnm_search_row(s,read,context,kind,sites[kind],regs,c);if(!r)return 0;
    if(kind==6&&!mnm_combat_word(read,context,c->args[3]+16,r+300)){++s->errors;return 0;}
    if(kind==8){const unsigned sp=regs[3]+4;if(!mnm_combat_word(read,context,sp+0x18,r+300)||!mnm_combat_word(read,context,sp+0x10,r+301)||!mnm_combat_word(read,context,sp+0x14,r+302)){++s->errors;return 0;}}
    if(kind==9){r[300]=regs[4];r[301]=regs[1];}
    return r;
}
static int mnm_search_end(MnmSearchState* s,MnmCombatRead read,void* context,unsigned post){
    if(!s->phase)return 0;s->phase=0;if(s->depth||s->outer_depth||s->outer||s->coarse.eligible){++s->errors;return 0;}
    unsigned g[8];if(!mnm_combat_globals(read,context,g)||g[0]!=s->pool||g[2]!=s->cells||g[1]!=s->capacity){++s->errors;return 0;}
    if(s->count>=MNM_SEARCH_BUFFER||s->total>=MNM_SEARCH_RECORDS){++s->overflow;return 0;}
    unsigned* r=s->records[s->count++];for(unsigned i=0;i<320;++i)r[i]=0;r[0]=2;r[1]=++s->total;r[2]=s->world;r[3]=g[3];r[7]=s->thread;r[8]=s->prior;r[11]=s->epoch;r[12]=s->pool;r[13]=s->cells;r[14]=s->capacity;r[16]=post;r[17]=s->count-1;
    for(unsigned i=0;i<3;++i)r[60+i]=g[4+i];r[63]=s->owner;mnm_search_seal(r);return 1;
}
#endif
