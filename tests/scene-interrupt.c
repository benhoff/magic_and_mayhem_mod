// SM08. Let World maintenance dispatch the original motion callback.
#include "scene-movement.c"
#include "../reconstruction/rendering/scene_step_visit.h"

enum { uninterrupted=jitter, immediate=silent, halfway=noCapacity,
       early=blockedMode, late=blockedState, redirect=disabled };
WRAP(legal,0x4f4900,(U self,U x,U y,U z,U params),(self,x,y,z,params))
WATCH(completeStep,0x512460)
static void METHOD applyPending(U self,U selector) {
    observe(0x510c35,self,selector);
    ((void (METHOD *)(U,U))0x50aa30)(self,selector);
    observe(0x80510c35,self,selector);
}

static void METHOD stepCell(U self) {
    if (arm!=guarded || W(scene+0x79)!=cell) {
        produce(self);
        return;
    }
    assert(self==scene && !cells);
    observe(4,cell,0);
    // During motion, challenge the SM07 forced-idle case. After arrival,
    // challenge an inconsistent reservation. Also perturb projection.
    U p=actor+(W(actor+8) ? 0x5ec : 0x618), saved=W(p);
    W(p)=1;
    assert(mnm_visit_dispatched_step(services,self)==MNM_VISIT_REFUSED);
    W(p)=saved;
    W(actor+0xb7b)^=1;
    assert(mnm_visit_dispatched_step(services,self)==MNM_VISIT_REFUSED);
    W(actor+0xb7b)^=1;
    observe(14,cell,0);
    assert(mnm_visit_dispatched_step(services,self)==MNM_VISIT_ADVANCED);
    observe(5,cell,cells++);
}

static void runInterrupt(void) {
    prepare();
    // One map level, supported non-transforming destination, no tile art.
    W(0x5e1780)=1;
    H(cell)=1;
    B(W(0x65660c)+356+0xb0)=8;
    W(W(0x65660c)+356+0xc8)=~0u;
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
    for (U i=0;i<8;i++) W(definition+0xd8+4*i)=48;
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
    // One 48-unit animation sample per tick. Keep the engine-installed
    // callback, selector and reservation throughout, including arrival.
    W(actor+0xb63)=192;
    for (visit=0;visit<5;visit++) {
        cells=0;
        observe(15,actor,0);
        if ((scenario==immediate && visit==0) || (scenario==early && visit==1) ||
            (scenario==halfway && visit==2) || (scenario==late && visit==3))
            ((void (METHOD *)(U))0x50ab30)(actor);
        if (scenario==redirect && visit==2)
            ((void (METHOD *)(U,U,U,U))0x50fae0)(actor,2,0,0);
        observe(1,world,arm);
        advance(world);
        placement(7);
    }
    visit--;
    ((void (METHOD *)(U))0x506d30)(actor);
    placement(13);
}

void interruptStart(void) {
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
    output("SM08",4);
    for (arm=pristine;arm<=omitted;arm++) {
        if (arm==original) {
            probe(0x4f8741,0x4f8960,(U)stepCell);
            probe(0x4f87ce,0x4f8960,(U)stepCell);
            probe(0x506d7c,0x5093e0,(U)releaseCurrent);
            probe(0x506db4,0x5093e0,(U)releaseSaved);
            probe(0x46b735,0x509e50,(U)maintain);
            probe(0x510d4b,0x4f4900,(U)legal);
            probe(0x510949,0x512460,(U)completeStep);
            probe(0x510c35,0x50aa30,(U)applyPending);
            probe(0x51256b,0x5070e0,(U)position);
        }
        for (scenario=uninterrupted;scenario<count;scenario++) runInterrupt();
    }
    finish(0);
}
