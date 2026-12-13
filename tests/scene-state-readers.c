// Reuse the authored SM02 input construction, service probes and trace encoding.
// This executable never invokes the SM02 main or the original cell producer.
#define main unusedProducerFixture
#define _start unusedProducerEntry
#include "scene-phase-probe.c"
#undef main
#undef _start
#include "../reconstruction/rendering/scene_state_visit.h"
#include "../reconstruction/rendering/creature_drawing.h"

static Byte reference[end-data], saved[end-data], approved[end-data];

static int readBytes(void* ctx, U p, void* out, U n) {
    (void)ctx;
    if (p < data || p > end || n > end-p) return 0;
    memcpy(out,(const void*)p,n);
    return 1;
}
static int writeBytes(void* ctx, U p, const void* in, U n) {
    (void)ctx;
    if (p < actor+0x754 || p > actor+0x778 || n > actor+0x778-p) return 0;
    memcpy((void*)p,in,n);
    return 1;
}

static int admitted(void* context, U p) {
    (void)context;
    return p == scene && !memcmp(approved,(const void*)data,sizeof(approved));
}
static U read32(void* ctx,U p) { (void)ctx; assert(p >= data && p <= end-4); return W(p); }
static U read16(void* ctx,U p) { (void)ctx; assert(p >= data && p <= end-2); return H(p); }
static void write32(void* ctx,U p,U v) { (void)ctx; assert(p == 0x6e8db0); W(p) = v; }
static void write16(void* ctx,U p,U v) { (void)ctx; assert(p == cell+10 || p == cell+22); H(p) = v; }
static void unlinkEffect(void* ctx,U p,U c) { (void)ctx; clean(p,c); }
static U cutEffect(void* ctx,U p,U c) { (void)ctx; return cut(p,c); }
static U isLocal(void* fail,U p) {
    // Keep the injected history failure out of the comparison trace.
    return fail ? ((U (METHOD *)(U))0x506220)(p) : local(p);
}
static U owner(void* ctx,U p,U id) { (void)ctx; return commander(p,id); }
static void reveal(void* ctx,U p,U on,U id,U source) { (void)ctx; sight(p,on,id,source); }
static void particleWord(void* ctx,U p) { (void)ctx; draw(p); }
static int rotate(void* fail,U p,U x,U y) {
    if (fail) return 0;
    observe(0x51fa60,p,0);
    MnmCreatureDrawMemory mem = {0,readBytes,writeBytes};
    int ok = mnm_creature_draw_history(mem,p,x,y);
    observe(0x8051fa60,p,0);
    return ok;
}
static const MnmCellServices services = {
    0, admitted, read32, read16, write32, write16, unlinkEffect, cutEffect,
    isLocal, owner, reveal, rotate, particleWord
};

// Only the reference arm loads retained endpoints. Consume the pristine event
// stream in order, checking all addresses and case identities before use.
static void restoreOriginal(U phase) {
    U header[5];
    receive((Byte*)header,sizeof(header));
    assert(header[0] == scenario && header[1] == visit && header[2] == phase);
    assert(!header[3] && !header[4]);
    U last = data-1;
    for (;;) {
        U delta;
        receive((Byte*)&delta,4);
        if (!delta) break;
        U p = delta&0xffffff;
        assert(last < p && p < end && reference[p-data] != (delta>>24));
        reference[p-data] = delta>>24;
        last = p;
    }
    memcpy((void*)data,reference,sizeof(reference));
}

// Run each continuation on a fork of the endpoint. The second visit must see
// only the first visit's mutations, never the effects of these experiments.
static void readers(void) {
    memcpy(saved,(const void*)data,sizeof(saved));
    if (scenario < first) {
        // Request the successor by ID regardless of whether the visit ran.
        U target = effect + (scenario == middle ? 2 : 1)*0x22e;
        ((void (METHOD *)(U,U))0x488330)(target,cell);
    } else if (scenario < jitter) {
        // One eligible owner-3 observer with a locked target avoids geometry.
        // Capacity ten yields one cadence phase. Only two slots are in use.
        U observer = actor+0xe4b;
        W(0x6def5c) = 10;
        W(0x6def58+0x228) = 2;
        W(0x644520) = ~0u;
        W(observer) = 1;
        W(observer+4) = W(observer+0xe4) = W(observer+0x664) = 1;
        W(observer+0x174) = 3;
        W(observer+0x64c) = 0;
        ((void (METHOD *)(U))0x52b540)(0x6def58);
    } else {
        // Real particle constructor, including six uses of the particle stream.
        W(0x5eb480) = W(0x5eb484) = W(0x5eb488) = 128;
        U result = ((U (METHOD *)(U,U,U,U))0x545e90)(0x7d0000,20,30,40);
        assert(result == 0x7d0000);
    }
    observe(2,0,0);
    memcpy((void*)data,saved,sizeof(saved));
    memcpy(previous,saved,sizeof(saved));
}

static void testGuards(void) {
    MnmCellServices backend = services;
    for (scenario = 0; scenario < count; ++scenario) {
        setup();
        memcpy(approved,(const void*)data,sizeof(approved));
        // Unreviewed input must be refused, even outside the immediate reads.
        B(end-1) = 1;
        assert(mnm_visit_cell_state(backend,scene) == MNM_VISIT_REFUSED);
        B(end-1) = 0;
        assert(admitted(0,scene));
        if (scenario < first) H(effect+0x1a0) = 0; // cyclic list
        else if (scenario < jitter) H(cell+6) = 0; // artifact
        else W(particle+4) = 250;
        memcpy(approved,(const void*)data,sizeof(approved));
        assert(mnm_visit_cell_state(backend,scene) == MNM_VISIT_REFUSED);
        assert(admitted(0,scene));
    }
    scenario = jitter;
    setup();
    memcpy(approved,(const void*)data,sizeof(approved));
    backend.context = approved;
    assert(mnm_visit_cell_state(backend,scene) == MNM_VISIT_DISCARD);
    assert(H(cell+10) == 0x41 && W(particle) == 249 && !W(0x6e8db0));
}

void _start(void) {
    assert(mmap((void*)base,end-base,PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0) == (void*)base);
    receive((Byte*)base,data-base);
    // Private i386 exception-chain slot for 545e90's FS prologue.
    static U thread[1024];
    struct { U index, address, limit, flags; } segment = {~0u,(U)thread,0xfffff,0x51};
    int status;
    __asm__ volatile("int $0x80" : "=a"(status) : "0"(243), "b"(&segment) : "memory");
    assert(!status);
    unsigned short selector = (segment.index<<3)|3;
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
    testGuards();
    output("SM03",4);

    for (U arm = 0; arm < 3; ++arm) {
        for (scenario = 0; scenario < count; ++scenario) {
            setup();
            memset(reference,0,sizeof(reference));
            memcpy(approved,(const void*)data,sizeof(approved));
            for (visit = 0; visit < 2; ++visit) {
                if (arm == 0) restoreOriginal(0);
                observe(0,0,0);
                if (arm == 0) restoreOriginal(1);
                if (arm == 1) {
                    assert(mnm_visit_cell_state(services,scene) == MNM_VISIT_ADVANCED);
                    assert(W(scene+0x22d) == queue && W(scene+0x231) == 0);
                    memcpy(approved,(const void*)data,sizeof(approved));
                }
                observe(1,0,0);
                readers();
            }
        }
    }
    finish(0);
}
