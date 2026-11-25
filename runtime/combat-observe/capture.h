/* Read-only 40209ca7-build telemetry. No game calls, orders or simulation writes.
 * The caller supplies a settled, post-World engine-thread observation point.
 * Words are serialized little endian by the sink; pointers are diagnostic tokens.
 */
#ifndef MNM_COMBAT_CAPTURE_H
#define MNM_COMBAT_CAPTURE_H
typedef unsigned int MnmCombatWord;
typedef int (*MnmCombatRead)(void*,MnmCombatWord,void*,MnmCombatWord);
enum { MNM_COMBAT_MAX_ACTORS=256, MNM_COMBAT_WORDS=64, MNM_COMBAT_FRAMES=512,
       MNM_COMBAT_FRAME_WORDS=16+MNM_COMBAT_MAX_ACTORS*MNM_COMBAT_WORDS+16 };
typedef struct {
    MnmCombatWord frames,epoch,last_tick,pool,cells,capacity,dimensions[3];
    MnmCombatWord rejected,duplicates,untriggered,started,discontinuous;
    MnmCombatWord words[MNM_COMBAT_FRAME_WORDS];
} MnmCombatCapture;
static MnmCombatWord mnm_combat_get(const unsigned char* p) {
    return (MnmCombatWord)p[0]|((MnmCombatWord)p[1]<<8)|
        ((MnmCombatWord)p[2]<<16)|((MnmCombatWord)p[3]<<24);
}
static int mnm_combat_word(MnmCombatRead read,void* context,MnmCombatWord at,MnmCombatWord* out) {
    unsigned char b[4];if(!read(context,at,b,4))return 0;*out=mnm_combat_get(b);return 1;
}
static int mnm_combat_globals(MnmCombatRead read,void* context,MnmCombatWord* out) {
    const MnmCombatWord addresses[]={0x6def58,0x6def5c,0x6c54dc,0x6c4830,0x6c5494,0x6c5498,0x6c549c,0x5e1780};
    for(unsigned i=0;i<8;++i)if(!mnm_combat_word(read,context,addresses[i],out+i))return 0;
    return out[0]&&out[1]&&out[1]<=256&&out[2]&&out[4]>=4&&out[4]<=256&&
        out[5]>=4&&out[5]<=256&&out[6]>=1&&out[6]<=32&&out[6]==out[7]&&
        out[0]+out[1]*0xe4b>=out[0];
}
static int mnm_combat_actor(MnmCombatRead read,void* context,MnmCombatWord base,
                            MnmCombatWord slot,MnmCombatWord* row) {
    unsigned char actor[0xe4b],profile[0x48];
    if(!read(context,base+slot*0xe4b,actor,sizeof(actor)))return -1;
    if(!mnm_combat_get(actor+4))return 0;
    if(mnm_combat_get(actor)!=slot)return -1;
    for(unsigned i=0;i<64;++i)row[i]=0;
    const unsigned offsets[]={0,0xa8,0x174,4,0xe4,0xac,0,0,8,12,16,0x14,0x18,0x1c,
        0x5ec,0x5f0,0x5fc,0x64c,0x650,0x654,0x658,0x96b,0x96f,0x973,0x977,0x97b,
        0,0,0,0,0xb3f,0xb43,0xb67,0xb6b,0x618,0x698,0x664,0x668,0x66c,0x688,
        0x694,0x6ac,0xb6f,0x6ec,0x6f0,0x6f4,0x6f8,0x6fc,0x700,0x608};
    for(unsigned i=0;i<sizeof(offsets)/sizeof(*offsets);++i)row[i]=mnm_combat_get(actor+offsets[i]);
    /* These are derived route fields, not offset-zero actor reads. Idle actors
     * with nonzero slots must have an absent next-point flag and zero payload. */
    for(unsigned i=26;i<=29;++i)row[i]=0;
    if(!row[5]||!read(context,row[5],profile,sizeof(profile)))return -1;
    row[6]=mnm_combat_get(profile+8);row[7]=mnm_combat_get(profile+12);
    row[50]=mnm_combat_get(profile+0x3c);row[51]=0xffffffff;
    row[52]=mnm_combat_get(profile+0x44);row[53]=mnm_combat_get(actor+0x104);row[54]=actor[0x723];
    row[55]=mnm_combat_get(actor+0x798);
    for(unsigned i=0;i<3;++i)row[56+i]=mnm_combat_get(actor+0xb77+i*4);
    row[59]=actor[0x71c];row[60]=actor[0x71d];row[61]=actor[0x901];
    row[62]=mnm_combat_get(actor+0x906);row[63]=mnm_combat_get(actor+0xe8);
    if(row[25]&&row[25]<=16&&row[24]<row[25]) {
        for(unsigned i=0;i<3;++i)row[26+i]=mnm_combat_get(actor+0x97f+row[24]*28+i*4);
        row[29]=1;
    }
    return 1;
}
/* Returns word count for one complete frame, 0 for a skipped/refused sample.
 * No frame is emitted after the bound. Caller must invalidate continuity when
 * the World observation point is not settled (including load/menu transitions).
 */
static unsigned mnm_combat_capture(MnmCombatCapture* s,MnmCombatRead read,void* context,
                                    MnmCombatWord thread,MnmCombatWord milliseconds) {
    MnmCombatWord before[8],after[8];
    if(s->frames>=MNM_COMBAT_FRAMES)return 0;
    if(!mnm_combat_globals(read,context,before))goto reject;
    int changed=s->discontinuous||!s->epoch||s->pool!=before[0]||s->capacity!=before[1]||
        s->cells!=before[2]||s->dimensions[0]!=before[4]||s->dimensions[1]!=before[5]||
        s->dimensions[2]!=before[6]||before[3]<s->last_tick;
    if(!changed&&before[3]==s->last_tick){++s->duplicates;return 0;}
    MnmCombatWord count=0;
    for(MnmCombatWord slot=0;slot<before[1];++slot) {
        int result=mnm_combat_actor(read,context,before[0],slot,s->words+16+count*64);
        if(result<0)goto reject;
        count+=(result!=0);
    }
    MnmCombatWord trigger=0xffffffff;
    for(MnmCombatWord i=0;i<count;++i) {
        MnmCombatWord* a=s->words+16+i*64;
        if(a[2]>7||a[14]!=3||(int)a[4]<=0)continue;
        for(MnmCombatWord j=0;j<count;++j) {
            MnmCombatWord* t=s->words+16+j*64;
            if(t[0]!=a[17]||t[0]==a[0]||t[2]>7||(int)t[4]<=0)continue;
            unsigned char relation;
            if(!read(context,0x643a80+a[2]*340+0x18+t[2],&relation,1))goto reject;
            a[51]=relation;
            if(relation)continue;
            for(MnmCombatWord k=0;k<i;++k) {
                MnmCombatWord* peer=s->words+16+k*64;
                if(peer[14]==3&&peer[2]==a[2]&&peer[17]==a[17]&&(int)peer[4]>0&&peer[51]==0)
                    trigger=a[17];
            }
        }
    }
    if(!mnm_combat_globals(read,context,after))goto reject;
    for(unsigned i=0;i<8;++i)if(before[i]!=after[i])goto reject;
    if(changed)++s->epoch;
    s->discontinuous=0;s->pool=before[0];s->capacity=before[1];s->cells=before[2];s->last_tick=before[3];
    for(unsigned i=0;i<3;++i)s->dimensions[i]=before[4+i];
    if(!s->started&&trigger==0xffffffff){++s->untriggered;return 0;}
    s->started=1;
    MnmCombatWord* h=s->words;
    for(unsigned i=0;i<16;++i)h[i]=0;
    h[0]=1;h[1]=++s->frames;h[2]=s->epoch;h[3]=before[3];h[4]=milliseconds;h[5]=thread;
    h[6]=before[0];h[7]=before[2];h[8]=before[1];h[9]=count;
    for(unsigned i=0;i<3;++i)h[10+i]=before[4+i];
    h[13]=trigger;h[14]=1;h[15]=16+count*64+16;
    MnmCombatWord hash=2166136261u;
    for(unsigned i=0;i<16+count*64;++i)for(unsigned j=0;j<4;++j)hash=(hash^((h[i]>>(j*8))&255))*16777619u;
    MnmCombatWord* end=h+16+count*64;
    for(unsigned i=0;i<16;++i)end[i]=0;
    end[0]=2;end[1]=s->frames;end[2]=s->epoch;end[3]=before[3];end[9]=count;end[15]=hash;
    return h[15];
reject:
    ++s->rejected;s->discontinuous=1;return 0;
}
#endif
