#include "simulation/pe32_ai_loadout_deploy.hpp"
#include "simulation/pe32_ai_session_rules.hpp"
#include "simulation/pe32_ai_tactical.hpp"
#include "simulation/pe32_ai_utility.hpp"
#include "simulation/pe32_ballistic_solver.hpp"
#include "simulation/pe32_blast_wave.hpp"
#include "simulation/pe32_combat_formulas.hpp"
#include "simulation/pe32_creature_status_fsm.hpp"
#include "simulation/pe32_doors_traps.hpp"
#include "simulation/pe32_evt_vm.hpp"
#include "simulation/pe32_iso_drowning_speech.hpp"
#include "simulation/pe32_kinematics_pushback.hpp"
#include "simulation/pe32_lockstep.hpp"
#include "simulation/pe32_los_raycast.hpp"
#include "simulation/pe32_mana_wizard_rules.hpp"
#include "simulation/pe32_pathfinding_scheduler.hpp"
#include "simulation/pe32_progression_rules.hpp"
#include "simulation/pe32_spell_ai_offense.hpp"
#include "simulation/pe32_spell_ai_scoring.hpp"
#include "simulation/pe32_spell_ai_spatial.hpp"
#include "simulation/pe32_spell_ai_tasks.hpp"
#include "simulation/pe32_spell_cast_rules.hpp"
#include "simulation/pe32_spell_effects.hpp"
#include "simulation/pe32_spell_hazards.hpp"
#include "simulation/pe32_spell_mechanics.hpp"
#include "simulation/pe32_spell_parity.hpp"
#include "simulation/pe32_terrain_placement_intel.hpp"
#include "simulation/pe32_world_tick.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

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
    std::size_t range(std::size_t n) { return n == 0 ? 0 : static_cast<std::size_t>(next32()) % n; }
    std::int32_t srange(std::int32_t lo, std::int32_t hi) {
        if (hi <= lo)
            return lo;
        const std::uint64_t span = static_cast<std::uint64_t>(static_cast<std::int64_t>(hi) - static_cast<std::int64_t>(lo)) + 1ull;
        return static_cast<std::int32_t>(static_cast<std::int64_t>(lo) + static_cast<std::int64_t>(next32() % span));
    }
    bool coin() { return (next32() & 1u) != 0u; }
};

constexpr std::int32_t kI32Edges[] = {
    std::numeric_limits<std::int32_t>::min(),
    std::numeric_limits<std::int32_t>::min() + 1,
    -100000,
    -1024,
    -64,
    -2,
    -1,
    0,
    1,
    2,
    16,
    64,
    1024,
    100000,
    std::numeric_limits<std::int32_t>::max() - 1,
    std::numeric_limits<std::int32_t>::max(),
};

constexpr std::uint32_t kU32Edges[] = {
    0u, 1u, 2u, 15u, 64u, 255u, 1024u, 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu,
};

std::int32_t pickI32(Rng& rng) {
    return rng.coin() ? kI32Edges[rng.range(std::size(kI32Edges))] : rng.srange(-128, 128);
}

std::uint32_t pickU32(Rng& rng) {
    return rng.coin() ? kU32Edges[rng.range(std::size(kU32Edges))] : rng.next32();
}

float pickFloat(Rng& rng) {
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float edges[] = {
        0.0f, -0.0f, 0.25f, 1.0f, -1.0f, 16.0f, -16.0f, 1e12f, -1e12f, 1e30f, -1e30f,
        std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest(), inf, -inf, qnan};
    return edges[rng.range(std::size(edges))];
}

double pickDouble(Rng& rng) {
    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const double edges[] = {
        0.0, -0.0, 0.5, 1.0, -1.0, 100.0, -100.0, 1e15, -1e15, 1e100, -1e100,
        std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest(), inf, -inf, qnan};
    return edges[rng.range(std::size(edges))];
}

void mutateBytes(Rng& rng, std::vector<std::uint8_t>& buf) {
    if (buf.empty()) {
        buf.resize(1u + rng.range(64u));
        for (auto& b : buf)
            b = static_cast<std::uint8_t>(rng.next32());
        return;
    }
    const std::size_t ops = 1u + rng.range(6u);
    for (std::size_t k = 0; k < ops; ++k) {
        switch (rng.range(4u)) {
        case 0:
            buf[rng.range(buf.size())] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
            break;
        case 1:
            buf[rng.range(buf.size())] = static_cast<std::uint8_t>(rng.next32());
            break;
        case 2:
            if (buf.size() > 1u)
                buf.resize(rng.range(buf.size()));
            break;
        case 3:
            if (buf.size() < 2048u)
                buf.push_back(static_cast<std::uint8_t>(rng.next32()));
            break;
        }
    }
}

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

// ===========================================================================
// 1. PE32 Lockstep Wire Codec, Host/Client State Machine & Battle Log Player
// ===========================================================================
void fuzzLockstep(Rng& rng) {
    using namespace mnm::game;

    for (std::int32_t v : kI32Edges) {
        const std::int32_t clamped = pe32ClampMessageDelayFrames(v);
        require(clamped >= kPe32MinMessageDelayFrames && clamped <= kPe32MaxMessageDelayFrames,
                "pe32ClampMessageDelayFrames out of range");
        (void)pe32LockstepDelayMs(v);
        (void)pe32ShouldEnqueueMultiplayerCast(v);
    }

    // Seed valid packet + battle log record for structural mutation.
    Pe32LockstepPacket seedPkt;
    seedPkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
    seedPkt.senderSlot = 1u;
    seedPkt.targetFrame = 12u;
    seedPkt.sequence = 3u;
    seedPkt.events.push_back({static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast), 1u, 58u, 10, 20, 4});
    seedPkt.text = "hello";
    std::vector<std::uint8_t> seedPktBytes;
    require(encodeLockstepPacket(seedPkt, seedPktBytes), "seed encodeLockstepPacket");

    Pe32BattleLogRecord seedRec;
    seedRec.recordedFrame = 12u;
    seedRec.prngWord = 0x12345678u;
    seedRec.flags = 1u;
    seedRec.framePacket = seedPkt;
    std::vector<std::uint8_t> seedLogBytes;
    require(encodeBattleLogRecord(seedRec, seedLogBytes), "seed encodeBattleLogRecord");

    const std::string seedNetIni =
        "[NETWORK]\nMessageDelayFramesLAN = 3\nMessageDelayFramesNet = 6\n"
        "MessageDelayFramesSerial = 6\nMessageResendDelay = 500\nValidationMessages = TRUE\n"
        "NumRandomSpells = 10\n[BATTLE_LOG]\nLogBufferSize = 1024\nLogFileName = save/event.log\n";

    for (int iter = 0; iter < 1200; ++iter) {
        std::vector<std::uint8_t> raw = rng.coin() ? seedPktBytes : std::vector<std::uint8_t>{};
        mutateBytes(rng, raw);
        Pe32LockstepPacket decoded;
        std::string err;
        (void)decodeLockstepPacket(raw, decoded, &err);

        Pe32NetPacketHeader hdr;
        (void)pe32DecodeNetPacketHeader(raw.data(), raw.size(), hdr);

        std::vector<std::uint8_t> logRaw = rng.coin() ? seedLogBytes : std::vector<std::uint8_t>{};
        mutateBytes(rng, logRaw);
        Pe32BattleLogRecord rec;
        std::size_t consumed = 0;
        (void)decodeBattleLogRecord(logRaw.data(), logRaw.size(), rec, &consumed, &err);

        if (iter < 200) {
            Pe32BattleLogPlayer player;
            (void)player.loadStream(logRaw, &err);
            for (int f = 0; f < 5; ++f) {
                Pe32BattleLogRecord outRec;
                (void)player.stepPlayback(pickU32(rng), &outRec, &err);
            }

            std::vector<std::uint8_t> iniBytes(seedNetIni.begin(), seedNetIni.end());
            mutateBytes(rng, iniBytes);
            std::string iniStr(iniBytes.begin(), iniBytes.end());
            (void)parsePe32NetworkConfig(iniStr);
        }

        Pe32CastDescriptor desc{};
        for (auto& w : desc)
            w = pickU32(rng);
        auto packed = pe32BuildPackedCastCommand(desc);
        Pe32CastDescriptor unpacked{};
        pe32UnpackCastCommandPayload(packed, unpacked);
    }

    // Host + multi-client chaos state machine.
    Pe32LockstepHost host;
    for (std::uint8_t s = 0; s <= 10; ++s)
        (void)host.registerPeer(s, "p");
    Pe32NetworkConfig cfg;
    cfg.messageResendDelayMs = 0;
    Pe32LockstepClient c1(1u, Pe32LockstepTransport::IpxLan, cfg);
    Pe32LockstepClient c2(2u, Pe32LockstepTransport::TcpIp, {});
    c1.primeInitialLookahead();
    c2.primeInitialLookahead();
    for (int step = 0; step < 250; ++step) {
        const std::uint32_t frame = rng.coin() ? static_cast<std::uint32_t>(step) : pickU32(rng);
        Pe32LockstepEvent ev;
        ev.opcode = static_cast<std::uint8_t>(rng.range(32u));
        ev.peerSlot = static_cast<std::uint8_t>(rng.range(10u));
        ev.arg0 = pickU32(rng);
        ev.arg1 = pickI32(rng);
        ev.arg2 = pickI32(rng);
        ev.arg3 = pickI32(rng);
        (void)c1.queueLocalEvent(ev);
        auto pkt = c1.buildClientFramePacket(frame, pickU32(rng));
        if (rng.coin())
            pkt.opcode = static_cast<std::uint8_t>(rng.range(32u));
        std::vector<Pe32LockstepPacket> bcasts;
        (void)host.ingestClientPacket(pkt, bcasts);
        for (const auto& b : bcasts) {
            (void)c1.ingestHostPacket(b);
            (void)c2.ingestHostPacket(b);
        }
        (void)c1.pollResendRequest(frame, pickU32(rng));
        (void)c2.pollResendRequest(frame, pickU32(rng));
        (void)c1.executeFrame(frame);
        (void)c2.executeFrame(frame);
        if (step % 50 == 49)
            (void)host.removePeer(static_cast<std::uint8_t>(rng.range(10u)));
    }
}

// ===========================================================================
// 2. PE32 LOS, Ballistics, Kinematics/Pushback, Blast Wave & Terrain Intel
// ===========================================================================
void fuzzLosBallisticsKinematicsBlastTerrain(Rng& rng) {
    using namespace mnm::game;

    auto solidProbe = [](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                         std::int32_t vx, std::int32_t vy, std::int32_t vz) -> bool {
        return (((tx ^ ty ^ tz ^ vx ^ vy ^ vz) & 7) == 0);
    };
    auto mistProbe = [](std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
        return (((tx + ty + tz) & 3) == 0);
    };
    auto subSolidProbe = [](std::int32_t sx, std::int32_t sy, std::int32_t sz) -> bool {
        return (((sx >> 3) + (sy >> 3) + (sz >> 2)) & 3) == 0;
    };

    // Hitboxes & LOS / Linear / Vertical / Sky-Drop sweeps.
    for (int iter = 0; iter < 300; ++iter) {
        const auto hb = Pe32CreatureHitbox::init(pickI32(rng), rng.coin());
        (void)hb.contains(pickI32(rng), pickI32(rng), pickI32(rng));

        const std::int32_t mw = rng.coin() ? rng.srange(-2, 32) : pickI32(rng);
        const std::int32_t mh = rng.coin() ? rng.srange(-2, 32) : pickI32(rng);

        (void)pe32TraceLineOfSightQuarterSub(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            rng.coin() ? rng.srange(-10, 256) : pickI32(rng),
            mw, mh, solidProbe, mistProbe, rng.coin(), pickI32(rng));

        std::array<Pe32ProjectileTarget, 2> targets{{
            {1, static_cast<std::int32_t>(rng.range(30u)), {pickI32(rng), pickI32(rng), pickI32(rng)}, hb},
            {2, 27, {64, 64, 32}, Pe32CreatureHitbox::init(2, true)},
        }};
        (void)pe32SweepLinearProjectileSegment(
            {rng.srange(-128, 512), rng.srange(-128, 512), rng.srange(-32, 128)},
            {rng.srange(-128, 512), rng.srange(-128, 512), rng.srange(-32, 128)},
            rng.srange(-4, 64), rng.srange(-1, 105), rng.srange(-1, 3),
            rng.srange(-10, 512), rng.srange(-10, 512),
            rng.srange(-2, 32), rng.srange(-2, 32), rng.srange(-2, 16),
            solidProbe, targets.data(), targets.size(), rng.coin() ? 35 : 0);

        auto vdCell = [](std::int32_t tx, std::int32_t ty, std::int32_t tz) {
            Pe32VerticalDropCellInfo info;
            info.tileId = static_cast<std::uint16_t>((tx + ty + tz) & 3);
            info.occupant = ((tx + ty) & 1) ? 1u : 0xffffu;
            info.flags0b = ((tz & 1) ? 0x40u : 0u);
            return info;
        };
        (void)pe32StepVerticalDrop(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            rng.srange(-4, 48), rng.srange(-1, 4), rng.srange(-1, 2),
            rng.srange(-2, 32), rng.srange(-2, 32), rng.srange(-2, 16),
            vdCell, solidProbe, targets.data(), targets.size());

        auto sdCell = [](std::int32_t tx, std::int32_t ty, std::int32_t tz) {
            return Pe32SkyDropCellInfo{static_cast<std::uint16_t>((tx + ty + tz) & 3),
                                       static_cast<std::uint16_t>((tx & 1) ? 1u : 0xffffu)};
        };
        auto sdVox = [](std::uint16_t tid, std::int32_t, std::int32_t, std::int32_t vz) {
            return tid != 0 && vz == 0;
        };
        auto sdLookup = [&](std::int32_t slot) -> std::optional<Pe32ProjectileTarget> {
            if (slot == 1)
                return targets[0];
            return std::nullopt;
        };
        (void)pe32TraceSkyDropImpact(
            {rng.srange(-64, 512), rng.srange(-64, 512), rng.srange(-16, 256)},
            rng.srange(-1, 2), rng.srange(-2, 32), rng.srange(-2, 32), rng.srange(-2, 16),
            sdCell, sdVox, sdLookup);
    }

    // Ballistic solver & moving-caster lead.
    for (int iter = 0; iter < 300; ++iter) {
        Pe32MovingCasterLeadInput lead;
        lead.casterAction = rng.coin() ? 2 : rng.srange(-1, 5);
        lead.motionSpeed = pickI32(rng);
        lead.casterTile = {pickI32(rng), pickI32(rng), pickI32(rng)};
        lead.nextWaypoint = {pickI32(rng), pickI32(rng), pickI32(rng)};
        lead.mapWidthTiles = rng.coin() ? rng.srange(-2, 64) : pickI32(rng);
        lead.mapHeightTiles = rng.coin() ? rng.srange(-2, 64) : pickI32(rng);
        float vx = pickFloat(rng), vy = pickFloat(rng), vz = pickFloat(rng);
        (void)pe32ApplyMovingCasterVelocityLead(vx, vy, vz, lead);

        (void)pe32SolveBallisticThrowVelocity(
            {rng.srange(-64, 512), rng.srange(-64, 512), rng.srange(-16, 128)},
            {rng.srange(-64, 512), rng.srange(-64, 512), rng.srange(-16, 128)},
            rng.coin() ? rng.srange(-10, 64) : pickI32(rng),
            rng.srange(-2, 32), rng.srange(-2, 32), rng.srange(-2, 16),
            solidProbe, rng.coin(), pickFloat(rng), rng.coin() ? &lead : nullptr);

        (void)pe32EvalBallisticArcStep(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            pickFloat(rng), pickFloat(rng), pickFloat(rng),
            pickI32(rng), pickI32(rng), pickFloat(rng), pickFloat(rng));

        Pe32CoordRangedFireInput crf;
        crf.shooterFinePos = {rng.srange(-64, 512), rng.srange(-64, 512), rng.srange(-16, 128)};
        crf.targetFinePos = {rng.srange(-64, 512), rng.srange(-64, 512), rng.srange(-16, 128)};
        crf.shooterAimXY = pickI32(rng);
        crf.shooterAimZ = pickI32(rng);
        crf.muzzleOffset = {rng.srange(-32, 32), rng.srange(-32, 32), rng.srange(-32, 32)};
        crf.rangeFine = rng.srange(-10, 512);
        crf.rangedSpellId = static_cast<std::uint32_t>(rng.srange(90, 104));
        crf.projectileSpeed = rng.srange(-10, 64);
        crf.mapWidthTiles = rng.srange(-2, 32);
        crf.mapHeightTiles = rng.srange(-2, 32);
        crf.mapDepthTiles = rng.srange(-2, 16);
        (void)pe32CanCreatureFireAtPoint(crf, solidProbe);

        std::vector<Pe32BallisticApexCandidate> cands;
        for (int k = 0; k < 4; ++k)
            cands.push_back({rng.coin(), pickFloat(rng), pickFloat(rng), pickFloat(rng), pickFloat(rng)});
        Pe32MovingCasterMotion mcm;
        mcm.casterSlot = pickI32(rng);
        mcm.casterAction = rng.coin() ? 2u : pickU32(rng);
        mcm.casterCell = {pickI32(rng), pickI32(rng), pickI32(rng)};
        mcm.waypointCell = {pickI32(rng), pickI32(rng), pickI32(rng)};
        mcm.moveSpeed = pickU32(rng);
        mcm.mapWidthTiles = pickI32(rng);
        mcm.mapHeightTiles = pickI32(rng);
        (void)pe32SolveBallisticThrowVelocity(cands, mcm);
    }

    // Kinematics, kiting, cone pushback, ricochet.
    for (int iter = 0; iter < 300; ++iter) {
        (void)pe32EvaluateSplashKnockback(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng));
        (void)pe32CreatureDistance3D(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            pickI32(rng), pickI32(rng));
        (void)pe32DirectionFromDelta(pickI32(rng), pickI32(rng));
        (void)pe32RangedKiteStepScore(pickI32(rng), pickI32(rng),
                                      kPe32RetreatOffsets27[rng.range(kPe32RetreatOffsets27.size())]);

        Pe32RangedKiteInput ki;
        ki.selfTile = {rng.srange(-4, 20), rng.srange(-4, 20), rng.srange(-2, 8)};
        ki.targetTile = {rng.srange(-4, 20), rng.srange(-4, 20), rng.srange(-2, 8)};
        ki.mapWidthTiles = rng.srange(-2, 24);
        ki.mapHeightTiles = rng.srange(-2, 24);
        ki.mapDepthTiles = rng.srange(-2, 12);
        ki.fireRangeTiles = rng.srange(-2, 20);
        std::array<Pe32IntVec3, 2> hostiles{{{rng.srange(0, 16), rng.srange(0, 16), 2}, {4, 4, 2}}};
        (void)pe32SelectRangedKiteStep(
            ki, hostiles.data(), hostiles.size(),
            [](Pe32IntVec3) { return true; },
            [](Pe32IntVec3, Pe32IntVec3, std::uint32_t, bool) { return true; });

        auto cpi = pe32MakeTornadoPushbackInput(
            {rng.srange(-4, 20), rng.srange(-4, 20), rng.srange(-2, 8)},
            {rng.srange(-4, 20), rng.srange(-4, 20), rng.srange(-2, 8)},
            rng.srange(-1, 3), rng.srange(-1, 3),
            rng.srange(-2, 24), rng.srange(-2, 24), rng.srange(-2, 12), rng.srange(-2, 4));
        (void)pe32FindConePushbackTile(
            cpi,
            [](std::int32_t x, std::int32_t y, std::int32_t z) { return ((x ^ y ^ z) & 7) == 0; },
            [](Pe32IntVec3) { return true; });

        (void)pe32ReflectVelocityOnVoxels(
            {rng.srange(-32, 256), rng.srange(-32, 256), rng.srange(-16, 128)},
            pickFloat(rng), pickFloat(rng), pickFloat(rng), pickFloat(rng),
            rng.srange(-2, 24), rng.srange(-2, 24), rng.srange(-2, 12),
            subSolidProbe, rng.srange(-16, 16));

        (void)pe32ComputeRicochetTrajectory(
            {rng.srange(-32, 256), rng.srange(-32, 256), rng.srange(-16, 128)},
            {rng.srange(-32, 256), rng.srange(-32, 256), rng.srange(-16, 128)},
            {rng.srange(-32, 256), rng.srange(-32, 256), rng.srange(-16, 128)},
            {rng.srange(-32, 256), rng.srange(-32, 256), rng.srange(-16, 128)},
            rng.srange(-2, 24), rng.srange(-2, 24), rng.srange(-2, 12),
            subSolidProbe, pickFloat(rng), rng.srange(-16, 16));
    }

    // Blast wave propagation & morphing.
    {
        std::array<std::byte, 32> mask{};
        for (auto& b : mask)
            b = static_cast<std::byte>(rng.next32());
        (void)pe32ComputeBlastTerrainAtten(mask.data());
        (void)pe32ComputeBlastTerrainAtten(nullptr);

        std::array<std::uint8_t, 356> rawTtd{};
        for (auto& b : rawTtd)
            b = static_cast<std::uint8_t>(rng.next32());
        (void)pe32DecodeBlastTerrainRecord(rawTtd.data());
        (void)pe32DecodeBlastTerrainRecord(nullptr);

        std::vector<Pe32BlastTerrainRecord> terrain(4u);
        terrain[1] = {16, 20u, 0u, 1u, 0x08u};
        terrain[2] = {16, 0xffu, 0u, 0xffu, 0x00u};
        terrain[3] = {8, 10u, 1u, 1u, 0x08u};

        for (int iter = 0; iter < 40; ++iter) {
            const std::int32_t mw = rng.srange(-1, 16);
            const std::int32_t mh = rng.srange(-1, 16);
            const std::int32_t md = rng.srange(-1, 8);
            auto qCell = [](std::int32_t x, std::int32_t y, std::int32_t z) {
                Pe32BlastCellInfo ci;
                ci.blockedFlag0x40 = ((x + y + z) & 7) == 0;
                ci.atten = {(x & 3) * 25, (y & 3) * 25, (z & 3) * 25};
                ci.blastResistance = ((x ^ y) & 1) ? 20u : 0xffu;
                return ci;
            };
            (void)pe32BlastAttenuateAxis(rng.srange(-1, 4), pickI32(rng), {pickI32(rng), pickI32(rng), pickI32(rng)},
                                         pickU32(rng), rng.coin());
            auto grid = pe32PropagateBlastWave(
                {rng.srange(-4, 16), rng.srange(-4, 16), rng.srange(-2, 8)},
                rng.coin() ? rng.srange(-10, 200) : pickI32(rng),
                rng.coin() ? rng.srange(-5, 30) : pickI32(rng),
                rng.coin(), mw, mh, md, qCell);
            std::vector<Pe32BlastMorphCellState> cells(static_cast<std::size_t>(std::max(1, mw) * std::max(1, mh) * std::max(1, md)));
            for (std::size_t i = 0; i < cells.size(); ++i)
                cells[i].kind = static_cast<std::uint16_t>(i % 4u);
            auto getC = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> Pe32BlastMorphCellState {
                if (mw <= 0 || mh <= 0 || md <= 0 || x < 0 || x >= mw || y < 0 || y >= mh || z < 0 || z >= md)
                    return {};
                return cells[static_cast<std::size_t>((z * mh + y) * mw + x)];
            };
            auto setC = [&](std::int32_t x, std::int32_t y, std::int32_t z, const Pe32BlastMorphCellState& s) {
                if (mw <= 0 || mh <= 0 || md <= 0 || x < 0 || x >= mw || y < 0 || y >= mh || z < 0 || z >= md)
                    return;
                cells[static_cast<std::size_t>((z * mh + y) * mw + x)] = s;
            };
            (void)pe32ApplyBlastWave(grid, rng.coin() ? Pe32BlastWaveMode::explosive : Pe32BlastWaveMode::fireWave,
                                     pickI32(rng), mw, mh, md, terrain, getC, setC);
        }
    }

    // Terrain placement intel.
    for (int iter = 0; iter < 200; ++iter) {
        (void)pe32SpreadGroupDestination(
            {pickI32(rng), pickI32(rng), pickI32(rng)}, pickI32(rng), rng.coin(),
            rng.srange(-2, 32), rng.srange(-2, 32), rng.srange(-2, 16),
            [](Pe32IntVec3) { return true; },
            [](Pe32IntVec3) { return true; },
            [](Pe32IntVec3, Pe32IntVec3) { return true; });

        Pe32FallShatterInput fsi;
        fsi.species = pickI32(rng);
        fsi.mode = rng.srange(-1, 4);
        fsi.startZ = pickI32(rng);
        fsi.landZ = pickI32(rng);
        fsi.waterline = pickI32(rng);
        fsi.softGround = rng.coin();
        (void)pe32EvaluateFallShatter(fsi, [&rng]() { return rng.next32(); }, pickI32(rng), pickI32(rng));

        (void)pe32EvaluateGooeyBlobStrike(static_cast<std::uint16_t>(rng.next32()), rng.coin(),
                                          pickI32(rng), pickI32(rng), [&rng]() { return rng.next32(); });

        Pe32CorpseRelocateOldCellInput cri;
        cri.kind = static_cast<std::uint16_t>(rng.next32());
        cri.links = static_cast<std::uint16_t>(rng.next32());
        cri.flags = static_cast<std::uint16_t>(rng.next32());
        cri.actorsAtOldCell = pickU32(rng);
        cri.mistAllowsOpenBit = rng.coin();
        (void)pe32RelocateDeadOldCellFlags(cri);
        (void)pe32RelocateDeadNewCellFlags(static_cast<std::uint16_t>(rng.next32()),
                                           static_cast<std::uint16_t>(rng.next32()));

        (void)pe32CheckBresenhamPath3D(
            {rng.srange(-16, 32), rng.srange(-16, 32), rng.srange(-4, 16)},
            {rng.srange(-16, 32), rng.srange(-16, 32), rng.srange(-4, 16)},
            rng.srange(-2, 32), rng.srange(-2, 32),
            [](Pe32IntVec3, Pe32IntVec3) { return true; });

        std::vector<Pe32PoPSpawnSlot> pops(rng.range(6u));
        for (auto& p : pops)
            p = {pickI32(rng), pickI32(rng), pickI32(rng), rng.coin()};
        (void)pe32AllocateRandomUnusedPoP(pops, rng.srange(-2, 32), rng.srange(-2, 32),
                                          rng.coin(), [&rng]() { return rng.next32(); });

        (void)pe32IsFootprintBlocked(
            {rng.srange(-4, 20), rng.srange(-4, 20), rng.srange(-2, 8)},
            rng.srange(-2, 4), rng.srange(-2, 4), pickI32(rng),
            rng.srange(-2, 20), rng.srange(-2, 20), rng.srange(-2, 12),
            [](std::int32_t, std::int32_t, std::int32_t) { return Pe32FootprintCellState{}; });
    }
}

// ===========================================================================
// 3. PE32 Spell Handlers (Hazards, Mechanics, Effects, Parity)
// ===========================================================================
void fuzzSpellHandlers(Rng& rng) {
    using namespace mnm::game;

    for (int iter = 0; iter < 300; ++iter) {
        const Pe32TileCoord3 dims{rng.srange(-2, 32), rng.srange(-2, 32), rng.srange(-2, 16)};
        const Pe32TileCoord3 origin{pickI32(rng), pickI32(rng), pickI32(rng)};
        const Pe32TileCoord3 other{pickI32(rng), pickI32(rng), pickI32(rng)};

        (void)pe32EvaluateFireSpread(
            origin, dims, rng.next32(), rng.next32(),
            [](std::int32_t, std::int32_t, std::int32_t) {
                return Pe32FireSpreadCellInfo{1u, 0u, 80u};
            });

        (void)pe32EvaluateGooeyBlob2x2Wrap(
            origin, pickU32(rng), pickU32(rng), pickI32(rng), pickI32(rng),
            dims, rng.coin(), rng.coin(), other);

        (void)pe32EvaluateGooeyBlobSpread(
            origin, dims, pickU32(rng), pickI32(rng), pickU32(rng), rng.next32(),
            [](std::int32_t, std::int32_t, std::int32_t) {
                return Pe32GooeyBlobSpreadCellInfo{1u, 0x08u, 0x10};
            },
            rng.coin());

        (void)pe32ComputeGraveyardColumnSink(
            rng.srange(-4, 16), rng.srange(-2, 16), 466u,
            [](std::int32_t z) { return (z & 1) == 0; });

        Pe32GraveyardCollapseStepState gstate;
        for (int s = 0; s < 5; ++s) {
            (void)pe32StepGraveyardColumnCollapse(
                gstate, rng.srange(-4, 16), rng.srange(-2, 16), 466u,
                [](std::int32_t z) { return z >= 0 && z < 8; },
                [](std::int32_t z) { return static_cast<std::uint16_t>(z & 7); });
        }

        (void)pe32SnapToNearestValidGroundCell25(
            origin, dims,
            [](std::int32_t, std::int32_t, std::int32_t) {
                return Pe32GroundSnapCellInfo{1u, 0xffffu, 0xffffu, 0x08u, 0x10};
            },
            rng.coin());

        (void)pe32JudgementBoltOriginSubcell(pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng));

        (void)pe32Direction8FromDelta(pickI32(rng), pickI32(rng));
        const auto scs = pe32ComputeSlothConeSetup(origin, other, dims, rng.coin());
        (void)pe32EvaluateSlothConeTarget(scs.origin, scs.forwardDir, origin, dims,
                                          pickI32(rng), pickI32(rng), rng.coin());

        (void)pe32ValidateAndDropFirePlacement(
            {rng.srange(-4, 32), rng.srange(-4, 32), rng.srange(-4, 16)}, dims, pickI32(rng),
            [](std::int32_t, std::int32_t, std::int32_t z) {
                return Pe32FirePlacementCellInfo{static_cast<std::uint16_t>(z == 0 ? 1u : 0u), 0u, 50u, 0u};
            });

        (void)pe32SpreadTangleVineDir(
            origin, pickU32(rng), dims,
            [](std::int32_t, std::int32_t, std::int32_t) {
                return Pe32GooeyBlobSpreadCellInfo{1u, 0x08u, 0x10};
            },
            rng.coin());

        (void)pe32ScoreScythianBowCandidate(pickI32(rng), pickI32(rng), pickI32(rng), rng.next32());

        (void)pe32DropEffectToGroundSurface(
            {rng.srange(-4, 32), rng.srange(-4, 32), rng.srange(-4, 16)}, dims,
            [](std::int32_t, std::int32_t, std::int32_t z) {
                return Pe32GroundDropCellInfo{static_cast<std::uint16_t>(z <= 2 ? 1u : 0u), z == 2 ? 8 : 16};
            });

        (void)pe32TornadoVortexOctagonalDistance(origin, other, dims, rng.coin());
        (void)pe32ConvertWorldObjectToFallingEffect3D(
            {origin, pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng)}, rng.coin());

        std::vector<Pe32VerticalSwayChild> swayChildren{
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
        };
        (void)pe32StepVerticalMultiTileSway(pickI32(rng), pickI32(rng), pickI32(rng), swayChildren);

        Pe32BlastTriggerState bts{rng.coin(), origin, pickI32(rng)};
        (void)pe32TickBlastCountdown(bts);

        (void)pe32EvaluateTotemOfLifePoisonCure(rng.coin(), rng.next32(), pickI32(rng), pickI32(rng));
        (void)pe32Blast3DNeighborhoodCells(origin, dims, rng.coin());
        (void)pe32EvaluateExplosion45GooeyBlobDrain(static_cast<std::uint16_t>(rng.next32()),
                                                    pickU32(rng), pickI32(rng), pickI32(rng));
        (void)pe32EvaluateExplosion45Tick(
            static_cast<Pe32Explosion45Mode>(rng.range(3u)),
            origin, dims, static_cast<std::uint16_t>(rng.next32()),
            static_cast<std::uint16_t>(rng.next32()), pickU32(rng), pickI32(rng),
            pickI32(rng), pickI32(rng),
            [](Pe32TileCoord3 c) {
                return Pe32Explosion45CellOccupant{true, 1u, c, 2u};
            },
            rng.coin());

        (void)pe32EvaluateFallingEffectWaterlineAndLanding(
            rng.coin(), rng.coin(), pickU32(rng), pickI32(rng), pickU32(rng), pickI32(rng), pickU32(rng));
        (void)pe32EvaluateEffect64CastFailure(
            rng.coin(), rng.coin(), rng.coin(), pickU32(rng), pickI32(rng), pickI32(rng));
        (void)pe32ValidateTotemPlacement(
            pickU32(rng), rng.srange(-4, 16), rng.srange(-2, 16), rng.coin(),
            static_cast<std::uint16_t>(rng.next32()), static_cast<std::uint16_t>(rng.next32()),
            [](std::int32_t) { return true; });
        (void)pe32StepTotemWarmupSlice(pickU32(rng), pickI32(rng), rng.coin(), rng.coin(), rng.coin());
    }
}

// ===========================================================================
// 4. PE32 Doors/Traps & AI Utility / Tactical / Spell AI / Spatial
// ===========================================================================
void fuzzDoorsTrapsAndAi(Rng& rng) {
    using namespace mnm::game;

    const auto aiTable = pe32CanonicalAiSlotTable();

    for (int iter = 0; iter < 300; ++iter) {
        (void)pe32DoorClampCount(pickI32(rng));
        (void)pe32DoorClampHeight(pickI32(rng));
        (void)pe32DoorClampU16Cap(pickI32(rng));
        (void)pe32DoorSpanMultiplier(pickI32(rng), pickI32(rng), pickI32(rng));
        (void)pe32DoorClearSliceCount(pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng));
        std::vector<Pe32DoorInventorySlot> inv{{51, true, pickI32(rng)}, {16, true, pickI32(rng)}};
        (void)pe32DoorCanOpenTile(static_cast<std::uint16_t>(rng.next32()), pickI32(rng), inv, rng.coin());
        (void)pe32TrapPromotionXpGrants(pickI32(rng), pickI32(rng),
                                        static_cast<Pe32TrapPromotion>(rng.range(3u)),
                                        pickI32(rng), pickI32(rng));

        // AI Utility & Fusion
        (void)pe32AiNormalizeFactor(pickI32(rng), pickFloat(rng), pickFloat(rng), rng.coin());
        (void)pe32AiNormalizeContinuous(pickDouble(rng), pickDouble(rng), pickDouble(rng), rng.coin());
        (void)pe32AiScaleOddsTanh(pickDouble(rng), pickDouble(rng));
        (void)pe32AiBayesPriorTransform(pickDouble(rng), pickDouble(rng));
        (void)pe32AiApplyPersonalityBias(pickDouble(rng), pickI32(rng));

        Pe32AiSpellCastInput sci;
        sci.manaFp8 = pickI32(rng);
        sci.castRange = pickI32(rng);
        sci.spellManaCost = pickI32(rng);
        sci.castCount = pickI32(rng);
        sci.spellPriorP = pickDouble(rng);
        sci.rngRaw = pickU32(rng);
        sci.initialTotalWeight = pickDouble(rng);
        sci.initialScore = pickDouble(rng);
        sci.applyJitter = rng.coin();
        (void)pe32AiScoreSpellCast(sci, aiTable);

        auto makeMetrics = [&]() {
            Pe32AiCreatureMetrics m;
            m.species = static_cast<std::uint32_t>(rng.range(30u));
            m.health = pickI32(rng);
            m.maxSpeed = pickI32(rng);
            m.magicResist = pickI32(rng);
            m.intelligence = pickI32(rng);
            m.bravery = pickI32(rng);
            m.isUndead = rng.coin();
            m.canFly = rng.coin();
            m.isWizard = rng.coin();
            m.stunnedOrBlocked = rng.coin();
            m.isIllusion = rng.coin();
            m.ironSkin = rng.coin();
            m.bloodlust = rng.coin();
            m.hasted = rng.coin();
            m.slowed = rng.coin();
            m.giantPct = pickI32(rng);
            m.rank = rng.srange(-1, 4);
            for (auto& h : m.hthRow)
                h = rng.srange(-50, 200);
            for (auto& l : m.lrcRow)
                l = rng.srange(-50, 200);
            return m;
        };

        Pe32AiCreatureMetrics cm = makeMetrics();
        Pe32AiStrengthModifiers sm{pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng)};
        (void)pe32AiEffectiveSpeed(cm);
        (void)pe32AiSpecificHthVs(cm, static_cast<std::uint32_t>(rng.range(32u)), rng.coin(), rng.coin(), sm);
        (void)pe32AiSpecificLrcVs(cm, static_cast<std::uint32_t>(rng.range(32u)), rng.coin(), rng.coin(), sm);
        (void)pe32AiGeneralHthStrength(cm, pickU32(rng), rng.coin(), sm);
        (void)pe32AiGeneralLrcStrength(cm, pickU32(rng), rng.coin(), sm);

        std::vector<Pe32AiCreatureMetrics> allies{cm};
        std::vector<Pe32AiCreatureMetrics> enemies{makeMetrics()};
        (void)pe32AiComputeSummonBaseScore(allies, enemies, pickU32(rng), aiTable, sm);

        Pe32AiCreatureProfileInput cpi;
        cpi.candidate = cm;
        cpi.friendlyGroup = allies;
        cpi.enemyGroup = enemies;
        cpi.threatGroup = enemies;
        cpi.casterDanger = pickI32(rng);
        cpi.baseScore = pickDouble(rng);
        cpi.undeadSpeciesMask = pickU32(rng);
        cpi.mods = sm;
        (void)pe32AiScoreCreatureProfile(cpi, aiTable);

        // Offense / Area / Totem / Sacrifice / Illusion scorers
        Pe32AiBoltInput bi;
        bi.caster = cm;
        bi.target = enemies[0];
        bi.baseDamage = pickI32(rng);
        bi.netDamage = pickI32(rng);
        bi.wizardHits = pickI32(rng);
        bi.affordableHits = pickI32(rng);
        bi.protectionPct = pickI32(rng);
        bi.targetProtected = rng.coin();
        bi.targetPetrified = rng.coin();
        bi.petrifiedThreshold = pickI32(rng);
        bi.contextAllies = allies;
        bi.contextEnemies = enemies;
        (void)pe32AiScoreFireball(bi, aiTable);
        (void)pe32AiScoreChainLightning(bi, aiTable);
        (void)pe32AiScoreLightning(bi, aiTable);
        (void)pe32AiScoreMagicSphere(bi, aiTable);

        Pe32AiAreaSpellInput asi;
        asi.caster = cm;
        asi.primaryTarget = enemies[0];
        asi.netImpact = pickI32(rng);
        asi.wizardHits = pickI32(rng);
        asi.distance = pickI32(rng);
        asi.maxMana = pickI32(rng);
        asi.affectedAllies = allies;
        asi.affectedEnemies = enemies;
        asi.contextAllies = allies;
        asi.contextEnemies = enemies;
        (void)pe32AiScoreFire(asi, aiTable);
        (void)pe32AiScoreSuperFireball(asi, aiTable);
        (void)pe32AiScoreBombardment(rng.coin(), asi, aiTable);
        (void)pe32AiScorePestilence(asi, aiTable);
        (void)pe32AiScoreJudgement(asi, aiTable);
        (void)pe32AiScoreTerrainSpell(rng.coin(), asi, aiTable);
        (void)pe32AiScoreMagicMist(asi, aiTable);
        (void)pe32AiScoreTerror(asi, aiTable);
        (void)pe32AiScoreSloth(asi, aiTable);
        (void)pe32AiScoreTornado(asi, aiTable);
        (void)pe32AiScoreEntangling(asi, aiTable);

        Pe32AiTotemInput ti;
        const Pe32AiTotemSpellKind tkinds[] = {
            Pe32AiTotemSpellKind::totemOfLife, Pe32AiTotemSpellKind::guardian,
            Pe32AiTotemSpellKind::totemOfFear, Pe32AiTotemSpellKind::lorelei};
        ti.kind = tkinds[rng.range(4u)];
        ti.casterDanger = pickI32(rng);
        ti.totemHealingBenefit = pickI32(rng);
        ti.maxMana = pickI32(rng);
        ti.affectedAllies = allies;
        ti.affectedEnemies = enemies;
        (void)pe32AiScoreTotemEffect(ti, aiTable);

        Pe32AiLucifersFarewellInput lfi;
        lfi.target = cm;
        lfi.baseDamage = pickI32(rng);
        lfi.healthScale = pickI32(rng);
        lfi.ironSkinPct = pickI32(rng);
        lfi.collateralEnemies = enemies;
        lfi.collateralAllies = allies;
        (void)pe32AiScoreLucifersFarewell(lfi, aiTable);

        Pe32AiUnsummonInput ui;
        ui.maxMana = pickI32(rng);
        ui.casterDanger = pickI32(rng);
        ui.targetDistance = pickI32(rng);
        ui.ownedGroup = allies;
        ui.enemyGroup = enemies;
        (void)pe32AiScoreUnsummon(ui, aiTable);

        Pe32AiIllusionInput ii;
        ii.creatureProfileScore = pickDouble(rng);
        ii.disenchantHostileCount = pickI32(rng);
        ii.ownedGroup = allies;
        ii.enemyGroup = enemies;
        (void)pe32AiScoreIllusion(ii, aiTable);

        // Tactical & Spatial
        Pe32AiKind7Input k7;
        k7.members.push_back({1u, 1u, rng.coin(), rng.coin(), rng.coin(), rng.coin(), rng.coin(),
                              rng.coin(), rng.coin(), pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng)});
        k7.enemies.push_back({2u, 2u, rng.coin(), rng.coin(), pickI32(rng), pickI32(rng),
                              rng.coin(), rng.coin(), rng.coin()});
        k7.targetCenterX = pickI32(rng);
        k7.targetCenterY = pickI32(rng);
        k7.targetCenterZ = pickI32(rng);
        k7.wizardInDanger = rng.coin();
        (void)pe32AiExecuteKind7CautiousAttack(k7);

        std::vector<Pe32AiClusterUnit> cunits{
            {1u, pickI32(rng), pickI32(rng), pickI32(rng), rng.coin(), pickI32(rng), -1},
            {2u, pickI32(rng), pickI32(rng), pickI32(rng), rng.coin(), pickI32(rng), -1},
        };
        (void)pe32AiClusterOwnerUnits(cunits, {}, rng.srange(-2, 32), rng.srange(-2, 32));

        (void)pe32AiWithinTileDistance3D(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            pickI32(rng), rng.srange(-2, 64), rng.srange(-2, 64), rng.coin());

        Pe32AiManaReserveInput mri;
        mri.manaFp8 = pickI32(rng);
        mri.manaSpritesReserve = pickI32(rng);
        mri.maximumMana = pickI32(rng);
        mri.activeProducers = pickI32(rng);
        mri.producerRate = pickI32(rng);
        mri.pressured = rng.coin();
        mri.summonCount = pickI32(rng);
        mri.summonLimit = pickI32(rng);
        mri.dangerTotal = pickI32(rng);
        mri.deductionTotal = pickI32(rng);
        (void)pe32AiScoreManaReserve(mri);

        (void)pe32AiFindTotemHazardCell(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            pickU32(rng), {rng.srange(-2, 32), rng.srange(-2, 32), rng.srange(-2, 16)}, rng.coin(),
            [](std::int32_t, std::int32_t, std::int32_t) {
                return Pe32AiTotemCellInfo{1u, 0xffffu, 0xffffu, 0x08u, 0x10};
            });

        if (iter < 60) {
            Pe32AiStandSearchInput ssi;
            ssi.start = {rng.srange(0, 12), rng.srange(0, 12), 2};
            ssi.mapWidth = rng.srange(-2, 16);
            ssi.mapHeight = rng.srange(-2, 16);
            ssi.mapDepth = rng.srange(-2, 8);
            ssi.maxExpansions = rng.srange(-2, 16);
            ssi.maxRadiusTiles = rng.srange(-2, 6);
            ssi.motionSpeed = pickI32(rng);
            ssi.wrapXY = rng.coin();
            (void)pe32AiFindSpellCastStand(
                ssi,
                [](Pe32AiGridCell c) { return ((c.x + c.y) & 3) == 0; },
                [](Pe32AiGridCell from, std::vector<Pe32AiStandNeighbor>& out) {
                    out.push_back({{from.x + 1, from.y, from.z}, 10});
                    out.push_back({{from.x, from.y + 1, from.z}, 10});
                },
                [&rng]() { return rng.next32(); });
        }
    }
}

// ===========================================================================
// 5. EVT VM, Creature Status FSM, Iso/Drowning/Speech, Combat/Mana, Scheduler, WorldTick
// ===========================================================================
void fuzzEvtStatusIsoCombatSchedulerTick(Rng& rng) {
    using namespace mnm::game;
    using namespace mnm::game::simulation;

    for (int iter = 0; iter < 300; ++iter) {
        // EVT VM
        std::array<std::uint8_t, kPe32EvtFlagArraySize> flags{};
        (void)pe32EvtFlagGatesAllow(flags, pickI32(rng), pickI32(rng));
        (void)pe32EvtExecuteFlagAction(flags, pickI32(rng), pickI32(rng));
        (void)pe32EvtCompleteEventTransition(pickI32(rng), pickI32(rng), pickI32(rng));
        (void)pe32EvtFindLocationCenter(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            pickI32(rng), pickI32(rng));
        (void)pe32EvtEvaluateHermesDeparture(
            "Hermes", rng.coin(), pickI32(rng), pickI32(rng), pickI32(rng),
            {pickI32(rng), pickI32(rng), rng.coin(), pickI32(rng)}, {});

        // Creature Status FSM
        Pe32CreatureStatusState st;
        st.invisTicks = pickI32(rng);
        st.ironSkinTicks = pickI32(rng);
        st.bloodLustTicks = pickI32(rng);
        st.popManaActive = rng.coin();
        st.popNextTick = pickU32(rng);
        st.ownerWizardManaFp8 = pickI32(rng);
        st.ownerManaSpriteChargeTotal = pickI32(rng);
        st.pestilenceActive = rng.coin();
        st.pestilenceNextTick = pickU32(rng);
        st.illusionLifespan = pickI32(rng);
        st.burnTicks = pickI32(rng);
        st.burnSubTimer = pickI32(rng);
        st.earthbindTicks = pickI32(rng);
        st.hasteTicks = pickI32(rng);
        st.slothTicks = pickI32(rng);
        st.fearTicks = pickI32(rng);
        st.levitateTicks = pickI32(rng);
        st.petrifyTicks = pickI32(rng);
        st.lucifersFarewellActive = rng.coin();
        st.lucifersFarewellNextTick = pickU32(rng);
        st.ornithopterFuel = pickI32(rng);
        st.poisonPoints = pickI32(rng);
        st.poisonNextTick = pickU32(rng);
        st.currentMagicResist = pickI32(rng);
        st.mrNextTick = pickU32(rng);
        Pe32CreatureSpeciesTraits tr;
        tr.speciesId = pickI32(rng);
        tr.tileSizeXY = rng.srange(-1, 3);
        tr.magicResist = pickI32(rng);
        tr.immuneSystem = pickI32(rng);
        tr.intelligence = pickI32(rng);
        tr.burnDamage = pickI32(rng);
        Pe32StatusTickConfig scfg;
        scfg.manaGenDelay = pickI32(rng);
        scfg.manaPerPulse = pickI32(rng);
        scfg.poisonDelay = pickI32(rng);
        scfg.mrRecoveryDelay = pickI32(rng);
        scfg.spell65Strength = pickI32(rng);
        scfg.spell65Damage = pickI32(rng);
        std::vector<Pe32PestilenceNeighbor> pn{{rng.coin(), rng.srange(-10, 110), pickI32(rng)}};
        (void)StepPe32CreatureStatusTick(st, tr, scfg, pickU32(rng), pickI32(rng), pn, rng.coin(), rng.coin());

        Pe32DispatchAiOrderInput dao;
        dao.orderKind = rng.srange(-1, 6);
        dao.x = pickI32(rng);
        dao.y = pickI32(rng);
        dao.z = pickI32(rng);
        dao.mapWidth = pickI32(rng);
        dao.mapHeight = pickI32(rng);
        dao.mapDepth = pickI32(rng);
        dao.targetHealth = pickI32(rng);
        dao.playerCount = pickI32(rng);
        (void)EvaluatePe32DispatchAiOrder(dao);

        // Iso projection, drowning, speech box
        (void)pe32WrapSignedSubTile(pickI32(rng), pickI32(rng));
        Pe32IsoCamera icam;
        icam.camTileX = pickI32(rng);
        icam.camTileY = pickI32(rng);
        icam.camTileZ = pickI32(rng);
        icam.camOffX = pickI32(rng);
        icam.camOffY = pickI32(rng);
        icam.camOffZ = pickI32(rng);
        icam.viewLeft = pickI32(rng);
        icam.viewTop = pickI32(rng);
        icam.viewWidth = pickI32(rng);
        icam.viewHeight = pickI32(rng);
        icam.mapTilesW = rng.coin() ? rng.srange(-2, 128) : pickI32(rng);
        icam.mapTilesH = rng.coin() ? rng.srange(-2, 128) : pickI32(rng);
        icam.rotation = pickU32(rng);
        (void)pe32ProjectSubTile(pickI32(rng), pickI32(rng), pickI32(rng), icam);
        (void)pe32ComputeDrowningHealthDelta(pickI32(rng), pickI32(rng), pickI32(rng),
                                             rng.srange(-1, 5), rng.coin(), pickI32(rng));
        (void)pe32StepSpeechBoxSpeed(pickI32(rng), pickI32(rng), pickI32(rng), pickU32(rng));
        (void)pe32StepSpeechBoxSpeed2D(pickI32(rng), pickI32(rng), pickI32(rng),
                                       pickI32(rng), pickI32(rng), pickU32(rng));
        Pe32SpeechBoxState sbs;
        sbs.active = true;
        sbs.closing = rng.coin();
        sbs.skipScroll = rng.coin();
        sbs.targetSubX = rng.srange(-64, 512);
        sbs.targetSubY = rng.srange(-64, 512);
        sbs.curSubX = rng.srange(-64, 512);
        sbs.curSubY = rng.srange(-64, 512);
        sbs.speed = rng.srange(-10, 256);
        sbs.speedTier = static_cast<std::uint32_t>(rng.range(5u));
        (void)pe32TickSpeechBoxScrollAndDismiss(sbs, rng.srange(-2, 64), rng.srange(-2, 64));

        // Combat formulas & mana rules
        Pe32MeleeDamageInput mdi;
        mdi.baseHth = pickI32(rng);
        mdi.attackerUndead = rng.coin();
        mdi.defenderUndead = rng.coin();
        mdi.meleeBonusPct = pickI32(rng);
        mdi.berserk = rng.coin();
        mdi.heightCmp = pickI32(rng);
        mdi.facingSector = pickU32(rng);
        mdi.charging = rng.coin();
        mdi.chargeSpeed = pickI32(rng);
        mdi.targetVulnerable = rng.coin();
        mdi.attackerRank = pickU32(rng);
        mdi.attackerGiant = rng.coin();
        (void)pe32ComputeMeleeDamage(mdi, pickI32(rng));
        (void)pe32ComputeRangedDamage({pickI32(rng), rng.coin(), rng.coin(), pickU32(rng)}, pickU32(rng));
        (void)pe32EvaluateRangedIllusionDisbelief(rng.next32(), pickI32(rng), pickI32(rng), pickI32(rng));
        (void)pe32ApplyDamageMitigation(pickI32(rng), rng.coin(), pickI32(rng), rng.coin(), rng.coin());
        (void)pe32SpellResistChancePct(pickU32(rng), pickU32(rng));
        (void)pe32UnsummonManaRefundFp8(pickU32(rng), pickU32(rng), pickU32(rng), rng.coin(), pickU32(rng));
        (void)pe32CureHealHp(pickU32(rng), pickU32(rng), pickU32(rng));
        (void)pe32AddManaFp8(pickI32(rng), pickI32(rng), pickU32(rng));
        (void)pe32EstimateManaAffordFrames(pickI32(rng), pickU32(rng));
        (void)pe32UpdateWorldBalance(pickI32(rng), pickU32(rng), pickI32(rng));

        // Pathfinding scheduler & world tick
        (void)pe32CorridorOctagonalDistance(pickI32(rng), pickI32(rng), pickI32(rng),
                                            pickI32(rng), pickI32(rng), pickI32(rng));
        (void)pe32ContStepTransition(pickI32(rng), pickI32(rng), pickI32(rng), rng.coin());
        (void)pe32ClampMapWaterline(pickI32(rng), pickI32(rng));

        std::vector<Pe32TerrainMorphEntry> cat(8u);
        for (auto& e : cat)
            e = {rng.coin() ? 0xffu : 10u, static_cast<std::uint32_t>(rng.range(12u))};
        (void)pe32TerrainMorphChainHasIndestructibleOrCycle(pickU32(rng), cat);
    }

    // WizardProfile::InitDefault + PerceivedManaSnapshots
    {
        std::array<std::uint32_t, kPe32DefaultWizardSpellCount> costs{};
        for (auto& c : costs)
            c = static_cast<std::uint32_t>(rng.range(100u));
        for (int iter = 0; iter < 50; ++iter) {
            Pe32DefaultWizardProfile prof;
            (void)pe32InitDefaultWizardProfile(rng.coin() ? "Merlin" : nullptr, pickI32(rng),
                                               pickU32(rng), rng.srange(-5, 120), rng.next32(),
                                               costs, prof, canonicalPe32PersonalityDefaults(), rng.coin());
            std::array<std::int32_t, 8> perc{};
            std::array<std::int32_t, 8> maxm{};
            for (std::size_t i = 0; i < 8u; ++i) {
                perc[i] = pickI32(rng);
                maxm[i] = pickI32(rng);
            }
            std::vector<Pe32PopHolderEntry> pops{{rng.srange(-1, 9), pickI32(rng)}};
            (void)pe32UpdateWizardPerceivedManaSnapshots(0u, rng.srange(-1, 9), pops, perc, maxm);
        }
    }
}

// ===========================================================================
// 6. AI Spell Scoring, AI Tasks, Loadout/Deploy, Session & Progression Rules
// ===========================================================================
void fuzzAiTasksLoadoutProgressionAndSession(Rng& rng) {
    using namespace mnm::game;

    const auto aiTable = pe32CanonicalAiSlotTable();
    for (int iter = 0; iter < 250; ++iter) {
        auto makeMetric = [&]() {
            Pe32AiCreatureMetrics m;
            m.species = static_cast<std::uint32_t>(rng.range(30u));
            m.health = pickI32(rng);
            m.maxSpeed = pickI32(rng);
            m.magicResist = pickI32(rng);
            m.intelligence = pickI32(rng);
            m.bravery = pickI32(rng);
            m.isWizard = rng.coin();
            m.isUndead = rng.coin();
            m.canFly = rng.coin();
            m.onPowerPoint = rng.coin();
            for (auto& h : m.hthRow)
                h = rng.srange(-50, 200);
            for (auto& l : m.lrcRow)
                l = rng.srange(-50, 200);
            return m;
        };
        std::vector<Pe32AiCreatureMetrics> allies{makeMetric(), makeMetric()};
        std::vector<Pe32AiCreatureMetrics> enemies{makeMetric(), makeMetric()};

        // Spell AI scoring (Cure, Subversion, Levitate, Haste, Teleport, BloodLust)
        Pe32AiCureInput cureIn;
        cureIn.target = allies[0];
        cureIn.maxHealth = pickI32(rng);
        cureIn.healing = pickI32(rng);
        cureIn.recentDamage = pickI32(rng);
        cureIn.curePriority = rng.coin();
        cureIn.threats = enemies;
        (void)pe32AiScoreCure(cureIn, aiTable);

        Pe32AiTargetDebuffInput debuffIn;
        debuffIn.caster = allies[0];
        debuffIn.target = enemies[0];
        debuffIn.spellStrength = pickI32(rng);
        debuffIn.expectedDamage = pickI32(rng);
        debuffIn.statusBonusValue = pickI32(rng);
        debuffIn.creatureProfileScore = pickDouble(rng);
        debuffIn.distance = pickI32(rng);
        debuffIn.maxMana = pickI32(rng);
        debuffIn.cast.manaFp8 = pickI32(rng);
        debuffIn.areaAllies = allies;
        debuffIn.areaEnemies = enemies;
        (void)pe32AiScoreSubversion(debuffIn, aiTable);
        (void)pe32AiScoreLevitate(debuffIn, aiTable);

        // AI Tasks
        (void)pe32AiSpyingEyeAdmits(pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng));
        Pe32AiSpyingEyeInput sei;
        sei.visibleSightSamples = pickI32(rng);
        sei.restrictedDirs = pickI32(rng);
        sei.aimZ = pickI32(rng);
        sei.elevated = rng.coin();
        sei.ownedGroup = allies;
        sei.enemyGroup = enemies;
        (void)pe32AiScoreSpyingEye(sei, aiTable);

        Pe32AiGroupHasteInput ghi;
        ghi.unhurriedCount = pickI32(rng);
        ghi.alreadyHurried = pickI32(rng);
        ghi.totalTravelMetric = pickI32(rng);
        ghi.maxRange = pickI32(rng);
        ghi.includesCaster = rng.coin();
        ghi.groupMembers = allies;
        ghi.enemyGroup = enemies;
        (void)pe32AiScoreGroupHaste(ghi, aiTable);

        std::vector<Pe32AiGridCell> gy{{pickI32(rng), pickI32(rng), pickI32(rng)}};
        Pe32AiGridCell nearest{};
        (void)pe32AiHasGraveyardInRange(
            gy, {pickI32(rng), pickI32(rng), pickI32(rng)}, pickI32(rng),
            {rng.srange(-2, 64), rng.srange(-2, 64), rng.srange(-2, 16)}, rng.coin(),
            [](std::int32_t, std::int32_t, std::int32_t) { return true; }, &nearest);
        (void)pe32AiTaskEvaluationDeadline(static_cast<std::uint32_t>(rng.range(18u)),
                                           pickI32(rng), pickI32(rng));
        (void)pe32AiWizardIsCriticalLowHealthAndDanger(
            rng.coin(), rng.coin(), pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng));
        (void)pe32AiRoamCellSupported(
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            {pickI32(rng), pickI32(rng), pickI32(rng)},
            pickI32(rng), pickI32(rng), static_cast<std::uint32_t>(rng.range(5u)),
            pickI32(rng), pickI32(rng),
            {rng.srange(-2, 64), rng.srange(-2, 64), rng.srange(-2, 16)}, rng.coin(),
            [](Pe32AiGridCell) { return true; });
        std::vector<Pe32AiGridCell> pops{{pickI32(rng), pickI32(rng), pickI32(rng)}};
        std::vector<Pe32AiPopAllyProbeCreature> pcr{{true, true, 1, {pickI32(rng), pickI32(rng), pickI32(rng)}}};
        (void)pe32AiPlaceOfPowerOccupiedByAlly(
            0, 0, pops, pcr, [](std::int32_t, std::int32_t) { return true; },
            {rng.srange(-2, 64), rng.srange(-2, 64), 8}, rng.coin());
        Pe32AiGridCell stepPos{pickI32(rng), pickI32(rng), pickI32(rng)};
        (void)pe32AiStepOneCellTowardTarget(
            stepPos, {pickI32(rng), pickI32(rng), pickI32(rng)},
            {rng.srange(-2, 64), rng.srange(-2, 64), rng.srange(-2, 16)},
            [](std::int32_t, std::int32_t, std::int32_t) { return Pe32AiStepCellProbe{false, 0, true, 0u}; },
            rng.coin());

        // AI Loadout & Wizard Start Pos
        Pe32AiLoadoutCatalog cat;
        cat.spells[1].manaCost = pickU32(rng);
        cat.spells[41].manaCost = pickU32(rng);
        cat.spells[41].aiDefensivePowerUp = true;
        cat.spells[71].manaCost = pickU32(rng);
        std::vector<std::uint8_t> sp{1u, 41u, 71u, 22u, 2u};
        std::vector<std::int32_t> items{1, 2, 7, 10, 12, 18};
        (void)pe32ScoreAiWizardLoadout(sp, items, pickU32(rng), cat, [&rng]() { return rng.next32(); });
        std::vector<Pe32WizardStartAnchor> anchors{
            {pickI32(rng), pickI32(rng), pickI32(rng), 0, -1, pickI32(rng), false},
            {pickI32(rng), pickI32(rng), pickI32(rng), 0, -1, pickI32(rng), false},
        };
        std::vector<Pe32AiGridCell> actWiz{{pickI32(rng), pickI32(rng), pickI32(rng)}};
        (void)pe32SelectWizardStartPos(anchors, 0, -1, actWiz,
                                       rng.srange(-2, 64), rng.srange(-2, 64),
                                       [&rng]() { return rng.next32(); });

        // AI Session Rules
        (void)pe32ComputeOwnerTaskTrainingBucket(
            rng.coin(), pickI32(rng), rng.coin(), pickI32(rng), pickI32(rng),
            pickI32(rng), pickI32(rng), pickFloat(rng));
        (void)pe32AiTauntCandidateScore(pickI32(rng), pickI32(rng), rng.next32());
        (void)pe32AiAssistDistanceThreshold(pickI32(rng), pickI32(rng), pickI32(rng),
                                            pickI32(rng), rng.coin());

        // Progression Rules
        (void)applyPe32DifficultyStat(pickI32(rng), pickI32(rng), pickI32(rng), 0);
        Pe32CampaignRating cr;
        cr.ratingMax = pickI32(rng);
        cr.ratingEarned = pickI32(rng);
        (void)cr.evaluate();
        Pe32CharacterUpgradeSpec uspec;
        uspec.increment = std::max<std::int32_t>(1, rng.srange(1, 50));
        uspec.initial = pickDouble(rng);
        uspec.linear = pickDouble(rng);
        uspec.exponential = pickDouble(rng);
        (void)pe32CharacterUpgradePrice(pickI32(rng), uspec, rng.coin());
        Pe32ManaSystemRules msr;
        msr.lordBooster = pickI32(rng);
        msr.kingBooster = pickI32(rng);
        msr.manaGeneration = pickI32(rng);
        (void)pe32ApplyCreatureRankBooster(pickI32(rng), static_cast<std::uint32_t>(rng.range(4u)), msr);
        (void)pe32DeathManaRefundFp8(pickI32(rng), msr);

        // Effect Facing & Totem Center
        std::uint32_t f16 = pickU32(rng);
        pe32UpdateEffectFacing16(pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng),
                                 pickI32(rng), pickI32(rng), f16);
        (void)pe32ComputeEffectFacing8(pickI32(rng), pickI32(rng), pickI32(rng), pickI32(rng),
                                       pickI32(rng), pickI32(rng));
        (void)pe32SnapTotemTileCenter(pickI32(rng), pickI32(rng), pickI32(rng));
    }
}

} // namespace

int main() {
    try {
        Rng rng(0x51a5a0f0u);
        fuzzLockstep(rng);
        fuzzLosBallisticsKinematicsBlastTerrain(rng);
        fuzzSpellHandlers(rng);
        fuzzDoorsTrapsAndAi(rng);
        fuzzEvtStatusIsoCombatSchedulerTick(rng);
        fuzzAiTasksLoadoutProgressionAndSession(rng);
        std::cout << "simulation-pe32-asan-fuzz-test: all checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "simulation-pe32-asan-fuzz-test failed: " << e.what() << '\n';
        return 1;
    }
}
