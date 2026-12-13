// Independent, fixture-limited services for replay through the recovered producer.
// Only the first entry image is imported. Later states are comparison targets.
#include "../reconstruction/rendering/effect_cleanup.hpp"
#include "../reconstruction/rendering/kind8_random.hpp"
#include "../reconstruction/rendering/world_cell_producer.hpp"
#include "scene-phase-cases.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using U = unsigned;
using Bytes = std::vector<unsigned char>;
constexpr U start = 0x5d8000, end = 0x800000, scene = 0x689930, particle = 0x6574c8;
constexpr U actor = 0x720000, effects = 0x730000, cell = 0x710000, queue = 0x750000;
constexpr U returning = 0x80000000;
U scenario, visit, boundaries;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Trace {
    std::ifstream file;
    Bytes state = Bytes(end);
    explicit Trace(const char* path) : file(path, std::ios::binary) {}
    U word() {
        unsigned char b[4];
        require(bool(file.read(reinterpret_cast<char*>(b), 4)), "short trace");
        return b[0] | U(b[1])<<8 | U(b[2])<<16 | U(b[3])<<24;
    }
    U event(U phase, U self = 0) {
        require(word() == scenario && word() == visit && word() == phase && word() == self,
                "unexpected case, visit, service or receiver");
        U result = word();
        if (!(phase & returning)) require(!result, "unexpected result");
        if (!phase && !visit) std::fill(state.begin(), state.end(), 0);
        U previous = start-1;
        while (U change = word()) {
            U p = change & 0xffffff;
            require(p > previous && p < end && state[p] != change>>24, "invalid delta");
            state[p] = change>>24;
            previous = p;
        }
        return result;
    }
    void compare(const Bytes& actual) const {
        auto it = std::mismatch(state.begin()+start, state.end(), actual.begin()+start);
        if (it.first == state.end()) return;
        std::cerr << "address 0x" << std::hex << it.first-state.begin() << std::dec
                  << " expected " << U(*it.first) << " got " << U(*it.second) << '\n';
        throw std::runtime_error("state mismatch");
    }
};

struct Replay {
    Trace& trace;
    Bytes bytes = Bytes(end);
    bool checkedOwner = false;
    bool history = false;
    U scratch() const { return 0x10000; }
    [[noreturn]] void fault(const char* message) { throw std::runtime_error(message); }
    double real(U) { fault("unexpected threshold"); }
    double distance(int, int) { fault("unexpected distance"); }
    void relocate(U,U,U,U) { fault("unexpected relocation"); }
    U hit(U,U,U,U,U) { fault("unexpected picking"); }
    U r8(U p) const { return bytes.at(p); }
    U r16(U p) const { return r8(p) | (r8(p+1)<<8); }
    U r(U p) const { return r16(p) | (r16(p+2)<<16); }
    void w8(U p,U x) { bytes.at(p)=x; }
    void w16(U p,U x) { bytes.at(p)=x; bytes.at(p+1)=x>>8; }
    void w(U p,U x) {
        // 51fa60 is inlined in the native producer.
        if (p == actor+0x760) boundary(0x51fa60,actor);
        w16(p,x);
        w16(p+2,x>>16);
        if (p == actor+0x75c) {
            boundary(returning|0x51fa60,actor);
            history = true;
        }
    }
    U boundary(U phase, U self) {
        U result = trace.event(phase,self);
        trace.compare(bytes);
        ++boundaries;
        return result;
    }
    void unlink(U self) {
        U link = cell+2;
        if (r16(link) != r(self)) link = effects+0x1a0;
        require(r16(link) == r(self), "unsupported predecessor");
        w16(link,r16(self+0x1a0));
        w16(self+0x1a0,0xffff);
        mnm::reconstruction::EffectCell c;
        c.head = r16(cell+2);
        c.terrain = r16(cell);
        c.flags = r(cell+8);
        mnm::reconstruction::cleanupEmptyEffectCell(c,0,4,4,1,{},r16(cell+4),r16(cell+6));
        w(cell+8,c.flags);
    }
    void discover(U player,U commander) {
        U table = r(0x65b250+0x936), type = r(actor+0xa8), n = r(table+0x578);
        require(type == 7 && !r8(table+0x1f0+type) && !r(actor+0xc73), "unsupported discovery");
        bytes.at(table+0x1f0+type) = 1;
        if (n < 20) {
            w(table+0x4d8+8*n,4);
            w(table+0x4dc+8*n,type);
            w(table+0x578,n+1);
        }
        w(actor+0xbfb,1);
        w(actor+0xc73,1);
        w(actor+0xcf7,r(0x6f2a94)+732);
        U army = 0x643a80+player*0x154;
        for (U i = 0; i < 8; ++i) {
            if (i != player && !(r8(army+0x18+i) && r8(army+0x20+i))) continue;
            w(actor+0x24+4*i,30);
            w(actor+0x48+4*i,i == player ? commander : 0);
        }
    }
    U randomWord() {
        mnm::reconstruction::Kind8Random rng(1);
        rng.first = r(particle);
        rng.second = r(particle+4);
        require(rng.first < 250 && rng.second < 250, "invalid particle indices");
        for (U i = 0; i < 250; ++i) rng.words[i] = r(particle+8+4*i);
        U result = rng.next();
        w(particle,rng.first);
        w(particle+4,rng.second);
        for (U i = 0; i < 250; ++i) w(particle+8+4*i,rng.words[i]);
        return result;
    }
    template<class... Args>
    U call(U entry,U self,Args... args) {
        std::array<U,sizeof...(Args)> a{args...};
        // These later body/overlay calls lie outside the selected call sites.
        if (entry == 0x507190) {
            U out = a.at(0), descriptor = r(self+0xb4), collection = r(r(self+0xcc)+0x110);
            w(out,r(collection+12)+r(r(collection+8)));
            w(out+4,r(descriptor+8));
            w(out+8,r(descriptor+12));
            return 0;
        }
        if (entry == 0x507250 || entry == 0x5072c0) return 0;
        if (entry == 0x51fef0) return r(self+0x7cd);
        if (entry == 0x506220 && checkedOwner) return r(self+0x174) == r(0x644520);
        if (entry == 0x466870 && scenario >= jitter) {
            require(!r(self+0x154*a.at(0)), "unexpected active army");
            return 0;
        }
        boundary(entry,self);
        U result = 0;
        switch (entry) {
        case 0x49bd20:
            require(a.at(0) == cell, "cleanup cell");
            unlink(self);
            break;
        case 0x49a600: {
            require(a.at(0) == cell, "cut cell");
            U type = r(self+0x28);
            if (!type) break;
            require(type == 51 || type == 66, "unsupported cut type");
            U target = actor+0xe4b*r(self+(type == 51 ? 0x44 : 0x48));
            w(self+0x198,target);
            result = r(scene+0x65) < (r8(cell+12*r(target+8)+8)&3);
            break;
        }
        case 0x506220:
            checkedOwner = true;
            result = r(self+0x174) == r(0x644520);
            break;
        case 0x466870: {
            U army = self+0x154*a.at(0);
            if (r(army)) result = actor+0xe4b*r(army+12);
            break;
        }
        case 0x508ca0:
            require(a.at(0) == 1 && a.at(1) == 2, "sight arguments");
            discover(a.at(1),a.at(2));
            break;
        case 0x54e200:
            require(history && !r(scene+0x231), "jitter order");
            result = randomWord();
            break;
        default: fault("unhandled service");
        }
        U observed = boundary(entry|returning,self);
        if (entry != 0x49bd20 && entry != 0x508ca0)
            require(result == observed,"service result mismatch");
        return result;
    }
    void run(Trace& pristine) {
        pristine.event(0);
        trace.event(0);
        if (!visit) bytes = pristine.state;
        else {
            w(scene+0x231,0);
            w(scene+0x22d,queue);
        }
        pristine.compare(bytes);
        trace.compare(bytes);
        checkedOwner = history = false;
        mnm::reconstruction::WorldCellProducer<Replay>(*this).produce(scene);
        trace.event(1);
        pristine.event(1);
        pristine.compare(bytes);
        trace.compare(bytes);
        bool body = scenario >= jitter;
        require(history == body && r(scene+0x231) == U(body && scenario != noCapacity),
                "body coverage");
        require(r(particle) == (body && scenario <= noCapacity ? visit : 249), "R250 coverage");
        if (scenario >= first && scenario <= missingCommander)
            require(r(actor+0x2c) == 30 && r(actor+0x30) == 30, "sharing coverage");
    }
};
}

int main(int argc,char** argv) try {
    require(argc == 3,"expected pristine and observed traces");
    Trace pristine(argv[1]), observed(argv[2]);
    Replay replay{observed};
    for (scenario = 0; scenario < count; ++scenario)
        for (visit = 0; visit < 2; ++visit) replay.run(pristine);
    require(pristine.file.peek() == EOF && observed.file.peek() == EOF,"trailing data");
    std::cout << "{\"cases\":" << count << ",\"visits\":" << 2*count
              << ",\"service_boundaries\":" << boundaries << "}\n";
} catch (const std::exception& e) {
    std::cerr << "case " << scenario << " visit " << visit << " " << e.what() << '\n';
    return 1;
}
