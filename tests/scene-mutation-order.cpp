// Native producer ordering controls. External services below are authored probes.
#include "../reconstruction/rendering/creature_drawing.h"
#include "../reconstruction/rendering/kind8_random.hpp"
#include "../reconstruction/rendering/world_cell_producer.hpp"
#include <array>
#ifdef NDEBUG
#error These controls require assertions
#endif
#include <cassert>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
using U = unsigned;
constexpr U scene = 0x10000, cell = 0x11000, actor = 0x12000, attacker = actor + 0xe4b;
constexpr U effects = 0x14000, queue = 0x15000, descriptor = 0x16000, style = 0x17000;
constexpr U owner = 2, sighting = actor + 0x24 + owner * 4, marker = actor + 0x6e4;
constexpr U manager = 0x6def58, pool = 0x689498;

struct Probe {
    std::vector<unsigned char> bytes = std::vector<unsigned char>(0x700000);
    mnm::reconstruction::Kind8Random particle{1};
    std::vector<U> events;

    U r8(U p) const { return bytes.at(p); }
    U r16(U p) const { return r8(p) | (r8(p + 1) << 8); }
    U r(U p) const { return r16(p) | (r16(p + 2) << 16); }
    void w8(U p, U v) { bytes.at(p) = static_cast<unsigned char>(v); }
    void w16(U p, U v) { w8(p, v); w8(p + 1, v >> 8); }
    void w(U p, U v) { w16(p, v); w16(p + 2, v >> 16); }

    MnmCreatureDrawMemory memory() {
        return {this,
            [](void* ctx, U p, void* out, U n) {
                auto& data = static_cast<Probe*>(ctx)->bytes;
                if (p > data.size() || n > data.size() - p) return 0;
                std::memcpy(out, data.data() + p, n);
                return 1;
            },
            [](void* ctx, U p, const void* in, U n) {
                auto& data = static_cast<Probe*>(ctx)->bytes;
                if (p > data.size() || n > data.size() - p) return 0;
                std::memcpy(data.data() + p, in, n);
                return 1;
            }};
    }

    Probe() {
        w(scene + 0x79, cell);
        w(0x6c54dc, cell);
        w(0x6c5c5c, 0x18000);
        w(0x65660c, 0x19000);
        w16(cell + 6, 0xffff);
        w16(cell + 10, 0x40);
        w(manager, actor);
        w(manager + 4, 2);
        w(manager + 0x228, 2);
        w(pool, effects);
        w(pool + 4, 2);
        w16(effects + 0x1a0, 0xffff);
        w(effects + 0x22e + 4, 1);
        w(0x644520, owner);
        w(0x5e1404, 1);
        w(actor + 4, 1);
        w(actor + 0xe4, 1);
        w(actor + 0x5ec, 1);
        w(actor + 0x798, 1);
        w(actor + 0x778, 1);
        w(actor + 0x754, 17);
        w(actor + 0xb4, descriptor);
        w(descriptor + 4, 42);
        w(actor + 0xcf7, style);
        for (U offset : {120u, 240u, 360u}) w(style + offset, ~0u);
        w(attacker + 0x5ec, 3);
        w(attacker + 0x68, 1);
        w(scene + 0x229, queue);
        w(scene + 0x22d, queue);
        w(scene + 0x235, 8);
        w(0x5e41ac, 1);
        particle.words[0] = 3;
        particle.words[103] = 0;
    }

    U scratch() const { return 0x20000; }
    [[noreturn]] void fault(const char* message) { throw std::runtime_error(message); }
    double real(U) { fault("unexpected distance threshold"); }
    double distance(int, int) { fault("unexpected distance"); }
    void relocate(U, U, U, U) { fault("unexpected relocation"); }
    U hit(U, U, U, U, U) { return 0; }

    template<class... Args>
    U call(U entry, U receiver, Args... args) {
        const std::array<U, sizeof...(Args)> a{args...};
        events.push_back(entry);
        switch (entry) {
        case 0x49bd20: // Force traversal to reload the next link after stale removal.
            assert(receiver == effects && a.at(0) == cell);
            w16(effects + 0x1a0, 1);
            return 0;
        case 0x49a600:
            assert(receiver == effects + 0x22e && a.at(0) == cell);
            return 1;
        case 0x506220:
            assert(receiver == actor && r16(cell + 12 * r(actor + 8) + 10) == 0x41);
            return 1;
        case 0x466870:
            assert(receiver == 0x643a80 && a.at(0) == owner);
            return attacker;
        case 0x508ca0:
            assert(!r(sighting) && receiver == actor && a.at(0) == 1);
            assert(a.at(1) == owner && a.at(2) == attacker);
            w(sighting, 30);
            return 0;
        case 0x507190:
            assert(r(sighting) && r(marker) == 1);
            w(a.at(0), 0x21000);
            w(a.at(0) + 4, 91);
            w(a.at(0) + 8, 80);
            return 0;
        case 0x51fef0:
        case 0x507250:
        case 0x5072c0:
            return 0;
        case 0x54e200:
            assert(receiver == 0x6574c8 && !r(scene + 0x231));
            assert(r(actor + 0x758) == 80 && r(actor + 0x760) == 17);
            return particle.next();
        case 0x51faa0: // Read unjittered history after jittered body publication.
            assert(a.at(0) == 0 && r(actor + 0x754) == 91 && r(actor + 0x75c) == 42);
            assert(r(actor + 0x758) == 80 && r(queue + 12) == 77);
            w(a.at(1) + 4, ~0u);
            return 0;
        case 0x505aa0:
            assert(r(marker) == 1 && a.at(3) + 1 == r(scene + 0x231));
            w(a.at(0), 0);
            w(a.at(1), 0);
            return 0;
        default:
            fault("unexpected service");
        }
    }

    void visit() { mnm::reconstruction::WorldCellProducer<Probe>(*this).produce(scene); }
};

void visibleVisit() {
    Probe p;
    assert(mnm_creature_draw_prepare(p.memory(), attacker, actor, 2));
    p.visit();
    const std::vector<U> expected{
        0x49bd20, 0x49a600, 0x506220, 0x466870, 0x508ca0, 0x507190, 0x51fef0,
        0x54e200, 0x51faa0, 0x507250, 0x51fef0, 0x51fef0, 0x506220, 0x5072c0,
        0x505aa0, 0x505aa0, 0x505aa0, 0x505aa0};
    assert(p.events == expected);
    assert(p.particle.first == 1 && p.particle.second == 104);
    assert(p.r(scene + 0x231) == 5 && p.r(scene + 0x22d) == queue + 5 * 36);
    assert(mnm_scene_queue_retire(p.memory(), scene));
    assert(!p.r(scene + 0x231) && p.r(scene + 0x22d) == queue);
    assert(p.r(scene + 0x235) == 8 && p.r(queue + 12) == 77 && p.r(0x6e8db0) == 5);
    assert(p.r(marker) == 1);
    p.w(attacker + 0x6e4, 7); // Inactive slot is skipped by the finish helper.
    assert(mnm_creature_draw_finish(p.memory(), manager));
    assert(!p.r(marker) && p.r(attacker + 0x6e4) == 7 && p.r(sighting) == 30);
}

void noBodyVisit() {
    Probe p;
    // Actor coordinates resolve to the next cell. The visited cell stays unoccupied.
    p.w(actor + 8, 1);
    p.w16(cell + 12 + 10, 0x40);
    p.visit();
    assert((p.events == std::vector<U>{0x49bd20, 0x49a600, 0x506220, 0x466870, 0x508ca0}));
    assert(p.r16(cell + 10) == 0x40 && p.r16(cell + 12 + 10) == 0x41);
    assert(p.r(sighting) == 30 && !p.r(0x6e8db0) && !p.particle.first);
    assert(p.r(actor + 0x754) == 17);
    p.events.clear();
    p.w16(cell + 2, 0xffff);
    p.visit();
    assert((p.events == std::vector<U>{0x506220})); // Already sighted.
}
}

int main() {
    visibleVisit();
    noBodyVisit();
}
