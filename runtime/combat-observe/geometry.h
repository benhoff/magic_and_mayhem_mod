/* Frozen read-only geometry, 40209ca7 layout. Included after capture.h.
 * No engine helpers are called. Failure returns no usable packet. */
#ifndef MNM_COMBAT_GEOMETRY_H
#define MNM_COMBAT_GEOMETRY_H
#define MNM_GEOMETRY_PACKET_LIMIT (32u*1024u*1024u)
#define MNM_GEOMETRY_FILE_LIMIT (64u*1024u*1024u)
static int mnm_geometry_due(unsigned sequence) {
    const unsigned samples[]={1,64,78,79,80,128,256,512};
    for(unsigned i=0;i<8;++i)if(sequence==samples[i])return 1;
    return 0;
}
static unsigned mnm_geometry_capture(MnmCombatRead read,void* context,const MnmCombatWord* frame,
                                     unsigned char* output,unsigned capacity) {
    MnmCombatWord before[8],after[8],owner,terrain,plane,boundary;
    if(!output||capacity<144||!mnm_combat_globals(read,context,before))return 0;
    if(frame[0]!=1||frame[9]>256||frame[9]>before[1]||!frame[1]||!frame[2]||!frame[5]||
       frame[3]!=before[3]||frame[6]!=before[0]||frame[7]!=before[2]||frame[8]!=before[1])return 0;
    for(unsigned i=0;i<3;++i)if(frame[10+i]!=before[4+i])return 0;
    if(!mnm_combat_word(read,context,0x644520,&owner)||owner>=8||
       !mnm_combat_word(read,context,0x65660c,&terrain)||!terrain||
       !mnm_combat_word(read,context,0x6c54a0,&plane)||plane!=before[4]*before[5]||
       !mnm_combat_word(read,context,0x6c5c80,&boundary)||boundary>before[6])return 0;
    const unsigned rows=before[5]*4,layers=before[6]*4,cells=plane*before[6]*12,actors=frame[9]*256;
    unsigned cursor=128;
    if(cells>24u*1024u*1024u||cursor+rows+layers+cells+actors+16>capacity)return 0;
    if(!read(context,0x6cb942,output+cursor,rows))return 0;
    for(unsigned i=0;i<before[5];++i)if(mnm_combat_get(output+cursor+i*4)!=i*before[4])return 0;
    cursor+=rows;
    if(!read(context,0x6cb8c2,output+cursor,layers))return 0;
    for(unsigned i=0;i<before[6];++i)if(mnm_combat_get(output+cursor+i*4)!=i*plane)return 0;
    cursor+=layers;
    if(!read(context,before[2],output+cursor,cells))return 0;
    unsigned terrain_count=1;
    for(unsigned i=0;i<cells;i+=12){unsigned id=output[cursor+i]|((unsigned)output[cursor+i+1]<<8);if(id>=terrain_count)terrain_count=id+1;}
    cursor+=cells;
    if(terrain_count>4096||cursor+terrain_count*0x164+actors+16>capacity)return 0;
    if(!read(context,terrain,output+cursor,terrain_count*0x164))return 0;
    cursor+=terrain_count*0x164;
    for(unsigned i=0;i<actors;++i)output[cursor+i]=((const unsigned char*)(frame+16))[i];
    cursor+=actors;
    MnmCombatWord h[32]={1,cursor+16,frame[1],frame[2],frame[3],frame[5],before[0],before[2],before[1],frame[9],
        before[4],before[5],before[6],owner,0,plane,boundary,terrain,terrain_count,rows,layers,cells,terrain_count*0x164,actors,1,0,0,0,0,0,0,0};
    for(unsigned i=0;i<8;++i){unsigned char relation;if(!read(context,0x643a80+owner*340+0x18+i,&relation,1))return 0;if(!relation)h[14]|=1u<<i;}
    /* Re-read all actor projections, including inactive slots, before accepting
     * the binding. Relation is derived separately by the combat collector. */
    unsigned count=0;
    for(unsigned slot=0;slot<before[1];++slot){
        MnmCombatWord row[64];int result=mnm_combat_actor(read,context,before[0],slot,row);
        if(result<0)return 0;if(!result)continue;
        if(count>=frame[9])return 0;
        for(unsigned i=0;i<64;++i)if(i!=51&&row[i]!=frame[16+count*64+i])return 0;
        ++count;
    }
    if(count!=frame[9]||!mnm_combat_globals(read,context,after))return 0;
    for(unsigned i=0;i<8;++i)if(before[i]!=after[i])return 0;
    const unsigned addresses[]={0x644520,0x65660c,0x6c54a0,0x6c5c80};
    const unsigned values[]={owner,terrain,plane,boundary};
    for(unsigned i=0;i<4;++i){unsigned value;if(!mnm_combat_word(read,context,addresses[i],&value)||value!=values[i])return 0;}
    for(unsigned i=0;i<before[5];++i){unsigned value;if(!mnm_combat_word(read,context,0x6cb942+i*4,&value)||value!=i*before[4])return 0;}
    for(unsigned i=0;i<before[6];++i){unsigned value;if(!mnm_combat_word(read,context,0x6cb8c2+i*4,&value)||value!=i*plane)return 0;}
    unsigned mask=0;
    for(unsigned i=0;i<8;++i){unsigned char relation;if(!read(context,0x643a80+owner*340+0x18+i,&relation,1))return 0;if(!relation)mask|=1u<<i;}
    if(mask!=h[14])return 0;
    for(unsigned i=0;i<32;++i)for(unsigned j=0;j<4;++j)output[i*4+j]=(unsigned char)(h[i]>>(j*8));
    unsigned hash=2166136261u;
    for(unsigned i=0;i<cursor;++i)hash=(hash^output[i])*16777619u;
    const unsigned end[]={2,frame[1],cursor+16,hash};
    for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)output[cursor+i*4+j]=(unsigned char)(end[i]>>(j*8));
    return cursor+16;
}
#endif
