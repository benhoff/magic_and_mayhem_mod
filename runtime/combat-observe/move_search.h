/* MNMOMS01 contains initialized calls. MNMOMS02 also retains consecutive
 * cached continuations for an accepted ordinary Move.
 * Raw route scratch has no host pointers. Address fields identify the pinned
 * original caller, receiver and map cells for offline evidence joins.
 */
enum { MOVE_SEARCH_WORDS=24, MOVE_SEARCH_ROUTE=0x20c, MOVE_SEARCH_CAP=4, MOVE_SEQUENCE_CAP=16, MOVE_SEQUENCE_BYTES=56*1024*1024 };
typedef struct {
    unsigned stack,object,receiver,budget,owner,cells,terrain;
    unsigned epoch,generation,order,submission,tick,caller,before,stop,world_bytes;
    unsigned init,predecessor,start[3];
} MoveSearchCall;
static MoveSearchCall move_search_call,move_search_previous;
static HANDLE move_search_file;
static u8* move_search_buffer;
static unsigned move_search_count,move_search_order,move_search_sequence,move_search_bytes;

static void move_search_close(unsigned reason){
    move_search_probe=0;
    move_search_thread=0;
    move_search_call.stack=move_search_previous.stack=0;
    if(!move_search_file)return;
    const unsigned footer[16]={0,move_search_count,reason};
    combat_discovery_write(&move_search_file,footer,16);
    if(move_search_file)CloseHandle(move_search_file);
    move_search_file=0;
}

static void move_search_end(void){
    move_search_thread=0;
    move_search_call.stack=0;
}

static int move_search_current(const MoveSearchCall* call){
    if(!combat_live_sync())return 0;
    const MnmLiveActor* actor=combat_live_identity.actors+combat_live_slot;
    return combat_live_identity.epoch==call->epoch&&combat_live_identity.tick==call->tick&&
           combat_live_identity.pool+combat_live_slot*0xe4b==call->object&&
           actor->generation==call->generation&&actor->order==call->order&&actor->kind==2&&
           !actor->pending&&actor->accepted_submission==call->submission&&
           get((void*)0x6c54dc)==call->cells&&get((void*)0x65660c)==call->terrain&&
           get((void*)0x644520)==call->owner;
}

static void move_search_enter(const unsigned* regs){
    MoveSearchCall* call=&move_search_call;
    if(call->stack){call->stack=move_search_previous.stack=0;return;}
    if(!combat_live_installed)return;
    unsigned entry[7];
    const unsigned stack=regs[3]+4,receiver=regs[6];
    if(!combat_trace_read(0,stack,entry,sizeof(entry))){
        if(receiver==0x6c4bd0)move_search_previous.stack=0;
        return;
    }
    const unsigned caller=entry[0],object=entry[1];
    const MoveSearchCall* prior=&move_search_previous;
    const unsigned previous=prior->stack;
    /* Any entry using this receiver consumes its eligibility. Only a sealed
     * exhausted call can arm another native replay slice. */
    if(receiver==0x6c4bd0)move_search_previous.stack=0;
    if(move_search_sequence&&(caller!=0x5131b8||receiver!=0x6c4bd0||entry[2]!=1))return;
    if(object!=combat_live_identity.pool+combat_live_slot*0xe4b||
       !((caller==0x512852&&receiver==0x690148)||(caller==0x5131b8&&receiver==0x6c4bd0))||
       !combat_live_sync()||combat_live_slot>=combat_live_rts[9]||
       object!=combat_live_identity.pool+combat_live_slot*0xe4b)return;
    const MnmLiveActor* actor=combat_live_identity.actors+combat_live_slot;
    if(!actor->order||actor->kind!=2||
       actor->pending||!actor->accepted_submission)return;
    for(unsigned i=0;i<3;++i)if(entry[3+i]!=actor->xyz[i])return;

    unsigned owner,shape[64],budget;
    u8 init;
    if(!combat_trace_read(0,receiver+0x20c,&init,1)||init>1||(!move_search_sequence&&!init)||
       !mnm_combat_word(combat_trace_read,0,entry[6],&budget)||!budget||budget>4096||
       !mnm_combat_word(combat_trace_read,0,0x644520,&owner)||owner>=8||
       mnm_combat_actor(combat_trace_read,0,combat_live_identity.pool,combat_live_slot,shape)!=1||
       shape[2]!=owner||(int)shape[4]<=0||(shape[1]!=10&&shape[1]!=17)||
       shape[6]<1||shape[6]>2||shape[7]<1||shape[7]>5||
       shape[50]||shape[52]>3||shape[53]||shape[54]||shape[55])return;
    if(entry[3]==shape[8]&&entry[4]==shape[9]&&entry[5]==shape[10])return;
    const unsigned overhead=MOVE_SEARCH_WORDS*4+MOVE_SEARCH_ROUTE;
    const unsigned cells=get((void*)0x6c54dc),terrain=get((void*)0x65660c);
    unsigned predecessor=0;
    if(init){
        if(actor->order==move_search_order)return;
        move_search_order=actor->order;
    }else{
        if(!previous||prior->object!=object||prior->epoch!=combat_live_identity.epoch||
           prior->generation!=actor->generation||prior->order!=actor->order||
           prior->submission!=actor->accepted_submission||prior->owner!=owner||
           prior->cells!=cells||prior->terrain!=terrain||!equal(prior->start,shape+8,12))return;
        predecessor=previous;
    }
    const MoveSearchCall next={stack,object,receiver,entry[6],owner,cells,terrain,
         combat_live_identity.epoch,actor->generation,actor->order,actor->accepted_submission,
         combat_live_identity.tick,caller,budget,0,0,init,predecessor,{shape[8],shape[9],shape[10]}};
    copy(call,&next,sizeof(next));
    call->world_bytes=mnm_search_world(combat_trace_read,0,object,entry+1,budget,
                                     move_search_buffer+overhead,MNM_SEARCH_WORLD_LIMIT-overhead);
    if(!call->world_bytes||!move_search_current(call))call->stack=0;
}

static void move_search_observe(unsigned kind,const unsigned* regs){
    MoveSearchCall* call=&move_search_call;
    if(kind==3){move_search_enter(regs);return;}
    if(!call->stack)return;
    if(kind==11){
        unsigned queued;
        u8 flag;
        if(regs[2]!=call->receiver||call->stop||
           !combat_trace_read(0,call->receiver+0x20c,&flag,1)||flag>1||
           !mnm_combat_word(combat_trace_read,0,call->receiver+0x22d,&queued)){
            call->stack=0;
            return;
        }
        call->stop=!flag?1:!queued?2:3;
    }else if(kind==4){
        const unsigned stack=regs[3]+4+0xd4;
        unsigned caller,budget,best;
        u8 flag;
        unsigned* row=(unsigned*)move_search_buffer;
        u8* route=(u8*)(row+MOVE_SEARCH_WORDS);
        const u8* body=route+MOVE_SEARCH_ROUTE;
        if(stack!=call->stack||!call->stop||
           !mnm_combat_word(combat_trace_read,0,stack,&caller)||caller!=call->caller||
           !mnm_combat_word(combat_trace_read,0,call->budget,&budget)||budget>call->before||
           !combat_trace_read(0,call->receiver,route,MOVE_SEARCH_ROUTE)||get(route+16)>16||
           !combat_trace_read(0,call->receiver+0x20c,&flag,1)||flag!=(call->stop!=1)||
           !mnm_combat_word(combat_trace_read,0,call->receiver+0x215,&best)||!move_search_current(call)){
            call->stack=0;
            return;
        }
        const unsigned size=MOVE_SEARCH_WORDS*4+MOVE_SEARCH_ROUTE+call->world_bytes;
        const unsigned words[MOVE_SEARCH_WORDS]={
            size,move_search_count+1,call->epoch,combat_live_slot,call->generation,call->order,
            call->submission,call->tick,caller,call->receiver,call->init,call->before,budget,call->stop,
            flag,best,call->world_bytes,combat_live_hash(body,call->world_bytes),
            combat_live_hash(route,MOVE_SEARCH_ROUTE),0,0,0,0,0
        };
        copy(row,words,sizeof(words));
        if(move_search_sequence){
            if(size>MOVE_SEQUENCE_BYTES-move_search_bytes){move_search_close(1);return;}
            if(!mnm_combat_word(combat_trace_read,0,call->receiver+0x211,row+19)||
               !mnm_combat_word(combat_trace_read,0,call->receiver+0x265,row+20)){
                call->stack=0;
                return;
            }
            row[21]=call->predecessor;
        }
        row[MOVE_SEARCH_WORDS-1]=combat_live_hash(row,(MOVE_SEARCH_WORDS-1)*4);
        call->stack=0;
        unsigned wrote=0;
        if(!WriteFile(move_search_file,move_search_buffer,size,&wrote,0)||wrote!=size)move_search_close(3);
        else{
            ++move_search_count;
            move_search_bytes+=size;
            if(move_search_sequence&&call->stop==1){
                copy(&move_search_previous,call,sizeof(*call));
                move_search_previous.stack=move_search_count;
            }
            if(move_search_count==(move_search_sequence?MOVE_SEQUENCE_CAP:MOVE_SEARCH_CAP))move_search_close(1);
        }
    }
}

static int move_search_open(void){
    char path[2048];
    const unsigned n=GetEnvironmentVariableA("MNM_ORDINARY_SEARCH_TRACE",path,sizeof(path));
    if(!n)return 1;
    if(n>=sizeof(path)||!move_shadow_file||combat_search_file||!combat_search_sites_match(1))return 0;
    char mode[2];
    const unsigned choice=GetEnvironmentVariableA("MNM_ORDINARY_CONTINUATION",mode,sizeof(mode));
    if(choice&&(choice!=1||mode[0]!='1'))return 0;
    move_search_sequence=choice==1;
    move_search_buffer=VirtualAlloc(0,MNM_SEARCH_WORLD_LIMIT,0x3000,4);
    if(!move_search_buffer)return 0;
    move_search_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(move_search_file==(HANDLE)-1){move_search_file=0;return 0;}
    const unsigned header[16]={0x4f4d4e4d,move_search_sequence?0x3230534d:0x3130534d,
                                move_search_sequence?2:1,MOVE_SEARCH_WORDS,MOVE_SEARCH_ROUTE,
                                move_search_sequence?MOVE_SEQUENCE_CAP:MOVE_SEARCH_CAP,combat_live_slot,0x40209ca7};
    if(!combat_discovery_write(&move_search_file,header,16)||!combat_search_install(1)){
        move_search_close(3);
        return 0;
    }
    move_search_probe=move_search_observe;
    return 1;
}
