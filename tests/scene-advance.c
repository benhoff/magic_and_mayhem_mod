// Private No-CD World fixture. The host verifies the entire image before use.
#define main unusedProducerFixture
#define _start unusedProducerEntry
#include "scene-phase-probe.c"
#undef main
#undef _start
#include "../reconstruction/rendering/scene_state_visit.h"
#include "../reconstruction/rendering/creature_drawing.h"

enum { world=0x6cbb78, map=0x6c5490, pool=0x6def58, viewport=0x7e0000 };
enum Arm { pristine, original, guarded, omitted };
static U arm, cells, inTraversal;

static int owns(void* ctx,U p) {
    (void)ctx;
    return inTraversal && arm==guarded && p==scene && scenario<count &&
           W(scene+0x79)==cell && W(pool)==actor && W(0x689498)==effect;
}
static U read32(void* ctx,U p) { (void)ctx; assert(p>=data && p<=end-4); return W(p); }
static U read16(void* ctx,U p) { (void)ctx; assert(p>=data && p<=end-2); return H(p); }
static void write32(void* ctx,U p,U v) { (void)ctx; assert(p==0x6e8db0); W(p)=v; }
static void write16(void* ctx,U p,U v) { (void)ctx; assert(p==cell+10 || p==cell+22); H(p)=v; }
static int readBytes(void* ctx,U p,void* dst,U n) {
    (void)ctx;
    if (p<data || p>end || n>end-p) return 0;
    memcpy(dst,(const void*)p,n);
    return 1;
}
static int writeBytes(void* ctx,U p,const void* src,U n) {
    (void)ctx;
    if (p<actor+0x754 || p>actor+0x778 || n>actor+0x778-p) return 0;
    memcpy((void*)p,src,n);
    return 1;
}
static int rotate(void* ctx,U p,U x,U y) {
    MnmCreatureDrawMemory m={ctx,readBytes,writeBytes};
    return mnm_creature_draw_history(m,p,x,y);
}
static void unlinkEffect(void* ctx,U p,U c) {
    (void)ctx; ((void (METHOD *)(U,U))0x49bd20)(p,c);
}
static U cutEffect(void* ctx,U p,U c) {
    (void)ctx; return ((U (METHOD *)(U,U))0x49a600)(p,c);
}
static U isLocal(void* ctx,U p) {
    (void)ctx; return ((U (METHOD *)(U))0x506220)(p);
}
static U owner(void* ctx,U p,U id) {
    (void)ctx; return ((U (METHOD *)(U,U))0x466870)(p,id);
}
static void reveal(void* ctx,U p,U on,U id,U source) {
    (void)ctx; ((void (METHOD *)(U,U,U,U))0x508ca0)(p,on,id,source);
}
static void advanceParticle(void* ctx,U p) {
    (void)ctx; ((void (METHOD *)(U))0x54e200)(p);
}
static const MnmCellServices services={
    0,owns,read32,read16,write32,write16,unlinkEffect,cutEffect,isLocal,
    owner,reveal,rotate,advanceParticle
};

static void METHOD produce(U self) {
    U here=W(scene+0x79);
    assert(self==scene && inTraversal && cells<4);
    observe(4,here,cells);
    if (arm==original) {
        ((void (METHOD *)(U))0x4f8960)(self);
    } else if (arm==guarded) {
        if (here==cell) {
            assert(mnm_visit_cell_state(services,self)==MNM_VISIT_ADVANCED);
        } else {
            // The remaining three authored cells contain no renderable content.
            assert(here==cell+12 || here==cell+48 || here==cell+60 ||
                   here==cell+36 || here==cell+144 || here==cell+180);
            assert(!H(here) && H(here+2)==0xffff && H(here+4)==0xffff &&
                   H(here+6)==0xffff && !(H(here+10)&~0x41));
        }
    }
    observe(5,here,cells++);
}

static void METHOD traverse(U self) {
    assert(self==scene && !inTraversal);
    inTraversal=1;
    ((void (METHOD *)(U,U))0x4f83f0)(self,viewport);
    inTraversal=0;
    assert(cells==(arm==pristine ? 0u : 4u));
    observe(6,self,cells);
    // Isolate publication lifetime. No sort, consumer or raster pass.
    W(scene+0x22d)=queue;
    W(scene+0x231)=0;
    memset((void*)queue,0,36);
}

static void METHOD visibility(U self) {
    assert(self==pool);
    observe(2,self,0);
    ((void (METHOD *)(U))0x52b540)(self);
    observe(3,self,0);
}

// Retain the original World control flow. Unmodelled subsystem calls are
// neutral in every arm. Check each original call and its target before use.
static void METHOD neutral(U self) { (void)self; }
static void METHOD six(U self,U a,U b,U c,U d,U e,U f) {
    (void)self; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
}

static void install(void) {
    probe(0x46b735,0x509e50,(U)neutral);
    probe(0x46b7de,0x4724c0,(U)neutral);
    probe(0x46b805,0x4970e0,(U)neutral);
    probe(0x46b847,0x534380,(U)neutral);
    probe(0x46b851,0x4f2e20,(U)neutral);
    probe(0x46b85b,0x4f3900,(U)neutral);
    probe(0x46b865,0x544d10,(U)neutral);
    probe(0x46b86d,0x545910,(U)neutral);
    probe(0x46b878,0x4e0f00,(U)neutral);
    probe(0x46b87f,0x46f5d0,(U)neutral);
    probe(0x46b90b,0x564e90,(U)six);
    probe(0x46b915,0x564b40,(U)neutral);
    probe(0x46ba1f,0x574410,(U)neutral);
    probe(0x46bb89,0x52b540,(U)visibility);
    probe(0x46bbb2,0x4d9ba0,(U)neutral);
    probe(0x46bbbf,0x469b30,(U)neutral);
    probe(0x46bbc9,0x58d660,(U)neutral);
    probe(0x46bbd3,0x4fd280,(U)traverse);
    probe(0x46bbda,0x46ec30,(U)neutral);
}
static void instrumentCells(void) {
    probe(0x4f8741,0x4f8960,(U)produce);
    probe(0x4f87ce,0x4f8960,(U)produce);
}

static void prepare(void) {
    setup();
    W(world+0xfd62)=40;
    W(0x6c4830)=90;
    W(0x6a2898+0x3c)=100; // ready commands, no network
    // Local two-slot packet ring and receive slot for the real 537fe0.
    const U commands=0x6a2898, ring=0x7e0100, sink=0x7e0200;
    W(commands+0x10)=sink;
    W(sink)=0x7e0300;
    W(commands+0x24)=ring;
    W(commands+0x28)=2;
    W(commands+0x30)=W(commands+0x34)=1;
    for (U i=0;i<2;i++) {
        U slot=ring+i*21;
        W(slot)=0x7e0400+64*i;
        W(slot+4)=64;
        W(slot+8)=W(slot)+20;
        W(slot+12)=W(W(slot)+8)=20;
    }
    W(0x6deed0)=1;
    W(world+0xfdea)=100;
    W(scene+0x21)=W(scene+0x25)=map;
    W(map+12)=1;
    W(map+0x64b2+4)=4;
    W(map+0x64b2+12)=12;
    W(scene+0x59)=2;
    W(viewport+8)=W(viewport+12)=128;
    for (U i=1;i<16;++i) {
        U p=cell+12*i;
        H(p+2)=H(p+4)=H(p+6)=0xffff;
        H(p+10)=0x40;
    }
    W(0x6e1f44)=1; // run the scheduler at zero search budget
    W(pool+0x25c)=W(pool+0x264)=5; // outside living slot 1 this window
    W(pool+4)=20; // two visibility phases
    W(pool+0x228)=1;
    if (scenario>=first && scenario<jitter) {
        U observer=actor+0xe4b;
        W(pool+0x228)=2;
        W(observer)=W(observer+4)=W(observer+0xe4)=W(observer+0x664)=1;
        W(observer+0xac)=0x7c0000;
        W(0x7c0000+12)=1;
        W(observer+0x174)=3;
        W(observer+0x64c)=0;
    }
}

void _start(void) {
    assert(mmap((void*)base,end-base,PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)base);
    receive((Byte*)base,data-base);
    install();
    output("SM04",4);
    for (arm=pristine;arm<=omitted;++arm) {
        if (arm==original) instrumentCells();
        for (scenario=0;scenario<count;++scenario) {
            prepare();
            for (visit=0;visit<4;++visit) {
                cells=0;
                W(0x6e1f00)=visit==1;
                B(world+0x100b2)=visit==3;
                // Second draw wraps both axes. Origin is visited last,
                // through the ordinary instead of the special-layer site.
                if (visit==2) {
                    W(map+0x7f0)=1;
                    W(scene+0x39)=W(scene+0x3d)=3;
                    W(scene+0x15)=0u-32;
                }
                observe(1,world,arm);
                ((void (METHOD *)(U))0x46afc0)(world);
                assert(cells==(arm==pristine || visit%2 ? 0u : 4u));
                observe(7,world,arm);
            }
        }
    }
    finish(0);
}
