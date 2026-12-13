// SM06. Keep the SM05 World and expiry path. Run the creatorless branch
// of the engine's effect spawn service for both generations of slot zero.
#include "scene-reuse.c"

enum { definition=0x6a5f80+7*0x5c9, request=0x7e8000, retry=0x7e8400 };
static U METHOD loaded(U self,U type,U animation) {
    assert(self==definition && type==7 && animation==W(0x5c7144+4*7));
    return 1;
}
static void METHOD one(U self,U arg) { (void)self; (void)arg; }
static void METHOD two(U self,U a,U b) { (void)self; (void)a; (void)b; }
static U METHOD valid(U self,U x,U y,U z) {
    assert(self==actor && W(actor+8)==x && !y && !z);
    return 1;
}

static void isolate(void) {
    // Private catalog and clip in place of asset loading. No external
    // registration, terrain support query, style manager or histogram storage.
    probe(0x5062c9,0x5055a0,(U)loaded);
    probe(0x5064c5,0x416590,(U)one);
    probe(0x506522,0x54ddf0,(U)neutral);
    probe(0x506551,0x54dad0,(U)one);
    probe(0x50655a,0x54dad0,(U)one);
    probe(0x506562,0x54dcb0,(U)one);
    probe(0x506c97,0x414890,(U)valid);
    probe(0x506cb2,0x50ab30,(U)neutral);
    probe(0x506cf7,0x58f750,(U)two);
    probe(0x506d06,0x58f7f0,(U)one);
    probe(0x506d14,0x58f830,(U)one);
    probe(0x506d1b,0x58f890,(U)neutral);
}

static U retrying;
static U METHOD checkSpace(U self,U x,U y,U z,U h,U w,U except) {
    U phase=retrying ? 12 : 0x4f13f0;
    observe(phase,self,x);
    U result=((U (METHOD *)(U,U,U,U,U,U,U))0x4f13f0)(self,x,y,z,h,w,except);
    observe(phase|0x80000000u,self,result);
    return result;
}
WRAP(freeSlot,0x52a640,(U self),(self))
WATCH(baseline,0x5065e0)
WRAP(expirySlot,0x49cdb0,(U self),(self))
static void METHOD expiryEffect(U self,U index) {
    observe(0x49d070,self,index);
    ((void (METHOD *)(U,U))0x49d070)(self,index);
    observe(0x8049d070,self,index);
}

static void METHOD position(U self,U x,U y,U z,U type) {
    observe(0x5070e0,self,x);
    ((void (METHOD *)(U,U,U,U,U))0x5070e0)(self,x,y,z,type);
    observe(0x805070e0,self,x);
}
static void METHOD attach(U self,U x,U y,U z) {
    observe(0x509230,self,x);
    ((void (METHOD *)(U,U,U,U))0x509230)(self,x,y,z);
    observe(0x80509230,self,x);
}
static void METHOD activate(U self,U type,U id,U preloaded) {
    assert(type==7 && !preloaded);
    observe(0x506290,self,id);
    ((void (METHOD *)(U,U,U,U))0x506290)(self,type,id,preloaded);
    observe(0x80506290,self,id);
}
static void watchSpawn(void) {
    instrument();
    probe(0x50a1ca,0x49d070,(U)expiryEffect);
    probe(0x49d07c,0x49cdb0,(U)expirySlot);
    probe(0x48f6c8,0x4f13f0,(U)checkSpace);
    probe(0x48f729,0x52a640,(U)freeSlot);
    probe(0x48f74c,0x5070e0,(U)position);
    probe(0x48f7ee,0x506290,(U)activate);
    probe(0x50636f,0x509230,(U)attach);
    probe(0x506486,0x5065e0,(U)baseline);
}

static U spawn(U p) { return ((U (METHOD *)(U,U,U))0x48f690)(p,7,0); }
static void generation(void) {
    U x=visit && (scenario==silent || scenario==disabled) ? 2 : 0;
    W(request+8)=W(retry+8)=x;
    W(request+0x48)=~0u;
    W(request+0x198)=0;
    observe(8,request,x);
    U ok=spawn(request);
    observe(9,request,ok);
    assert(ok==1);
    retrying=1;
    ok=spawn(retry);
    retrying=0;
    observe(10,retry,ok);
    assert(!ok);

    // Admit a healthy update before introducing expiry. Leave the
    // activation-produced owner sight and refresh flag untouched.
    W(actor+0x600)=(U)neutral;
    W(actor+0x5ec)=1;
    W(actor+0xcf7)=style;
    W(actor+0xcc)=asset;
    W(actor+0xb4)=descriptor;
}

static void expire(void) {
    // Enter the bounded SM05 expiry and stationary drawing domain. Keep
    // the engine's position, ownership, attachment, active flag and history.
    W(actor+0xe4)=0;
    // Only the extra control clears the prior lifetime's expiry latch.
    if (visit==4 && scenario==blockedMode) W(actor+0x750)=0;
    W(actor+0xcff)=10;
    W(descriptor+8)=visit==4 ? 107 : 91;
    W(descriptor+12)=visit==4 ? 72 : 80;
    W(actor+0x798)=3;
    B(actor+0x723)=1;
    // Deliberate damage only in the paired relocation control.
    if (visit==1 && scenario==disabled) H(cell+10)&=~1u;
}

static void runSpawn(void) {
    prepare();
    W(particle+8+4*249)=0x80000103u; // identical jitter pool in both relocation cases
    H(cell+4)=0xffff;
    W(pool+0x228)=0;
    memset((void*)actor,0,0xe4b);
    allocations=0;
    ((void (METHOD *)(U,U))0x5060a0)(actor,0);
    assert(allocations==3);
    W(army)=1;
    W(army+12)=W(request+0x44)=W(retry+0x44)=W(retry+0x48)=~0u;
    W(definition)=7;
    W(definition+8)=W(definition+12)=1;
    W(definition+24)=50;
    W(definition+0x74)=~0u;
    W(asset+4)=W(script+4)=0x7e3000;
    W(asset+8)=descriptor;
    W(script+8)=0x7e3100;
    W(0x7e3100)=6;
    for (visit=0;visit<6;++visit) {
        if (visit%3==0) generation();
        if (visit%3==1) expire();
        cells=0;
        W(0x6e1f00)=visit%3==0 || visit==2;
        B(world+0x100b2)=visit==5;
        observe(1,world,arm);
        advance(world);
        observe(7,world,arm);
    }
}

void spawnStart(void) {
    assert(mmap((void*)base,end-base,PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)base);
    receive((Byte*)base,data-base);
    static U thread[1024];
    struct { U index, address, limit, flags; } segment={~0u,(U)thread,0xfffff,0x51};
    int status;
    __asm__ volatile("int $0x80" : "=a"(status) : "0"(243), "b"(&segment) : "memory");
    assert(!status);
    unsigned short selector=(segment.index<<3)|3;
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
    install();
    probe(0x46b735,(U)neutral,0x509e50);
    probe(0x46b805,(U)neutral,0x4970e0);
    probe(0x506120,0x597850,(U)allocate);
    probe(0x50615c,0x597850,(U)allocate);
    probe(0x50617a,0x597850,(U)allocate);
    isolate();
    output("SM06",4);
    // SM02 names select initial data. The last two are one-field controls.
    static const U cases[]={jitter,silent,noCapacity,disabled,blockedMode};
    for (arm=pristine;arm<=omitted;++arm) {
        if (arm==original) watchSpawn();
        for (U i=0;i<sizeof(cases)/sizeof(*cases);++i) {
            scenario=cases[i];
            runSpawn();
        }
    }
    finish(0);
}
