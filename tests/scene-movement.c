// SM07. Observe the original move, reservation, cell visit and release.
#include "scene-spawn.c"
#include "../reconstruction/rendering/scene_motion_visit.h"

// Use the six actor-only seeds from SM02. Normalize their particle seed.
// Only noCapacity retains its queue limit.
enum { moving=jitter, deferred=silent, completed=blockedMode,
       landing=blockedState, forcedIdle=disabled };

static void METHOD movingCell(U self) {
    if (arm!=guarded || W(scene+0x79)!=cell) {
        produce(self);
        return;
    }
    assert(self==scene && !cells);
    observe(4,cell,cells);
    // Missing reservation, wrong route row, unsupported selector and jitter
    // must all refuse without changing the candidate.
    const U fields[]={0x618,0x977,0x5ec,0x798};
    for (U i=0;i<4;++i) {
        U p=actor+fields[i], saved=W(p);
        W(p)=i==3 ? 1 : 0;
        assert(mnm_visit_motion_state(services,self)==MNM_VISIT_REFUSED);
        W(p)=saved;
    }
    observe(14,cell,0);
    assert(mnm_visit_motion_state(services,self)==MNM_VISIT_ADVANCED);
    observe(5,cell,cells++);
}

#define DETACH(name,site) \
    static void METHOD name(U self,U x,U y,U z) { \
        assert(!y && !z); \
        observe(site,self,x); \
        ((void (METHOD *)(U,U,U,U))0x5093e0)(self,x,y,z); \
        observe(site|0x80000000u,self,x); \
    }
DETACH(startStep,0x5112d9)
DETACH(landCurrent,0x510379)
DETACH(landSaved,0x5103af)
DETACH(releaseCurrent,0x506d7c)
DETACH(releaseSaved,0x506db4)

static void watchMovement(void) {
    probe(0x5112d9,0x5093e0,(U)startStep);
    probe(0x5112eb,0x509230,(U)attach);
    probe(0x51256b,0x5070e0,(U)position);
    probe(0x510379,0x5093e0,(U)landCurrent);
    probe(0x5103af,0x5093e0,(U)landSaved);
    probe(0x5103c0,0x5070e0,(U)position);
    probe(0x5103ca,0x509230,(U)attach);
    probe(0x506d7c,0x5093e0,(U)releaseCurrent);
    probe(0x506db4,0x5093e0,(U)releaseSaved);
    probe(0x4f8741,0x4f8960,(U)movingCell);
    probe(0x4f87ce,0x4f8960,(U)movingCell);
}


static U METHOD inactiveCheck(U self) { (void)self; return 0; }
static U METHOD rate(U self,U x,U y,U z,U a) {
    (void)self; (void)x; (void)y; (void)z; (void)a;
    return 192;
}
static U METHOD accept(U self,U x,U y,U z,U a,U b,U c,U *mode,U extra) {
    (void)a; (void)b; (void)c; (void)extra;
    assert(self==actor && x==1 && !y && !z);
    *mode=0;
    return 1;
}
static U METHOD damage(U self,U a,U b) { two(self,a,b); return 0; }
static void METHOD noDamage(U self,U a,U b,U c) { two(self,a,b); (void)c; }
static U METHOD adjust(U self,U index,U params,U* x,U* y,U* z) {
    (void)params;
    assert(self==map && !index && *x==1 && !*y && !*z);
    *x=2;
    return 1;
}
static U space(U self,U x) {
    return ((U (METHOD *)(U,U,U,U,U,U,U))0x4f13f0)(self,x,0,0,1,1,0xfffe);
}
static void placement(U phase) {
    U bits=0;
    for (U i=0;i<3;i++) {
        U blocked=space(map,i);
        assert(blocked<=1);
        bits|=blocked<<i;
    }
    observe(phase,map,bits);
}
static void runMovement(void) {
    prepare();
    W(particle+8+4*249)=0x80000103u;
    H(cell+4)=0xffff;
    W(pool+0x228)=0;
    memset((void*)actor,0,0xe4b);
    allocations=0;
    ((void (METHOD *)(U,U))0x5060a0)(actor,0);
    assert(allocations==3);
    W(army)=1;
    W(army+12)=W(request+0x44)=~0u;
    W(definition)=7;
    W(definition+8)=W(definition+12)=1;
    W(definition+24)=50;
    W(definition+0x74)=~0u;
    W(asset+4)=W(script+4)=0x7e3000;
    W(asset+8)=descriptor;
    W(script+8)=0x7e3100;
    W(0x7e3100)=6;
    visit=0;
    W(request+8)=1;
    W(request+0x48)=~0u;
    observe(8,request,arm);
    assert(spawn(request)==1);
    W(actor+0x600)=(U)neutral;
    W(actor+0x5ec)=1;
    W(actor+0xcf7)=style;
    W(actor+0xcc)=asset;
    W(actor+0xb4)=descriptor;
    W(descriptor+8)=91;
    W(descriptor+12)=80;
    placement(9);
    ((void (METHOD *)(U,U,U,U))0x50fae0)(actor,0,0,0);
    observe(10,actor,0);
    // Supply an accepted route at cursor 1, with a distinct unused first row.
    W(actor+0xb8b)=1;
    W(actor+0x688)=0;
    W(actor+0x977)=1;
    W(actor+0x97b)=2;
    const U dest=actor+0x97f+28;
    memset((void*)dest,0,28);
    W(dest+12)=6;
    W(actor+0x97f)=3;
    ((void (METHOD *)(U))0x510010)(actor);
    placement(11);
    if (scenario==deferred || scenario==forcedIdle) ((void (METHOD *)(U))0x50ab30)(actor);
    if (scenario==forcedIdle) W(actor+0x5ec)=1;
    W(actor+0x600)=(U)neutral;
    W(actor+0x604)=0; // hold the segment across one World pass
    cells=0;
    observe(1,world,arm);
    advance(world);
    placement(7);
    if (scenario==completed) ((void (METHOD *)(U))0x512460)(actor);
    if (scenario==landing) {
        W(actor+0xb8b)=0;
        B(actor+0x71c)=1;
        ((void (METHOD *)(U))0x510010)(actor);
    }
    placement(12);
    ((void (METHOD *)(U))0x506d30)(actor);
    placement(13);
}
void movementStart(void) {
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
    probe(0x510ebf,0x516ee0,(U)inactiveCheck);
    probe(0x51120e,0x514360,(U)accept);
    probe(0x5110ab,0x505840,(U)rate);
    probe(0x511168,0x505840,(U)rate);
    probe(0x51153a,0x505840,(U)rate);
    probe(0x5115bd,0x464cb0,(U)two);
    probe(0x5101d8,0x50ed80,(U)inactiveCheck);
    probe(0x510274,0x513c20,(U)damage);
    probe(0x510285,0x514860,(U)noDamage);
    probe(0x510352,0x4f5230,(U)adjust);
    output("SM07",4);
    for (arm=pristine;arm<=omitted;++arm) {
        if (arm==original) watchMovement();
        for (scenario=moving;scenario<count;scenario++) runMovement();
    }
    finish(0);
}
