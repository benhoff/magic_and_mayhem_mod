#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

namespace mnm::render {

// Static PE32 recovery constants from Chaos.exe (40209ca7):
// see research/runtime/pe32-vfx-particles-blood.md.
// Scope: static binary-anchored physics/pool formulas only (not a live_equivalence claim).
inline constexpr std::size_t kPe32ParticlePoolCapacity = 1792u; // 0x1c00 / 4 (0x00545910)
inline constexpr int kPe32SubTileShiftXY = 5;                   // 32 sub-units/tile (0x005459d6)
inline constexpr int kPe32SubTileShiftZ = 4;                    // 16 sub-units/tile (0x005459d3)
inline constexpr int kPe32SpellCastSplitIntensityThreshold = 10; // 0x0a (0x00546901)

struct Pe32VfxConfig {
    // [BLOOD_N_GORE] (0x005e1420..0x005e1438)
    int bloodLevel = 50;             // [0, 200] (.data default 100)
    int percentAsGore = 100;         // [1, 100] (.data default 50)
    int goreTimeOnFloor = 300;       // [1, 1200] (.data default 40)
    int goreSize = 2;                // cfg [1, 10], runtime [1, 16] (.data default 2)
    bool texturedGore = true;        // 0x005e1430 (.data default true)
    float texturedGoreUpper = 1.25f; // 0x005e1434 (.data default 1.3f)
    float texturedGoreLower = 0.75f; // 0x005e1438 (.data default 0.7f)

    // [SPELL_CAST_EFFECT] (0x005e1460..0x005e147c)
    int particlesPerFrame = 4;            // [0, 10]
    int castLives = 4;                    // [0, 10]
    int castSpeed = 5;                    // [1, 32]
    int castDelay = 5;                    // [1, 12]
    int castDecay = 6;                    // [-100, 100]
    int castBoost = 24;                   // [-100, 100]
    int indirectSpellParticleLevel = 100; // [0, 200]
    int indirectSpellParticlePeriod = 3;  // [1, 100] (.data default 20)

    // [PEST_FLY] (0x005e14b8..0x005e14c0)
    int pestFlyMinDist = 18;  // [1, 128]
    int pestFlyTopSpeed = 8;  // [1, 32]
    int pestFlyRandom = 4;    // [0, pestFlyTopSpeed / 2]

    // [EARTH_BIND_EFFECT] / [LEVITATE_EFFECT] / [SUBVERT_EFFECT]
    int earthBindDensityMod = 25; // [0, 200] (.data default 50)
    int levitateDensityMod = 25;  // [0, 200] (.data default 50)
    int subvertFailParticles = 25; // [0, 100]

    Pe32VfxConfig clamped() const;

    static Pe32VfxConfig retailDefaults() { return {}; }
    static Pe32VfxConfig binaryDataDefaults() {
        Pe32VfxConfig c;
        c.bloodLevel = 100;
        c.percentAsGore = 50;
        c.goreTimeOnFloor = 40;
        c.texturedGoreUpper = 1.3f;
        c.texturedGoreLower = 0.7f;
        c.indirectSpellParticlePeriod = 20;
        c.earthBindDensityMod = 50;
        c.levitateDensityMod = 50;
        return c;
    }
};

// Parses exact [BLOOD_N_GORE], [SPELL_CAST_EFFECT], [PEST_FLY], [EARTH_BIND_EFFECT],
// [LEVITATE_EFFECT], and [SUBVERT_EFFECT] keys from decoded chaos.cfg INI text
// (0x004e6095..0x004e6807) and returns clamped Pe32VfxConfig.
Pe32VfxConfig parsePe32VfxConfigFromChaosCfg(std::string_view iniText);

struct Pe32SubTilePos {
    int x = 0;
    int y = 0;
    int z = 0;
};

struct Pe32TileCoord {
    int x = 0;
    int y = 0;
    int z = 0;
};

// Exact 0x005459bf..0x005459dc sub-tile to map-tile coordinate shift.
Pe32TileCoord pe32SubTileToTile(Pe32SubTilePos pos);

// Exact 0x005456c0 BaseParticle::Update toroidal XY wrap + Z bounds check.
bool pe32StepBaseParticle(Pe32SubTilePos& pos,
                          int vx,
                          int vy,
                          int vz,
                          int worldSubW,
                          int worldSubH,
                          int worldSubD);

// Exact 0x005468f5..0x00546909 spell-cast split trigger.
bool pe32ShouldSplitCastParticle(int vzAfterGravity, int intensityAfterDecay, int delay);

// Exact 0x00548e61..0x00548e84 Blood vs. Gore selection roll.
bool pe32ShouldSpawnGore(std::uint32_t prngWord, int percentAsGore);

// Exact 0x00548763..0x005487a9 runtime gore size clamp [1, 16].
int pe32ClampGoreSizeRuntime(int size);

// Exact 0x00547b79..0x00547c58 diagonal textured-gore brightness multiplier.
float pe32TexturedGoreScale(int x, int y, int width, int height, float upper, float lower);

// Exact 0x005495ef..0x0054967b Pest Fly symmetric velocity clamp [-TopSpeed, +TopSpeed].
int pe32ClampPestFlyVelocity(int v, int topSpeed);

enum class Pe32ParticleKind : std::uint8_t {
    spellCast = 0,
    bloodDroplet = 1,
    goreChunk = 2,
    pestFly = 3,
    ambientEffect = 4,
};

struct Pe32Particle {
    Pe32ParticleKind kind = Pe32ParticleKind::spellCast;
    Pe32SubTilePos pos{};
    int vx = 0;
    int vy = 0;
    int vz = 0;
    int intensity = 127;
    int lives = 4;
    int floorTimer = 0;
    int size = 2;
    bool canSpawnChild = true;
    bool landed = false;
    Pe32SubTilePos target{}; // Orbit anchor for PestFly
    std::uint32_t tag = 0;
};

struct Pe32ParticleStepStats {
    std::size_t updated = 0;
    std::size_t spawnedChildren = 0;
    std::size_t removed = 0;
    std::size_t activeAfter = 0;
};

// Fixed-capacity 1,792-slot polymorphic-style VFX ParticleManager matching
// Chaos.exe 0x00545910 (backwards update + O(1) swap-and-pop).
class Pe32ParticleManager {
public:
    using PrngFn = std::function<std::uint32_t()>;

    Pe32ParticleManager(int worldSubW,
                        int worldSubH,
                        int worldSubD,
                        Pe32VfxConfig config = Pe32VfxConfig::retailDefaults(),
                        std::uint32_t seed = 0x12345678u);

    void reconfigure(const Pe32VfxConfig& config);
    void setPrng(PrngFn prng) { prng_ = std::move(prng); }
    void clear() { particles_.clear(); }

    bool spawn(const Pe32Particle& particle);
    bool spawnSpellCastParticle(Pe32SubTilePos pos, int vx, int vy, int vz, int intensity = 64,
                                std::uint32_t tag = 0);
    // Rolls PercentAsGore (0x00548e61) to spawn either a goreChunk or bloodDroplet.
    bool spawnBloodOrGore(Pe32SubTilePos pos, int vx, int vy, int vz, std::uint32_t tag = 0);
    bool spawnPestFly(Pe32SubTilePos pos, Pe32SubTilePos target, std::uint32_t tag = 0);

    // Advances all active particles in exact backwards order with O(1) swap-and-pop removal.
    Pe32ParticleStepStats stepTick();

    // Removes all active particles of `kind` whose `tag` is not in `keepTags` (or all if empty).
    std::size_t pruneKindNotInTags(Pe32ParticleKind kind, const std::vector<std::uint32_t>& keepTags);
    std::size_t countKind(Pe32ParticleKind kind) const;

    std::size_t activeCount() const { return particles_.size(); }
    static constexpr std::size_t capacity() { return kPe32ParticlePoolCapacity; }
    const std::vector<Pe32Particle>& particles() const { return particles_; }
    const Pe32VfxConfig& config() const { return config_; }

private:
    std::uint32_t nextRandom();
    bool updateSingleParticle(Pe32Particle& p, std::vector<Pe32Particle>& pendingSpawns);

    int worldSubW_ = 1;
    int worldSubH_ = 1;
    int worldSubD_ = 1;
    Pe32VfxConfig config_;
    std::uint32_t rngState_ = 0x12345678u;
    PrngFn prng_{};
    std::vector<Pe32Particle> particles_;
};

} // namespace mnm::render
