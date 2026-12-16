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

} // namespace mnm::render
