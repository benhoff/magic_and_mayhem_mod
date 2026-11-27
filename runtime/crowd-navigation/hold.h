/* Optional post-arrival group-move policy for the pinned No-CD World. */
enum { HOLD_PENDING=1, HOLD_MOVING, HOLD_ARRIVED };
typedef struct {
    u32 state, session, generation, order, tick, pool, owner, type, profile, cells, terrain;
    u32 width, height;
    MnmCrowdCell goal;
} CrowdHold;
/* The entry prefilter checks only slot state. The C guard still validates
 * the actor pointer and complete live World identity before suppression. */
_Static_assert(sizeof(CrowdHold)==64&&HOLD_MOVING==2,"hold entry slot layout");
static CrowdHold crowd_holds[256] __asm__("mnm_hold_slots") __attribute__((used));
static u32 hold_count,hold_overflow;
static u32 hold_pending,hold_last_sample;
static u32 hold_arrived_slots[8],hold_arrival_session;
static u32 hold_rows[256][8];
static const u8 hold_call_bytes[]={0xe8,0xa6,0x55,0,0,0x85,0xc0,0x74,0x09};
static const u32 hold_original __asm__("mnm_hold_original") __attribute__((used))=0x51db30;

static void hold_record(u32 event,u32 slot,const CrowdHold* h) {
    if(hold_count==256){hold_overflow=1;return;}
    u32* r=hold_rows[hold_count++];
    r[0]=event;r[1]=h->session;r[2]=h->order;r[3]=get((void*)0x6c4830);r[4]=slot;
    r[5]=(u32)h->goal.x;r[6]=(u32)h->goal.y;r[7]=(u32)h->goal.z;
}

static void hold_disarm(u32 slot) {
    crowd_holds[slot].state=0;
    hold_arrived_slots[slot/32]&=~(1u<<(slot%32));
}

static int hold_has_arrivals(void) {
    if(!hold_enabled||hold_arrival_session!=session)return 0;
    for(u32 i=0;i<8;++i)if(hold_arrived_slots[i])return 1;
    return 0;
}

static void hold_invalidate(u32 slot) {
    CrowdHold* h=crowd_holds+slot;
    if(h->state==HOLD_ARRIVED)hold_record(2,slot,h);
    hold_disarm(slot);
}

static void hold_command(const u8* command) {
    if(readable(command,12)){
        u32 op=get(command+4), size=get(command+8);
        /* The original Region producer receives header-only World pause and
         * resume records. Actor orders and other records still invalidate. */
        if((op==26||op==27)&&size==12&&!get(command))return;
        if(size>=13&&size<=1048576&&readable(command,13)&&
           (op==5||op==6||op==7||op==10||op==11||op==12||op==13)){
            hold_invalidate(command[12]);return;
        }
    }
    for(u32 i=0;i<256;++i)hold_invalidate(i);
}

static void hold_arm(const CrowdFrame* f,u32 index,MnmCrowdCell goal,u32 tick) {
    const MnmCrowdActor* a=f->request.actors+index;
    if(!hold_enabled||crowd_equal(a->position,goal))return;
    u32 type=snapshot.actors[a->slot].type;
    if(!type||type>=24)return;
    hold_disarm(a->slot);
    crowd_holds[a->slot]=(CrowdHold){HOLD_PENDING,session,a->generation,f->request.order,
        tick,f->pool,f->owner,type,f->profiles[index],f->cells,f->terrain,
        a->width,a->height,goal};
    hold_pending=1;
}

/* The shared progress trace watches one cohort. Hold observes outstanding
 * actor orders independently at a bounded cadence on the captured World. */
static int hold_due(u32 tick) {
    return hold_enabled&&hold_pending&&
           (tick<hold_last_sample||tick-hold_last_sample>=5);
}

static void hold_sample(u32 pool,u32 tick) {
    if(!hold_due(tick))return;
    hold_last_sample=tick;
    hold_pending=0;
    u32 cells=get((void*)0x6c54dc),terrain=get((void*)0x65660c);
    for(u32 slot=0;slot<256;++slot) {
        CrowdHold* h=crowd_holds+slot;
        if(h->state!=HOLD_PENDING)continue;
        if(slot>=snapshot.count){h->state=0;continue;}
        const MnmRtsActor* actor=snapshot.actors+slot;
        u8* p=(void*)(pool+slot*0xe4b),parameters[22];
        if(h->session!=session||h->generation!=actor->generation||h->pool!=pool||
           h->owner!=snapshot.owner||h->owner!=actor->owner||!actor->active||
           actor->health<=0||h->type!=actor->type||h->profile!=get(p+0xac)||
           h->cells!=cells||h->terrain!=terrain||tick<h->tick||
           !crowd_profile(p,parameters)||h->width!=get(parameters+4)||
           h->height!=get(parameters)) {
            h->state=0;continue;
        }
        if(get(p+0x5ec)==2&&crowd_equal(crowd_cell(p+0x96b),h->goal))
            h->state=HOLD_MOVING;
        else hold_pending=1;
    }
}

static int hold_check(u32 slot,const u8* actor) {
    CrowdHold* h=crowd_holds+slot;
    if(h->state<HOLD_MOVING)return 0;
    if(h->session!=session||h->generation!=generations[slot]||
       h->pool!=get((void*)0x6def58)||h->owner!=get((void*)0x644520)||
       h->owner!=get(actor+0x174)||h->type!=get(actor+0xa8)||h->profile!=get(actor+0xac)||
       h->cells!=get((void*)0x6c54dc)||h->terrain!=get((void*)0x65660c)||
       get((void*)0x6c4830)<h->tick||!get(actor+4)||(int)get(actor+0xe4)<=0||
       !crowd_equal(crowd_cell(actor+8),h->goal)||
       !crowd_equal(crowd_cell(actor+0x96b),h->goal)||
       !crowd_equal(crowd_cell(actor+0xbc3),h->goal)){
        hold_disarm(slot);return 0;
    }
    const u8* queue=(void*)get(actor+0x8f9);
    if(get(actor+0x5ec)!=1||get(actor+0xfc)||get(actor+0x906)!=UINT32_MAX||
       get(actor+0x64c)!=UINT32_MAX||get(actor+0x6a8)!=UINT32_MAX||
       !readable(queue,12)||get(queue+8)){
        hold_disarm(slot);return 0;
    }
    if(h->state!=HOLD_ARRIVED){
        if(hold_arrival_session!=session){
            for(u32 i=0;i<8;++i)hold_arrived_slots[i]=0;
            hold_arrival_session=session;
        }
        hold_arrived_slots[slot/32]|=1u<<(slot%32);
        h->state=HOLD_ARRIVED;hold_record(1,slot,h);
    }
    return 1;
}

static int hold_select(const u8* actor) __asm__("mnm_hold_select") __attribute__((used,noinline));
static int hold_select(const u8* actor) {
    if(!hold_enabled||!enabled||!owner_thread)return 0;
    u32 error=GetLastError();int result=0;
    if(owner_thread==GetCurrentThreadId()&&readable(actor,0xe4b)){
        u32 slot=get(actor),count=get((void*)0x6df180),pool=get((void*)0x6def58);
        if(pool&&slot<count&&count<=256&&(u32)actor==pool+slot*0xe4b&&
           crowd_holds[slot].state>=HOLD_MOVING&&world())
            result=hold_check(slot,actor);
    }
    SetLastError(error);return result;
}

/* Forward the exact original CALL arguments and return PC on fallthrough.
 * On suppression only EAX becomes zero for the following TEST instruction. */
#define HOLD_SLOT_INVERSE 0x72cfcb63
#define HOLD_ASM_LITERAL_(value) #value
#define HOLD_ASM_LITERAL(value) HOLD_ASM_LITERAL_(value)
_Static_assert((u32)HOLD_SLOT_INVERSE*0xe4bu==1u,"hold actor stride inverse");
static void __attribute__((naked)) hold_entry(void) {
    __asm__ volatile(
        /* An actor offset times the modular inverse must be a slot <256.
         * Those slots times the stride fit without wrapping, so this also
         * rejects non-slot pointers before touching the actor. */
        "pushfl\n pushl %eax\n movl %ecx,%eax\n subl 0x6def58,%eax\n"
        "imull $" HOLD_ASM_LITERAL(HOLD_SLOT_INVERSE) ",%eax\n cmpl $256,%eax\n jae 2f\n"
        "shll $6,%eax\n cmpl $2,mnm_hold_slots(%eax)\n jb 2f\n"
        "popl %eax\n popfl\n"
        "pushfl\n pushal\n movl %esp,%ebx\n"
        /* Preserve x87, MXCSR and XMM as in the World tick bridge. */
        "subl $271,%esp\n andl $-16,%esp\n fnsave (%esp)\n"
        "movups %xmm0,112(%esp)\n movups %xmm1,128(%esp)\n"
        "movups %xmm2,144(%esp)\n movups %xmm3,160(%esp)\n"
        "movups %xmm4,176(%esp)\n movups %xmm5,192(%esp)\n"
        "movups %xmm6,208(%esp)\n movups %xmm7,224(%esp)\n stmxcsr 240(%esp)\n cld\n"
        "subl $12,%esp\n pushl 24(%ebx)\n call mnm_hold_select\n addl $16,%esp\n"
        "frstor (%esp)\n ldmxcsr 240(%esp)\n"
        "movups 112(%esp),%xmm0\n movups 128(%esp),%xmm1\n"
        "movups 144(%esp),%xmm2\n movups 160(%esp),%xmm3\n"
        "movups 176(%esp),%xmm4\n movups 192(%esp),%xmm5\n"
        "movups 208(%esp),%xmm6\n movups 224(%esp),%xmm7\n"
        "movl %ebx,%esp\n"
        "testl %eax,%eax\n jnz 1f\n popal\n popfl\n jmp *mnm_hold_original\n"
        "1: movl $0,28(%esp)\n popal\n popfl\n ret\n"
        "2: popl %eax\n popfl\n jmp *mnm_hold_original\n");
}
#undef HOLD_ASM_LITERAL
#undef HOLD_ASM_LITERAL_
#undef HOLD_SLOT_INVERSE

static void hold_close(void) {
    char path[2048];
    u32 n=GetEnvironmentVariableA("MNM_CROWD_HOLD_TRACE",path,sizeof(path)),written=0;
    if(!n||n>=sizeof(path))return;
    HANDLE file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(file==(HANDLE)-1)return;
    const u32 header[]={0x484d4e4d,0x31444c4f,1,32};
    const u32 end[]={0x454d4e4d,0x3130444e,hold_count,hold_overflow};
    u32 size=hold_count*sizeof(*hold_rows);
    if(WriteFile(file,header,sizeof(header),&written,0)&&written==sizeof(header)&&
       (!size||(WriteFile(file,hold_rows,size,&written,0)&&written==size)))
        WriteFile(file,end,sizeof(end),&written,0);
    CloseHandle(file);
}
