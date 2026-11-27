/* Single-slot, read-only ordinary Move observer. Included after live identity.
 * MNMMOV01 uses little-endian words and an optional MNMWLD01 byte payload.
 * Allocator addresses are used locally to detect map changes.
 */
enum {
    MOVE_WORLD=1, MOVE_CAPTURE=2, MOVE_STOP=3, MOVE_REPLACED=4,
    MOVE_FENCE=5, MOVE_REJECTED=6, MOVE_CLOSED=7
};
static HANDLE move_shadow_file;
static unsigned move_shadow_sequence,move_shadow_epoch,move_shadow_cells,move_shadow_terrain;
static unsigned move_shadow_identity_epoch,move_shadow_submitted,move_shadow_stop;
static unsigned move_shadow_order,move_shadow_generation,move_shadow_current;
static unsigned move_shadow_captures,move_shadow_bytes;

static int move_shadow_emit(unsigned kind,unsigned order,unsigned generation,
                            const unsigned* goal,const unsigned char* body,unsigned bytes){
    if(!move_shadow_file)return 0;
    if(move_shadow_sequence>=16384)goto fail;
    const unsigned row[16]={
        kind,64+bytes,++move_shadow_sequence,move_shadow_epoch,combat_live_slot,generation,
        order,combat_live_identity.tick,goal?goal[0]:0,goal?goal[1]:0,goal?goal[2]:0,
        bytes?combat_live_hash(body,bytes):0,bytes,0,0,0
    };
    if(!combat_discovery_write(&move_shadow_file,row,16))return 0;
    if(bytes){
        unsigned wrote=0;
        if(!WriteFile(move_shadow_file,body,bytes,&wrote,0)||wrote!=bytes)goto fail;
    }
    return 1;
fail:
    CloseHandle(move_shadow_file);
    move_shadow_file=0;
    return 0;
}

static void move_shadow_boundary(void){
    if(!move_shadow_file)return;
    if(move_shadow_cells){
        move_shadow_emit(MOVE_WORLD,0,0,0,0,0);
        move_shadow_cells=0;
    }
    move_shadow_submitted=move_shadow_stop=move_shadow_order=move_shadow_current=0;
}

static void move_shadow_map(void){
    if(!move_shadow_file)return;
    const unsigned cells=get((void*)0x6c54dc),terrain=get((void*)0x65660c);
    if(!cells||!terrain){move_shadow_boundary();return;}
    if(move_shadow_cells==cells&&move_shadow_terrain==terrain&&
       move_shadow_identity_epoch==combat_live_identity.epoch)return;
    move_shadow_boundary();
    move_shadow_cells=cells;
    move_shadow_terrain=terrain;
    move_shadow_identity_epoch=combat_live_identity.epoch;
    ++move_shadow_epoch;
}

static void move_shadow_submit(unsigned slot,unsigned mode,int player){
    if(!move_shadow_file||slot!=combat_live_slot)return;
    move_shadow_submitted=player&&mode==2?combat_live_identity.submitted:0;
    move_shadow_stop=0;
}

static void move_shadow_commit(unsigned slot,unsigned address,unsigned kind){
    if(!move_shadow_file||slot!=combat_live_slot||kind!=5)return;
    const MnmLiveActor* a=combat_live_identity.actors+slot;
    if(!move_shadow_submitted||a->accepted_submission!=move_shadow_submitted)return;
    if(a->xyz[0]==get((void*)(address+8))&&a->xyz[1]==get((void*)(address+12))&&
       a->xyz[2]==get((void*)(address+16)))move_shadow_stop=a->order;
}

static void move_shadow_close(void){
    if(!move_shadow_file)return;
    move_shadow_emit(MOVE_CLOSED,0,0,0,0,0);
    if(move_shadow_file)CloseHandle(move_shadow_file);
    move_shadow_file=0;
}

static int move_shadow_open(const char* path){
    move_shadow_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(move_shadow_file==(HANDLE)-1){move_shadow_file=0;return 0;}
    const unsigned header[16]={0x4d4d4e4d,0x3130564f,1,64,combat_live_slot,53,8};
    return combat_discovery_write(&move_shadow_file,header,16);
}

static void move_shadow_sample(const unsigned* actor,unsigned owner){
    if(!move_shadow_file||!move_shadow_cells)return;
    const MnmLiveActor* a=combat_live_identity.actors+combat_live_slot;
    const int live=actor[0]==combat_live_slot&&actor[3]&&(int)actor[4]>0&&actor[2]==owner;
    const int changed=a->order!=move_shadow_order;
    const int matched=changed&&a->kind==2&&!a->pending&&move_shadow_submitted&&
                      move_shadow_submitted==a->accepted_submission;
    if(move_shadow_current){
        unsigned reason=0;
        if(!live||a->generation!=move_shadow_generation||!a->kind||a->pending)reason=MOVE_FENCE;
        else if(changed)reason=matched&&move_shadow_stop==a->order?MOVE_STOP:MOVE_REPLACED;
        if(reason){
            move_shadow_emit(reason,move_shadow_current,move_shadow_generation,0,0,0);
            move_shadow_current=0;
        }
    }
    move_shadow_order=a->order;
    if(!matched||!live||move_shadow_stop==a->order)return;
    move_shadow_submitted=0;
    /* Movement flags at +0x618 and +0x698 can change during the original
     * World update which consumes this order. The captured graph admits the
     * actor's ground profile and logical cell even after movement starts. */
    if((actor[1]!=10&&actor[1]!=17)||actor[6]<1||actor[6]>2||actor[7]<1||actor[7]>5||
       actor[50]||actor[52]>3||actor[53]||actor[54]||actor[55]||
       move_shadow_captures>=8)goto rejected;

    const unsigned epoch=combat_live_identity.epoch,generation=a->generation,order=a->order;
    const unsigned object=combat_live_identity.pool+combat_live_slot*0xe4b;
    const unsigned args[6]={object,a->xyz[0],a->xyz[1],a->xyz[2],0,0};
    /* Keep the existing attack capture buffer and its framing unchanged. */
    unsigned bytes=mnm_search_world(combat_trace_read,0,object,args,53,
                                   combat_live_buffer,MNM_SEARCH_WORLD_LIMIT);
    unsigned after[64];
    if(!bytes||move_shadow_bytes+bytes>32u*1024u*1024u||
       !combat_live_sync()||combat_live_identity.epoch!=epoch||a->generation!=generation||
       a->order!=order||a->pending||get((void*)0x6c54dc)!=move_shadow_cells||
       get((void*)0x65660c)!=move_shadow_terrain||get((void*)0x644520)!=owner||
       mnm_combat_actor(combat_trace_read,0,combat_live_identity.pool,combat_live_slot,after)<=0||
       !equal(after,actor,sizeof(after)))goto rejected;
    if(move_shadow_emit(MOVE_CAPTURE,a->order,a->generation,args+1,combat_live_buffer,bytes)){
        move_shadow_current=a->order;
        move_shadow_generation=a->generation;
        ++move_shadow_captures;
        move_shadow_bytes+=bytes;
    }
    return;
rejected:
    move_shadow_emit(MOVE_REJECTED,a->order,a->generation,a->xyz,0,0);
}
