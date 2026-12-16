#include "../renderer/scenes/pe32_vfx_particles.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void check(bool cond, const char* msg) {
    if (!cond) {
        throw std::runtime_error(std::string("renderer-pe32-vfx-particles-test failed: ") + msg);
    }
}

void testConfigClampsAndBasePrimitives() {
    using namespace mnm::render;

    Pe32VfxConfig raw;
    raw.bloodLevel = 999;
    raw.percentAsGore = 0;
    raw.goreTimeOnFloor = 5000;
    raw.goreSize = 99;
    raw.castSpeed = 0;
    raw.castDelay = 99;
    raw.castDecay = -500;
    raw.castBoost = 500;
    raw.pestFlyTopSpeed = 10;
    raw.pestFlyRandom = 99;
    const auto c = raw.clamped();
    check(c.bloodLevel == 200 && c.percentAsGore == 1 && c.goreTimeOnFloor == 1200 &&
              c.goreSize == 10 && c.castSpeed == 1 && c.castDelay == 12 &&
              c.castDecay == -100 && c.castBoost == 100 && c.pestFlyRandom == 5,
          "chaos.cfg VFX clamps match 0x004e5ffe..0x004e7080");

    // 32x32x16 sub-tile shift (0x005459bf).
    const auto tile = pe32SubTileToTile({64, 96, 48});
    check(tile.x == 2 && tile.y == 3 && tile.z == 3, "sub-tile shift x>>5, y>>5, z>>4");

    // BaseParticle toroidal wrap and Z bounds (0x005456c0).
    Pe32SubTilePos pos{2, 62, 10};
    check(pe32StepBaseParticle(pos, -5, 4, 2, 64, 64, 32), "in-bounds particle survives");
    check(pos.x == 61 && pos.y == 2 && pos.z == 12, "toroidal wrap exact");

    Pe32SubTilePos floorPos{10, 10, 2};
    check(!pe32StepBaseParticle(floorPos, 0, 0, -3, 64, 64, 32) && floorPos.z == 0,
          "floor hit (z==0 && vz<0) despawns");

    Pe32SubTilePos ceilPos{10, 10, 64};
    check(!pe32StepBaseParticle(ceilPos, 0, 0, 1, 64, 64, 32) && ceilPos.z == 65,
          "double-ceiling escape (z > 2*worldSubD && vz>=0) despawns");

    // Spell-cast split trigger (0x005468f5).
    check(!pe32ShouldSplitCastParticle(-4, 11, 5), "no split above delay & threshold");
    check(pe32ShouldSplitCastParticle(-5, 50, 5), "splits on vz <= -Delay");
    check(pe32ShouldSplitCastParticle(0, 10, 5), "splits on intensity <= 10");

    // Blood vs. Gore roll & diagonal TexturedGore gradient (0x00548e61, 0x00547b79).
    check(pe32ShouldSpawnGore(50u, 50) && !pe32ShouldSpawnGore(51u, 50),
          "exact <= PercentAsGore roll");
    check(pe32ClampGoreSizeRuntime(0) == 1 && pe32ClampGoreSizeRuntime(25) == 16,
          "runtime gore size clamp [1, 16]");
    check(std::fabs(pe32TexturedGoreScale(0, 0, 4, 4, 1.25f, 0.75f) - 1.25f) < 1e-5f,
          "textured gore origin == upper");
    check(std::fabs(pe32TexturedGoreScale(3, 3, 4, 4, 1.25f, 0.75f) - 0.75f) < 1e-5f,
          "textured gore far corner == lower");
    check(pe32ClampPestFlyVelocity(15, 8) == 8 && pe32ClampPestFlyVelocity(-15, 8) == -8,
          "pest fly symmetric velocity clamp");
}

void testSpellCastSplitAndSwapPopPool() {
    using namespace mnm::render;
    Pe32ParticleManager mgr(1024, 1024, 256, Pe32VfxConfig::retailDefaults(), 42u);

    // Deterministic PRNG stream for reproducible split velocities.
    std::vector<std::uint32_t> draws = {2u, 1u, 0u, 1u};
    std::size_t drawCursor = 0u;
    mgr.setPrng([&]() {
        const std::uint32_t v = draws[drawCursor % draws.size()];
        ++drawCursor;
        return v;
    });

    // Spawn spell-cast particle with vz = -4 so gravity (-1) triggers vz == -5 == -Delay on tick 1!
    check(mgr.spawnSpellCastParticle({200, 200, 100}, 1, 1, -4, /*intensity=*/60, /*tag=*/7u),
          "spawn spell-cast particle");
    const auto st1 = mgr.stepTick();
    check(st1.updated == 1u && st1.spawnedChildren == 1u && st1.removed == 0u &&
              st1.activeAfter == 2u,
          "spell-cast split spawns 1 child particle");
    const auto& parent = mgr.particles()[0];
    check(parent.lives == 3 && parent.vz == 0 && parent.intensity == 60 - 6 + 24 &&
              !parent.canSpawnChild,
          "parent decremented lives, reset vz=0, applied -Decay+Boost, cleared child flag");
    const auto& child = mgr.particles()[1];
    check(child.vx == -parent.vx && child.vy == -parent.vy && !child.canSpawnChild,
          "child spawned with opposite planar velocity");
}

void testGoreFloorTimerBloodSplitAndCapacityCap() {
    using namespace mnm::render;
    auto cfg = Pe32VfxConfig::retailDefaults();
    cfg.percentAsGore = 50;
    cfg.goreTimeOnFloor = 3;
    Pe32ParticleManager mgr(1024, 1024, 256, cfg);

    // Force deterministic Blood vs Gore draws: 10 (<=50 -> gore), 80 (>50 -> blood).
    std::vector<std::uint32_t> rolls = {10u, 80u};
    std::size_t idx = 0u;
    mgr.setPrng([&]() { return rolls[(idx++) % rolls.size()]; });

    check(mgr.spawnBloodOrGore({100, 100, 1}, 0, 0, -2, 1u), "spawn gore");
    check(mgr.spawnBloodOrGore({120, 120, 1}, 0, 0, -2, 2u), "spawn blood");
    check(mgr.particles()[0].kind == Pe32ParticleKind::goreChunk, "roll 10 -> goreChunk");
    check(mgr.particles()[1].kind == Pe32ParticleKind::bloodDroplet, "roll 80 -> bloodDroplet");

    // Tick 1: blood hits floor and despawns; gore lands and starts 3-tick floor timer.
    const auto s1 = mgr.stepTick();
    check(s1.removed == 1u && s1.activeAfter == 1u && mgr.particles()[0].landed,
          "blood despawns on floor while gore lands");
    // Ticks 2, 3, 4: gore timer counts 3 -> 2 -> 1 -> despawn.
    check(mgr.stepTick().activeAfter == 1u, "gore floor tick 1");
    check(mgr.stepTick().activeAfter == 1u, "gore floor tick 2");
    check(mgr.stepTick().activeAfter == 0u, "gore despawns after GoreTimeOnFloor ticks");

    // Pool capacity cap: exactly 1,792 slots (0x1c00 / 4).
    for (std::size_t i = 0; i < kPe32ParticlePoolCapacity; ++i) {
        check(mgr.spawnPestFly({50, 50, 50}, {80, 80, 50}, static_cast<std::uint32_t>(i)),
              "spawn up to 1792 capacity");
    }
    check(!mgr.spawnPestFly({50, 50, 50}, {80, 80, 50}, 9999u),
          "1793rd particle rejected cleanly at 0x00545910 pool cap");

    // Step full pool and verify PestFly velocity clamping holds for every active particle.
    const auto fullStats = mgr.stepTick();
    check(fullStats.updated == kPe32ParticlePoolCapacity, "all 1792 particles updated");
    for (const auto& p : mgr.particles()) {
        check(p.vx >= -cfg.pestFlyTopSpeed && p.vx <= cfg.pestFlyTopSpeed &&
                  p.vy >= -cfg.pestFlyTopSpeed && p.vy <= cfg.pestFlyTopSpeed &&
                  p.vz >= -cfg.pestFlyTopSpeed && p.vz <= cfg.pestFlyTopSpeed,
              "every pest fly stays within [-TopSpeed, +TopSpeed]");
    }

    // Verify pruneKindNotInTags keeps matching tags and removes stale ones cleanly.
    check(mgr.countKind(Pe32ParticleKind::pestFly) == kPe32ParticlePoolCapacity, "countKind pestFly");
    const std::size_t pruned = mgr.pruneKindNotInTags(Pe32ParticleKind::pestFly, {7u, 42u});
    check(pruned == kPe32ParticlePoolCapacity - 2u && mgr.activeCount() == 2u,
          "pruneKindNotInTags retains only matching tags");
}

void testChaosCfgParsing() {
    using namespace mnm::render;
    const char* sampleIni = R"INI(
[BLOOD_N_GORE]
BloodLevel = 50 ; retail half-blood
PercentAsGore = 100
GoreTimeOnFloor = 300
TexturedGore = TRUE
TexturedGoreUpper = 125
TexturedGoreLower = 75
Size = 2

[SPELL_CAST_EFFECT]
ParticlesPerFrame = 4
Lives = 4
Speed = 5
Delay = 5
Decay = 6
Boost = 24
IndirectSpellParticleLevel = 100
IndirectSpellParticlePeriod = 3

[PEST_FLY]
MinDist = 18
TopSpeed = 8
Random = 4

[EARTH_BIND_EFFECT]
DensityMod = 25

[LEVITATE_EFFECT]
DensityMod = 25

[SUBVERT_EFFECT]
FailParticleCount = 25
)INI";
    const auto cfg = parsePe32VfxConfigFromChaosCfg(sampleIni);
    check(cfg.bloodLevel == 50 && cfg.percentAsGore == 100 && cfg.goreTimeOnFloor == 300,
          "chaos.cfg BLOOD_N_GORE integers parsed");
    check(cfg.texturedGore && std::fabs(cfg.texturedGoreUpper - 1.25f) < 1e-4f &&
              std::fabs(cfg.texturedGoreLower - 0.75f) < 1e-4f && cfg.goreSize == 2,
          "chaos.cfg textured gore multipliers & size parsed");
    check(cfg.particlesPerFrame == 4 && cfg.castLives == 4 && cfg.castSpeed == 5 &&
              cfg.castDelay == 5 && cfg.castDecay == 6 && cfg.castBoost == 24 &&
              cfg.indirectSpellParticleLevel == 100 && cfg.indirectSpellParticlePeriod == 3,
          "chaos.cfg SPELL_CAST_EFFECT parsed");
    check(cfg.pestFlyMinDist == 18 && cfg.pestFlyTopSpeed == 8 && cfg.pestFlyRandom == 4,
          "chaos.cfg PEST_FLY parsed");
    check(cfg.earthBindDensityMod == 25 && cfg.levitateDensityMod == 25 &&
              cfg.subvertFailParticles == 25,
          "chaos.cfg density & subvert particle keys parsed");
}

} // namespace

int main() {
    testConfigClampsAndBasePrimitives();
    testSpellCastSplitAndSwapPopPool();
    testGoreFloorTimerBloodSplitAndCapacityCap();
    testChaosCfgParsing();
    std::cout << "renderer-pe32-vfx-particles-test: PASS\n";
    return 0;
}
