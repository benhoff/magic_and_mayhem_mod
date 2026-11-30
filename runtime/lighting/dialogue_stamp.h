/* The four script-event paths call the same maximum stamp with index 33, then
 * immediately copy the work field to the published field themselves. */
API u32 WIN GetCurrentThreadId(void);
static u32 dialogue_thread;
static const u32 dialogue_calls[] = {0x5670b1, 0x567533, 0x56760b, 0x567c7f};

static void recordDialogueStamp(u32 map,u32 caller,u32 column,u32 row,u32 layer) {
    u32* shadow=publication_shadow;
    if (!dialogue_thread || dialogue_thread!=GetCurrentThreadId() || !shadow ||
        busy || sessionPhase()!=MNM_LS_IDLE || map!=0x6c5490)
        return;

    const u32 count=shadow[MNM_LPS_DIALOGUE_COUNT];
    if (count>=MNM_LPS_DIALOGUE_RECORDS) {
        if (shadow[MNM_LPS_DIALOGUE_DROPPED]!=0xffffffffu) ++shadow[MNM_LPS_DIALOGUE_DROPPED];
        shadow[MNM_LPS_DIALOGUE_SEQUENCE]=0;
        return;
    }
    u32* event=(u32*)((u8*)shadow+mnm_lps_dialogue_serial(count));
    const u32 tick=get((const void*)0x6c4830);
    event[MNM_LPD_SEQUENCE]=sequence;
    event[MNM_LPD_GENERATION]=delta_generation;
    event[MNM_LPD_TICK]=tick;
    event[MNM_LPD_CALLER]=caller;
    event[MNM_LPD_COLUMN]=column;
    event[MNM_LPD_ROW]=row;
    event[MNM_LPD_LAYER]=layer;
    event[MNM_LPD_RESULT]=MNM_LPD_UNAVAILABLE;

    if (shadow[MNM_LPS_ACCEPTED] && shadow[MNM_LPS_ACCEPTED]==sequence &&
        shadow[MNM_LPS_SEQUENCE]==sequence && shadow[MNM_LPS_GENERATION]==delta_generation &&
        shadow[MNM_LPS_TICK]==tick && delta_sequence==sequence &&
        equal((const void*)(map+0x7cc),delta_fields,sizeof(delta_fields))) {
        sessionPublish(MNM_LPS_DIALOGUE_REQUEST);
        if (sessionWait(MNM_LPS_DIALOGUE_REPLY)) sessionPublish(MNM_LS_IDLE);
    }
    __atomic_store_n(shadow+MNM_LPS_DIALOGUE_COUNT,count+1,__ATOMIC_RELEASE);
}

static void __attribute__((thiscall,noinline)) dialogueStamp(void* receiver,u32 column,u32 row,
                                                            u32 layer,u32 index) {
    typedef void(__attribute__((thiscall))*Stamp)(void*,u32,u32,u32,u32);
    const u32 caller=(u32)__builtin_return_address(0)-5;
    ((Stamp)0x4f2140)(receiver,column,row,layer,index);
    const u32 error=GetLastError();
    if (index==33) recordDialogueStamp((u32)receiver,caller,column,row,layer);
    SetLastError(error);
}

static int installDialogueStamps(void) {
    for (u32 i=0;i<sizeof(dialogue_calls)/sizeof(*dialogue_calls);++i) {
        const u32 site=dialogue_calls[i];
        const u8* instruction=(const u8*)site;
        if (*instruction!=0xe8 || get(instruction+1)!=0x4f2140u-site-5) return 0;
    }
    u32 old,unused;
    const u32 start=dialogue_calls[0], length=dialogue_calls[3]+5-start;
    if (!VirtualProtect((void*)start,length,0x40,&old)) return 0;
    for (u32 i=0;i<sizeof(dialogue_calls)/sizeof(*dialogue_calls);++i) {
        const u32 site=dialogue_calls[i];
        put((void*)(site+1),(u32)&dialogueStamp-site-5);
    }
    FlushInstructionCache(GetCurrentProcess(),(const void*)start,length);
    VirtualProtect((void*)start,length,old,&unused);
    return 1;
}
