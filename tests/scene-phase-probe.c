/* Isolated No-CD cell producer. The driver pins the input image before launch.
 * Record complete byte deltas in the writable fixture after each service. */
#include "rts-controls-freestanding32.h"

typedef unsigned U;
typedef unsigned char Byte;
typedef unsigned Word __attribute__((aligned(1),may_alias));
typedef unsigned short Half __attribute__((aligned(1),may_alias));
#define B(p) (*(Byte *)(p))
#define H(p) (*(Half *)(p))
#define W(p) (*(Word *)(p))
#define METHOD __attribute__((thiscall))
enum {
    base = 0x400000, data = 0x5d8000, end = 0x800000,
    scene = 0x689930, particle = 0x6574c8, action = 0x6e1ac8,
    player = 2, army = 0x643a80 + player * 0x154,
    cell = 0x710000, actor = 0x720000, effect = 0x730000,
    discovery = 0x740000, queue = 0x750000, descriptor = 0x760000,
    asset = 0x770000, style = 0x780000, animations = 0x790000
};
#include "scene-phase-cases.h"
static Byte previous[end-data];
static U scenario, visit;
static void observe(U phase, U receiver, U result) {
    /* Emit changed bytes in ascending address order. Zero terminates each event.
     * The high bit of the service address denotes return. */
    static U record[8192];
    record[0] = scenario;
    record[1] = visit;
    record[2] = phase;
    record[3] = receiver;
    record[4] = result;
    U n = 5;
    for (U p = data; p < end; ++p) {
        if (B(p) == previous[p-data]) continue;
        previous[p-data] = B(p);
        assert(n + 1 < sizeof(record)/sizeof(U));
        record[n++] = p | ((U)B(p) << 24u);
    }
    record[n++] = 0;
    output((const char *)record, n * 4);
}

#define WRAP(name, address, signature, args) \
    static U METHOD name signature { \
        observe(address, self, 0); \
        U value = ((U (METHOD *) signature)address) args; \
        observe(address | 0x80000000u, self, \
                address == 0x49bd20 || address == 0x508ca0 || address == 0x51fa60 ? 0 : value); \
        return value; \
    }
WRAP(cut, 0x49a600, (U self, U c), (self, c))
WRAP(clean, 0x49bd20, (U self, U c), (self, c))
WRAP(local, 0x506220, (U self), (self))
WRAP(commander, 0x466870, (U self, U id), (self, id))
WRAP(sight, 0x508ca0, (U self, U on, U id, U source), (self, on, id, source))
WRAP(history, 0x51fa60, (U self, U x, U y), (self, x, y))
WRAP(draw, 0x54e200, (U self), (self))

static void probe(U site, U target, U wrapper) {
    assert(B(site) == 0xe8 && site + 5 + W(site+1) == target);
    W(site+1) = wrapper - (site+5);
}

static void setup(void) {
    memset((void *)data, 0, end-data);
    memset(previous, 0, sizeof(previous));
    for (U i = 0; i < 250; ++i) {
        W(0x5eb940 + 4*i) = (i+1)%250;
        W(action + 8 + 4*i) = 1000+i;
    }
    W(action+4) = 103;
    W(particle) = 249;
    W(particle+4) = 102;
    W(particle+8+4*249) = 0x80000000u | (scenario == silent ? 4 : 3);
    W(particle+8) = 2;
    W(particle+8+102*4) = W(particle+8+103*4) = 0x100;
    W(particle+8+249*4) ^= 0x100;
    W(particle+8) ^= 0x100;
    W(scene+0x79) = W(0x6c54dc) = cell;
    W(0x6c5494) = W(0x6c5498) = 4;
    W(0x6c54a0) = 16;
    W(0x6c5c5c) = 0x7a0000;
    W(0x65660c) = 0x7b0000;
    H(cell+2) = H(cell+4) = H(cell+6) = 0xffff;
    H(cell+10) = 0x40;
    W(scene+0x229) = W(scene+0x22d) = queue;
    W(scene+0x235) = 8;
    W(0x5e41ac) = 1;
    W(0x6def58) = actor;
    W(0x6def5c) = 2;
    W(0x689498) = effect;
    W(0x68949c) = 3;
    W(0x644520) = player;
    W(actor+4) = 1;
    W(actor+0x174) = scenario == foreign ? 1 : player;
    W(actor+0x5ec) = 1;
    if (scenario < first) {
        H(cell+2) = 0;
        U last = scenario == middle ? 2 : 1;
        for (U i = 0; i <= last; ++i) {
            U e = effect + i*0x22e;
            W(e) = i;
            W(e+0x24) = 0x689498;
            H(e+0x1a0) = i == last ? 0xffff : i+1;
        }
        if (scenario != inactive) W(effect+4) = 1;
        if (scenario == displaced) W(effect+8) = 1;
        if (scenario == linked44 || scenario == linked48) {
            W(effect+0x28) = scenario == linked44 ? 51 : 66;
            W(effect+(scenario == linked44 ? 0x48 : 0x44)) = 1;
            W(actor+8) = 1;
            B(cell+12+8) = 2;
        }
        return;
    }
    H(cell+4) = 0;
    W(actor+0xa8) = 7;
    if (scenario < jitter) {
        W(actor+8) = 1;
        W(army) = scenario != missingCommander;
        W(army+12) = 1;
        B(army+0x18+3) = B(army+0x20+3) = 1;
        B(army+0x18+4) = 1;
        W(actor+0x48+12) = actor;
        W(0x65b250) = 1;
        W(0x65b250+0x936) = discovery;
        W(0x6f2a94) = animations;
        if (scenario == full) W(discovery+0x578) = 20;
        if (scenario == seen) W(actor+0x24+8) = 12;
        return;
    }
    W(actor+0x24+8) = 30;
    W(actor+0x798) = scenario != disabled;
    if (scenario == noCapacity) W(scene+0x235) = 0;
    W(actor+0x754) = 17;
    W(actor+0xac) = 0x7c0000;
    W(actor+0xb4) = descriptor;
    W(descriptor+8) = 91;
    W(descriptor+12) = 80;
    W(actor+0xcc) = asset;
    W(asset+0x110) = asset+0x200;
    W(asset+0x200) = asset+0x300;
    W(asset+0x208) = asset+0x400;
    W(asset+0x20c) = asset+0x500;
    W(actor+0xcf7) = style;
    W(style) = 3;
    W(style+120) = W(style+240) = W(style+360) = ~0u;
    if (scenario == blockedMode) W(actor+0xa0) = 1;
    if (scenario == blockedState) W(actor+0x7cd) = 3;
}

static void receive(Byte *p, U n) {
    while (n) {
        int got;
        __asm__ volatile("int $0x80":"=a"(got):"a"(3),"b"(0),"c"(p),"d"(n):"memory");
        assert(got > 0);
        p += got;
        n -= got;
    }
}

int main(void) {
    Byte enabled;
    receive(&enabled, 1);
    assert(mmap((void *)base, end-base, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE, -1, 0) == (void *)base);
    receive((Byte *)base, data-base);
    if (enabled) {
        probe(0x4f9009, 0x49a600, (U)cut);
        probe(0x4f92e8, 0x49a600, (U)cut);
        probe(0x4f925c, 0x49bd20, (U)clean);
        probe(0x4f951a, 0x49bd20, (U)clean);
        probe(0x4f9a61, 0x506220, (U)local);
        probe(0x4f9a87, 0x466870, (U)commander);
        probe(0x4f9a92, 0x508ca0, (U)sight);
        probe(0x4fa4ef, 0x51fa60, (U)history);
        probe(0x4fa546, 0x54e200, (U)draw);
    }
    for (scenario = 0; scenario < count; ++scenario) {
        setup();
        for (visit = 0; visit < 2; ++visit) {
            W(scene+0x22d) = queue;
            W(scene+0x231) = 0;
            observe(0, 0, 0);
            ((void (METHOD *)(U))0x4f8960)(scene);
            observe(1, 0, 0);
        }
    }
    return 0;
}
