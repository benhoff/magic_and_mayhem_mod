#include "simulation/ai_decision_profile.hpp"
#include "simulation/battle_systems.hpp"
#include "simulation/campaign_graph.hpp"
#include "simulation/campaign_playthrough.hpp"
#include "simulation/campaign_progression.hpp"
#include "simulation/campaign_session.hpp"
#include "simulation/combat.hpp"
#include "simulation/creature_encounter.hpp"
#include "simulation/creature_rules_session.hpp"
#include "simulation/difficulty_artifacts.hpp"
#include "simulation/doors_gates.hpp"
#include "simulation/grimoire_research.hpp"
#include "simulation/health_rules.hpp"
#include "simulation/melee_exchange.hpp"
#include "simulation/mission.hpp"
#include "simulation/movement.hpp"
#include "simulation/occupancy.hpp"
#include "simulation/scenario_runner.hpp"
#include "simulation/skirmish.hpp"
#include "simulation/tick_clock.hpp"
#include "simulation/world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::game;

struct Rng {
    std::uint64_t state;
    explicit Rng(std::uint64_t seed) : state(seed ? seed : 0x9e3779b97f4a7c15ull) {}
    std::uint32_t next32() {
        std::uint64_t x = state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        state = x;
        return static_cast<std::uint32_t>((x * 0x2545f4914f6cdd1dull) >> 32);
    }
    std::uint64_t next64() {
        return (static_cast<std::uint64_t>(next32()) << 32) | next32();
    }
    std::size_t range(std::size_t n) {
        return n == 0 ? 0 : static_cast<std::size_t>(next32()) % n;
    }
    std::int32_t srange(std::int32_t lo, std::int32_t hi) {
        if (hi <= lo)
            return lo;
        const std::uint64_t span =
            static_cast<std::uint64_t>(static_cast<std::int64_t>(hi) - static_cast<std::int64_t>(lo)) + 1ull;
        return static_cast<std::int32_t>(
            static_cast<std::int64_t>(lo) + static_cast<std::int64_t>(next32() % span));
    }
    bool coin() { return (next32() & 1u) != 0u; }
};

constexpr std::int32_t kI32Edges[] = {
    std::numeric_limits<std::int32_t>::min(),
    std::numeric_limits<std::int32_t>::min() + 1,
    -1000000, -1000, -64, -16, -2, -1, 0, 1, 2, 16, 64, 1000, 1000000,
    std::numeric_limits<std::int32_t>::max() - 1,
    std::numeric_limits<std::int32_t>::max(),
};

constexpr std::uint32_t kU32Edges[] = {
    0u, 1u, 2u, 3u, 4u, 7u, 8u, 16u, 32u, 64u, 100u, 255u, 256u, 1000u,
    0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu,
};

constexpr std::uint64_t kU64Edges[] = {
    0ull, 1ull, 2ull, 50ull, 100ull, 1000ull, 1000000ull,
    static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()),
    static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()),
    std::numeric_limits<std::uint64_t>::max() / 2ull,
    std::numeric_limits<std::uint64_t>::max() - 1ull,
    std::numeric_limits<std::uint64_t>::max(),
};

std::int32_t pickI32(Rng& rng) {
    if (rng.range(3u) == 0u)
        return kI32Edges[rng.range(sizeof(kI32Edges) / sizeof(kI32Edges[0]))];
    if (rng.coin())
        return rng.srange(-128, 128);
    return static_cast<std::int32_t>(rng.next32());
}

std::uint32_t pickU32(Rng& rng) {
    if (rng.range(3u) == 0u)
        return kU32Edges[rng.range(sizeof(kU32Edges) / sizeof(kU32Edges[0]))];
    if (rng.coin())
        return static_cast<std::uint32_t>(rng.range(256u));
    return rng.next32();
}

std::uint64_t pickU64(Rng& rng) {
    if (rng.range(3u) == 0u)
        return kU64Edges[rng.range(sizeof(kU64Edges) / sizeof(kU64Edges[0]))];
    if (rng.coin())
        return static_cast<std::uint64_t>(rng.range(5000u));
    return rng.next64();
}

double pickDouble(Rng& rng) {
    switch (rng.range(12u)) {
    case 0u: return 0.0;
    case 1u: return -0.0;
    case 2u: return 1.0;
    case 3u: return -1.0;
    case 4u: return std::numeric_limits<double>::quiet_NaN();
    case 5u: return std::numeric_limits<double>::infinity();
    case 6u: return -std::numeric_limits<double>::infinity();
    case 7u: return 1e30;
    case 8u: return -1e30;
    case 9u: return 1e-12;
    case 10u: return static_cast<double>(rng.srange(-500, 500));
    default: return static_cast<double>(rng.srange(-1000, 1000)) / 37.0;
    }
}

Bytes mutateBytes(const Bytes& seed, Rng& rng) {
    Bytes out = seed;
    const std::size_t mode = rng.range(6u);
    if (mode == 0u || out.empty()) {
        const std::size_t len = rng.range(96u);
        out.resize(len);
        for (auto& b : out)
            b = static_cast<std::uint8_t>(rng.next32() & 0xffu);
        return out;
    }
    if (mode == 1u) {
        out.resize(rng.range(out.size() + 1u));
        return out;
    }
    if (mode == 2u) {
        const std::size_t extra = 1u + rng.range(32u);
        for (std::size_t i = 0; i < extra; ++i)
            out.push_back(static_cast<std::uint8_t>(rng.next32() & 0xffu));
        return out;
    }
    const std::size_t flips = 1u + rng.range(std::min<std::size_t>(out.size(), 8u));
    for (std::size_t i = 0; i < flips; ++i) {
        const std::size_t idx = rng.range(out.size());
        if (mode == 3u)
            out[idx] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
        else if (mode == 4u)
            out[idx] = static_cast<std::uint8_t>(rng.coin() ? 0xffu : 0x00u);
        else
            out[idx] = static_cast<std::uint8_t>(rng.next32() & 0xffu);
    }
    return out;
}

template <typename Fn>
void ignoreExceptions(Fn&& fn) {
    try {
        fn();
    } catch (const std::exception&) {
    }
}

// ---------------------------------------------------------------------------
// Minimal deterministic mock Navigation for MovementSession / CombatSession / SkirmishSession
// ---------------------------------------------------------------------------
class FuzzNavigation final : public Navigation {
    Point dims_{16, 16, 4};
    std::uint32_t type_ = 1u;
    std::uint32_t maxMoving_ = 8u;
    Point footprint_{1, 1, 1};

public:
    explicit FuzzNavigation(Point dims = {16, 16, 4},
                            std::uint32_t type = 1u,
                            std::uint32_t maxMoving = 8u,
                            Point footprint = {1, 1, 1})
        : dims_(dims), type_(type), maxMoving_(maxMoving), footprint_(footprint) {}

    NavigationBinding binding() const override { return {dims_, 0x51a5a0f012345678ull}; }
    std::uint32_t creatureType() const override { return type_; }
    bool supportsStationaryOccupants() const override { return true; }
    std::uint32_t maxMovingCreatures() const override { return maxMoving_; }
    Point creatureFootprint() const override { return footprint_; }

    RoutePlan plan(const Entity& e, Point dest, std::uint32_t budget) const override {
        RoutePlan rp;
        if (!contains(dest, binding()) || budget == 0u) {
            rp.status = budget == 0u ? PlanStatus::budgetExhausted : PlanStatus::unreachable;
            return rp;
        }
        Point cur{e.x, e.y, e.z};
        std::uint32_t steps = 0u;
        while (cur != dest && steps < 64u && steps < budget) {
            const std::int32_t dx = (dest.x > cur.x) ? 1 : (dest.x < cur.x ? -1 : 0);
            const std::int32_t dy = (dest.y > cur.y) ? 1 : (dest.y < cur.y ? -1 : 0);
            const std::int32_t dz = (dest.z > cur.z) ? 1 : (dest.z < cur.z ? -1 : 0);
            cur.x += dx;
            cur.y += dy;
            cur.z += dz;
            RoutePoint pt;
            pt.position = cur;
            pt.direction = 0;
            pt.verticalDelta = dz;
            pt.category = 0;
            pt.scalar = 1u;
            rp.route.push_back(pt);
            ++steps;
        }
        rp.expansions = steps;
        rp.status = (cur == dest) ? PlanStatus::reachable : PlanStatus::budgetExhausted;
        return rp;
    }

    bool accepts(const Entity&, const RoutePoint& pt) const override {
        return contains(pt.position, binding());
    }
    void validateSpawnPosition(Point p) const override {
        if (!contains(p, binding()))
            throw std::invalid_argument("spawn out of bounds");
    }
};

class FuzzHealthRules final : public HealthRules {
    std::shared_ptr<const HealthRules> inner_ = nativeFixtureHealthRules();

public:
    std::uint64_t identity() const override { return 0x4845414c54483031ull; }
    std::uint32_t change(std::uint32_t cur, std::uint32_t maxHp, std::int32_t delta,
                         bool defended) const override {
        return inner_->change(cur, maxHp, delta, defended);
    }
};

class FuzzMeleeDriver final : public MeleeDriver {
public:
    std::uint64_t identity() const override { return 0x4d454c4545303031ull; }
    std::uint32_t maximumHealth() const override { return 30u; }
    Bytes random(std::uint32_t seed) const override {
        return {static_cast<std::uint8_t>(seed & 0xffu), 0x11u, 0x22u, 0x33u};
    }
    Bytes start() const override { return {0u}; }
    void validate(const Bytes& cursor, const Bytes& rnd, bool attacking) const override {
        if ((attacking ? cursor.size() != 1u : !cursor.empty()) || rnd.size() != 4u)
            throw std::invalid_argument("bad melee cursor/rng");
    }
    MeleeSample advance(Bytes& cursor, Bytes& rnd) const override {
        MeleeSample s;
        cursor[0] = static_cast<std::uint8_t>((cursor[0] + 1u) % 4u);
        rnd[0] = static_cast<std::uint8_t>(rnd[0] * 33u + 7u);
        if (cursor[0] == 2u) {
            s.animationEvent = 2;
            s.damage = static_cast<std::uint32_t>(3u + (rnd[0] % 9u));
        } else if (cursor[0] == 3u) {
            s.animationEvent = 1;
            s.cooldown = 2u;
            s.finished = true;
        }
        s.draws = 1u;
        return s;
    }
};

class FuzzCreatureRules final : public CreatureRules {
public:
    std::uint64_t identity() const override { return 0x4352454154303031ull; }
    std::uint32_t maximumHealth() const override { return 25u; }
    int width() const override { return 1; }
    Bytes random(std::uint32_t seed) const override {
        return {static_cast<std::uint8_t>(seed & 0xffu), 0x5au, 0xa5u, 0x13u};
    }
    void validate(const CreatureActor& a, const Bytes& rnd) const override {
        if (rnd.size() != 4u || a.cursor.size() > 4u)
            throw std::invalid_argument("bad creature actor");
    }
    std::int32_t select(unsigned self, const State& st, const CreatureEncounter& enc) const override {
        const auto selfOwner = st.slots.at(enc.actors[self].handle.slot).entity->owner;
        for (unsigned i = 0; i < enc.actors.size(); ++i) {
            if (i != self && enc.actors[i].phase != CreaturePhase::dead &&
                st.slots.at(enc.actors[i].handle.slot).entity->owner != selfOwner)
                return static_cast<std::int32_t>(i);
        }
        return -1;
    }
    bool reach(Point a, Point b, Point, const std::function<bool(Point, Point)>&) const override {
        const std::int64_t dx = std::abs(static_cast<std::int64_t>(a.x) - b.x);
        const std::int64_t dy = std::abs(static_cast<std::int64_t>(a.y) - b.y);
        return dx <= 2 && dy <= 2;
    }
    unsigned facing(Point a, Point b, Point) const override {
        return static_cast<unsigned>(((b.x - a.x) & 7));
    }
    Bytes start(bool stun, unsigned f) const override {
        return {static_cast<std::uint8_t>(stun ? 1u : 0u), static_cast<std::uint8_t>(f & 7u)};
    }
    std::int32_t animation(Bytes& cursor, bool stun, unsigned) const override {
        if (cursor.empty())
            cursor.push_back(0u);
        cursor[0] = static_cast<std::uint8_t>((cursor[0] + 1u) % 4u);
        if (stun)
            return cursor[0] == 3u ? 1 : 0;
        if (cursor[0] == 2u)
            return 4;
        if (cursor[0] == 3u)
            return 1;
        return 0;
    }
    DamageRoll damage(Bytes& rnd) const override {
        rnd[0] = static_cast<std::uint8_t>(rnd[0] * 17u + 5u);
        return {static_cast<std::uint32_t>(4u + (rnd[0] % 7u)), (rnd[0] & 3u) == 0u};
    }
    StunRoll stun(Bytes& rnd, const Entity&, const CreatureActor&, const Entity& victim,
                  Point dims, const std::function<bool(Point)>& open) const override {
        rnd[1] = static_cast<std::uint8_t>(rnd[1] * 29u + 3u);
        StunRoll r;
        r.duration = static_cast<std::int32_t>(1 + (rnd[1] % 3u));
        Point kb{victim.x + 1, victim.y, victim.z};
        if (kb.x < dims.x && open && open(kb))
            r.knockback = kb;
        return r;
    }
    std::int32_t stunTick(std::int32_t timer, std::int32_t) const override {
        return timer > 0 ? timer - 1 : 0;
    }
    std::uint32_t cooldown(Bytes& rnd) const override {
        rnd[2] = static_cast<std::uint8_t>(rnd[2] + 1u);
        return static_cast<std::uint32_t>(1u + (rnd[2] % 2u));
    }
};

class FuzzRuleRuntime final : public CreatureRuleRuntime {
    struct Live final : LiveRuleState {
        std::uint32_t ticks = 0;
        std::uint32_t cmds = 0;
        std::unique_ptr<LiveRuleState> clone() const override {
            auto p = std::make_unique<Live>();
            p->ticks = ticks;
            p->cmds = cmds;
            return p;
        }
    };

public:
    void initialize(State& st, std::uint32_t seed) const override {
        st.systems = {static_cast<std::uint8_t>(seed & 0xffu), 0u, 0u, 0u};
        if (!st.slots.empty()) {
            Entity e;
            e.family = Family::creature;
            e.type = 1u;
            e.owner = 0u;
            st.slots[0].entity = e;
        }
    }
    void validate(const State& st) const override {
        if (st.systems.size() != 4u)
            throw std::invalid_argument("bad systems size");
    }
    std::unique_ptr<LiveRuleState> hydrate(const State& st) const override {
        auto p = std::make_unique<Live>();
        if (st.systems.size() == 4u)
            p->ticks = st.systems[0];
        return p;
    }
    void materialize(const LiveRuleState& live, Bytes& out) const override {
        const auto& l = static_cast<const Live&>(live);
        out = {
            static_cast<std::uint8_t>(l.ticks & 0xffu),
            static_cast<std::uint8_t>(l.cmds & 0xffu),
            0u,
            0u,
        };
    }
    std::vector<CreatureRuleEvent> step(State& st, TickInput) const override {
        if (st.systems.size() == 4u)
            ++st.systems[0];
        return {};
    }
    void command(State& st, const CreatureIntent&) const override {
        if (st.systems.size() == 4u)
            ++st.systems[1];
    }
    std::vector<CreatureRuleEvent> stepLive(State&, LiveRuleState& live, TickInput) const override {
        auto& l = static_cast<Live&>(live);
        ++l.ticks;
        return {};
    }
    void commandLive(State&, LiveRuleState& live, const CreatureIntent& intent) const override {
        auto& l = static_cast<Live&>(live);
        ++l.cmds;
        if (intent.kind == CreatureOrderKind::clear)
            l.cmds = 0;
    }
};

World makeBoundWorld(const Navigation& nav, std::uint32_t capacity = 32u) {
    World w(capacity);
    State st = w.state();
    st.map = "fuzz-map";
    st.navigation = nav.binding();
    w.restore(std::move(st));
    return w;
}

// ===========================================================================
// 1. World, TickClock, Occupancy, MovementReservations, MovementSession
// ===========================================================================
void fuzzWorldTickMovementOccupancy(Rng& rng) {
    // TickClock edge timestamps
    TickClock clock;
    for (int i = 0; i < 200; ++i) {
        const std::uint64_t ts = pickU64(rng);
        switch (rng.range(4u)) {
        case 0u: clock.play(ts); break;
        case 1u: clock.pause(); break;
        default: ignoreExceptions([&]() { (void)clock.admit(ts); }); break;
        }
    }

    // Occupancy & MovementReservations boundary dimensions / footprints / coordinates
    for (int iter = 0; iter < 150; ++iter) {
        State st;
        st.slots.resize(8u);
        for (std::size_t i = 0; i < 4u; ++i) {
            Entity e;
            e.family = Family::creature;
            e.type = 1u;
            e.x = rng.coin() ? rng.srange(-2, 10) : pickI32(rng);
            e.y = rng.coin() ? rng.srange(-2, 10) : pickI32(rng);
            e.z = rng.coin() ? rng.srange(-1, 4) : pickI32(rng);
            st.slots[i].entity = e;
        }
        Point dims{
            rng.coin() ? rng.srange(-2, 12) : pickI32(rng),
            rng.coin() ? rng.srange(-2, 12) : pickI32(rng),
            rng.coin() ? rng.srange(-2, 6) : pickI32(rng),
        };
        Point fp{
            rng.coin() ? rng.srange(-1, 3) : pickI32(rng),
            rng.coin() ? rng.srange(-1, 3) : pickI32(rng),
            rng.coin() ? rng.srange(-1, 3) : pickI32(rng),
        };
        ignoreExceptions([&]() {
            Occupancy occ(st, dims, 1u, fp);
            (void)occ.owner({pickI32(rng), pickI32(rng), pickI32(rng)});
            (void)occ.blocked({pickI32(rng), pickI32(rng), pickI32(rng)}, {0u, 1u});
        });
        ignoreExceptions([&]() {
            MovementReservations res(st, dims, 1u, fp);
            (void)res.owner({pickI32(rng), pickI32(rng), pickI32(rng)});
            (void)res.tryReserve({0u, 1u},
                                 {pickI32(rng), pickI32(rng), pickI32(rng)},
                                 {pickI32(rng), pickI32(rng), pickI32(rng)});
        });
    }

    // World lifecycle & MovementSession chaos
    auto nav = std::make_shared<FuzzNavigation>(Point{12, 12, 3}, 1u, 6u, Point{1, 1, 1});
    MovementSession session(makeBoundWorld(*nav, 32u), nav);
    std::vector<Handle> actors;
    for (int i = 0; i < 6; ++i) {
        Entity e;
        e.family = Family::creature;
        e.type = 1u;
        e.owner = static_cast<std::uint32_t>(i & 1);
        e.x = i * 2;
        e.y = i;
        e.z = 0;
        actors.push_back(session.spawn(e));
    }
    for (int step = 0; step < 80; ++step) {
        const Handle h = actors[rng.range(actors.size())];
        switch (rng.range(5u)) {
        case 0u:
            ignoreExceptions([&]() {
                session.move(h, {rng.srange(-1, 13), rng.srange(-1, 13), rng.srange(-1, 3)});
            });
            break;
        case 1u:
            ignoreExceptions([&]() { session.stop(h); });
            break;
        case 2u:
            (void)session.cancelQueuedMoves(h);
            break;
        case 3u:
            ignoreExceptions([&]() {
                session.enqueue({Operation::target, h, actors[rng.range(actors.size())]});
            });
            break;
        default:
            break;
        }
        (void)session.step({rng.range(8u) != 0u, rng.coin(), rng.coin()});
    }

    // Direct World::validate on adversarial States
    for (int iter = 0; iter < 100; ++iter) {
        State bad;
        bad.slots.resize(rng.range(6u));
        bad.navigation = NavigationBinding{{pickI32(rng), pickI32(rng), pickI32(rng)}, pickU64(rng)};
        if (!bad.slots.empty()) {
            Entity e;
            e.x = pickI32(rng);
            e.y = pickI32(rng);
            e.z = pickI32(rng);
            CreatureMotion m;
            m.action = static_cast<Action>(rng.range(10u));
            m.origin = {pickI32(rng), pickI32(rng), pickI32(rng)};
            m.destination = {pickI32(rng), pickI32(rng), pickI32(rng)};
            m.budget = pickU32(rng);
            m.next = pickU32(rng);
            e.motion = m;
            bad.slots[0].entity = e;
        }
        ignoreExceptions([&]() { World::validate(bad, Limits{}); });
        ignoreExceptions([&]() {
            (void)contains({pickI32(rng), pickI32(rng), pickI32(rng)}, *bad.navigation);
        });
    }
}

// ===========================================================================
// 2. Combat, BattleSystems, MeleeExchange, Skirmish, CreatureEncounter, CreatureRuleSession
// ===========================================================================
void fuzzCombatMeleeSkirmishCreature(Rng& rng) {
    // HealthRules boundary checks
    const auto hr = nativeFixtureHealthRules();
    const auto fhr = std::make_shared<FuzzHealthRules>();
    for (int i = 0; i < 300; ++i) {
        ignoreExceptions([&]() { (void)hr->change(pickU32(rng), pickU32(rng), pickI32(rng), rng.coin()); });
    }

    // Seed valid encoded blobs for mutation fuzzing
    CombatState cs;
    cs.acquisitionRange = 12u;
    cs.fighters.push_back({{0u, 1u}, {20u, 6u, 2u, 3u}, 18u, CombatAction::idle, 0u, {}, CombatControl::automatic, {}});
    cs.pending.push_back({CombatOrderKind::move, {0u, 1u}, {}, Point{3, 4, 0}});
    const Bytes combatSeed = encodeCombat(cs);

    BattleSystems bs;
    bs.combat = combatSeed;
    bs.effects.identity = 0x1234ull;
    bs.effects.data = {1u, 2u, 3u};
    bs.effects.entities = {{1u, 1u}};
    bs.rules.identity = 0x5678ull;
    bs.rules.data = {4u, 5u};
    const Bytes battleSysSeed = encodeBattleSystems(bs);

    ExchangeState es;
    es.driver = 0x4d454c4545303031ull;
    es.healthRules = fhr->identity();
    es.random = {1u, 2u, 3u, 4u};
    es.actors[0] = {{0u, 1u}, 20u, 0u, ExchangePhase::attacking, {0u}};
    es.actors[1] = {{1u, 1u}, 20u, 1u, ExchangePhase::recovering, {1u}};
    const Bytes exchangeSeed = encodeExchange(es);

    SkirmishState sk;
    sk.mission = arenaMission();
    sk.wizards[0].actor = {0u, 1u};
    sk.wizards[1].actor = {1u, 1u};
    sk.units.push_back({{0u, 1u}, UnitRole::wizard});
    sk.units.push_back({{1u, 1u}, UnitRole::wizard});
    sk.projectiles.push_back({1u, 0u, {0u, 1u}, {1u, 1u}, {2, 2, 0}, {5, 5, 0}, 3u});
    const Bytes skirmishSeed = encodeSkirmish(sk);

    CreatureEncounter ce;
    ce.rules = 0x4352454154303031ull;
    ce.healthRules = fhr->identity();
    ce.random = {1u, 2u, 3u, 4u};
    ce.dimensions = {8, 8, 2};
    ce.walls.assign(128u, 0u);
    ce.actors.push_back({{0u, 1u}, {1, 1, 0}, 20u, 0u, 0u, 0u, 0u, -1, 0, CreaturePhase::idle, {0u}});
    const Bytes encounterSeed = encodeCreatureEncounter(ce);

    // 600 binary mutation rounds across all 5 wire codecs
    for (int iter = 0; iter < 600; ++iter) {
        ignoreExceptions([&]() { (void)decodeCombat(mutateBytes(combatSeed, rng)); });
        ignoreExceptions([&]() {
            const Bytes mb = mutateBytes(battleSysSeed, rng);
            (void)isBattleSystems(mb);
            (void)decodeBattleSystems(mb);
        });
        ignoreExceptions([&]() { (void)decodeExchange(mutateBytes(exchangeSeed, rng)); });
        ignoreExceptions([&]() { (void)decodeSkirmish(mutateBytes(skirmishSeed, rng)); });
        ignoreExceptions([&]() { (void)decodeCreatureEncounter(mutateBytes(encounterSeed, rng)); });
    }

    // CombatSession multi-tick chaos
    {
        auto nav = std::make_shared<FuzzNavigation>(Point{16, 16, 2}, 1u, 8u);
        CombatSession combat(makeBoundWorld(*nav, 32u), nav, hr);
        std::vector<Handle> fighters;
        for (int i = 0; i < 6; ++i) {
            Entity e;
            e.family = Family::creature;
            e.type = 1u;
            e.owner = static_cast<std::uint32_t>(i & 1);
            e.x = 2 + i * 2;
            e.y = 4 + (i % 3);
            e.z = 0;
            CombatStats st;
            st.maximumHealth = static_cast<std::uint32_t>(10u + rng.range(40u));
            st.damage = static_cast<std::uint32_t>(1u + rng.range(15u));
            st.windupTicks = static_cast<std::uint32_t>(1u + rng.range(3u));
            st.recoveryTicks = static_cast<std::uint32_t>(1u + rng.range(3u));
            fighters.push_back(combat.spawn(e, st));
        }
        for (int t = 0; t < 60; ++t) {
            const Handle a = fighters[rng.range(fighters.size())];
            const Handle b = fighters[rng.range(fighters.size())];
            switch (rng.range(6u)) {
            case 0u:
                ignoreExceptions([&]() {
                    combat.enqueue({CombatOrderKind::attack, a, b, {}});
                });
                break;
            case 1u:
                ignoreExceptions([&]() {
                    combat.enqueue({CombatOrderKind::move, a, {}, Point{rng.srange(0, 15), rng.srange(0, 15), 0}});
                });
                break;
            case 2u:
                ignoreExceptions([&]() { combat.enqueue({CombatOrderKind::stop, a, {}, {}}); });
                break;
            case 3u:
                ignoreExceptions([&]() { (void)combat.damage(a, pickU32(rng), b); });
                break;
            case 4u:
                ignoreExceptions([&]() { (void)combat.heal(a, pickU32(rng), b); });
                break;
            default:
                break;
            }
            (void)combat.step({true, rng.coin(), rng.coin()});
        }
    }

    // SkirmishSession multi-tick chaos
    {
        auto nav = std::make_shared<FuzzNavigation>(arenaMission().dimensions, 1u, 16u);
        SkirmishSession sks(nav, hr);
        for (int t = 0; t < 60; ++t) {
            const auto st = sks.state();
            if (st.outcome != Outcome::running)
                break;
            const Handle wiz = st.wizards[rng.range(2u)].actor;
            const Handle enemy = st.wizards[1u - rng.range(2u)].actor;
            switch (rng.range(5u)) {
            case 0u:
                ignoreExceptions([&]() {
                    sks.enqueue({SkirmishOrderKind::summon, wiz, {}, Point{rng.srange(1, 14), rng.srange(1, 14), 0}});
                });
                break;
            case 1u:
                ignoreExceptions([&]() {
                    sks.enqueue({SkirmishOrderKind::bolt, wiz, enemy, Point{rng.srange(1, 14), rng.srange(1, 14), 0}});
                });
                break;
            case 2u:
                ignoreExceptions([&]() {
                    sks.enqueue({SkirmishOrderKind::move, wiz, {}, Point{rng.srange(1, 14), rng.srange(1, 14), 0}});
                });
                break;
            case 3u:
                ignoreExceptions([&]() { sks.enqueue({SkirmishOrderKind::stop, wiz, {}, {}}); });
                break;
            default:
                break;
            }
            (void)sks.step({true, false, false});
        }
    }

    // MeleeExchangeSession, CreatureEncounterSession, CreatureRuleSession
    {
        auto meleeDrv = std::make_shared<FuzzMeleeDriver>();
        MeleeExchangeSession ms(meleeDrv, fhr, {1u, 2u}, rng.next32());
        for (int t = 0; t < 40 && !ms.finished(); ++t)
            (void)ms.step({true, false, false});

        auto crRules = std::make_shared<FuzzCreatureRules>();
        CreatureEncounterSession ces(crRules, fhr, {1u}, rng.next32());
        for (int t = 0; t < 40 && !ces.finished(); ++t)
            (void)ces.step({true, false, false});

        auto rt = std::make_shared<FuzzRuleRuntime>();
        CreatureRuleSession crs(rt, {1u, 2u}, rng.next32());
        for (int t = 0; t < 30; ++t) {
            CreatureIntent intent;
            intent.actor = {0u, 1u};
            intent.kind = static_cast<CreatureOrderKind>(rng.range(7u));
            intent.position = {pickI32(rng), pickI32(rng), pickI32(rng)};
            ignoreExceptions([&]() { crs.command(intent); });
            (void)crs.step({true, false, false});
            if (t % 10 == 0)
                (void)crs.world();
        }
    }
}

// ===========================================================================
// 3. CampaignGraph, CampaignProgression, GrimoireResearch, DifficultyArtifacts
// ===========================================================================
void fuzzCampaignGrimoireDifficultyArtifacts(Rng& rng) {
    // CampaignGraph validation fuzzing
    for (int iter = 0; iter < 150; ++iter) {
        CampaignGraph g;
        const std::size_t n = rng.range(8u);
        g.nodes.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (i > 0 && rng.coin())
                g.nodes[i].all.push_back(static_cast<std::uint32_t>(rng.range(n + 2u)));
            if (i > 0 && rng.coin())
                g.nodes[i].any.push_back(static_cast<std::uint32_t>(rng.range(n + 2u)));
            if (rng.coin())
                g.nodes[i].rewards.push_back(rng.coin() ? "cure" : "invalid_spell");
        }
        ignoreExceptions([&]() {
            validateCampaignGraph(g);
            CampaignGraphProgress gp;
            if (n > 0)
                gp.completed.push_back(0u);
            (void)campaignNodeAvailable(g, gp, static_cast<std::uint32_t>(rng.range(n + 2u)));
        });
    }

    // CampaignProgression, GrimoireKnowledgeBook, SpellResearch
    const auto recipes = canonicalInstalledSpellRecipes();
    auto prog = CampaignProgression::startNew();
    for (int iter = 0; iter < 200; ++iter) {
        ignoreExceptions([&]() { prog.setDifficulty(pickU32(rng)); });
        prog.setUpgradePricingMode(rng.coin() ? UpgradePricingMode::nativeFlatPolicy
                                              : UpgradePricingMode::pe32CharacterScreen);
        CampaignMissionSettlement s;
        s.realmIndex = static_cast<std::uint32_t>(rng.range(5u));
        s.localRegionId = static_cast<std::uint32_t>(rng.range(20u));
        s.difficulty = pickU32(rng);
        s.victory = rng.coin();
        s.attemptToken = rng.coin() ? static_cast<std::uint64_t>(iter + 1) : pickU64(rng);
        s.experienceEarned = pickU64(rng);
        s.maxRegionExperience = pickU64(rng);
        s.alignmentDelta = pickI32(rng);
        s.gainedItems = {pickI32(rng), static_cast<std::int32_t>(rng.range(130u))};
        s.unlockedSpells = {pickU32(rng), static_cast<std::uint32_t>(rng.range(105u))};
        ignoreExceptions([&]() { (void)prog.settleMission(s); });

        const auto attr = static_cast<WizardAttribute>(rng.range(8u));
        (void)prog.attributeUpgradeCost(attr);
        (void)prog.attributeDowngradeRefund(attr);
        (void)prog.upgradeAttribute(attr);
        (void)prog.downgradeAttribute(attr);
        (void)prog.equipIngredient(pickU32(rng), pickU32(rng), pickU32(rng));
        (void)prog.unequipIngredient(pickU32(rng), pickU32(rng));
        (void)prog.unlockGrimoireFlat(static_cast<std::uint16_t>(rng.next32() & 0xffffu),
                                      static_cast<std::uint8_t>(rng.range(8u)));
        (void)prog.recordBattleObservations({pickU32(rng)}, {pickU32(rng)}, {pickU32(rng)});
        (void)prog.unlockSpell(pickU32(rng), pickU64(rng));
        (void)prog.selectRegion(pickU32(rng));
        (void)prog.advanceToNextRealm();
        ignoreExceptions([&]() { (void)prog.switchRealm(static_cast<std::uint32_t>(rng.range(5u))); });
        (void)prog.campaignRatingSummary();
        (void)prog.wizardLevel();

        const auto spellId = static_cast<std::uint32_t>(rng.range(110u));
        const auto mode = rng.coin() ? SpellDiscoveryMode::nativeXpResearch
                                     : SpellDiscoveryMode::pe32FreePortmanteau;
        (void)researchSpell(prog, spellId, recipes, mode);
        (void)discoverPortmanteauSpell(prog, static_cast<std::uint32_t>(rng.range(25u)),
                                       static_cast<std::uint32_t>(rng.range(4u)), recipes);
        (void)syncEquippedTalismanRecipes(prog, recipes);
    }

    // CampaignSession + MissionPlan / MissionObjectives fuzzing
    {
        struct FuzzCampaignResources final : CampaignResources {
            std::shared_ptr<const Navigation> nav =
                std::make_shared<FuzzNavigation>(arenaMission().dimensions, 1u, 16u);
            std::shared_ptr<const HealthRules> hr = nativeFixtureHealthRules();
            SkirmishSession create(const CampaignMission&) const override {
                return SkirmishSession(nav, hr);
            }
            SkirmishSession restore(const CampaignMission&, State st) const override {
                World w(0u);
                w.restore(std::move(st));
                return SkirmishSession(std::move(w), nav, hr);
            }
        };
        CampaignDefinition def;
        def.initial.identity = {"fuzz-camp", "v1"};
        def.initial.player = "cornelius";
        def.initial.realm = "celtic";
        def.initial.region = "r1";
        CampaignWizard cw1;
        cw1.id = "cornelius";
        CampaignWizard cw2;
        cw2.id = "rival";
        def.initial.wizards.push_back(cw1);
        def.initial.wizards.push_back(cw2);
        def.initial.realms.push_back({"celtic", {{"r1", std::string("rival"), false}}});
        def.missions.push_back({"celtic", "r1", arenaMission().map, "rival"});
        MissionPlan plan;
        plan.version = 2u;
        plan.id = "m1";
        plan.briefing = "Fuzz mission";
        plan.groups.push_back({"g0", {arenaMission().aiSummons.front()}, {}});
        plan.nodes.push_back({"o0", "Eliminate", ObjectiveKind::eliminate, MissionTarget::group, 0u, 0u, {}});
        plan.nodes.push_back({"o1", "Survive", ObjectiveKind::survive, MissionTarget::group, 0u, 3u, {}});
        plan.nodes.push_back({"o2", "Protect", ObjectiveKind::protect, MissionTarget::player, 0u, 0u, {}});
        def.plans.push_back(plan);
        validateMissionPlan(plan, arenaMission());

        CampaignSession cs(def, std::make_shared<FuzzCampaignResources>());
        cs.startMission();
        for (int t = 0; t < 10; ++t) {
            (void)cs.step({true, false, false});
        }
        const auto cp = cs.checkpoint();
        cs.restore(cp);
    }

    // Settle multiple adjacent regions with extreme alignment & XP deltas
    {
        auto p2 = CampaignProgression::startNew();
        for (std::uint32_t reg : {1u, 2u, 3u, 5u, 6u, 7u, 8u}) {
            CampaignMissionSettlement ms;
            ms.realmIndex = 0u;
            ms.localRegionId = reg;
            ms.difficulty = reg % 4u;
            ms.victory = true;
            ms.attemptToken = 1000u + reg;
            ms.experienceEarned = (reg == 1u) ? std::numeric_limits<std::uint64_t>::max() : 500u;
            ms.alignmentDelta = (reg % 2u == 0u) ? std::numeric_limits<std::int32_t>::max()
                                                 : std::numeric_limits<std::int32_t>::min();
            (void)p2.settleMission(ms);
        }
        (void)p2.advanceToNextRealm();
    }

    // Cold MNMCAMP v6 export + mutation fuzzing
    const Bytes campSeed = prog.exportBytes();
    const auto reimported = CampaignProgression::importBytes(campSeed);
    if (reimported.exportBytes() != campSeed)
        throw std::runtime_error("CampaignProgression cold round-trip mismatch");
    for (int iter = 0; iter < 300; ++iter) {
        ignoreExceptions([&]() {
            (void)CampaignProgression::importBytes(mutateBytes(campSeed, rng));
        });
    }

    // Difficulty & Artifact Catalog / Dispatch / Drop Cell fuzzing
    const auto artCat = canonicalInstalledArtifactCatalog();
    std::vector<ActiveArtifactEffect> activeFx;
    for (int iter = 0; iter < 300; ++iter) {
        const auto diff = clampCampaignDifficulty(pickU32(rng));
        (void)difficultyModifiers(diff);
        (void)scaleByPercent(pickI32(rng), pickI32(rng));
        (void)scaleExperienceReward(pickU64(rng), diff);
        (void)clampPe32ObjectCount(pickI32(rng));
        (void)clampPe32ObjectData1(pickDouble(rng));
        (void)clampPe32ObjectData2(pickDouble(rng));
        (void)clampPe32ObjectData3(pickDouble(rng));
        (void)clampPe32ObjectData4(pickDouble(rng));
        (void)clampPe32ObjectOccurrence(pickI32(rng));
        (void)clampPe32ObjectAnimNum(pickI32(rng));
        (void)clampPe32ObjectWeighting(pickI32(rng));
        (void)pe32FoodPickupHealHp(pickU32(rng), pickI32(rng));
        (void)pe32SyrinxPipesCharmChancePct(pickI32(rng), pickI32(rng));
        (void)pe32ApplyArtifactOutgoingMelee(pickI32(rng), rng.coin());
        (void)pe32ApplyArtifactIncomingDamage(pickI32(rng), rng.coin(), rng.coin());

        const std::uint32_t objId = static_cast<std::uint32_t>(rng.range(130u));
        if (const auto* spec = artCat.find(objId)) {
            (void)activateArtifact(*spec, rng.coin(), activeFx, &prog);
        }
        (void)tickActiveArtifactEffects(activeFx, pickU32(rng));
        (void)evaluateUnitModifiers(activeFx, artCat, diff, rng.coin());

        int dx = pickI32(rng), dy = pickI32(rng), dz = pickI32(rng);
        (void)pe32FindArtifactDropCell(
            dx, dy, dz, rng.srange(-2, 64), rng.srange(-2, 64), rng.srange(-2, 16),
            [&rng](int, int, int) {
                Pe32ArtifactDropCellProbe p;
                p.isVoid = rng.coin();
                p.hasObject = rng.coin();
                p.objectType = rng.coin() ? kPe32PlaceOfPowerObjectType : 10u;
                p.terrainId = rng.coin() ? 0u : 5u;
                p.classification94 = rng.coin() ? 0x10 : 8;
                p.flagsB0 = rng.coin() ? 0x08u : 0u;
                p.belowTerrainId = 1u;
                p.belowClassification94 = 0x10;
                p.belowFlagsB0 = 0x08u;
                return p;
            },
            rng.coin());

        Pe32SpawnWorldObjectRequest sreq;
        sreq.itemType = pickU32(rng);
        sreq.x = pickI32(rng);
        sreq.y = pickI32(rng);
        sreq.z = pickI32(rng);
        sreq.checkPedestalFlag = rng.coin();
        std::array<Pe32PedestalNeighborProbe, 4> nbs{};
        for (auto& nb : nbs) {
            nb.wallFlagsB0 = rng.coin() ? 0x10u : 0u;
            nb.upperTileId = static_cast<std::uint16_t>(0xd8u + rng.range(6u));
            nb.upperAlreadyAnimated = rng.coin();
        }
        (void)pe32EvaluateSpawnWorldObjectOrTriggerPedestal(sreq, rng.coin(), nbs);

        if (iter < 40) {
            (void)pe32DeployQuickBattleArtefacts(
                artCat, rng.range(32u), static_cast<std::uint32_t>(rng.range(24u)),
                static_cast<std::uint32_t>(rng.range(10u)), [&rng]() { return rng.next32(); });
        }
    }
}

// ===========================================================================
// 4. ScenarioRunner & CampaignPlaythroughSession
// ===========================================================================
void fuzzScenarioRunnerAndPlaythrough(Rng& rng) {
    mnm::assets::ScenarioScript script;
    script.events.reserve(16u);
    const std::array<mnm::assets::ScenarioEventType, 8> types{
        mnm::assets::ScenarioEventType::dialogue,
        mnm::assets::ScenarioEventType::deployment,
        mnm::assets::ScenarioEventType::command,
        mnm::assets::ScenarioEventType::trap,
        mnm::assets::ScenarioEventType::diplomacy,
        mnm::assets::ScenarioEventType::experience,
        mnm::assets::ScenarioEventType::portal,
        mnm::assets::ScenarioEventType::flag,
    };
    for (std::uint32_t id = 0; id < 16u; ++id) {
        mnm::assets::ScenarioEvent ev;
        ev.id = id;
        ev.valid = true;
        ev.type = types[id % types.size()];
        ev.numberOfActions = rng.coin() ? -1 : rng.srange(-2, 4);
        ev.prePause = rng.coin() ? rng.srange(-2, 5) : pickI32(rng);
        ev.postPause = rng.coin() ? rng.srange(-2, 5) : pickI32(rng);
        ev.timeElapsed = rng.coin() ? static_cast<std::int32_t>(rng.range(20u)) : pickI32(rng);
        ev.timeLimit = rng.coin() ? static_cast<std::int32_t>(rng.range(60u)) : pickI32(rng);
        ev.minimumDifficulty = rng.srange(-1, 3);
        ev.maximumDifficulty = rng.srange(-1, 3);
        if (id > 0 && rng.coin())
            ev.completeIds.push_back(static_cast<std::uint32_t>(rng.range(id)));
        if (rng.coin())
            ev.conditions.flagSet = rng.srange(-2, 40);
        if (rng.coin())
            ev.conditions.flagClear = rng.srange(-2, 40);
        if (rng.coin()) {
            ev.conditions.dependentCharacter = "Cornelius";
            ev.conditions.rangeCharacter = "Rival";
            ev.conditions.range = pickI32(rng);
            ev.conditions.outOfRange = rng.coin();
        }
        if (ev.type == mnm::assets::ScenarioEventType::dialogue) {
            ev.dialogue.speakingCharacter = "Cornelius";
            ev.dialogue.speech = "Fuzz speech";
            if (rng.coin())
                ev.conditions.tutorialCommand = "SPELL_CAST";
        } else if (ev.type == mnm::assets::ScenarioEventType::deployment) {
            ev.deployment.deployedCharacter = "Hero" + std::to_string(id);
            ev.deployment.deployedArmy = "Cornelius";
            ev.deployment.deploymentLocation = "AreaA";
            ev.deployment.keyCharacter = rng.coin();
            ev.deployment.temporary = rng.coin();
            ev.deployment.initialHealth = pickI32(rng);
            ev.deployment.initialMana = pickI32(rng);
        } else if (ev.type == mnm::assets::ScenarioEventType::command) {
            ev.command.commandCharacter = "Cornelius";
            ev.command.destinationLocation = "AreaA";
        } else if (ev.type == mnm::assets::ScenarioEventType::trap) {
            ev.trap.terrainEvent = rng.coin() ? "DESTRUCTION" : "CREATION";
            ev.trap.trapTargetLocation = "AreaA";
            ev.trap.createdTerrain = pickI32(rng);
            ev.trap.poisonCharacter = pickI32(rng);
        } else if (ev.type == mnm::assets::ScenarioEventType::diplomacy) {
            ev.diplomacy.firstArmy = "Cornelius";
            ev.diplomacy.secondArmy = "Enemy";
            ev.diplomacy.hostile = rng.coin();
        } else if (ev.type == mnm::assets::ScenarioEventType::experience) {
            ev.experience.experiencePoints = pickI32(rng);
            ev.conditions.itemGained = pickI32(rng);
        } else if (ev.type == mnm::assets::ScenarioEventType::portal) {
            ev.portal.portalCharacter = "Cornelius";
            ev.portal.portalLocation = "AreaA";
            ev.portal.portalCountdown = pickI32(rng);
        } else if (ev.type == mnm::assets::ScenarioEventType::flag) {
            ev.flag.setFlag = rng.srange(-2, 40);
            ev.flag.clearFlag = rng.srange(-2, 40);
        }
        script.events.push_back(std::move(ev));
    }

    ScenarioAreaIndex areas;
    areas.setMapDimensions(16, 16);
    areas.addArea("AreaA", {0, 0, 0}, {8, 8, 2});
    areas.addWrappedArea("WrapBox", {10, 10, 0}, {2, 2, 2});
    areas.addWrappedArea("EdgeBox", {pickI32(rng), pickI32(rng), pickI32(rng)},
                         {pickI32(rng), pickI32(rng), pickI32(rng)});
    mnm::assets::EvtAsset evtAsset;
    mnm::assets::EvtArea ea;
    ea.nameBytes = {'E', 'v', 't', 'A', 0};
    ea.first = {pickI32(rng), pickI32(rng), pickI32(rng)};
    ea.second = {pickI32(rng), pickI32(rng), pickI32(rng)};
    evtAsset.areas.push_back(ea);
    areas.addEvtAsset(evtAsset, {pickI32(rng), pickI32(rng), pickI32(rng)},
                      rng.srange(-4, 7), rng.srange(-4, 32), rng.srange(-4, 32));
    (void)areas.centerOf("WrapBox");
    (void)areas.centerOf("EdgeBox");
    (void)areas.centerOf("EvtA");

    ScenarioRunnerConfig cfg;
    cfg.autoCompleteDialogue = false;
    cfg.difficulty = 1;
    ScenarioRunner runner(script, areas, {}, cfg);

    ScenarioWorldView world;
    ScenarioActorState player;
    player.name = "Cornelius";
    player.army = "Cornelius";
    player.position = {4, 4, 0};
    player.status = ScenarioCharacterStatus::aliveInBattle;
    player.isWizard = true;
    world.actors.push_back(player);
    ScenarioActorState rival;
    rival.name = "Rival";
    rival.army = "Enemy";
    rival.position = {std::numeric_limits<std::int32_t>::max(),
                      std::numeric_limits<std::int32_t>::min(), 0};
    rival.status = ScenarioCharacterStatus::aliveInBattle;
    world.actors.push_back(rival);

    for (int t = 0; t < 40; ++t) {
        world.actors[0].position = rng.coin()
            ? Point{rng.srange(-2, 18), rng.srange(-2, 18), rng.srange(-1, 4)}
            : Point{pickI32(rng), pickI32(rng), pickI32(rng)};
        world.actors[1].position = {pickI32(rng), pickI32(rng), pickI32(rng)};
        runner.setFlag(pickI32(rng), rng.coin());
        (void)runner.hasFlag(pickI32(rng));
        (void)runner.step(world);
        (void)runner.pollBrainCommandEvents(world, [&](std::string_view) { return rng.coin(); });
        (void)runner.handleInterfaceCommand("SPELL_CAST", pickI32(rng), pickI32(rng), world);
        (void)runner.handleArtefactEvent(
            rng.coin() ? simulation::Pe32EvtTriggerClass::ArtefactPickedUp
                       : simulation::Pe32EvtTriggerClass::ArtefactUsed,
            pickI32(rng), "Cornelius", world);
        (void)runner.isInterfaceCommandRestricted("SPELL_CAST", pickI32(rng), pickI32(rng));
        if (auto pid = runner.pendingDialogueEventId()) {
            (void)runner.acknowledgeDialogue(*pid);
            (void)runner.processDialogueChain(world, rng.coin());
        }
    }
    (void)runner.evaluatePlayerExitGate(world, "Cornelius");

    // Snapshot export + 400 mutation rounds
    const Bytes snapSeed = runner.exportSnapshot();
    runner.importSnapshot(snapSeed);
    for (int iter = 0; iter < 400; ++iter) {
        ignoreExceptions([&]() { runner.importSnapshot(mutateBytes(snapSeed, rng)); });
    }

    // End-to-end CampaignPlaythroughSession mission run
    auto play = CampaignPlaythroughSession::startNew();
    PlaythroughMissionInput mi;
    mi.realmIndex = 0;
    mi.localRegionId = 1;
    mi.script = script;
    mi.areas = areas;
    mi.totalTicks = 15;
    mi.snapshotRoundTripTick = 7;
    mi.usePe32ProgressionRules = true;
    mi.autoEquipAndResearch = true;
    PlaythroughMissionStep step;
    step.atTick = 3;
    step.moveToArea = "AreaA";
    step.activateArtifactId = 7u;
    mi.steps.push_back(step);
    ignoreExceptions([&]() { (void)play.runMission(mi); });
}

// ===========================================================================
// 5. DoorGateSystem & AiDecisionProfile
// ===========================================================================
void fuzzDoorsGatesAndAiDecisionProfile(Rng& rng) {
    // DoorGateSystem chaos & boundary geometry
    DoorGateSystem doors;
    doors.setMapDimensions(16, 16);
    std::vector<std::uint32_t> doorIds;
    for (int i = 0; i < 24; ++i) {
        DoorInstance d;
        d.doorTypeId = static_cast<std::uint32_t>(rng.range(6u));
        d.name = "Door" + std::to_string(i);
        d.locationName = (i % 3 == 0) ? "GateLoc" : "";
        if (i < 16) {
            d.minCorner = {rng.srange(0, 14), rng.srange(0, 14), 0};
            d.maxCorner = {d.minCorner.x + rng.srange(0, 2), d.minCorner.y + rng.srange(0, 2), 0};
            d.tileHeight = rng.srange(-2, 12);
            d.spanMultiplier = rng.srange(-1, 5);
        } else {
            d.minCorner = {pickI32(rng), pickI32(rng), pickI32(rng)};
            d.maxCorner = {pickI32(rng), pickI32(rng), pickI32(rng)};
            d.tileHeight = pickI32(rng);
            d.spanMultiplier = pickI32(rng);
        }
        d.lockMode = static_cast<DoorLockMode>(rng.range(3u));
        d.proximityAutoOpen = rng.coin();
        d.proximityRadius = pickI32(rng);
        d.autoCloseDelayTicks = pickU32(rng);
        d.consumeKeyOnUnlock = rng.coin();
        ignoreExceptions([&]() { doorIds.push_back(doors.addDoor(d)); });
    }

    for (int t = 0; t < 150; ++t) {
        doors.setPe32RulesEnabled(rng.coin());
        DoorActorProbe actor;
        actor.actorName = "Cornelius";
        actor.owner = rng.srange(-1, 3);
        actor.position = {rng.coin() ? rng.srange(0, 15) : pickI32(rng),
                          rng.coin() ? rng.srange(0, 15) : pickI32(rng),
                          rng.coin() ? rng.srange(0, 3) : pickI32(rng)};
        actor.alive = rng.coin();
        actor.speciesId = rng.coin() ? 0 : 5;
        actor.footprint2x2 = rng.coin();
        actor.carriedObjects = {51, 16, pickI32(rng)};

        if (!doorIds.empty()) {
            const std::uint32_t did = doorIds[rng.range(doorIds.size())];
            DoorStepResult res;
            switch (rng.range(8u)) {
            case 0u: (void)doors.tryOpen(did, actor, &res); break;
            case 1u: (void)doors.tryOpenPe32(did, actor, &res, rng.coin()); break;
            case 2u: (void)doors.tryClose(did, {actor}, &res); break;
            case 3u: (void)doors.tryToggle(did, actor, {actor}, &res); break;
            case 4u: (void)doors.unlockByScript(did, rng.coin(), &res); break;
            case 5u: (void)doors.sealByScript(did, pickI32(rng), &res); break;
            case 6u: (void)doors.destroyDoor(did, &res); break;
            default:
                (void)doors.restoreDoorState(did, static_cast<DoorState>(rng.range(5u)),
                                             static_cast<DoorLockMode>(rng.range(3u)), &res);
                break;
            }
            if (const auto* ptr = doors.findDoor(did)) {
                (void)ptr->distanceXY(actor.position);
                (void)ptr->containsCell(actor.position);
                (void)ptr->occupiedCells();
            }
        }
        (void)doors.isCellBlocked(actor.position);
        (void)doors.step({actor});
    }

    const Bytes doorSeed = encodeDoorSystemState(doors);
    (void)decodeDoorSystemState(doorSeed);
    for (int iter = 0; iter < 400; ++iter) {
        ignoreExceptions([&]() { (void)decodeDoorSystemState(mutateBytes(doorSeed, rng)); });
    }

    // AiDecisionProfile with extreme/non-finite doubles and Training.cfg overrides
    for (int iter = 0; iter < 250; ++iter) {
        mnm::assets::SkirmishTuningOverrides tuning;
        tuning.waterLevel = pickI32(rng);
        tuning.minWaterLevel = pickI32(rng);
        tuning.maxWaterLevel = pickI32(rng);
        tuning.avLandHeight = pickI32(rng);
        tuning.maxRegionOfPower = pickI32(rng);
        tuning.maxManaSprites = pickI32(rng);
        tuning.manaSpriteRegenRate = pickI32(rng);
        tuning.maxWanderingCreatures = pickI32(rng);
        auto prof = canonicalInstalledAiDecisionProfile(
            clampCampaignDifficulty(pickU32(rng)),
            rng.coin() ? std::optional<mnm::assets::SkirmishTuningOverrides>(tuning) : std::nullopt);

        AiFeatureCurve curve{pickI32(rng), pickI32(rng)};
        (void)curve.normalize(pickDouble(rng));
        (void)prof.effectiveCadenceTicks(pickU32(rng));
        (void)prof.applyPe32PersonalityBias(pickDouble(rng), pickI32(rng));

        auto makeGroup = [&]() {
            AiGroupSnapshot g;
            g.creatures = pickDouble(rng);
            g.averageHealth = pickDouble(rng);
            g.averageMaxSpeed = pickDouble(rng);
            g.generalHthStrength = pickDouble(rng);
            g.generalLrcStrength = pickDouble(rng);
            g.specificHthStrength = pickDouble(rng);
            g.specificLrcStrength = pickDouble(rng);
            g.averageMagicResistance = pickDouble(rng);
            g.mana = pickDouble(rng);
            g.maxMana = pickDouble(rng);
            g.manaGain = pickDouble(rng);
            g.averageIntelligence = pickDouble(rng);
            g.undeadCount = pickDouble(rng);
            g.flierCount = pickDouble(rng);
            g.wizardCount = pickDouble(rng);
            g.averageBravery = pickDouble(rng);
            g.averageDanger = pickDouble(rng);
            g.percentIllusions = pickDouble(rng);
            return g;
        };
        AiGroupSnapshot og = makeGroup();
        AiGroupSnapshot eg = makeGroup();
        (void)evaluateGroupEngagement(prof, og, eg);

        AiWizardArmySnapshot wa;
        wa.creatures = pickDouble(rng);
        wa.scouts = pickDouble(rng);
        wa.attackers = pickDouble(rng);
        wa.defenders = pickDouble(rng);
        wa.mana = pickDouble(rng);
        wa.maxMana = pickDouble(rng);
        wa.manaGain = pickDouble(rng);
        wa.wizardHealth = pickDouble(rng);
        wa.wizardMaxHealth = pickDouble(rng);
        wa.averageDanger = pickDouble(rng);
        wa.wizardDanger = pickDouble(rng);
        wa.controlledPowerPoints = pickU32(rng);
        wa.totalPowerPoints = pickU32(rng);
        wa.availableMapItems = pickU32(rng);
        wa.summonSlotsFree = pickU32(rng);
        (void)evaluateStrategicPriorities(prof, wa);

        std::vector<AiSpellCastCandidate> cands;
        for (std::uint32_t k = 0; k < 3u; ++k) {
            AiSpellCastCandidate sc;
            sc.spellId = k + 1u;
            sc.manaRemainingAfterCast = pickDouble(rng);
            sc.manaDelayTicks = pickDouble(rng);
            sc.spellCost = pickDouble(rng);
            sc.rangeUsed = pickDouble(rng);
            sc.expectedDeltaHealth = pickDouble(rng);
            sc.successChancePct = pickDouble(rng);
            sc.isDefensive = rng.coin();
            sc.isSummon = rng.coin();
            sc.spellPriorP = pickDouble(rng);
            sc.personalityPreferencePct = pickI32(rng);
            cands.push_back(sc);
        }
        (void)selectBestSpellCast(prof, cands, wa);
        (void)extractNormalizedFeatureVector(prof, og, eg, wa, cands[0]);
    }
}

} // namespace

int main() {
    try {
        Rng rng(0x7a71fe51u);
        fuzzWorldTickMovementOccupancy(rng);
        fuzzCombatMeleeSkirmishCreature(rng);
        fuzzCampaignGrimoireDifficultyArtifacts(rng);
        fuzzScenarioRunnerAndPlaythrough(rng);
        fuzzDoorsGatesAndAiDecisionProfile(rng);
        std::cout << "simulation-native-asan-fuzz-test: all checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "simulation-native-asan-fuzz-test failed: " << e.what() << '\n';
        return 1;
    }
}
