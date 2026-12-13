// SM04 supplies the private World, service backend and camera traversal.
// Link with -e reuseStart. Its original entry is discarded by --gc-sections.
#include "scene-advance.c"

enum { effects=0x689498, bound=0x6898dc, second=effect+0x22e,
       kind=0x7c0000, script=0x6dbf00+7*276, packet=0x7e1000 };
static U allocations;
static U allocate(U size) {
    static const U sizes[]={16,12,48};
    assert(allocations<3 && size==sizes[allocations]);
    return 0x7e2000+64*allocations++;
}

#define WATCH(name,addr) \
    static void METHOD name(U self) { \
        observe(addr,self,0); \
        ((void (METHOD *)(U))addr)(self); \
        observe(addr|0x80000000u,self,0); \
    }
WATCH(maintain,0x509e50)
WATCH(updateEffect,0x4970e0)
WATCH(releaseActor,0x506d30)
WATCH(releaseEffect,0x4943f0)

static void METHOD cleanup(U self,U flag) {
    observe(0x51f5e0,self,flag);
    ((void (METHOD *)(U,U))0x51f5e0)(self,flag);
    observe(0x8051f5e0,self,flag);
}

static void METHOD detach(U self,U x,U y,U z) {
    assert(!y && !z && (x==0 || x==2));
    observe(0x5093e0,self,x);
    ((void (METHOD *)(U,U,U,U))0x5093e0)(self,x,y,z);
    observe(0x805093e0,self,x);
}

static void METHOD removeLink(U self,U from) {
    observe(0x488330,self,from);
    ((void (METHOD *)(U,U))0x488330)(self,from);
    observe(0x80488330,self,from);
}

static void instrument(void) {
    probe(0x506d7c,0x5093e0,(U)detach);
    probe(0x4944a0,0x488330,(U)removeLink);
    probe(0x46b735,0x509e50,(U)maintain);
    probe(0x46b805,0x4970e0,(U)updateEffect);
    probe(0x50a20b,0x51f5e0,(U)cleanup);
    probe(0x50a212,0x506d30,(U)releaseActor);
    probe(0x51f88a,0x4943f0,(U)releaseEffect);
    probe(0x499bd1,0x4943f0,(U)releaseEffect);
    instrumentCells();
}

static void activateActor(int replacement) {
    // Authored active state at the same slot. No full spawn or action dispatch.
    W(actor+4)=W(pool+0x228)=1;
    W(actor+0x5ec)=W(actor+0x750)=1;
    W(actor+0xcff)=10;
    W(actor+0x174)=player;
    W(actor+0xa8)=W(kind)=7;
    W(actor+0xac)=kind;
    W(kind+12)=1;
    W(actor+0xcc)=asset;
    W(asset+4)=W(script+4)=0x7e3000;
    W(asset+8)=W(actor+0xb4)=descriptor;
    W(script+8)=0x7e3100;
    W(0x7e3100)=6;
    W(actor+0x600)=(U)neutral;
    W(actor+0xcf7)=style;
    if (scenario<first) {
        W(actor+0xe4)=1;
    } else {
        W(actor+0x24+4*player)=30;
        W(descriptor+8)=replacement ? 107 : 91;
        W(descriptor+12)=replacement ? 72 : 80;
        W(actor+0x798)=3; // same jitter input in the pre-attached control
        B(actor+0x723)=1;
        if (replacement || scenario==disabled) {
            // One replacement is outside the two-by-two camera window.
            U x=replacement && scenario==silent ? 2 : 0;
            W(actor+8)=x;
            W(actor+0x14)=32*x;
            ((void (METHOD *)(U,U,U,U))0x509230)(actor,x,0,0);
        }
    }
}

static void activateEffect(void) {
    assert(((U (METHOD *)(U))0x49cec0)(effects)==second);
    // Every selected animation entry points to the same two-instruction clip.
    W(effects+0x438)=0x7e4000;
    W(effects+8)=0x7e5000;
    W(0x7e5004)=0x7e6000;
    W(0x7e5008)=0x7e6100;
    W(0x7e6100+44)=6;
    W(packet+0x18)=~0u; // no creator
    W(packet+0x20)=scenario==displaced ? 0x32 : 0;
    ((void (METHOD *)(U,U,U))0x493f20)(second,66,packet);
    assert(W(second+4) && W(bound)==2);
}

static void reuse(void) {
    assert(!W(actor+4) && !W(pool+0x228));
    U slot=((U (METHOD *)(U))0x52a640)(pool);
    assert(slot==actor);
    observe(8,slot,0);
    allocations=0;
    ((void (METHOD *)(U,U))0x5060a0)(slot,0);
    assert(allocations==3 && !W(slot+4));
    observe(9,slot,0);
    activateActor(1);
    if (scenario<first) {
        assert(!W(second+4) && !W(bound));
        activateEffect();
    }
    observe(10,slot,0);
}

// The local packet builder copies a 20-byte stack header after assigning
// offsets 0, 4, 8 and 16. Initialize the private scratch below the caller
// identically for all arms. Never mask the intervening DWORD in comparisons.
static void METHOD __attribute__((naked)) advance(U self) {
    __asm__ volatile(
        "pushl %edi\n"
        "pushl %ecx\n"
        "leal -2048(%esp),%edi\n"
        "movl $512,%ecx\n"
        "xorl %eax,%eax\n"
        "rep stosl\n"
        "popl %ecx\n"
        "popl %edi\n"
        "movl $0x46afc0,%eax\n"
        "jmp *%eax\n");
}

static void lifetime(void) {
    prepare();
    activateActor(0);
    if (scenario<first) {
        // Stale inactive head, reserved against allocation. The successor
        // belongs to the same cell and tracks actor slot zero.
        W(effect+4)=W(effect+8)=0;
        W(effect+0x20e)=1;
        H(effect+0x1a0)=0xffff;
        activateEffect();
    }
    for (visit=0;visit<4;++visit) {
        if (visit==2) reuse();
        cells=0;
        W(0x6e1f00)=visit==1;
        B(world+0x100b2)=visit==3;
        observe(1,world,arm);
        advance(world);
        assert(cells==(arm==pristine || visit%2 ? 0u : 4u));
        observe(7,world,arm);
    }
}

void reuseStart(void) {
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
    output("SM05",4);
    // SM02 names select the initial data only. The last body variant
    // differs from jitter solely in the initial map attachment bit.
    static const U cases[]={jitter,silent,noCapacity,disabled,inactive,displaced};
    for (arm=pristine;arm<=omitted;++arm) {
        if (arm==original) instrument();
        for (U i=0;i<sizeof(cases)/sizeof(*cases);++i) {
            scenario=cases[i];
            lifetime();
        }
    }
    finish(0);
}
