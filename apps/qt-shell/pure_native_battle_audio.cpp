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

BattleAudioSnapshot captureBattleAudioSnapshot(
    const mnm::command_session::Continuation &c,
    const std::optional<mnm::scene::BattleStatus> &status,
    const std::vector<std::uint8_t> *minimapVisibility) {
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
    out.activeCreatureProjectiles.push_back(entry);
  }
  for (const auto &obj : c.native.worldObjects)
    if (obj.active)
      ++out.worldObjectsActive;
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
      if (!e.active || !e.extended)
        continue;
      const auto aim = e.extended->aim;
      const auto fowVis = cellFowVisibility(aim.x, aim.y);
      const bool dark = fowVis.has_value() && *fowVis < 0;
      const BattleAudioSnapshot::ActiveEventAnchor anchor{
          float(aim.x), float(aim.y), dark, true, fowVis};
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
            {std::uint32_t(idx + 1u), e.spell, float(aim.x), float(aim.y), dark, fowVis});
        break;
      case mnm::command_session::NativeExtendedEffectKind::totem:
        ++out.extendedTotemActive;
        out.lastTotemEmitter = anchor;
        out.activeLoopEmitters.push_back(
            {std::uint32_t(idx + 1u), e.spell, float(aim.x), float(aim.y), dark, fowVis});
        break;
      default:
        break;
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
    out.activeCreatureHealth.push_back(
        {std::uint32_t(idx), std::uint32_t(creature.ai.health), pos,
         std::uint32_t(creature.ai.type), std::int32_t(creature.ai.owner)});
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
  return std::uint64_t(std::max<qint64>(0, clock_.elapsed()));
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
    for (const std::uint32_t spellId : {kSpellCureId, kSpellMagicSphereId, kSpellBloodLustId}) {
      if (const auto id = player_->catalog().spellSoundId(spellId, mnm::audio::SpellSoundPhase::cast))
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
  if (ok)
    lastCue_ = audioCueForSpell(spellId);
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
  if (ok)
    lastCue_ = audioCueForSpell(spellId);
  return ok;
}

bool PureNativeBattleAudio::playPe32SoundId(std::int32_t soundId,
                                            std::int32_t volumeAttenuation,
                                            std::uint64_t cooldownMs) {
  if (!player_ || !running() || muted_)
    return false;
  return player_->playPe32SoundId(soundId, nowMs(), volumeAttenuation, 0, cooldownMs,
                                  mnm::audio::AudioChannel::spells);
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
  return player_->playSystem(cue, nowMs(), volumeAttenuation, 0, 50);
}

bool PureNativeBattleAudio::playSpell(std::uint32_t spellId,
                                      mnm::audio::SpellSoundPhase phase,
                                      std::int32_t volumeAttenuation) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playSpell(spellId, phase, nowMs(), volumeAttenuation, 0, 80);
  if (ok) {
    lastCue_ = audioCueForSpell(spellId);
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
  }
  return ok;
}

bool PureNativeBattleAudio::play(BattleAudioCue cue, std::int32_t volumeAttenuation) {
  if (!player_ || !running() || muted_)
    return false;

  const auto now = nowMs();
  bool ok = false;
  switch (cue) {
  case BattleAudioCue::orderClick:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::orderClick, now, volumeAttenuation, 0, 40);
    break;
  case BattleAudioCue::summon:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::summonCast, now, volumeAttenuation, 0, 80);
    break;
  case BattleAudioCue::cure:
    ok = player_->playSpell(kSpellCureId, mnm::audio::SpellSoundPhase::cast, now, volumeAttenuation,
                            0, 100);
    break;
  case BattleAudioCue::bloodLust:
    ok = player_->playSpell(kSpellBloodLustId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 100);
    break;
  case BattleAudioCue::magicSphere:
    ok = player_->playSpell(kSpellMagicSphereId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 90);
    break;
  case BattleAudioCue::castFail:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::castFail, now, volumeAttenuation, 0, 100);
    break;
  case BattleAudioCue::meleeHit:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::genericMeleeHit, now, volumeAttenuation, 0,
                             80);
    break;
  case BattleAudioCue::creatureDeath:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::creatureExplode, now, volumeAttenuation, 0,
                             100);
    break;
  case BattleAudioCue::wizardDeath:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::enemyWizardDeath, now, volumeAttenuation,
                             0, 180);
    break;
  case BattleAudioCue::manaPulse:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::manaRecharge, now, volumeAttenuation, 0,
                             4000);
    break;
  case BattleAudioCue::victory:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::victorySting, now, volumeAttenuation, 0,
                             250);
    break;
  case BattleAudioCue::defeat:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::defeatSting, now, volumeAttenuation, 0,
                             250);
    break;
  case BattleAudioCue::rangedShot:
    ok = player_->playSpell(kSpellRangedShotId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 80);
    break;
  case BattleAudioCue::fireball:
    ok = player_->playSpell(kSpellFireballId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 90);
    break;
  case BattleAudioCue::lightning:
    ok = player_->playSpell(kSpellLightningId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 90);
    break;
  case BattleAudioCue::meteor:
    ok = player_->playSpell(kSpellMeteorId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 120);
    break;
  case BattleAudioCue::areaHazard:
    ok = player_->playSpell(kSpellAreaHazardId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 140);
    break;
  case BattleAudioCue::totem:
    ok = player_->playSpell(kSpellTotemId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 120);
    break;
  case BattleAudioCue::bury:
    ok = player_->playSpell(kSpellBuryId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 120);
    break;
  case BattleAudioCue::disenchant:
    ok = player_->playSpell(kSpellDisenchantId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 110);
    break;
  case BattleAudioCue::teleport:
    ok = player_->playSpell(kSpellTeleportId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 110);
    break;
  case BattleAudioCue::invisibility:
    ok = player_->playSpell(kSpellInvisibilityId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 110);
    break;
  case BattleAudioCue::gorgonStare:
    ok = player_->playSpell(kSpellGorgonStareId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 110);
    break;
  case BattleAudioCue::levitate:
    ok = player_->playSpell(kSpellLevitateId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 110);
    break;
  case BattleAudioCue::subversion:
    ok = player_->playSpell(kSpellSubversionId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 110);
    break;
  case BattleAudioCue::buff:
    ok = player_->playSpell(kSpellBuffId, mnm::audio::SpellSoundPhase::cast, now,
                            volumeAttenuation, 0, 110);
    break;
  case BattleAudioCue::itemPickup:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::itemPickup, now, volumeAttenuation, 0, 90);
    break;
  case BattleAudioCue::castInterrupt:
    ok = player_->playSystem(mnm::audio::SystemSoundCue::castInterrupt, now, volumeAttenuation, 0,
                             100);
    break;
  }
  if (ok)
    lastCue_ = cue;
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
  if (after.terrainEdits > before.terrainEdits)
    play(BattleAudioCue::bury, -400);
  if (after.dispels > before.dispels)
    play(BattleAudioCue::disenchant, -450);
  if (after.teleports > before.teleports)
    play(BattleAudioCue::teleport, -450);
  if (after.subversions > before.subversions)
    play(BattleAudioCue::subversion, -450);
  if (after.itemsCollected > before.itemsCollected ||
      after.worldObjectsActive < before.worldObjectsActive)
    play(BattleAudioCue::itemPickup, -500);
  if (after.extendedLightningActive > before.extendedLightningActive) {
    if (after.lastLightningEmitter.valid)
      playSpellAt(kSpellLightningId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastLightningEmitter, -450));
    else
      play(BattleAudioCue::lightning, -450);
  }
  if (after.extendedBombardmentActive > before.extendedBombardmentActive) {
    if (after.lastBombardmentEmitter.valid)
      playSpellAt(kSpellMeteorId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastBombardmentEmitter, -450));
    else
      play(BattleAudioCue::meteor, -450);
  }
  if (after.extendedHazardActive > before.extendedHazardActive) {
    if (after.lastHazardEmitter.valid)
      playSpellAt(kSpellAreaHazardId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastHazardEmitter, -550));
    else
      play(BattleAudioCue::areaHazard, -550);
  }
  if (after.extendedTotemActive > before.extendedTotemActive) {
    if (after.lastTotemEmitter.valid)
      playSpellAt(kSpellTotemId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastTotemEmitter, -500));
    else
      play(BattleAudioCue::totem, -500);
  }
  if (after.extendedProjectileActive > before.extendedProjectileActive) {
    if (after.lastFireballEmitter.valid)
      playSpellAt(kSpellFireballId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastFireballEmitter, -500));
    else
      play(BattleAudioCue::fireball, -500);
  } else if (after.extendedProjectileActive < before.extendedProjectileActive &&
             before.lastFireballEmitter.valid) {
    // Fireball / Super Fireball detonation sound (1026 Explode group).
    playSpellAt(kSpellFireballId, mnm::audio::SpellSoundPhase::impact,
                makeEmitter(before.lastFireballEmitter, -450));
  }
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
      if (prev.emitter.valid) {
        playSpellAt(spellId, mnm::audio::SpellSoundPhase::impact,
                    makeEmitter(prev.emitter, -650));
      }
    }
  }
  if (after.heals > before.heals)
    play(BattleAudioCue::cure, -450);
  if (after.impacts > before.impacts)
    playSpell(kSpellMagicSphereId, mnm::audio::SpellSoundPhase::impact, -450);

  // Species-specific death sounds when creatures die (spatially localized when known).
  // Do not fall back to a global cue when a positional death was culled by FOW/distance.
  if (after.deaths > before.deaths) {
    bool playedSpeciesDeath = false;
    bool handledSpatially = false;
    if (before.enemyWizardAlive && !after.enemyWizardAlive) {
      if (before.enemyWizardPos.valid) {
        handledSpatially = true;
        playedSpeciesDeath = playSpeciesAt(0u, mnm::audio::SpeciesSoundAction::death,
                                           makeEmitter(before.enemyWizardPos, -400), true);
      } else {
        playedSpeciesDeath = playSystem(mnm::audio::SystemSoundCue::enemyWizardDeath, -400);
      }
    } else if (before.playerWizardAlive && !after.playerWizardAlive) {
      if (before.playerWizardPos.valid) {
        handledSpatially = true;
        playedSpeciesDeath = playSpeciesAt(0u, mnm::audio::SpeciesSoundAction::death,
                                           makeEmitter(before.playerWizardPos, -400), false);
      } else {
        playedSpeciesDeath = playSystem(mnm::audio::SystemSoundCue::friendlyWizardDeath, -400);
      }
    } else {
      for (std::uint32_t sp = 1; sp < before.aliveBySpecies.size(); ++sp) {
        if (before.aliveBySpecies[sp] > after.aliveBySpecies[sp]) {
          const auto &pos = before.lastSpeciesPos[sp];
          if (pos.valid) {
            handledSpatially = true;
            if (playSpeciesAt(sp, mnm::audio::SpeciesSoundAction::death,
                              makeEmitter(pos, -450), false)) {
              playedSpeciesDeath = true;
              break;
            }
          } else if (playSpecies(sp, mnm::audio::SpeciesSoundAction::death, false, -450)) {
            playedSpeciesDeath = true;
            break;
          }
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
                player_->playSoundIdAt(id, makeEmitter(*anchor, -650), nowMs(),
                                       mnm::audio::AudioChannel::creatures, 80)) {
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
