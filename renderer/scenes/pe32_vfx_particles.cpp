#include "pe32_vfx_particles.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>

namespace mnm::render {

Pe32VfxConfig Pe32VfxConfig::clamped() const {
    Pe32VfxConfig c = *this;
    c.bloodLevel = std::clamp(c.bloodLevel, 0, 200);
    c.percentAsGore = std::clamp(c.percentAsGore, 1, 100);
    c.goreTimeOnFloor = std::clamp(c.goreTimeOnFloor, 1, 1200);
    c.goreSize = std::clamp(c.goreSize, 1, 10);
    c.particlesPerFrame = std::clamp(c.particlesPerFrame, 0, 10);
    c.castLives = std::clamp(c.castLives, 0, 10);
    c.castSpeed = std::clamp(c.castSpeed, 1, 32);
    c.castDelay = std::clamp(c.castDelay, 1, 12);
    c.castDecay = std::clamp(c.castDecay, -100, 100);
    c.castBoost = std::clamp(c.castBoost, -100, 100);
    c.indirectSpellParticleLevel = std::clamp(c.indirectSpellParticleLevel, 0, 200);
    c.indirectSpellParticlePeriod = std::clamp(c.indirectSpellParticlePeriod, 1, 100);
    c.pestFlyMinDist = std::clamp(c.pestFlyMinDist, 1, 128);
    c.pestFlyTopSpeed = std::clamp(c.pestFlyTopSpeed, 1, 32);
    c.pestFlyRandom = std::clamp(c.pestFlyRandom, 0, c.pestFlyTopSpeed / 2);
    c.earthBindDensityMod = std::clamp(c.earthBindDensityMod, 0, 200);
    c.levitateDensityMod = std::clamp(c.levitateDensityMod, 0, 200);
    c.subvertFailParticles = std::clamp(c.subvertFailParticles, 0, 100);
    return c;
}

namespace {

std::string trimUpper(std::string_view sv) {
    std::size_t start = 0u;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])))
        ++start;
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1u])))
        --end;
    std::string out;
    out.reserve(end - start);
    for (std::size_t i = start; i < end; ++i)
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(sv[i]))));
    return out;
}

bool parseIniInt(std::string_view sv, int& out) {
    std::size_t start = 0u;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])))
        ++start;
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1u])))
        --end;
    if (start >= end)
        return false;
    int value = 0;
    const auto res = std::from_chars(sv.data() + start, sv.data() + end, value);
    if (res.ec != std::errc{} || res.ptr != sv.data() + end)
        return false;
    out = value;
    return true;
}

} // namespace

Pe32VfxConfig parsePe32VfxConfigFromChaosCfg(std::string_view iniText) {
    Pe32VfxConfig c = Pe32VfxConfig::binaryDataDefaults();
    std::string section;
    std::size_t pos = 0u;
    while (pos < iniText.size()) {
        std::size_t nl = iniText.find('\n', pos);
        if (nl == std::string_view::npos)
            nl = iniText.size();
        std::string_view line = iniText.substr(pos, nl - pos);
        pos = (nl < iniText.size()) ? (nl + 1u) : iniText.size();
        const std::size_t semi = line.find(';');
        if (semi != std::string_view::npos)
            line = line.substr(0u, semi);
        const std::string trimmed = trimUpper(line);
        if (trimmed.empty())
            continue;
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            section = trimUpper(std::string_view(trimmed).substr(1u, trimmed.size() - 2u));
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos || section.empty())
            continue;
        const std::string key = trimUpper(line.substr(0u, eq));
        const std::string_view valText = line.substr(eq + 1u);
        int val = 0;
        if (section == "BLOOD_N_GORE") {
            if (key == "TEXTUREDGORE") {
                const std::string v = trimUpper(valText);
                if (v == "TRUE" || v == "1")
                    c.texturedGore = true;
                else if (v == "FALSE" || v == "0")
                    c.texturedGore = false;
                continue;
            }
            if (!parseIniInt(valText, val))
                continue;
            if (key == "BLOODLEVEL")
                c.bloodLevel = val;
            else if (key == "PERCENTASGORE")
                c.percentAsGore = val;
            else if (key == "GORETIMEONFLOOR")
                c.goreTimeOnFloor = val;
            else if (key == "SIZE")
                c.goreSize = val;
            else if (key == "TEXTUREDGOREUPPER")
                c.texturedGoreUpper = static_cast<float>(std::clamp(val, 100, 200)) / 100.0f;
            else if (key == "TEXTUREDGORELOWER")
                c.texturedGoreLower = static_cast<float>(std::clamp(val, 1, 100)) / 100.0f;
        } else if (section == "SPELL_CAST_EFFECT") {
            if (!parseIniInt(valText, val))
                continue;
            if (key == "PARTICLESPERFRAME")
                c.particlesPerFrame = val;
            else if (key == "LIVES")
                c.castLives = val;
            else if (key == "SPEED")
                c.castSpeed = val;
            else if (key == "DELAY")
                c.castDelay = val;
            else if (key == "DECAY")
                c.castDecay = val;
            else if (key == "BOOST")
                c.castBoost = val;
            else if (key == "INDIRECTSPELLPARTICLELEVEL")
                c.indirectSpellParticleLevel = val;
            else if (key == "INDIRECTSPELLPARTICLEPERIOD")
                c.indirectSpellParticlePeriod = val;
        } else if (section == "PEST_FLY") {
            if (!parseIniInt(valText, val))
                continue;
            if (key == "MINDIST")
                c.pestFlyMinDist = val;
            else if (key == "TOPSPEED")
                c.pestFlyTopSpeed = val;
            else if (key == "RANDOM")
                c.pestFlyRandom = val;
        } else if (section == "EARTH_BIND_EFFECT") {
            if (key == "DENSITYMOD" && parseIniInt(valText, val))
                c.earthBindDensityMod = val;
        } else if (section == "LEVITATE_EFFECT") {
            if (key == "DENSITYMOD" && parseIniInt(valText, val))
                c.levitateDensityMod = val;
        } else if (section == "SUBVERT_EFFECT") {
            if (key == "FAILPARTICLECOUNT" && parseIniInt(valText, val))
                c.subvertFailParticles = val;
        }
    }
    return c.clamped();
}

Pe32TileCoord pe32SubTileToTile(Pe32SubTilePos pos) {
    return {
        pos.x >> kPe32SubTileShiftXY,
        pos.y >> kPe32SubTileShiftXY,
        pos.z >> kPe32SubTileShiftZ,
    };
}

bool pe32StepBaseParticle(Pe32SubTilePos& pos,
                          int vx,
                          int vy,
                          int vz,
                          int worldSubW,
                          int worldSubH,
                          int worldSubD) {
    int nx = pos.x + vx;
    if (worldSubW > 0) {
        while (nx < 0)
            nx += worldSubW;
        while (nx >= worldSubW)
            nx -= worldSubW;
    }
    int ny = pos.y + vy;
    if (worldSubH > 0) {
        while (ny < 0)
            ny += worldSubH;
        while (ny >= worldSubH)
            ny -= worldSubH;
    }
    int nz = pos.z + vz;
    if (nz < 0)
        nz = 0;

    pos.x = nx;
    pos.y = ny;
    pos.z = nz;

    if ((nz > 2 * worldSubD && vz >= 0) || (nz == 0 && vz < 0))
        return false;
    return true;
}

bool pe32ShouldSplitCastParticle(int vzAfterGravity, int intensityAfterDecay, int delay) {
    return (vzAfterGravity <= -delay) ||
           (intensityAfterDecay <= kPe32SpellCastSplitIntensityThreshold);
}

bool pe32ShouldSpawnGore(std::uint32_t prngWord, int percentAsGore) {
    const int roll = static_cast<int>((prngWord & 0x7fffffffu) % 100u);
    return roll <= percentAsGore;
}

int pe32ClampGoreSizeRuntime(int size) {
    return std::clamp(size, 1, 16);
}

float pe32TexturedGoreScale(int x, int y, int width, int height, float upper, float lower) {
    const float maxDist =
        std::sqrt(static_cast<float>((width - 1) * (width - 1) + (height - 1) * (height - 1)));
    if (maxDist <= 0.0f)
        return upper;
    const float dist = std::sqrt(static_cast<float>(x * x + y * y));
    return upper - (dist / maxDist) * (upper - lower);
}

int pe32ClampPestFlyVelocity(int v, int topSpeed) {
    return std::clamp(v, -topSpeed, topSpeed);
}

int pe32SyrinxCharmParticleCount(int width, int height) {
    const int count = (width * (height + 1) + 1) * 6;
    return count > 0 ? count : 0;
}

Pe32ParticleManager::Pe32ParticleManager(int worldSubW,
                                         int worldSubH,
                                         int worldSubD,
                                         Pe32VfxConfig config,
                                         std::uint32_t seed)
    : worldSubW_(worldSubW),
      worldSubH_(worldSubH),
      worldSubD_(worldSubD),
      config_(config.clamped()),
      rngState_(seed ? seed : 0x12345678u) {
    if (worldSubW_ <= 0 || worldSubH_ <= 0 || worldSubD_ <= 0) {
        throw std::invalid_argument("Pe32ParticleManager world dimensions must be positive");
    }
    particles_.reserve(64u);
}

void Pe32ParticleManager::reconfigure(const Pe32VfxConfig& config) {
    config_ = config.clamped();
}

std::uint32_t Pe32ParticleManager::nextRandom() {
    if (prng_)
        return prng_();
    // Deterministic fallback LCG matching standard 31-bit masked draw.
    rngState_ = rngState_ * 1103515245u + 12345u;
    return (rngState_ >> 16) & 0x7fffu;
}

bool Pe32ParticleManager::spawn(const Pe32Particle& particle) {
    if (particles_.size() >= kPe32ParticlePoolCapacity)
        return false;
    particles_.push_back(particle);
    return true;
}

bool Pe32ParticleManager::spawnSpellCastParticle(Pe32SubTilePos pos,
                                                 int vx,
                                                 int vy,
                                                 int vz,
                                                 int intensity,
                                                 std::uint32_t tag) {
    Pe32Particle p;
    p.kind = Pe32ParticleKind::spellCast;
    p.pos = pos;
    p.vx = vx;
    p.vy = vy;
    p.vz = vz;
    p.intensity = intensity;
    p.lives = config_.castLives;
    p.canSpawnChild = true;
    p.tag = tag;
    return spawn(p);
}

bool Pe32ParticleManager::spawnBloodOrGore(Pe32SubTilePos pos,
                                           int vx,
                                           int vy,
                                           int vz,
                                           std::uint32_t tag) {
    const bool isGore = pe32ShouldSpawnGore(nextRandom(), config_.percentAsGore);
    Pe32Particle p;
    p.kind = isGore ? Pe32ParticleKind::goreChunk : Pe32ParticleKind::bloodDroplet;
    p.pos = pos;
    p.vx = vx;
    p.vy = vy;
    p.vz = vz;
    p.floorTimer = config_.goreTimeOnFloor;
    p.size = pe32ClampGoreSizeRuntime(config_.goreSize);
    p.tag = tag;
    return spawn(p);
}

bool Pe32ParticleManager::spawnPestFly(Pe32SubTilePos pos,
                                       Pe32SubTilePos target,
                                       std::uint32_t tag) {
    Pe32Particle p;
    p.kind = Pe32ParticleKind::pestFly;
    p.pos = pos;
    p.target = target;
    p.lives = 1;
    p.tag = tag;
    return spawn(p);
}

std::size_t Pe32ParticleManager::spawnCharmBurst(Pe32SubTilePos basePos,
                                                 int width,
                                                 int height,
                                                 std::uint32_t tag) {
    // Exact Chaos.exe 0x00467a35..0x00467b26 + 0x00549a00 (type 0x19):
    // count = (width * (height + 1) + 1) * 6, zSpan = height * 16,
    // dx/dy in [-16, +15], dz in [0, zSpan), lifetime = 0x19 + rand % 12.
    const int count = pe32SyrinxCharmParticleCount(width, height);
    if (count <= 0)
        return 0u;
    const int zSpan = height > 0 ? (height << 4) : 0;
    std::size_t spawned = 0u;
    for (int i = 0; i < count; ++i) {
        const std::uint32_t rZ = nextRandom() & 0x7fffffffu;
        const std::uint32_t rY = nextRandom() & 0x7fffffffu;
        const std::uint32_t rX = nextRandom() & 0x7fffffffu;
        const int dz = zSpan > 0 ? static_cast<int>(rZ % static_cast<std::uint32_t>(zSpan)) : 0;
        const int dy = static_cast<int>(rY & 0x1fu) - 16;
        const int dx = static_cast<int>(rX & 0x1fu) - 16;
        const int life = 25 + static_cast<int>((nextRandom() & 0x7fffffffu) % 12u);

        Pe32Particle p;
        p.kind = Pe32ParticleKind::charmSparkle;
        p.pos = {basePos.x + dx, basePos.y + dy, std::max(0, basePos.z + dz)};
        p.vx = 0;
        p.vy = 0;
        p.vz = 1;
        p.intensity = 96;
        p.lives = life;
        p.tag = tag;
        if (spawn(p))
            ++spawned;
    }
    return spawned;
}

bool Pe32ParticleManager::updateSingleParticle(Pe32Particle& p,
                                               std::vector<Pe32Particle>& pendingSpawns) {
    switch (p.kind) {
    case Pe32ParticleKind::spellCast: {
        // Exact 0x005468bb..0x005469c0 SpellCastParticle::Update.
        const bool baseAlive =
            pe32StepBaseParticle(p.pos, p.vx, p.vy, p.vz, worldSubW_, worldSubH_, worldSubD_);
        --p.vz;
        if (!baseAlive || p.pos.z <= 0)
            return false;

        p.intensity -= config_.castDecay;
        if (pe32ShouldSplitCastParticle(p.vz, p.intensity, config_.castDelay)) {
            --p.lives;
            if (p.lives <= 0)
                return false;

            p.intensity += config_.castBoost;
            const int speed = std::max(1, config_.castSpeed);
            int nvx = static_cast<int>((nextRandom() & 0x7fffffffu) % static_cast<std::uint32_t>(speed));
            const int rem = std::max(1, speed - nvx);
            int nvy = static_cast<int>((nextRandom() & 0x7fffffffu) % static_cast<std::uint32_t>(rem));
            if ((nextRandom() & 1u) != 0u)
                nvx = -nvx;
            if ((nextRandom() & 1u) != 0u)
                nvy = -nvy;
            p.vx = nvx;
            p.vy = nvy;
            p.vz = 0;

            if (p.canSpawnChild) {
                p.canSpawnChild = false;
                Pe32Particle child = p;
                child.vx = -nvx;
                child.vy = -nvy;
                child.canSpawnChild = false;
                pendingSpawns.push_back(child);
            }
        }
        return true;
    }

    case Pe32ParticleKind::bloodDroplet: {
        const bool baseAlive =
            pe32StepBaseParticle(p.pos, p.vx, p.vy, p.vz, worldSubW_, worldSubH_, worldSubD_);
        --p.vz;
        return baseAlive && p.pos.z > 0;
    }

    case Pe32ParticleKind::goreChunk: {
        if (!p.landed) {
            const bool baseAlive =
                pe32StepBaseParticle(p.pos, p.vx, p.vy, p.vz, worldSubW_, worldSubH_, worldSubD_);
            --p.vz;
            if (!baseAlive || p.pos.z <= 0) {
                p.pos.z = 0;
                p.vx = 0;
                p.vy = 0;
                p.vz = 0;
                p.landed = true;
            }
            return true;
        }
        if (p.floorTimer <= 1)
            return false;
        --p.floorTimer;
        return true;
    }

    case Pe32ParticleKind::pestFly: {
        const int dx = p.target.x - p.pos.x;
        const int dy = p.target.y - p.pos.y;
        const int dz = p.target.z - p.pos.z;
        const int dist = std::abs(dx) + std::abs(dy) + std::abs(dz);
        const int steer = (dist > config_.pestFlyMinDist) ? 1 : -1;
        auto wobble = [&]() -> int {
            if (config_.pestFlyRandom <= 0)
                return 0;
            const int span = config_.pestFlyRandom * 2 + 1;
            return static_cast<int>((nextRandom() & 0x7fffffffu) % static_cast<std::uint32_t>(span)) -
                   config_.pestFlyRandom;
        };
        const int ax = (dx != 0 ? (dx > 0 ? steer : -steer) : 0) + wobble();
        const int ay = (dy != 0 ? (dy > 0 ? steer : -steer) : 0) + wobble();
        const int az = (dz != 0 ? (dz > 0 ? steer : -steer) : 0) + wobble();
        p.vx = pe32ClampPestFlyVelocity(p.vx + ax, config_.pestFlyTopSpeed);
        p.vy = pe32ClampPestFlyVelocity(p.vy + ay, config_.pestFlyTopSpeed);
        p.vz = pe32ClampPestFlyVelocity(p.vz + az, config_.pestFlyTopSpeed);
        return pe32StepBaseParticle(p.pos, p.vx, p.vy, p.vz, worldSubW_, worldSubH_, worldSubD_);
    }

    case Pe32ParticleKind::ambientEffect: {
        const bool baseAlive =
            pe32StepBaseParticle(p.pos, p.vx, p.vy, p.vz, worldSubW_, worldSubH_, worldSubD_);
        if (!baseAlive || p.lives <= 1)
            return false;
        --p.lives;
        return true;
    }

    case Pe32ParticleKind::charmSparkle: {
        const bool baseAlive =
            pe32StepBaseParticle(p.pos, p.vx, p.vy, p.vz, worldSubW_, worldSubH_, worldSubD_);
        if (!baseAlive || p.lives <= 1)
            return false;
        --p.lives;
        return true;
    }
    }
    return false;
}

Pe32ParticleStepStats Pe32ParticleManager::stepTick() {
    Pe32ParticleStepStats stats;
    std::vector<Pe32Particle> pendingSpawns;

    // Exact 0x00545910 backwards traversal + O(1) swap-and-pop deletion.
    for (std::size_t idx = particles_.size(); idx > 0u; --idx) {
        const std::size_t slot = idx - 1u;
        ++stats.updated;
        if (!updateSingleParticle(particles_[slot], pendingSpawns)) {
            const std::size_t last = particles_.size() - 1u;
            if (slot < last) {
                particles_[slot] = particles_[last];
            }
            particles_.pop_back();
            ++stats.removed;
        }
    }

    for (const auto& child : pendingSpawns) {
        if (spawn(child))
            ++stats.spawnedChildren;
    }
    stats.activeAfter = particles_.size();
    return stats;
}

std::size_t Pe32ParticleManager::pruneKindNotInTags(Pe32ParticleKind kind,
                                                    const std::vector<std::uint32_t>& keepTags) {
    std::size_t removed = 0u;
    for (std::size_t idx = particles_.size(); idx > 0u; --idx) {
        const std::size_t slot = idx - 1u;
        if (particles_[slot].kind != kind)
            continue;
        if (std::find(keepTags.begin(), keepTags.end(), particles_[slot].tag) != keepTags.end())
            continue;
        const std::size_t last = particles_.size() - 1u;
        if (slot < last)
            particles_[slot] = particles_[last];
        particles_.pop_back();
        ++removed;
    }
    return removed;
}

std::size_t Pe32ParticleManager::countKind(Pe32ParticleKind kind) const {
    return static_cast<std::size_t>(std::count_if(
        particles_.begin(), particles_.end(),
        [kind](const Pe32Particle& p) { return p.kind == kind; }));
}

// ===========================================================================
// PE32 3D Midpoint-Displacement Fractal Lightning VFX Pool
// (0x004E08A0, 0x004E0F00, callers 0x00491810 & 0x004918B0)
// ===========================================================================
namespace {

inline int pe32WrapSubPositive(int value, int span) noexcept {
    if (span <= 0)
        return 0;
    int r = value % span;
    if (r < 0)
        r += span;
    return r;
}

// Exact 0x0040F7A0 / 0x0040FB00 signed toroidal sub-tile delta (to - from).
inline int pe32WrapSubDelta(int toVal, int fromVal, int span) noexcept {
    if (span <= 0)
        return toVal - fromVal;
    int d = (toVal - fromVal) % span;
    if (d < 0)
        d += span;
    if (static_cast<unsigned>(d) > static_cast<unsigned>(span) / 2u)
        d -= span;
    return d;
}

} // namespace

int pe32LightningMaxSegments(int subdivisions, int branchStyle) noexcept {
    int needed = 1;
    for (int i = 0; i < subdivisions; ++i) {
        needed += needed;
        if (branchStyle != -1)
            ++needed;
    }
    return needed;
}

Pe32LightningPool::Pe32LightningPool(int worldSubW, int worldSubH)
    : worldSubW_(std::max(1, worldSubW)), worldSubH_(std::max(1, worldSubH)) {
    segments_.reserve(64u);
}

bool Pe32LightningPool::spawnBolt(const Pe32LightningBoltParams& params, const PrngFn& rngNext) {
    // Exact 0x004E08A3..0x004E08EB worst-case capacity check (< 1024).
    const int maxNeeded = pe32LightningMaxSegments(params.subdivisions, params.branchStyle);
    if (static_cast<int>(segments_.size()) + maxNeeded >=
        static_cast<int>(kPe32LightningPoolCapacity)) {
        return false;
    }

    auto nextR = [&]() -> int {
        return rngNext ? static_cast<int>(rngNext() & 0x7fffffffu) : 0;
    };

    std::vector<Pe32LightningSegment3D> segs;
    std::vector<int> styles;
    segs.reserve(static_cast<std::size_t>(std::max(1, maxNeeded)));
    styles.reserve(static_cast<std::size_t>(std::max(1, maxNeeded)));
    segs.push_back(params.initial);
    styles.push_back(params.style);

    // Exact 0x004E0957..0x004E0E20 subdivision + optional fork loop.
    for (int iter = 0; iter < params.subdivisions; ++iter) {
        // Step 1 (0x004E0957..0x004E0B26): optional branch spawn on iter > 1 when branchStyle != -1.
        if (iter > 1 && params.branchStyle != -1 && segs.size() > 1u) {
            const int roll = nextR() % 100;
            if (roll >= 100 - params.branchChancePercent) {
                const int parentIdx = nextR() % static_cast<int>(segs.size() - 1u);
                const auto parent = segs[static_cast<std::size_t>(parentIdx)];

                // Copy last segment to back, overwrite [count - 1] with branch & branchStyle.
                segs.push_back(segs.back());
                styles.push_back(styles.back());
                const std::size_t branchSlot = segs.size() - 2u;
                styles[branchSlot] = params.branchStyle;

                Pe32LightningSegment3D branch{};
                branch.x0 = parent.x1;
                branch.y0 = parent.y1;
                branch.z0 = parent.z1;

                // X endpoint (0x004E09F2..0x004E0A6A)
                const int rx = 50 + (nextR() % 100);
                const int px0 = pe32WrapSubPositive(parent.x0, worldSubW_);
                const int px1 = pe32WrapSubPositive(parent.x1, worldSubW_);
                const int pdx = pe32WrapSubDelta(px1, px0, worldSubW_);
                branch.x1 = px1 + (pdx * rx) / 100;

                // Y endpoint (0x004E0A6D..0x004E0AE6)
                const int ry = 50 + (nextR() % 100);
                const int py0 = pe32WrapSubPositive(parent.y0, worldSubH_);
                const int py1 = pe32WrapSubPositive(parent.y1, worldSubH_);
                const int pdy = pe32WrapSubDelta(py1, py0, worldSubH_);
                branch.y1 = py1 + (pdy * ry) / 100;

                // Z endpoint (0x004E0AE9..0x004E0B1F)
                const int rz = 50 + (nextR() % 100);
                const int pdz = parent.z1 - parent.z0;
                branch.z1 = parent.z1 + (pdz * rz) / 100;

                segs[branchSlot] = branch;
            }
        }

        // Step 2 (0x004E0B2A..0x004E0E09): backwards midpoint-displacement split.
        const int snapshotCount = static_cast<int>(segs.size());
        for (int idx = snapshotCount - 1; idx >= 0; --idx) {
            auto& cur = segs[static_cast<std::size_t>(idx)];
            const int x0 = pe32WrapSubPositive(cur.x0, worldSubW_);
            const int x1 = pe32WrapSubPositive(cur.x1, worldSubW_);
            const int dx = pe32WrapSubDelta(x1, x0, worldSubW_);
            int midX = pe32WrapSubPositive(x0 + dx / 2, worldSubW_);

            const int y0 = pe32WrapSubPositive(cur.y0, worldSubH_);
            const int y1 = pe32WrapSubPositive(cur.y1, worldSubH_);
            const int dy = pe32WrapSubDelta(y1, y0, worldSubH_);
            int midY = pe32WrapSubPositive(y0 + dy / 2, worldSubH_);

            const int z0 = cur.z0;
            const int z1 = cur.z1;
            const int dz = z1 - z0;
            int midZ = z0 + dz / 2;

            const int ax = std::abs(dx);
            const int ay = std::abs(dy);
            const int az = std::abs(dz);
            if (ax <= kPe32LightningMinSplitXY &&
                ay <= kPe32LightningMinSplitXY &&
                az <= kPe32LightningMinSplitZ) {
                continue;
            }

            // X jitter (0x004E0C79..0x004E0CEB)
            const int spanX = (ay + az) / 2;
            const int jx = ((nextR() % (spanX + 1)) - spanX / 2) * params.jitterPercent / 100;
            midX = pe32WrapSubPositive(midX + jx, worldSubW_);

            // Y jitter (0x004E0CEB..0x004E0D50)
            const int spanY = (ax + az) / 2;
            const int jy = ((nextR() % (spanY + 1)) - spanY / 2) * params.jitterPercent / 100;
            midY = pe32WrapSubPositive(midY + jy, worldSubH_);

            // Z jitter (0x004E0D50..0x004E0D9E)
            const int spanZ = (ay + ax) / 2;
            const int jz = ((nextR() % (spanZ + 1)) - spanZ / 2) * params.jitterPercent / 100;
            midZ += jz;

            // Append second half [mid -> end] and truncate current segment to [start -> mid].
            const int segStyle = styles[static_cast<std::size_t>(idx)];
            cur.x1 = midX;
            cur.y1 = midY;
            cur.z1 = midZ;
            segs.push_back(Pe32LightningSegment3D{midX, midY, midZ, x1, y1, z1});
            styles.push_back(segStyle);
        }
    }

    // Exact 0x004E0E26..0x004E0EBC commit into pool.
    for (std::size_t k = 0u; k < segs.size(); ++k) {
        if (segments_.size() >= kPe32LightningPoolCapacity)
            return false;
        Pe32LightningPoolSegment entry;
        entry.seg = segs[k];
        entry.remainingTicks = params.lifetime + 1;
        entry.style = styles[k];
        entry.param20 = params.param20;
        entry.param24 = params.param24;
        segments_.push_back(entry);
    }
    return true;
}

bool Pe32LightningPool::spawnSkyStrike(Pe32SubTilePos impactSub,
                                       int lifetime,
                                       bool forked,
                                       const PrngFn& rngNext) {
    Pe32LightningBoltParams p;
    p.initial = {impactSub.x, impactSub.y, impactSub.z + kPe32SkyLightningHeightOffsetSub,
                 impactSub.x, impactSub.y, impactSub.z};
    p.lifetime = lifetime;
    p.style = 0;
    p.param20 = 0;
    p.param24 = 0;
    p.subdivisions = 4;
    p.jitterPercent = 32;
    p.branchStyle = forked ? 0 : -1;
    p.branchChancePercent = 50;
    return spawnBolt(p, rngNext);
}

bool Pe32LightningPool::spawnEntityArc(Pe32SubTilePos fromSub,
                                       Pe32SubTilePos toSub,
                                       int lifetime,
                                       int style,
                                       int param20,
                                       int param24,
                                       int subdivisions,
                                       int jitterPercent,
                                       const PrngFn& rngNext) {
    // Exact 0x00491914..0x00491940 wrap target XY into [0, worldSub).
    const int tx = pe32WrapSubPositive(toSub.x, worldSubW_);
    const int ty = pe32WrapSubPositive(toSub.y, worldSubH_);
    const Pe32LightningSegment3D seg{fromSub.x, fromSub.y, fromSub.z, tx, ty, toSub.z};
    if (subdivisions <= 0 || jitterPercent <= 0) {
        // Exact 0x0049195F / 0x00491967 -> 0x004E0850 single unsubdivided segment.
        if (segments_.size() >= kPe32LightningPoolCapacity)
            return false;
        segments_.push_back(
            Pe32LightningPoolSegment{seg, lifetime + 1, style, param20, param24});
        return true;
    }
    Pe32LightningBoltParams p;
    p.initial = seg;
    p.lifetime = lifetime;
    p.style = style;
    p.param20 = param20;
    p.param24 = param24;
    p.subdivisions = subdivisions;
    p.jitterPercent = jitterPercent;
    p.branchStyle = -1;
    p.branchChancePercent = 50;
    return spawnBolt(p, rngNext);
}

std::size_t Pe32LightningPool::stepTick() {
    // Exact 0x004E0F00..0x004E0F4D forward scan with swap-with-last removal.
    std::size_t removed = 0u;
    std::size_t idx = 0u;
    while (idx < segments_.size()) {
        auto& entry = segments_[idx];
        --entry.remainingTicks;
        if (entry.remainingTicks <= 0) {
            if (idx + 1u < segments_.size())
                segments_[idx] = segments_.back();
            segments_.pop_back();
            ++removed;
            continue;
        }
        ++idx;
    }
    return removed;
}

std::vector<Pe32FloatingDigitSpawn> pe32BuildFloatingNumberDigits(
    Pe32TileCoord cell,
    int value,
    int terrainHeightSub) {
    // Exact Chaos.exe 0x0049D720 (EffectManager::SpawnFloatingNumber):
    //   - Rejects value >= 0x3e8 (1000) and guards negative values (< 0).
    //   - Sub-tile anchor (0x0049D746..0x0049D793): (x*32 + 16, y*32 + 16, z*16),
    //     raised by TerrainDef+0x94 when tile is non-air (0x00496AB5..0x00496ACC).
    //   - Effect::Setup[0x52] (0x00496B0E..0x00496B1A) plays one-shot EFFECTS5.ani
    //     sequence = effectani[aniOrdinal].AnimationNo + digit:
    //       ANI_82 (0x52) = 12, ANI_83 (0x53) = 22, ANI_84 (0x54) = 32,
    //       ANI_85 (0x55) = 42, ANI_86 (0x56) = 52.
    std::vector<Pe32FloatingDigitSpawn> out;
    if (value < 0 || value > kPe32FloatingNumberMaxValue)
        return out;

    const Pe32SubTilePos fine{
        cell.x * 32 + 16,
        cell.y * 32 + 16,
        cell.z * 16 + std::max(0, terrainHeightSub),
    };
    auto makeDigit = [&](std::uint32_t aniOrdinal, std::uint32_t baseSeq, int digitVal) {
        const auto d = static_cast<std::uint32_t>(digitVal);
        return Pe32FloatingDigitSpawn{
            kPe32EffectTypeDigit,
            aniOrdinal,
            d,
            baseSeq + d,
            fine,
            cell,
        };
    };

    if (value < 10) {
        // 0x0049D7A1..0x0049D7D5: single centered digit via ANI_83 (0x53).
        out.reserve(1u);
        out.push_back(makeDigit(kPe32FloatingDigitAniCenter, 22u, value));
    } else if (value < 100) {
        // 0x0049D7DD..0x0049D83E: two digits via ANI_85 (0x55 tens) & ANI_86 (0x56 ones).
        out.reserve(2u);
        out.push_back(makeDigit(kPe32FloatingDigitAni2Left, 42u, value / 10));
        out.push_back(makeDigit(kPe32FloatingDigitAni2Right, 52u, value % 10));
    } else {
        // 0x0049D84F..0x0049D8FF: three digits via ANI_82 (0x52 hundreds),
        // ANI_83 (0x53 tens), and ANI_84 (0x54 ones).
        const int hundreds = value / 100;
        const int rem = value - hundreds * 100;
        out.reserve(3u);
        out.push_back(makeDigit(kPe32FloatingDigitAni3Left, 12u, hundreds));
        out.push_back(makeDigit(kPe32FloatingDigitAniCenter, 22u, rem / 10));
        out.push_back(makeDigit(kPe32FloatingDigitAni3Right, 32u, rem % 10));
    }
    return out;
}

} // namespace mnm::render
