#include "pure_native_battle_audio.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::shell {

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
  case 46:
  case 101: return BattleAudioCue::gorgonStare;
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
  case 98:
  case 102: return BattleAudioCue::rangedShot;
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
  out.simulationTick = c.native.tick;
  const int localOwner =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? c.world.localOwner : 0;
  out.localOwner = localOwner;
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
    if (!w.admission.resource.empty()) {
      unsigned localActor = 0u;
      if (unsigned(localOwner) < w.controllers.size() &&
          w.controllers[unsigned(localOwner)].actor < w.admission.resource.size()) {
        localActor = w.controllers[unsigned(localOwner)].actor;
      } else {
        for (const auto &ctrl : w.controllers) {
          if (ctrl.actor < c.world.creatures.size() &&
              c.world.creatures[ctrl.actor].ai.owner == localOwner &&
              ctrl.actor < w.admission.resource.size()) {
            localActor = ctrl.actor;
            break;
          }
        }
      }
      out.playerWizardMana = w.admission.resource[localActor];
    }
    for (std::size_t idx = 0; idx < w.effects.size(); ++idx) {
      const auto &e = w.effects[idx];
      if (!e.active || e.spell == 0u)
        continue;
      if (e.extended) {
        int px = e.extended->aim.x;
        int py = e.extended->aim.y;
        if ((e.extended->kind == mnm::command_session::NativeExtendedEffectKind::areaProjectile ||
             e.extended->kind == mnm::command_session::NativeExtendedEffectKind::summonThrow ||
             e.extended->kind == mnm::command_session::NativeExtendedEffectKind::castDelivery) &&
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
            e.placement.active ? std::uint32_t(e.placement.type) : 0u,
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
    const bool dark = (creature.ai.owner != localOwner && c.native.ownerVisibility &&
                       !creature.ai.visible[unsigned(localOwner)]);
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
    const bool isWizardType =
        creature.ai.type == 0 ||
        (creature.ai.type >= 24 && creature.ai.type <= 26);
    const auto voiceForWizard = [&](std::uint32_t sp, int owner) -> std::uint8_t {
      if (sp == 24u) return 1u; // Mwiz (middle)
      if (sp == 25u) return 2u; // Owiz (old)
      if (sp == 26u) return 4u; // Fwiz (female)
      return owner == localOwner ? 0u : 3u; // Ywiz / Ewiz
    };
    if (isWizardType)
      ch.wizardVoice = voiceForWizard(std::uint32_t(creature.ai.type), creature.ai.owner);
    out.activeCreatureHealth.push_back(ch);
    if (isWizardType) {
      if (creature.ai.owner == localOwner) {
        out.playerWizardAlive = true;
        out.playerWizardPos = pos;
        out.playerWizardSpecies = std::uint32_t(creature.ai.type);
        out.playerWizardVoice = *ch.wizardVoice;
      } else {
        out.enemyWizardAlive = true;
        out.enemyWizardPos = pos;
        out.enemyWizardSpecies = std::uint32_t(creature.ai.type);
        out.enemyWizardVoice = *ch.wizardVoice;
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
  auto wrapAxis = [](int coord, int span) {
    int r = coord % span;
    return r < 0 ? r + span : r;
  };
  const int mapW = int(map.width);
  const int mapH = int(map.height);
  const int cx = wrapAxis(int(std::lround(cam.column)), mapW);
  const int cy = wrapAxis(int(std::lround(cam.row)), mapH);
  const int rX = std::min(kSampleRadius, std::max(0, (mapW - 1) / 2));
  const int rY = std::min(kSampleRadius, std::max(0, (mapH - 1) / 2));

  const bool hasWaterLayer = cam.specialLayer > 0 && cam.specialLayer < map.layers;
  std::uint32_t landCells = 0;
  for (int dy = -rY; dy <= rY; ++dy) {
    const int y = wrapAxis(cy + dy, mapH);
    for (int dx = -rX; dx <= rX; ++dx) {
      const int x = wrapAxis(cx + dx, mapW);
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
    float dx = std::abs(px - float(cam.column));
    float dy = std::abs(py - float(cam.row));
    if (map.width > 0)
      dx = std::min(dx, float(map.width) - dx);
    if (map.height > 0)
      dy = std::min(dy, float(map.height) - dy);
    const float d = std::hypot(dx, dy);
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

} // namespace mnm::shell
