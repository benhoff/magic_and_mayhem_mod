#include "pure_native_battle_audio.hpp"
#include "../../assets/asset_file.hpp"
#include <QMediaDevices>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mnm::shell {
namespace {

constexpr std::uint32_t kSpellCureId = 41u;
constexpr std::uint32_t kSpellBloodLustId = 42u;
constexpr std::uint32_t kSpellMagicSphereId = 73u;
constexpr std::int32_t kSoundAmbientCricketsId = 1015;
constexpr std::int32_t kSoundAmbientWaterId = 1021;
constexpr std::int32_t kSoundAmbientPortalId = 1040;
constexpr std::int32_t kSoundPortalOpenId = 1044;
constexpr std::int32_t kChannelSilenceFloor = -5000;
constexpr std::uint32_t kSpellFireballId = 71u;
constexpr std::uint32_t kSpellLightningId = 87u;
constexpr std::uint32_t kSpellMeteorId = 34u;
constexpr std::uint32_t kSpellAreaHazardId = 33u;
constexpr std::uint32_t kSpellTotemId = 69u;
constexpr std::uint32_t kSpellBuryId = 38u;
constexpr std::uint32_t kSpellDisenchantId = 43u;
constexpr std::uint32_t kSpellTeleportId = 55u;
constexpr std::uint32_t kSpellInvisibilityId = 85u;
constexpr std::uint32_t kSpellGorgonStareId = 46u;
constexpr std::uint32_t kSpellLevitateId = 80u;
constexpr std::uint32_t kSpellSubversionId = 54u;
constexpr std::uint32_t kSpellBuffId = 74u;
constexpr std::uint32_t kSpellRangedShotId = 93u;
constexpr std::int32_t kSoundExplodeGroupId = 1026;
constexpr std::uint64_t kFootfallGlobalCadenceMs = 380u;
constexpr std::uint64_t kFootfallSpeciesCadenceMs = 450u;
constexpr std::uint64_t kIdleBarkIntervalMs = 7500u;
constexpr std::size_t kMaxPlayedHistory = 256u;

bool isAnchorVisibleToPlayer(const BattleAudioSnapshot::ActiveEventAnchor &a) {
  if (!a.valid || a.inDarkness)
    return false;
  if (a.fowVisibility.has_value() && *a.fowVisibility < 0)
    return false;
  return true;
}

} // namespace

BattleAudioCue audioCueForSpell(unsigned spellId) {
  if (mnm::command_session::isAnySummonSpell(spellId) || spellId == 52 || spellId == 86)
    return BattleAudioCue::summon;
  switch (spellId) {
  case 41: return BattleAudioCue::cure;
  case 42: return BattleAudioCue::bloodLust;
  case 73: return BattleAudioCue::magicSphere;
  case 62:
  case 71:
  case 89:
  case 99: return BattleAudioCue::fireball;
  case 72:
  case 87:
  case 88:
  case 100: return BattleAudioCue::lightning;
  case 34: return BattleAudioCue::meteor;
  case 33:
  case 35:
  case 58:
  case 65:
  case 68:
  case 75:
  case 76:
  case 77:
  case 81: return BattleAudioCue::areaHazard;
  case 69:
  case 70:
  case 91:
  case 92: return BattleAudioCue::totem;
  case 38: return BattleAudioCue::bury;
  case 43: return BattleAudioCue::disenchant;
  case 55: return BattleAudioCue::teleport;
  case 85: return BattleAudioCue::invisibility;
  case 46: return BattleAudioCue::gorgonStare;
  case 80: return BattleAudioCue::levitate;
  case 54:
  case 50:
  case 44:
  case 97: return BattleAudioCue::subversion;
  case 74:
  case 78:
  case 82:
  case 83:
  case 84: return BattleAudioCue::buff;
  case 60:
  case 79:
  case 90: return BattleAudioCue::fireball;
  case 93:
  case 94:
  case 95:
  case 96:
  case 98: return BattleAudioCue::rangedShot;
  default: return BattleAudioCue::magicSphere;
  }
}

mnm::audio::FootfallSurface inferFootfallSurface(
    const mnm::command_session::Continuation &c,
    const mnm::reconstruction::combat::Cell &pos,
    const std::vector<mnm::reconstruction::TerrainValidityRecord> *terrain,
    unsigned waterLevel) {
  // Exact Chaos.exe 0x005107e7..0x00510860 -> 0x00570e80 footfall surface lookup:
  //   1. Wet override when pos.z < waterLevel (cmpl %ecx, %esi; setg %dl where esi=waterLevel).
  //   2. Tile kind at (x, y, z), falling back to (x, y, z - 1) if 0 (or non-ground 0xf0 == 0).
  //   3. Little-endian uint32 at TTD record offset 0xf0: 1=grass, 2=hard, 3=marshy, 4=wood.
  if (waterLevel > 0u && pos.z < int(waterLevel))
    return mnm::audio::FootfallSurface::wet;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return mnm::audio::FootfallSurface::grass;
  const std::size_t totalCells =
      std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
  if (c.native.cells.size() < totalCells)
    return mnm::audio::FootfallSurface::grass;
  if (pos.x < 0 || pos.x >= dims.x || pos.y < 0 || pos.y >= dims.y ||
      pos.z < 0 || pos.z >= dims.z)
    return mnm::audio::FootfallSurface::grass;
  if (!terrain || terrain->empty())
    return mnm::audio::FootfallSurface::grass;

  auto surfaceFromKind = [&](std::uint16_t kind) -> std::uint32_t {
    if (kind == 0u || std::size_t(kind) >= terrain->size())
      return 0u;
    const auto &rec = (*terrain)[std::size_t(kind)];
    // TerrainValidityRecord::unknown_b1 starts at offset 0xb1; TTD surface dword is at 0xf0.
    constexpr std::size_t kOff = 0xf0u - 0xb1u;
    return std::uint32_t(std::to_integer<std::uint8_t>(rec.unknown_b1[kOff])) |
           (std::uint32_t(std::to_integer<std::uint8_t>(rec.unknown_b1[kOff + 1u])) << 8) |
           (std::uint32_t(std::to_integer<std::uint8_t>(rec.unknown_b1[kOff + 2u])) << 16) |
           (std::uint32_t(std::to_integer<std::uint8_t>(rec.unknown_b1[kOff + 3u])) << 24);
  };

  auto kindAt = [&](int z) -> std::uint16_t {
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(pos.y)) *
            std::size_t(dims.x) +
        std::size_t(pos.x);
    return c.native.cells[idx].kind;
  };

  std::uint32_t surfaceCode = surfaceFromKind(kindAt(pos.z));
  if (surfaceCode == 0u && pos.z > 0)
    surfaceCode = surfaceFromKind(kindAt(pos.z - 1));

  switch (surfaceCode) {
  case 1u: return mnm::audio::FootfallSurface::grass;
  case 2u: return mnm::audio::FootfallSurface::hard;
  case 3u: return mnm::audio::FootfallSurface::marshy;
  case 4u: return mnm::audio::FootfallSurface::wood;
  default: return mnm::audio::FootfallSurface::grass;
  }
}

BattleAudioSnapshot captureBattleAudioSnapshot(
    const mnm::command_session::Continuation &c,
    const std::optional<mnm::scene::BattleStatus> &status,
    const std::vector<std::uint8_t> *minimapVisibility,
    const std::vector<mnm::reconstruction::TerrainValidityRecord> *terrain,
    unsigned waterLevel) {
  BattleAudioSnapshot out;
  const auto dims = c.world.dimensions;
  auto cellFowVisibility = [&](int x, int y) -> std::optional<std::int8_t> {
    if (!minimapVisibility || minimapVisibility->empty() || dims.x <= 0 || dims.y <= 0)
      return std::nullopt;
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y)
      return std::nullopt;
    const std::size_t idx = std::size_t(y) * std::size_t(dims.x) + std::size_t(x);
    if (idx >= minimapVisibility->size())
      return std::nullopt;
    const std::uint8_t vis = (*minimapVisibility)[idx];
    if (vis >= 2u)
      return std::int8_t(0);    // Currently visible (above SoundsInDarkness=-65 threshold)
    if (vis == 1u)
      return std::int8_t(-96);  // Explored shroud (muffled per PE32 FOW formula)
    return std::int8_t(-127);   // Unexplored darkness (silenced per PE32 FOW formula)
  };
  const auto stats = mnm::encounter::statistics(c);
  out.hits = stats.hits;
  out.deaths = stats.deaths;
  for (std::size_t idx = 0; idx < c.native.projectiles.size(); ++idx) {
    const auto &pr = c.native.projectiles[idx];
    if (!pr.active)
      continue;
    ++out.creatureProjectilesActive;
    int px = 0;
    int py = 0;
    if (pr.placement.active) {
      px = int(pr.placement.units[0]) / 32;
      py = int(pr.placement.units[1]) / 32;
    } else if (pr.attacker < c.world.creatures.size()) {
      px = c.world.creatures[pr.attacker].ai.position.x;
      py = c.world.creatures[pr.attacker].ai.position.y;
    }
    const auto fowVis = cellFowVisibility(px, py);
    const bool dark = fowVis.has_value() && *fowVis < 0;
    BattleAudioSnapshot::ActiveCreatureProjectile entry;
    entry.slot = std::uint32_t(idx);
    entry.generation = std::uint32_t(pr.generation);
    entry.spellId = std::uint32_t(pr.spell);
    entry.emitter = {float(px), float(py), dark, true, fowVis};
    if (pr.attacker < c.world.creatures.size()) {
      const auto &atk = c.world.creatures[pr.attacker];
      entry.attackerSpeciesId = std::uint32_t(atk.ai.type);
      entry.attackerOwner = std::int32_t(atk.ai.owner);
      entry.hasAttacker = true;
    }
    out.activeCreatureProjectiles.push_back(entry);
  }
  for (const auto &obj : c.native.worldObjects) {
    if (!obj.active)
      continue;
    ++out.worldObjectsActive;
    const auto fowVis = cellFowVisibility(obj.position.x, obj.position.y);
    const bool dark = fowVis.has_value() && *fowVis < 0;
    BattleAudioSnapshot::ActiveWorldObject entry;
    entry.id = std::uint32_t(obj.id);
    entry.objectType = std::uint32_t(obj.objectType);
    entry.category = obj.category;
    entry.emitter = {float(obj.position.x), float(obj.position.y), dark, true, fowVis};
    out.activeWorldObjects.push_back(entry);
  }
  if (c.native.wizards) {
    const auto &w = *c.native.wizards;
    out.casts = w.casts;
    out.heals = w.heals;
    out.impacts = w.impacts;
    out.summons = w.summons;
    out.regeneration = w.regeneration;
    out.interruptions = w.interruptions;
    out.subversions = w.subversions;
    out.teleports = w.teleports;
    out.terrainEdits = w.terrainEdits;
    out.dispels = w.dispels;
    out.itemsCollected = w.strategic.itemsCollected;
    if (!w.admission.resource.empty())
      out.playerWizardMana = w.admission.resource[0];
    for (std::size_t idx = 0; idx < w.effects.size(); ++idx) {
      const auto &e = w.effects[idx];
      if (!e.active || e.spell == 0u)
        continue;
      if (e.extended) {
        int px = e.extended->aim.x;
        int py = e.extended->aim.y;
        if ((e.extended->kind == mnm::command_session::NativeExtendedEffectKind::areaProjectile ||
             e.extended->kind == mnm::command_session::NativeExtendedEffectKind::summonThrow) &&
            e.placement.active) {
          px = int(e.placement.units[0]) / 32;
          py = int(e.placement.units[1]) / 32;
        }
        const auto fowVis = cellFowVisibility(px, py);
        const bool dark = fowVis.has_value() && *fowVis < 0;
        const BattleAudioSnapshot::ActiveEventAnchor anchor{
            float(px), float(py), dark, true, fowVis};
        out.activeExtendedEffects.push_back({
            std::uint32_t(idx),
            std::uint32_t(e.generation),
            std::uint32_t(e.spell),
            e.extended->kind,
            anchor,
        });
        switch (e.extended->kind) {
        case mnm::command_session::NativeExtendedEffectKind::areaProjectile:
          ++out.extendedProjectileActive;
          out.lastFireballEmitter = anchor;
          break;
        case mnm::command_session::NativeExtendedEffectKind::lightning:
          ++out.extendedLightningActive;
          out.lastLightningEmitter = anchor;
          break;
        case mnm::command_session::NativeExtendedEffectKind::bombardment:
          ++out.extendedBombardmentActive;
          out.lastBombardmentEmitter = anchor;
          break;
        case mnm::command_session::NativeExtendedEffectKind::persistentZone:
          ++out.extendedHazardActive;
          out.lastHazardEmitter = anchor;
          out.activeLoopEmitters.push_back(
              {std::uint32_t(idx + 1u), e.spell, float(px), float(py), dark, fowVis});
          break;
        case mnm::command_session::NativeExtendedEffectKind::totem:
          ++out.extendedTotemActive;
          out.lastTotemEmitter = anchor;
          out.activeLoopEmitters.push_back(
              {std::uint32_t(idx + 1u), e.spell, float(px), float(py), dark, fowVis});
          break;
        default:
          break;
        }
      } else {
        BattleAudioSnapshot::ActiveEventAnchor anchor;
        if (e.placement.active) {
          const int px = int(e.placement.units[0]) / 32;
          const int py = int(e.placement.units[1]) / 32;
          const auto fowVis = cellFowVisibility(px, py);
          anchor = {float(px), float(py), fowVis.has_value() && *fowVis < 0, true, fowVis};
        } else if ((e.spell == 41u || e.spell == 42u) &&
                   e.cure.target < c.world.creatures.size()) {
          const auto &tpos = c.world.creatures[e.cure.target].ai.position;
          const auto fowVis = cellFowVisibility(tpos.x, tpos.y);
          anchor = {float(tpos.x), float(tpos.y), fowVis.has_value() && *fowVis < 0, true, fowVis};
        }
        out.activeExtendedEffects.push_back({
            std::uint32_t(idx),
            std::uint32_t(e.generation),
            std::uint32_t(e.spell),
            mnm::command_session::NativeExtendedEffectKind::none,
            anchor,
        });
      }
    }
  }
  out.playerWizardAlive = false;
  out.enemyWizardAlive = false;
  for (std::size_t idx = 0; idx < c.world.creatures.size(); ++idx) {
    const auto &creature = c.world.creatures[idx];
    if (!creature.ai.active || creature.ai.health <= 0)
      continue;
    const bool dark = (creature.ai.owner != 0 && c.native.ownerVisibility &&
                       !creature.ai.visible[0]);
    const auto cellFow = cellFowVisibility(creature.ai.position.x, creature.ai.position.y);
    const std::optional<std::int8_t> fowVis =
        dark ? std::optional<std::int8_t>(cellFow.value_or(std::int8_t(-96))) : cellFow;
    const BattleAudioSnapshot::ActiveEventAnchor pos{
        float(creature.ai.position.x), float(creature.ai.position.y), dark, true, fowVis};
    BattleAudioSnapshot::ActiveCreatureHealth ch;
    ch.slot = std::uint32_t(idx);
    ch.health = std::uint32_t(creature.ai.health);
    ch.emitter = pos;
    ch.speciesId = std::uint32_t(creature.ai.type);
    ch.owner = std::int32_t(creature.ai.owner);
    ch.motion = creature.ai.motion;
    ch.flying = creature.ai.flying != 0u;
    ch.targetSlot = creature.ai.target;
    ch.surface = inferFootfallSurface(c, creature.ai.position, terrain, waterLevel);
    out.activeCreatureHealth.push_back(ch);
    if (creature.ai.type == 0) {
      if (creature.ai.owner == 0) {
        out.playerWizardAlive = true;
        out.playerWizardPos = pos;
      } else {
        out.enemyWizardAlive = true;
        out.enemyWizardPos = pos;
      }
    } else if (creature.ai.type < out.aliveBySpecies.size()) {
      ++out.aliveBySpecies[creature.ai.type];
      out.lastSpeciesPos[creature.ai.type] = pos;
    }
  }
  if (status) {
    out.result = status->result;
    if (!status->realmPowerSites.empty()) {
      for (const auto &site : status->realmPowerSites) {
        if (site.player >= 0 && !site.contested) {
          ++out.playerPowerSites;
          out.playerPowerSitePos = {
              float(site.stand.x), float(site.stand.y), false, true,
              cellFowVisibility(site.stand.x, site.stand.y)};
        }
      }
    } else if (status->power && status->power->player >= 0 && !status->power->contested) {
      out.playerPowerSites = 1u;
      out.playerPowerSitePos = {
          float(status->power->stand.x), float(status->power->stand.y), false, true,
          cellFowVisibility(status->power->stand.x, status->power->stand.y)};
    }
  }
  const auto simCues = mnm::encounter::simulationCues(c);
  out.simulationCues.reserve(simCues.size());
  for (const auto &cue : simCues) {
    if (cue.seq > out.simulationCueCursor)
      out.simulationCueCursor = cue.seq;
    const auto fowVis = cellFowVisibility(cue.position.x, cue.position.y);
    const bool dark = fowVis.has_value() && *fowVis < 0;
    const bool inBounds = dims.x > 0 && dims.y > 0 &&
                          cue.position.x >= 0 && cue.position.x < dims.x &&
                          cue.position.y >= 0 && cue.position.y < dims.y;
    BattleAudioSnapshot::ActiveSimulationCue entry;
    entry.seq = cue.seq;
    entry.kind = cue.kind;
    entry.spellOrCueId = std::uint32_t(cue.spellOrCueId);
    entry.actorSlot = std::uint32_t(cue.actorSlot);
    entry.auxArg = std::uint32_t(cue.auxArg);
    entry.emitter = {float(cue.position.x), float(cue.position.y), dark, inBounds, fowVis};
    out.simulationCues.push_back(entry);
  }
  return out;
}

TerrainAmbientState sampleTerrainAmbient(const mnm::scene::EncounterScene &scene) {
  TerrainAmbientState out;
  const auto &cam = scene.scene().camera();
  const auto &map = scene.scene().map().map();
  const auto &catalog = scene.scene().map().catalog();
  if (map.width == 0 || map.height == 0 || map.layers == 0 || map.cells.empty())
    return out;

  constexpr int kSampleRadius = 12;
  const int cx = std::clamp(int(std::lround(cam.column)), 0, int(map.width) - 1);
  const int cy = std::clamp(int(std::lround(cam.row)), 0, int(map.height) - 1);
  const int xMin = std::max(0, cx - kSampleRadius);
  const int xMax = std::min(int(map.width) - 1, cx + kSampleRadius);
  const int yMin = std::max(0, cy - kSampleRadius);
  const int yMax = std::min(int(map.height) - 1, cy + kSampleRadius);

  const bool hasWaterLayer = cam.specialLayer > 0 && cam.specialLayer < map.layers;
  std::uint32_t landCells = 0;
  for (int y = yMin; y <= yMax; ++y) {
    for (int x = xMin; x <= xMax; ++x) {
      ++out.sampledCells;
      bool cellIsWater = false;
      if (hasWaterLayer) {
        // A cell is open water only when the water layer itself does not block
        // water AND no solid terrain sits at or above the water layer (otherwise
        // dry land above WaterLevel would be miscounted as open water).
        bool coveredAbove = false;
        for (std::uint32_t z = cam.specialLayer + 1u; z < map.layers; ++z) {
          const std::uint16_t aboveDef = map.cell(std::uint32_t(x), std::uint32_t(y), z).definition;
          if (aboveDef != 0) {
            coveredAbove = true;
            break;
          }
        }
        if (!coveredAbove) {
          const std::uint16_t def =
              map.cell(std::uint32_t(x), std::uint32_t(y), cam.specialLayer).definition;
          const bool blocksWater =
              def < catalog.records.size() && (catalog.records[def][0xa8] & 0x20u) != 0u;
          if (def == 0 || !blocksWater) {
            cellIsWater = true;
            ++out.openWaterCells;
            ++out.nonWaterCount;
          }
        }
      }
      if (!cellIsWater) {
        for (int z = int(map.layers) - 1; z >= 0; --z) {
          if (map.cell(std::uint32_t(x), std::uint32_t(y), std::uint32_t(z)).definition != 0) {
            ++landCells;
            break;
          }
        }
      }
    }
  }

  if (out.sampledCells > 0) {
    out.waterCoverage = float(out.openWaterCells) / float(out.sampledCells);
    out.landCoverage = float(landCells) / float(out.sampledCells);
  }
  // Exact Chaos.exe 0x004ff1d0 -> 0x004ff2b0 fallback: when the rendered water
  // layer reports nonWaterCount > 0 (SM10), keep subtle ambient Water (1021) active.
  if (hasWaterLayer && out.openWaterCells == 0u) {
    const std::uint32_t pe32WaterCount = scene.ambientNonWaterCount();
    if (pe32WaterCount > 0u) {
      out.nonWaterCount = pe32WaterCount;
      out.waterCoverage = std::clamp(float(pe32WaterCount) / 400.0f, 0.02f, 1.0f);
    }
  }

  // Compute open campaign portal proximity (within 24 tiles of camera center).
  // Places of Power are NOT portals and must not play the Portal ambient drone.
  constexpr float kPortalRange = 24.0f;
  float bestProx = 0.0f;
  auto considerPoint = [&](float px, float py) {
    const float d = std::hypot(px - float(cam.column), py - float(cam.row));
    if (d < kPortalRange)
      bestProx = std::max(bestProx, 1.0f - (d / kPortalRange));
  };
  if (const auto m = scene.missionStatus()) {
    for (const auto &p : m->portals) {
      if (p.open)
        considerPoint(float(p.arenaPosition.x), float(p.arenaPosition.y));
    }
  }
  out.portalProximity = std::clamp(bestProx, 0.0f, 1.0f);
  return out;
}

std::int32_t ambientAttenuationFromCoverage(float coverage,
                                            std::int32_t fullAttenuation,
                                            std::int32_t minAudibleAttenuation) {
  if (!std::isfinite(coverage) || coverage < 0.01f)
    return -10000;
  const float clamped = std::clamp(coverage, 0.01f, 1.0f);
  // Square-root curve gives gentle audibility near shorelines/portals without sudden jumps.
  const float gain = std::sqrt(clamped);
  const float atten = float(minAudibleAttenuation) +
                      gain * float(fullAttenuation - minAudibleAttenuation);
  return std::clamp<std::int32_t>(std::int32_t(std::lround(atten)), -10000, 0);
}

PureNativeBattleAudio::PureNativeBattleAudio(QObject *parent) : QObject(parent) {
  clock_.start();
}

PureNativeBattleAudio::~PureNativeBattleAudio() { stop(); }

std::uint64_t PureNativeBattleAudio::nowMs() const {
  return std::uint64_t(std::max<qint64>(0, clock_.elapsed())) + testClockOffsetMs_;
}

void PureNativeBattleAudio::recordPlayedEvent(std::int32_t catalogSoundId,
                                              std::uint32_t spellId,
                                              std::int32_t objectId,
                                              std::int32_t speciesId) {
  const std::int32_t concrete = (player_ && player_->lastPlayedSoundId().has_value())
                                    ? *player_->lastPlayedSoundId()
                                    : catalogSoundId;
  if (playedHistory_.size() >= kMaxPlayedHistory)
    playedHistory_.erase(playedHistory_.begin());
  playedHistory_.push_back(PlayedSoundEvent{
      catalogSoundId > 0 ? catalogSoundId : concrete,
      concrete,
      spellId,
      objectId,
      speciesId,
  });
}

std::vector<std::int32_t> PureNativeBattleAudio::recentPlayedSoundIds() const {
  std::vector<std::int32_t> ids;
  ids.reserve(playedHistory_.size());
  for (const auto &ev : playedHistory_)
    ids.push_back(ev.soundId);
  return ids;
}

bool PureNativeBattleAudio::start(const std::filesystem::path &assetsRoot,
                                  bool preferSilent) {
  stop();
  error_.clear();

  QAudioDevice audioDevice;
  std::uint32_t outputRate = 48000u;
  if (!preferSilent) {
    audioDevice = QMediaDevices::defaultAudioOutput();
    if (!audioDevice.isNull()) {
      const auto format = mnm::audio::selectOutputFormat(audioDevice, 48000);
      if (format.sampleRate() > 0)
        outputRate = std::uint32_t(format.sampleRate());
    }
  }

  try {
    auto catalog = mnm::audio::SoundCatalog::load(assetsRoot);
    auto storeResult = mnm::assets::AssetStore::create(assetsRoot);
    if (const auto *err = std::get_if<mnm::assets::Error>(&storeResult)) {
      error_ = QString::fromStdString(err->detail);
      return false;
    }
    auto store = std::get<mnm::assets::AssetStore>(std::move(storeResult));

    player_ = std::make_unique<mnm::audio::SoundCatalogPlayer>(
        std::move(catalog), std::move(store), outputRate, 64u * 1024u * 1024u);
    player_->setMuted(muted_);

    // Preload core system & staple spell sounds so first click/cast has zero disk hitch.
    const mnm::audio::SystemSoundCue preloadCues[] = {
        mnm::audio::SystemSoundCue::orderClick,
        mnm::audio::SystemSoundCue::spellClick,
        mnm::audio::SystemSoundCue::summonCast,
        mnm::audio::SystemSoundCue::castFail,
        mnm::audio::SystemSoundCue::castInterrupt,
        mnm::audio::SystemSoundCue::itemPickup,
        mnm::audio::SystemSoundCue::genericMeleeHit,
        mnm::audio::SystemSoundCue::creatureExplode,
        mnm::audio::SystemSoundCue::friendlyWizardDeath,
        mnm::audio::SystemSoundCue::enemyWizardDeath,
        mnm::audio::SystemSoundCue::manaRecharge,
        mnm::audio::SystemSoundCue::victorySting,
        mnm::audio::SystemSoundCue::defeatSting,
    };
    for (const auto cue : preloadCues) {
      const auto id = player_->catalog().systemCueSoundId(cue);
      if (id > 0)
        player_->preloadSoundId(id);
    }
    for (const std::int32_t ambientId :
         {kSoundAmbientCricketsId, kSoundAmbientWaterId, kSoundAmbientPortalId}) {
      player_->preloadSoundId(ambientId);
    }
    for (const std::uint32_t spellId :
         {kSpellCureId, kSpellMagicSphereId, kSpellBloodLustId, kSpellFireballId,
          kSpellLightningId}) {
      if (const auto id = player_->catalog().spellSoundId(spellId, mnm::audio::SpellSoundPhase::cast))
        player_->preloadSoundId(*id);
      if (const auto id =
              player_->catalog().spellSoundId(spellId, mnm::audio::SpellSoundPhase::impact))
        player_->preloadSoundId(*id);
    }
  } catch (const std::exception &e) {
    error_ = QString::fromUtf8(e.what());
    player_.reset();
    return false;
  }

  player_->setMuted(muted_);
  player_->setMasterVolume(masterVolume_);
  for (std::size_t i = 0; i < 4; ++i) {
    const auto ch = static_cast<mnm::audio::AudioChannel>(i);
    const std::int32_t effective =
        (channelVolumes_[i] <= kChannelSilenceFloor) ? -10000 : channelVolumes_[i];
    player_->setChannelVolume(ch, effective);
    player_->setChannelMuted(ch, channelMuted_[i]);
  }
  player_->setListener(listener_);

  output_ = std::make_unique<mnm::audio::QtOutput>(player_->device(), this);
  if (preferSilent || audioDevice.isNull() || !output_->start(audioDevice)) {
    output_->startSilent();
  }
  if (!output_->running()) {
    error_ = output_->lastError().isEmpty()
                 ? QStringLiteral("Failed to start native battle audio output")
                 : output_->lastError();
    stop();
    return false;
  }

  hasLastFootfall_ = false;
  lastFootfallMs_ = 0;
  lastSpeciesFootfallMs_.clear();
  lastIdleBarkMs_ = nowMs();
  idleBarkCursor_ = 0;
  return true;
}

void PureNativeBattleAudio::stop() {
  managedLoops_.clear();
  waterAmbientLoop_ = 0;
  natureAmbientLoop_ = 0;
  portalAmbientLoop_ = 0;
  ambientWaterVolume_ = -10000;
  ambientNatureVolume_ = -10000;
  ambientPortalVolume_ = -10000;
  hasLastFootfall_ = false;
  lastFootfallMs_ = 0;
  lastSpeciesFootfallMs_.clear();
  lastIdleBarkMs_ = 0;
  idleBarkCursor_ = 0;
  if (output_) {
    output_->stop();
    output_.reset();
  }
  if (player_) {
    player_->stopAllLoops();
    player_->stopAll();
    player_.reset();
  }
}

void PureNativeBattleAudio::setMuted(bool muted) {
  muted_ = muted;
  if (player_)
    player_->setMuted(muted_);
}

void PureNativeBattleAudio::setMasterVolume(std::int32_t attenuation) {
  masterVolume_ = std::clamp<std::int32_t>(attenuation, -10000, 0);
  if (player_)
    player_->setMasterVolume(masterVolume_);
}

std::size_t PureNativeBattleAudio::loadedCueCount() const {
  return player_ ? player_->cachedBufferCount() : 0;
}

std::size_t PureNativeBattleAudio::catalogEntryCount() const {
  return player_ ? player_->catalog().entryCount() : 0;
}

std::size_t PureNativeBattleAudio::playableEntryCount() const {
  return player_ ? player_->catalog().playableEntryCount() : 0;
}

std::size_t PureNativeBattleAudio::spellProfileCount() const {
  return player_ ? player_->catalog().spellProfileCount() : 0;
}

std::size_t PureNativeBattleAudio::activeLoopCount() const {
  return player_ ? player_->activeLoopCount() : 0;
}

std::size_t PureNativeBattleAudio::audibleLoopCount() const {
  return player_ ? player_->audibleLoopCount() : 0;
}

std::uint64_t PureNativeBattleAudio::playedCount() const {
  return player_ ? player_->playedCount() : 0;
}

std::uint64_t PureNativeBattleAudio::culledDistanceCount() const {
  return player_ ? player_->culledDistanceCount() : 0;
}

void PureNativeBattleAudio::setListener(const mnm::audio::SpatialListener2D &listener) {
  listener_ = listener;
  if (player_)
    player_->setListener(listener_);
}

bool PureNativeBattleAudio::playSpellAt(std::uint32_t spellId,
                                        mnm::audio::SpellSoundPhase phase,
                                        const mnm::audio::SpatialEmitter2D &emitter) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playSpellAt(spellId, phase, emitter, nowMs(), 80);
  if (ok) {
    lastCue_ = audioCueForSpell(spellId);
    const std::int32_t sid = player_->catalog().spellSoundId(spellId, phase).value_or(0);
    recordPlayedEvent(sid, spellId, -1, -1);
  }
  return ok;
}

bool PureNativeBattleAudio::playSpeciesAt(std::uint32_t speciesId,
                                          mnm::audio::SpeciesSoundAction action,
                                          const mnm::audio::SpatialEmitter2D &emitter,
                                          bool enemyWizard) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playSpeciesAt(speciesId, action, emitter, nowMs(), enemyWizard, 80);
  if (ok) {
    if (action == mnm::audio::SpeciesSoundAction::death)
      lastCue_ = (speciesId == 0) ? BattleAudioCue::wizardDeath : BattleAudioCue::creatureDeath;
    else if (action == mnm::audio::SpeciesSoundAction::meleeAttack ||
             action == mnm::audio::SpeciesSoundAction::rangedAttack)
      lastCue_ = BattleAudioCue::meleeHit;
    else if (action == mnm::audio::SpeciesSoundAction::summonAck)
      lastCue_ = BattleAudioCue::summon;
    const std::int32_t sid =
        player_->catalog().speciesSoundId(speciesId, action, enemyWizard).value_or(0);
    recordPlayedEvent(sid, 0u, -1, std::int32_t(speciesId));
  }
  return ok;
}

bool PureNativeBattleAudio::playObject(std::uint32_t objectId,
                                       mnm::audio::ObjectSoundAction action,
                                       std::int32_t volumeAttenuation,
                                       std::uint64_t cooldownMs) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playObject(objectId, action, nowMs(), volumeAttenuation, 0, cooldownMs);
  if (ok) {
    lastCue_ = BattleAudioCue::itemPickup;
    const std::int32_t sid = player_->catalog().objectSoundId(objectId, action).value_or(0);
    recordPlayedEvent(sid, 0u, std::int32_t(objectId), -1);
  }
  return ok;
}

bool PureNativeBattleAudio::playObjectAt(std::uint32_t objectId,
                                         mnm::audio::ObjectSoundAction action,
                                         const mnm::audio::SpatialEmitter2D &emitter,
                                         std::uint64_t cooldownMs) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playObjectAt(objectId, action, emitter, nowMs(), cooldownMs);
  if (ok) {
    lastCue_ = BattleAudioCue::itemPickup;
    const std::int32_t sid = player_->catalog().objectSoundId(objectId, action).value_or(0);
    recordPlayedEvent(sid, 0u, std::int32_t(objectId), -1);
  }
  return ok;
}

bool PureNativeBattleAudio::playFootfallAt(std::uint32_t speciesId,
                                           mnm::audio::FootfallSurface surface,
                                           const mnm::audio::SpatialEmitter2D &emitter,
                                           std::uint64_t cooldownMs) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok =
      player_->playSpeciesMovementAt(speciesId, surface, emitter, nowMs(), cooldownMs);
  if (ok) {
    const std::int32_t sid =
        player_->catalog().speciesMovementSoundId(speciesId, surface).value_or(0);
    recordPlayedEvent(sid, 0u, -1, std::int32_t(speciesId));
  }
  return ok;
}

bool PureNativeBattleAudio::playPe32SpellCast(
    std::uint32_t spellId,
    const std::optional<mnm::audio::SpatialEmitter2D> &emitter,
    bool isGlobal,
    std::uint64_t cooldownMs) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playPe32SpellCast(spellId, emitter, isGlobal, nowMs(), cooldownMs);
  if (ok) {
    lastCue_ = audioCueForSpell(spellId);
    const std::int32_t sid = mnm::audio::pe32SpellCastSoundId(spellId).value_or(0);
    recordPlayedEvent(sid, spellId, -1, -1);
  }
  return ok;
}

bool PureNativeBattleAudio::playPe32SoundId(std::int32_t soundId,
                                            std::int32_t volumeAttenuation,
                                            std::uint64_t cooldownMs) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playPe32SoundId(soundId, nowMs(), volumeAttenuation, 0, cooldownMs,
                                           mnm::audio::AudioChannel::spells);
  if (ok)
    recordPlayedEvent(soundId, 0u, -1, -1);
  return ok;
}

bool PureNativeBattleAudio::playSoundIdAt(std::int32_t soundId,
                                          const mnm::audio::SpatialEmitter2D &emitter,
                                          mnm::audio::AudioChannel channel,
                                          std::uint64_t cooldownMs) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playSoundIdAt(soundId, emitter, nowMs(), channel, cooldownMs);
  if (ok)
    recordPlayedEvent(soundId, 0u, -1, -1);
  return ok;
}

void PureNativeBattleAudio::syncLoops(
    const std::vector<BattleAudioSnapshot::ActiveLoopEmitter> &emitters) {
  if (!player_ || !running())
    return;
  std::unordered_map<std::uint64_t, BattleAudioSnapshot::ActiveLoopEmitter> active;
  active.reserve(emitters.size());
  for (const auto &e : emitters) {
    const std::uint64_t composite = (std::uint64_t(e.key) << 32) | std::uint64_t(e.spellId);
    active.emplace(composite, e);
  }
  for (auto it = managedLoops_.begin(); it != managedLoops_.end();) {
    if (active.find(it->first) == active.end()) {
      player_->stopLoop(it->second);
      it = managedLoops_.erase(it);
    } else {
      ++it;
    }
  }
  for (const auto &[composite, e] : active) {
    mnm::audio::SpatialEmitter2D em;
    em.x = e.x;
    em.y = e.y;
    em.inDarkness = e.inDarkness;
    em.baseAttenuation = -500;
    em.fowVisibility = e.fowVisibility;
    const auto it = managedLoops_.find(composite);
    if (it != managedLoops_.end()) {
      player_->updateLoop(it->second, em);
    } else {
      const auto handle = player_->startSpellLoop(e.spellId, em);
      if (handle != 0)
        managedLoops_.emplace(composite, handle);
    }
  }
}

void PureNativeBattleAudio::clearLoops() {
  managedLoops_.clear();
  waterAmbientLoop_ = 0;
  natureAmbientLoop_ = 0;
  portalAmbientLoop_ = 0;
  ambientWaterVolume_ = -10000;
  ambientNatureVolume_ = -10000;
  ambientPortalVolume_ = -10000;
  if (player_)
    player_->stopAllLoops();
}

std::size_t PureNativeBattleAudio::channelIndex(mnm::audio::AudioChannel channel) {
  const auto idx = static_cast<std::size_t>(channel);
  return idx < 4u ? idx : 1u;
}

void PureNativeBattleAudio::setChannelVolume(mnm::audio::AudioChannel channel,
                                             std::int32_t attenuation) {
  const std::size_t idx = channelIndex(channel);
  channelVolumes_[idx] = std::clamp<std::int32_t>(attenuation, -10000, 0);
  if (player_) {
    const std::int32_t effective =
        (channelVolumes_[idx] <= kChannelSilenceFloor) ? -10000 : channelVolumes_[idx];
    player_->setChannelVolume(channel, effective);
  }
}

std::int32_t PureNativeBattleAudio::channelVolume(mnm::audio::AudioChannel channel) const {
  return channelVolumes_[channelIndex(channel)];
}

void PureNativeBattleAudio::setChannelMuted(mnm::audio::AudioChannel channel, bool muted) {
  const std::size_t idx = channelIndex(channel);
  channelMuted_[idx] = muted;
  if (player_)
    player_->setChannelMuted(channel, muted);
}

bool PureNativeBattleAudio::channelMuted(mnm::audio::AudioChannel channel) const {
  return channelMuted_[channelIndex(channel)];
}

void PureNativeBattleAudio::syncAmbientBedLoop(mnm::audio::SoundCatalogPlayer::LoopHandle &handle,
                                               std::int32_t soundId,
                                               std::int32_t targetAttenuation) {
  if (!player_ || !running())
    return;
  if (handle == 0) {
    if (targetAttenuation <= -10000)
      return;
    handle = player_->startLoopSoundId(soundId, std::nullopt, mnm::audio::AudioChannel::ambient,
                                       targetAttenuation, 0);
    if (handle != 0 && (soundId == kSoundAmbientWaterId || soundId == kSoundAmbientPortalId)) {
      recordPlayedEvent(soundId, 0u, -1, -1);
    }
  } else {
    player_->setLoopVolume(handle, targetAttenuation, 0);
  }
}

void PureNativeBattleAudio::updateTerrainAmbient(const TerrainAmbientState &state) {
  terrainAmbient_ = state;
  const float scaledWater = std::min(1.0f, std::max(0.0f, state.waterCoverage) * 2.5f);
  const float natureFactor =
      std::max(0.0f, state.landCoverage) * (1.0f - 0.65f * std::clamp(state.waterCoverage, 0.0f, 1.0f));
  ambientWaterVolume_ = ambientAttenuationFromCoverage(scaledWater, -1350, -2900);
  ambientNatureVolume_ = ambientAttenuationFromCoverage(natureFactor, -2800, -3800);
  ambientPortalVolume_ = ambientAttenuationFromCoverage(state.portalProximity, -1350, -2900);

  syncAmbientBedLoop(waterAmbientLoop_, kSoundAmbientWaterId, ambientWaterVolume_);
  syncAmbientBedLoop(natureAmbientLoop_, kSoundAmbientCricketsId, ambientNatureVolume_);
  syncAmbientBedLoop(portalAmbientLoop_, kSoundAmbientPortalId, ambientPortalVolume_);
}

std::size_t PureNativeBattleAudio::ambientLoopCount() const {
  std::size_t n = 0;
  if (player_) {
    if (waterAmbientLoop_ != 0 && player_->isLoopActive(waterAmbientLoop_))
      ++n;
    if (natureAmbientLoop_ != 0 && player_->isLoopActive(natureAmbientLoop_))
      ++n;
    if (portalAmbientLoop_ != 0 && player_->isLoopActive(portalAmbientLoop_))
      ++n;
  }
  return n;
}

std::size_t PureNativeBattleAudio::audibleAmbientLoopCount() const {
  std::size_t n = 0;
  if (player_) {
    if (waterAmbientLoop_ != 0 && player_->loopVoiceInfo(waterAmbientLoop_).has_value())
      ++n;
    if (natureAmbientLoop_ != 0 && player_->loopVoiceInfo(natureAmbientLoop_).has_value())
      ++n;
    if (portalAmbientLoop_ != 0 && player_->loopVoiceInfo(portalAmbientLoop_).has_value())
      ++n;
  }
  return n;
}

std::optional<std::int32_t> PureNativeBattleAudio::lastSoundId() const {
  return player_ ? player_->lastPlayedSoundId() : std::nullopt;
}

bool PureNativeBattleAudio::playSystem(mnm::audio::SystemSoundCue cue,
                                       std::int32_t volumeAttenuation) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playSystem(cue, nowMs(), volumeAttenuation, 0, 50);
  if (ok)
    recordPlayedEvent(player_->catalog().systemCueSoundId(cue), 0u, -1, -1);
  return ok;
}

bool PureNativeBattleAudio::playSpell(std::uint32_t spellId,
                                      mnm::audio::SpellSoundPhase phase,
                                      std::int32_t volumeAttenuation) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playSpell(spellId, phase, nowMs(), volumeAttenuation, 0, 80);
  if (ok) {
    lastCue_ = audioCueForSpell(spellId);
    const std::int32_t sid = player_->catalog().spellSoundId(spellId, phase).value_or(0);
    recordPlayedEvent(sid, spellId, -1, -1);
  }
  return ok;
}

bool PureNativeBattleAudio::playSpecies(std::uint32_t speciesId,
                                        mnm::audio::SpeciesSoundAction action,
                                        bool enemyWizard,
                                        std::int32_t volumeAttenuation) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok =
      player_->playSpecies(speciesId, action, nowMs(), volumeAttenuation, 0, enemyWizard, 80);
  if (ok) {
    if (action == mnm::audio::SpeciesSoundAction::death)
      lastCue_ = (speciesId == 0) ? BattleAudioCue::wizardDeath : BattleAudioCue::creatureDeath;
    else if (action == mnm::audio::SpeciesSoundAction::meleeAttack ||
             action == mnm::audio::SpeciesSoundAction::rangedAttack)
      lastCue_ = BattleAudioCue::meleeHit;
    else if (action == mnm::audio::SpeciesSoundAction::summonAck)
      lastCue_ = BattleAudioCue::summon;
    const std::int32_t sid =
        player_->catalog().speciesSoundId(speciesId, action, enemyWizard).value_or(0);
    recordPlayedEvent(sid, 0u, -1, std::int32_t(speciesId));
  }
  return ok;
}

bool PureNativeBattleAudio::play(BattleAudioCue cue, std::int32_t volumeAttenuation) {
  if (!player_ || !running() || muted_)
    return false;

  const auto now = nowMs();
  bool ok = false;
  std::int32_t catalogSid = 0;
  std::uint32_t playedSpellId = 0;
  auto playSys = [&](mnm::audio::SystemSoundCue sc, std::uint64_t cd) {
    catalogSid = player_->catalog().systemCueSoundId(sc);
    return player_->playSystem(sc, now, volumeAttenuation, 0, cd);
  };
  auto playSp = [&](std::uint32_t spId, std::uint64_t cd) {
    playedSpellId = spId;
    catalogSid = player_->catalog().spellSoundId(spId, mnm::audio::SpellSoundPhase::cast).value_or(0);
    return player_->playSpell(spId, mnm::audio::SpellSoundPhase::cast, now, volumeAttenuation, 0,
                              cd);
  };
  switch (cue) {
  case BattleAudioCue::orderClick:
    ok = playSys(mnm::audio::SystemSoundCue::orderClick, 40);
    break;
  case BattleAudioCue::spellClick:
    ok = playSys(mnm::audio::SystemSoundCue::spellClick, 40);
    break;
  case BattleAudioCue::menuClick:
    ok = playSys(mnm::audio::SystemSoundCue::interfaceEnter, 40);
    break;
  case BattleAudioCue::summon:
    ok = playSys(mnm::audio::SystemSoundCue::summonCast, 80);
    break;
  case BattleAudioCue::cure:
    ok = playSp(kSpellCureId, 100);
    break;
  case BattleAudioCue::bloodLust:
    ok = playSp(kSpellBloodLustId, 100);
    break;
  case BattleAudioCue::magicSphere:
    ok = playSp(kSpellMagicSphereId, 90);
    break;
  case BattleAudioCue::castFail:
    ok = playSys(mnm::audio::SystemSoundCue::castFail, 100);
    break;
  case BattleAudioCue::meleeHit:
    ok = playSys(mnm::audio::SystemSoundCue::genericMeleeHit, 80);
    break;
  case BattleAudioCue::creatureDeath:
    ok = playSys(mnm::audio::SystemSoundCue::creatureExplode, 100);
    break;
  case BattleAudioCue::wizardDeath:
    ok = playSys(mnm::audio::SystemSoundCue::enemyWizardDeath, 180);
    break;
  case BattleAudioCue::manaPulse:
    ok = playSys(mnm::audio::SystemSoundCue::manaRecharge, 4000);
    break;
  case BattleAudioCue::victory:
    ok = playSys(mnm::audio::SystemSoundCue::victorySting, 250);
    break;
  case BattleAudioCue::defeat:
    ok = playSys(mnm::audio::SystemSoundCue::defeatSting, 250);
    break;
  case BattleAudioCue::rangedShot:
    ok = playSp(kSpellRangedShotId, 80);
    break;
  case BattleAudioCue::fireball:
    ok = playSp(kSpellFireballId, 90);
    break;
  case BattleAudioCue::lightning:
    ok = playSp(kSpellLightningId, 90);
    break;
  case BattleAudioCue::meteor:
    ok = playSp(kSpellMeteorId, 120);
    break;
  case BattleAudioCue::areaHazard:
    ok = playSp(kSpellAreaHazardId, 140);
    break;
  case BattleAudioCue::totem:
    ok = playSp(kSpellTotemId, 120);
    break;
  case BattleAudioCue::bury:
    ok = playSp(kSpellBuryId, 120);
    break;
  case BattleAudioCue::disenchant:
    ok = playSp(kSpellDisenchantId, 110);
    break;
  case BattleAudioCue::teleport:
    ok = playSp(kSpellTeleportId, 110);
    break;
  case BattleAudioCue::invisibility:
    ok = playSp(kSpellInvisibilityId, 110);
    break;
  case BattleAudioCue::gorgonStare:
    ok = playSp(kSpellGorgonStareId, 110);
    break;
  case BattleAudioCue::levitate:
    ok = playSp(kSpellLevitateId, 110);
    break;
  case BattleAudioCue::subversion:
    ok = playSp(kSpellSubversionId, 110);
    break;
  case BattleAudioCue::buff:
    ok = playSp(kSpellBuffId, 110);
    break;
  case BattleAudioCue::itemPickup:
    ok = playSys(mnm::audio::SystemSoundCue::itemPickup, 90);
    break;
  case BattleAudioCue::castInterrupt:
    ok = playSys(mnm::audio::SystemSoundCue::castInterrupt, 100);
    break;
  case BattleAudioCue::portalOpen:
    catalogSid = kSoundPortalOpenId;
    ok = player_->playSoundId(kSoundPortalOpenId, now, volumeAttenuation, 0, 120,
                              mnm::audio::AudioChannel::spells);
    break;
  }
  if (ok) {
    lastCue_ = cue;
    recordPlayedEvent(catalogSid, playedSpellId, -1, -1);
  }
  return ok;
}

void PureNativeBattleAudio::observeTransition(const BattleAudioSnapshot &before,
                                              const BattleAudioSnapshot &after) {
  if (!player_ || !running())
    return;
  player_->reapCompleted();
  syncLoops(after.activeLoopEmitters);

  if (muted_)
    return;

  // Outcome transition takes priority.
  if (before.result == mnm::scene::BattleResult::playing &&
      after.result != mnm::scene::BattleResult::playing) {
    clearLoops();
    if (after.result == mnm::scene::BattleResult::victory) {
      play(BattleAudioCue::wizardDeath, -350);
      play(BattleAudioCue::victory, -300);
    } else {
      playSystem(mnm::audio::SystemSoundCue::friendlyWizardDeath, -350);
      play(BattleAudioCue::defeat, -300);
    }
    return;
  }

  auto makeEmitter = [](const BattleAudioSnapshot::ActiveEventAnchor &a,
                        std::int32_t baseAtten) -> mnm::audio::SpatialEmitter2D {
    return {a.x, a.y, a.inDarkness, baseAtten, a.fowVisibility};
  };
  auto hasEffectSpell = [](const BattleAudioSnapshot &snap, std::uint32_t spellId) -> bool {
    return std::any_of(snap.activeExtendedEffects.begin(), snap.activeExtendedEffects.end(),
                       [&](const auto &e) { return e.spellId == spellId; });
  };

  // Species-specific summon acknowledgment when new creature(s) enter play.
  // Do not fall back to an unattenuated global summon cue when a positional
  // summon was already evaluated and culled by FOW or distance.
  if (after.summons > before.summons) {
    bool playedSpeciesAck = false;
    bool handledSpatially = false;
    for (std::uint32_t sp = 1; sp < after.aliveBySpecies.size(); ++sp) {
      if (after.aliveBySpecies[sp] > before.aliveBySpecies[sp]) {
        const auto &pos = after.lastSpeciesPos[sp];
        if (pos.valid) {
          handledSpatially = true;
          if (playSpeciesAt(sp, mnm::audio::SpeciesSoundAction::summonAck,
                            makeEmitter(pos, -500), false)) {
            playedSpeciesAck = true;
            break;
          }
        } else if (playSpecies(sp, mnm::audio::SpeciesSoundAction::summonAck, false, -500)) {
          playedSpeciesAck = true;
          break;
        }
      }
    }
    if (!playedSpeciesAck && !handledSpatially)
      play(BattleAudioCue::summon, -450);
  }
  if (after.interruptions > before.interruptions)
    play(BattleAudioCue::castInterrupt, -400);

  // Per-spell authentic audio for every newly spawned extended or classic wizard effect.
  bool handledExtendedLightning = false;
  bool handledExtendedBombardment = false;
  bool handledExtendedHazard = false;
  bool handledExtendedTotem = false;
  bool handledExtendedProjectileSpawn = false;
  bool handledExtendedProjectileImpact = false;
  std::vector<std::uint32_t> castSpellsPlayed;
  auto markCastPlayed = [&](std::uint32_t spellId) {
    if (spellId > 0u &&
        std::find(castSpellsPlayed.begin(), castSpellsPlayed.end(), spellId) ==
            castSpellsPlayed.end()) {
      castSpellsPlayed.push_back(spellId);
    }
  };
  auto wasCastPlayed = [&](std::uint32_t spellId) {
    return std::find(castSpellsPlayed.begin(), castSpellsPlayed.end(), spellId) !=
           castSpellsPlayed.end();
  };
  for (const auto &eff : after.activeExtendedEffects) {
    const bool alreadyActive = std::any_of(
        before.activeExtendedEffects.begin(), before.activeExtendedEffects.end(),
        [&](const auto &prev) {
          return prev.slot == eff.slot && prev.generation == eff.generation;
        });
    if (alreadyActive)
      continue;
    std::int32_t baseAtten = -450;
    switch (eff.kind) {
    case mnm::command_session::NativeExtendedEffectKind::lightning:
      handledExtendedLightning = true;
      baseAtten = -450;
      break;
    case mnm::command_session::NativeExtendedEffectKind::bombardment:
      handledExtendedBombardment = true;
      baseAtten = -450;
      break;
    case mnm::command_session::NativeExtendedEffectKind::persistentZone:
      handledExtendedHazard = true;
      baseAtten = -550;
      break;
    case mnm::command_session::NativeExtendedEffectKind::totem:
      handledExtendedTotem = true;
      baseAtten = -500;
      break;
    case mnm::command_session::NativeExtendedEffectKind::areaProjectile:
      handledExtendedProjectileSpawn = true;
      baseAtten = -450;
      break;
    case mnm::command_session::NativeExtendedEffectKind::summonThrow:
      baseAtten = -450;
      if (eff.emitter.valid) {
        playSoundIdAt(701, makeEmitter(eff.emitter, baseAtten), mnm::audio::AudioChannel::spells,
                      80u);
      } else if (player_->playSoundId(701, nowMs(), baseAtten, 0, 80u,
                                      mnm::audio::AudioChannel::spells)) {
        recordPlayedEvent(701, eff.spellId, -1, -1);
      }
      break;
    default:
      baseAtten = -450;
      break;
    }
    if (eff.spellId > 0u) {
      if (eff.emitter.valid) {
        playSpellAt(eff.spellId, mnm::audio::SpellSoundPhase::cast,
                    makeEmitter(eff.emitter, baseAtten));
      } else {
        playSpell(eff.spellId, mnm::audio::SpellSoundPhase::cast, baseAtten);
      }
      markCastPlayed(eff.spellId);
    }
  }

  // Direct simulation-emitted cues from admitCast / applyCureEffect / updateProjectile.
  bool handledCureCue = false;
  bool handledProjectileImpactCue = false;
  for (const auto &cue : after.simulationCues) {
    if (cue.seq <= before.simulationCueCursor)
      continue;
    switch (cue.kind) {
    case mnm::encounter::SimulationCueKind::cast: {
      if (cue.spellOrCueId == 0u || wasCastPlayed(cue.spellOrCueId))
        break;
      if ((mnm::command_session::isAnySummonSpell(cue.spellOrCueId) ||
           cue.spellOrCueId == 52u || cue.spellOrCueId == 86u) &&
          after.summons > before.summons) {
        markCastPlayed(cue.spellOrCueId);
        break;
      }
      if (cue.emitter.valid) {
        playSpellAt(cue.spellOrCueId, mnm::audio::SpellSoundPhase::cast,
                    makeEmitter(cue.emitter, -450));
      } else {
        playSpell(cue.spellOrCueId, mnm::audio::SpellSoundPhase::cast, -450);
      }
      markCastPlayed(cue.spellOrCueId);
      if (cue.spellOrCueId == kSpellCureId)
        handledCureCue = true;
      break;
    }
    case mnm::encounter::SimulationCueKind::effectCue: {
      if (cue.spellOrCueId == 0x3f3u) {
        if (!cue.emitter.valid || isAnchorVisibleToPlayer(cue.emitter))
          play(BattleAudioCue::castFail, -450);
      } else if (cue.spellOrCueId == 0x2dcu && !handledCureCue &&
                 !wasCastPlayed(kSpellCureId)) {
        if (cue.emitter.valid) {
          playSpellAt(kSpellCureId, mnm::audio::SpellSoundPhase::cast,
                      makeEmitter(cue.emitter, -450));
        } else {
          play(BattleAudioCue::cure, -450);
        }
        handledCureCue = true;
      }
      break;
    }
    case mnm::encounter::SimulationCueKind::cureFeedback: {
      if (!handledCureCue && !wasCastPlayed(kSpellCureId)) {
        if (cue.emitter.valid) {
          playSpellAt(kSpellCureId, mnm::audio::SpellSoundPhase::cast,
                      makeEmitter(cue.emitter, -450));
        } else {
          play(BattleAudioCue::cure, -450);
        }
        handledCureCue = true;
      }
      break;
    }
    case mnm::encounter::SimulationCueKind::visibleDamage: {
      if (!handledExtendedProjectileImpact) {
        const std::uint32_t spellId =
            cue.spellOrCueId > 0u ? cue.spellOrCueId : kSpellMagicSphereId;
        if (cue.emitter.valid) {
          playSpellAt(spellId, mnm::audio::SpellSoundPhase::impact,
                      makeEmitter(cue.emitter, -450));
        } else {
          playSpell(spellId, mnm::audio::SpellSoundPhase::impact, -450);
        }
        handledProjectileImpactCue = true;
      }
      break;
    }
    case mnm::encounter::SimulationCueKind::projectileFollow:
    case mnm::encounter::SimulationCueKind::visibilityNotice:
      break;
    }
  }
  // Exploding extended projectiles (Fireball 71, Super Fireball 62/89): play 1026 Explode on vanish.
  for (const auto &prev : before.activeExtendedEffects) {
    const bool stillActive = std::any_of(
        after.activeExtendedEffects.begin(), after.activeExtendedEffects.end(),
        [&](const auto &cur) {
          return cur.slot == prev.slot && cur.generation == prev.generation;
        });
    if (stillActive)
      continue;
    const bool isExplodingProjectile =
        prev.kind == mnm::command_session::NativeExtendedEffectKind::areaProjectile ||
        prev.spellId == 71u || prev.spellId == 62u || prev.spellId == 89u;
    if (!isExplodingProjectile)
      continue;
    handledExtendedProjectileImpact = true;
    const std::uint32_t impactSpell = (prev.spellId > 0u) ? prev.spellId : kSpellFireballId;
    if (prev.emitter.valid) {
      playSpellAt(impactSpell, mnm::audio::SpellSoundPhase::impact,
                  makeEmitter(prev.emitter, -450));
    } else {
      playSpell(impactSpell, mnm::audio::SpellSoundPhase::impact, -450);
    }
  }

  // Legacy counter-based fallbacks when callers did not populate activeExtendedEffects.
  if (after.terrainEdits > before.terrainEdits &&
      !wasCastPlayed(kSpellBuryId) &&
      !hasEffectSpell(before, kSpellBuryId) && !hasEffectSpell(after, kSpellBuryId)) {
    play(BattleAudioCue::bury, -400);
  }
  if (after.dispels > before.dispels &&
      !wasCastPlayed(kSpellDisenchantId) &&
      !hasEffectSpell(before, kSpellDisenchantId) && !hasEffectSpell(after, kSpellDisenchantId)) {
    play(BattleAudioCue::disenchant, -450);
  }
  if (after.teleports > before.teleports && !wasCastPlayed(kSpellTeleportId))
    play(BattleAudioCue::teleport, -450);
  if (after.subversions > before.subversions &&
      !wasCastPlayed(kSpellSubversionId) &&
      !hasEffectSpell(before, kSpellSubversionId) && !hasEffectSpell(after, kSpellSubversionId)) {
    play(BattleAudioCue::subversion, -450);
  }
  if (!handledExtendedLightning && after.activeExtendedEffects.empty() &&
      after.extendedLightningActive > before.extendedLightningActive) {
    if (after.lastLightningEmitter.valid)
      playSpellAt(kSpellLightningId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastLightningEmitter, -450));
    else
      play(BattleAudioCue::lightning, -450);
  }
  if (!handledExtendedBombardment && after.activeExtendedEffects.empty() &&
      after.extendedBombardmentActive > before.extendedBombardmentActive) {
    if (after.lastBombardmentEmitter.valid)
      playSpellAt(kSpellMeteorId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastBombardmentEmitter, -450));
    else
      play(BattleAudioCue::meteor, -450);
  }
  if (!handledExtendedHazard && after.activeExtendedEffects.empty() &&
      after.extendedHazardActive > before.extendedHazardActive) {
    if (after.lastHazardEmitter.valid)
      playSpellAt(kSpellAreaHazardId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastHazardEmitter, -550));
    else
      play(BattleAudioCue::areaHazard, -550);
  }
  if (!handledExtendedTotem && after.activeExtendedEffects.empty() &&
      after.extendedTotemActive > before.extendedTotemActive) {
    if (after.lastTotemEmitter.valid)
      playSpellAt(kSpellTotemId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastTotemEmitter, -500));
    else
      play(BattleAudioCue::totem, -500);
  }
  if (!handledExtendedProjectileSpawn && after.activeExtendedEffects.empty() &&
      after.extendedProjectileActive > before.extendedProjectileActive) {
    if (after.lastFireballEmitter.valid)
      playSpellAt(kSpellFireballId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastFireballEmitter, -500));
    else
      play(BattleAudioCue::fireball, -500);
  } else if (!handledExtendedProjectileImpact && before.activeExtendedEffects.empty() &&
             after.extendedProjectileActive < before.extendedProjectileActive &&
             before.lastFireballEmitter.valid) {
    // Fireball / Super Fireball detonation sound (1026 Explode group).
    playSpellAt(kSpellFireballId, mnm::audio::SpellSoundPhase::impact,
                makeEmitter(before.lastFireballEmitter, -450));
  }

  // Per-object authentic audio for all 123 world objects (OBJECT_0..122), plus creature eat cues.
  unsigned consumedWorldObjects = 0u;
  auto findAdjacentCreature = [&](const BattleAudioSnapshot::ActiveEventAnchor &objPos)
      -> const BattleAudioSnapshot::ActiveCreatureHealth * {
    const BattleAudioSnapshot::ActiveCreatureHealth *best = nullptr;
    float bestDist = 1.75f;
    auto scan = [&](const std::vector<BattleAudioSnapshot::ActiveCreatureHealth> &list) {
      for (const auto &c : list) {
        if (!c.emitter.valid)
          continue;
        const float d = std::hypot(c.emitter.x - objPos.x, c.emitter.y - objPos.y);
        if (d <= bestDist) {
          bestDist = d;
          best = &c;
        }
      }
    };
    scan(after.activeCreatureHealth);
    if (!best)
      scan(before.activeCreatureHealth);
    return best;
  };
  for (const auto &prev : before.activeWorldObjects) {
    const bool stillActive = std::any_of(
        after.activeWorldObjects.begin(), after.activeWorldObjects.end(),
        [&](const auto &cur) { return cur.id == prev.id; });
    if (stillActive)
      continue;
    ++consumedWorldObjects;
    const bool isFood = (prev.objectType <= 6u && prev.objectType != 5u);
    bool handledFoodEat = false;
    if (isFood && prev.emitter.valid) {
      if (const auto *eater = findAdjacentCreature(prev.emitter)) {
        const bool eaterIsEnemyWiz = (eater->speciesId == 0u && eater->owner != 0);
        const auto eatSid = player_->catalog().speciesSoundId(
            eater->speciesId, mnm::audio::SpeciesSoundAction::eat, eaterIsEnemyWiz);
        // Preserve Ale -> Drink (1028) when eaten by creatures without a dedicated eat/drink voice.
        const bool preserveDrink = (prev.objectType == 3u && eatSid == 1027);
        if (eatSid.has_value() && !preserveDrink) {
          playSpeciesAt(eater->speciesId, mnm::audio::SpeciesSoundAction::eat,
                        makeEmitter(prev.emitter, -450), eaterIsEnemyWiz);
          handledFoodEat = true;
        }
      }
    }
    if (!handledFoodEat) {
      if (prev.emitter.valid) {
        playObjectAt(prev.objectType, mnm::audio::ObjectSoundAction::activate,
                     makeEmitter(prev.emitter, -450), 60u);
      } else {
        playObject(prev.objectType, mnm::audio::ObjectSoundAction::activate, -450, 60u);
      }
    }
  }
  const unsigned deltaItems =
      (after.itemsCollected > before.itemsCollected) ? (after.itemsCollected - before.itemsCollected) : 0u;
  const bool legacyWorldObjectDropped =
      before.activeWorldObjects.empty() && after.worldObjectsActive < before.worldObjectsActive;
  if (deltaItems > consumedWorldObjects || legacyWorldObjectDropped)
    play(BattleAudioCue::itemPickup, -500);

  // Creature ranged projectiles + shooter rangedAttack vocalization (including Faun 97 -> 266).
  if (!after.activeCreatureProjectiles.empty()) {
    for (const auto &proj : after.activeCreatureProjectiles) {
      const bool alreadyActive = std::any_of(
          before.activeCreatureProjectiles.begin(), before.activeCreatureProjectiles.end(),
          [&](const auto &prev) {
            return prev.slot == proj.slot && prev.generation == proj.generation;
          });
      if (alreadyActive)
        continue;
      const std::uint32_t spellId =
          (proj.spellId >= 93u && proj.spellId <= 100u) ? proj.spellId : kSpellRangedShotId;
      if (spellId == 97u) {
        // Faun Hypnotic Gaze: play Faun rangedAttack (266 Faun pipes) instead of silent/dog gaze.
        const std::uint32_t sp = proj.hasAttacker ? proj.attackerSpeciesId : 19u;
        const bool isEnemyWiz = (sp == 0u && proj.attackerOwner != 0);
        if (proj.emitter.valid) {
          playSpeciesAt(sp, mnm::audio::SpeciesSoundAction::rangedAttack,
                        makeEmitter(proj.emitter, -550), isEnemyWiz);
        } else {
          playSpecies(sp, mnm::audio::SpeciesSoundAction::rangedAttack, isEnemyWiz, -550);
        }
        continue;
      }
      if (proj.hasAttacker && proj.attackerSpeciesId != 27u) {
        const bool isEnemyWiz = (proj.attackerSpeciesId == 0u && proj.attackerOwner != 0);
        const auto spSid = player_->catalog().speciesSoundId(
            proj.attackerSpeciesId, mnm::audio::SpeciesSoundAction::rangedAttack, isEnemyWiz);
        const auto projSid =
            player_->catalog().spellSoundId(spellId, mnm::audio::SpellSoundPhase::cast);
        if (spSid.has_value() && spSid != projSid) {
          if (proj.emitter.valid) {
            playSpeciesAt(proj.attackerSpeciesId, mnm::audio::SpeciesSoundAction::rangedAttack,
                          makeEmitter(proj.emitter, -600), isEnemyWiz);
          } else {
            playSpecies(proj.attackerSpeciesId, mnm::audio::SpeciesSoundAction::rangedAttack,
                        isEnemyWiz, -600);
          }
        }
      }
      if (proj.emitter.valid)
        playSpellAt(spellId, mnm::audio::SpellSoundPhase::cast, makeEmitter(proj.emitter, -600));
      else
        playSpell(spellId, mnm::audio::SpellSoundPhase::cast, -600);
    }
  } else if (after.creatureProjectilesActive > before.creatureProjectilesActive) {
    play(BattleAudioCue::rangedShot, -650);
  }
  if (!before.activeCreatureProjectiles.empty()) {
    for (const auto &prev : before.activeCreatureProjectiles) {
      const bool stillActive = std::any_of(
          after.activeCreatureProjectiles.begin(), after.activeCreatureProjectiles.end(),
          [&](const auto &cur) {
            return cur.slot == prev.slot && cur.generation == prev.generation;
          });
      if (stillActive)
        continue;
      const std::uint32_t spellId =
          (prev.spellId >= 93u && prev.spellId <= 100u) ? prev.spellId : kSpellRangedShotId;
      const std::int32_t impactAtten = (spellId == 99u) ? -450 : -650;
      if (prev.emitter.valid) {
        playSpellAt(spellId, mnm::audio::SpellSoundPhase::impact,
                    makeEmitter(prev.emitter, impactAtten));
      } else if (spellId == 99u) {
        playSpell(spellId, mnm::audio::SpellSoundPhase::impact, impactAtten);
      }
    }
  }
  if (!handledCureCue && after.heals > before.heals &&
      !hasEffectSpell(before, kSpellCureId) && !hasEffectSpell(after, kSpellCureId)) {
    play(BattleAudioCue::cure, -450);
  }
  if (!handledExtendedProjectileImpact && !handledProjectileImpactCue &&
      after.impacts > before.impacts)
    playSpell(kSpellMagicSphereId, mnm::audio::SpellSoundPhase::impact, -450);

  // Species-specific death sounds when creatures die (spatially localized when known).
  // Hellhound (species 8) and Phoenix (species 6) also emit authentic 1026 explosion SFX.
  // Do not fall back to a global cue when a positional death was culled by FOW/distance.
  const bool enemyWizDied = before.enemyWizardAlive && !after.enemyWizardAlive;
  const bool playerWizDied = before.playerWizardAlive && !after.playerWizardAlive;
  if (after.deaths > before.deaths || enemyWizDied || playerWizDied) {
    bool playedSpeciesDeath = false;
    bool handledSpatially = false;
    if (enemyWizDied) {
      if (before.enemyWizardPos.valid) {
        handledSpatially = true;
        playedSpeciesDeath = playSpeciesAt(0u, mnm::audio::SpeciesSoundAction::death,
                                           makeEmitter(before.enemyWizardPos, -400), true);
      }
      if (!playedSpeciesDeath) {
        playedSpeciesDeath = playSystem(mnm::audio::SystemSoundCue::enemyWizardDeath, -400);
      }
    } else if (playerWizDied) {
      if (before.playerWizardPos.valid) {
        handledSpatially = true;
        playedSpeciesDeath = playSpeciesAt(0u, mnm::audio::SpeciesSoundAction::death,
                                           makeEmitter(before.playerWizardPos, -400), false);
      }
      if (!playedSpeciesDeath) {
        playedSpeciesDeath = playSystem(mnm::audio::SystemSoundCue::friendlyWizardDeath, -400);
      }
    } else {
      auto findDeadSpeciesAnchor = [&](std::uint32_t sp) -> BattleAudioSnapshot::ActiveEventAnchor {
        for (const auto &prev : before.activeCreatureHealth) {
          if (prev.speciesId != sp)
            continue;
          const bool stillAlive = std::any_of(
              after.activeCreatureHealth.begin(), after.activeCreatureHealth.end(),
              [&](const auto &cur) { return cur.slot == prev.slot; });
          if (!stillAlive && prev.emitter.valid)
            return prev.emitter;
        }
        return before.lastSpeciesPos[sp];
      };
      for (std::uint32_t sp = 1; sp < before.aliveBySpecies.size(); ++sp) {
        if (before.aliveBySpecies[sp] > after.aliveBySpecies[sp]) {
          const auto pos = findDeadSpeciesAnchor(sp);
          if (pos.valid) {
            handledSpatially = true;
            if (playSpeciesAt(sp, mnm::audio::SpeciesSoundAction::death,
                              makeEmitter(pos, -450), false)) {
              playedSpeciesDeath = true;
            }
            if (sp == 8u || sp == 6u) {
              playSoundIdAt(kSoundExplodeGroupId, makeEmitter(pos, -400),
                            mnm::audio::AudioChannel::spells, 80u);
            }
          } else {
            if (playSpecies(sp, mnm::audio::SpeciesSoundAction::death, false, -450))
              playedSpeciesDeath = true;
            if (sp == 8u || sp == 6u)
              playPe32SoundId(kSoundExplodeGroupId, -400, 80u);
          }
          if (playedSpeciesDeath)
            break;
        }
      }
    }
    if (!playedSpeciesDeath && !handledSpatially)
      play(BattleAudioCue::creatureDeath, -450);
  }
  if (after.hits > before.hits) {
    if (!before.activeCreatureHealth.empty()) {
      bool foundDamaged = false;
      for (const auto &prev : before.activeCreatureHealth) {
        std::uint32_t nowHealth = 0;
        const BattleAudioSnapshot::ActiveEventAnchor *anchor = &prev.emitter;
        for (const auto &cur : after.activeCreatureHealth) {
          if (cur.slot == prev.slot) {
            nowHealth = cur.health;
            anchor = &cur.emitter;
            break;
          }
        }
        if (nowHealth < prev.health && anchor->valid) {
          foundDamaged = true;
          // Play nearest hostile melee attacker's swing vocalization alongside victim flinch.
          const BattleAudioSnapshot::ActiveCreatureHealth *bestAttacker = nullptr;
          bool bestTargeted = false;
          float bestDist = 3.5f;
          auto scanAttacker = [&](const std::vector<BattleAudioSnapshot::ActiveCreatureHealth> &list) {
            for (const auto &cand : list) {
              if (cand.slot == prev.slot || cand.owner == prev.owner || cand.speciesId == 27u ||
                  !cand.emitter.valid) {
                continue;
              }
              const float d = std::hypot(cand.emitter.x - anchor->x, cand.emitter.y - anchor->y);
              const bool targetingVictim = (cand.targetSlot == std::int32_t(prev.slot));
              const float maxReach = targetingVictim ? 3.5f : 2.5f;
              if (d > maxReach)
                continue;
              if (!bestAttacker || (targetingVictim && !bestTargeted) ||
                  (targetingVictim == bestTargeted && d < bestDist)) {
                bestAttacker = &cand;
                bestTargeted = targetingVictim;
                bestDist = d;
              }
            }
          };
          scanAttacker(after.activeCreatureHealth);
          if (!bestAttacker)
            scanAttacker(before.activeCreatureHealth);
          if (bestAttacker) {
            const bool atkEnemyWiz =
                (bestAttacker->speciesId == 0u && bestAttacker->owner != 0);
            playSpeciesAt(bestAttacker->speciesId, mnm::audio::SpeciesSoundAction::meleeAttack,
                          makeEmitter(bestAttacker->emitter, -550), atkEnemyWiz);
          }

          const bool isEnemyWiz = (prev.speciesId == 0u && prev.owner != 0);
          bool playedHit = false;
          if (prev.speciesId > 0u || prev.slot <= 1u) {
            playedHit = playSpeciesAt(prev.speciesId, mnm::audio::SpeciesSoundAction::flinch,
                                      makeEmitter(*anchor, -600), isEnemyWiz);
          }
          if (!playedHit) {
            const std::int32_t id =
                player_->catalog().systemCueSoundId(mnm::audio::SystemSoundCue::genericMeleeHit);
            if (id > 0 &&
                playSoundIdAt(id, makeEmitter(*anchor, -650),
                              mnm::audio::AudioChannel::creatures, 80u)) {
              playedHit = true;
            }
          }
          if (playedHit) {
            lastCue_ = BattleAudioCue::meleeHit;
            break;
          }
        }
      }
      if (!foundDamaged)
        play(BattleAudioCue::meleeHit, -650);
    } else {
      play(BattleAudioCue::meleeHit, -650);
    }
  }

  // Movement footfalls & flyer wingbeats (throttled cadence, visible living creatures only).
  const std::uint64_t now = nowMs();
  if (!after.activeCreatureHealth.empty() &&
      (!hasLastFootfall_ || (now >= lastFootfallMs_ && (now - lastFootfallMs_) >= kFootfallGlobalCadenceMs))) {
    const BattleAudioSnapshot::ActiveCreatureHealth *bestMover = nullptr;
    float bestMoverDist = float(player_->catalog().tuning().maxSoundDistance);
    for (const auto &cur : after.activeCreatureHealth) {
      if (cur.speciesId == 27u || !isAnchorVisibleToPlayer(cur.emitter))
        continue;
      bool moved = cur.motion || cur.flying;
      if (!moved) {
        for (const auto &prev : before.activeCreatureHealth) {
          if (prev.slot == cur.slot) {
            if (std::abs(cur.emitter.x - prev.emitter.x) > 0.01f ||
                std::abs(cur.emitter.y - prev.emitter.y) > 0.01f) {
              moved = true;
            }
            break;
          }
        }
      }
      if (!moved)
        continue;
      const auto spIt = lastSpeciesFootfallMs_.find(cur.speciesId);
      if (spIt != lastSpeciesFootfallMs_.end() && now >= spIt->second &&
          (now - spIt->second) < kFootfallSpeciesCadenceMs) {
        continue;
      }
      const float dist = std::hypot(cur.emitter.x - listener_.x, cur.emitter.y - listener_.y);
      if (dist < bestMoverDist) {
        bestMoverDist = dist;
        bestMover = &cur;
      }
    }
    if (bestMover &&
        playFootfallAt(bestMover->speciesId, bestMover->surface,
                       makeEmitter(bestMover->emitter, -750), 250u)) {
      hasLastFootfall_ = true;
      lastFootfallMs_ = now;
      lastSpeciesFootfallMs_[bestMover->speciesId] = now;
    }
  }

  // Periodic ambient idle barks (~7.5s cadence, visible living creatures only, -900 attenuation).
  if (!after.activeCreatureHealth.empty() && now >= lastIdleBarkMs_ &&
      (now - lastIdleBarkMs_) >= kIdleBarkIntervalMs) {
    std::vector<const BattleAudioSnapshot::ActiveCreatureHealth *> idleCandidates;
    std::vector<const BattleAudioSnapshot::ActiveCreatureHealth *> fallbackCandidates;
    for (const auto &cur : after.activeCreatureHealth) {
      if (cur.speciesId == 27u || !isAnchorVisibleToPlayer(cur.emitter))
        continue;
      if (!cur.motion)
        idleCandidates.push_back(&cur);
      fallbackCandidates.push_back(&cur);
    }
    const auto &pool = !idleCandidates.empty() ? idleCandidates : fallbackCandidates;
    if (!pool.empty()) {
      const auto *cand = pool[idleBarkCursor_++ % pool.size()];
      const bool isEnemyWiz = (cand->speciesId == 0u && cand->owner != 0);
      if (playSpeciesAt(cand->speciesId, mnm::audio::SpeciesSoundAction::idle,
                        makeEmitter(cand->emitter, -900), isEnemyWiz)) {
        lastIdleBarkMs_ = now;
      }
    }
  }

  if (after.playerPowerSites > before.playerPowerSites) {
    // Immediate audible Place-of-Power charging chime when player occupies a site.
    play(BattleAudioCue::manaPulse, -550);
  } else {
    const bool enemyOnlyManaRegen =
        before.playerWizardMana.has_value() && after.playerWizardMana.has_value() &&
        *after.playerWizardMana <= *before.playerWizardMana;
    if (after.regeneration > before.regeneration &&
        (after.playerPowerSites > 0u || !enemyOnlyManaRegen)) {
      play(BattleAudioCue::manaPulse, after.playerPowerSites > 0u ? -900 : -1400);
    }
  }
}

} // namespace mnm::shell
