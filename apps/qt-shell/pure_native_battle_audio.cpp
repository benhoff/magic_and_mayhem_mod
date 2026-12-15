#include "pure_native_battle_audio.hpp"
#include "../../assets/asset_file.hpp"
#include <QMediaDevices>
#include <algorithm>
#include <stdexcept>

namespace mnm::shell {
namespace {

constexpr std::uint32_t kSpellCureId = 41u;
constexpr std::uint32_t kSpellBloodLustId = 42u;
constexpr std::uint32_t kSpellMagicSphereId = 73u;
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
    const std::optional<mnm::scene::BattleStatus> &status) {
  BattleAudioSnapshot out;
  const auto stats = mnm::encounter::statistics(c);
  out.hits = stats.hits;
  out.deaths = stats.deaths;
  for (const auto &pr : c.native.projectiles)
    if (pr.active)
      ++out.creatureProjectilesActive;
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
    for (const auto &e : w.effects) {
      if (!e.active || !e.extended)
        continue;
      switch (e.extended->kind) {
      case mnm::command_session::NativeExtendedEffectKind::areaProjectile:
        ++out.extendedProjectileActive;
        break;
      case mnm::command_session::NativeExtendedEffectKind::lightning:
        ++out.extendedLightningActive;
        break;
      case mnm::command_session::NativeExtendedEffectKind::bombardment:
        ++out.extendedBombardmentActive;
        break;
      case mnm::command_session::NativeExtendedEffectKind::persistentZone:
        ++out.extendedHazardActive;
        break;
      case mnm::command_session::NativeExtendedEffectKind::totem:
        ++out.extendedTotemActive;
        break;
      default:
        break;
      }
    }
  }
  out.playerWizardAlive = false;
  out.enemyWizardAlive = false;
  for (const auto &creature : c.world.creatures) {
    if (!creature.ai.active || creature.ai.health <= 0)
      continue;
    if (creature.ai.type == 0) {
      if (creature.ai.owner == 0)
        out.playerWizardAlive = true;
      else
        out.enemyWizardAlive = true;
    } else if (creature.ai.type < out.aliveBySpecies.size()) {
      ++out.aliveBySpecies[creature.ai.type];
    }
  }
  if (status)
    out.result = status->result;
  return out;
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
  if (output_) {
    output_->stop();
    output_.reset();
  }
  if (player_) {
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

std::uint64_t PureNativeBattleAudio::playedCount() const {
  return player_ ? player_->playedCount() : 0;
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
                             400);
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
  if (!player_ || !running() || muted_)
    return;

  // Outcome transition takes priority.
  if (before.result == mnm::scene::BattleResult::playing &&
      after.result != mnm::scene::BattleResult::playing) {
    if (after.result == mnm::scene::BattleResult::victory) {
      play(BattleAudioCue::wizardDeath, -350);
      play(BattleAudioCue::victory, -300);
    } else {
      playSystem(mnm::audio::SystemSoundCue::friendlyWizardDeath, -350);
      play(BattleAudioCue::defeat, -300);
    }
    return;
  }

  // Species-specific summon acknowledgment when new creature(s) enter play.
  if (after.summons > before.summons) {
    bool playedSpeciesAck = false;
    for (std::uint32_t sp = 1; sp < after.aliveBySpecies.size(); ++sp) {
      if (after.aliveBySpecies[sp] > before.aliveBySpecies[sp]) {
        if (playSpecies(sp, mnm::audio::SpeciesSoundAction::summonAck, false, -500)) {
          playedSpeciesAck = true;
          break;
        }
      }
    }
    if (!playedSpeciesAck)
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
  if (after.extendedLightningActive > before.extendedLightningActive)
    play(BattleAudioCue::lightning, -450);
  if (after.extendedBombardmentActive > before.extendedBombardmentActive)
    play(BattleAudioCue::meteor, -450);
  if (after.extendedHazardActive > before.extendedHazardActive)
    play(BattleAudioCue::areaHazard, -550);
  if (after.extendedTotemActive > before.extendedTotemActive)
    play(BattleAudioCue::totem, -500);
  if (after.extendedProjectileActive > before.extendedProjectileActive)
    play(BattleAudioCue::fireball, -500);
  if (after.creatureProjectilesActive > before.creatureProjectilesActive)
    play(BattleAudioCue::rangedShot, -650);
  if (after.heals > before.heals)
    play(BattleAudioCue::cure, -450);
  if (after.impacts > before.impacts)
    playSpell(kSpellMagicSphereId, mnm::audio::SpellSoundPhase::impact, -450);

  // Species-specific death sounds when creatures die.
  if (after.deaths > before.deaths) {
    bool playedSpeciesDeath = false;
    if (before.enemyWizardAlive && !after.enemyWizardAlive) {
      playedSpeciesDeath =
          playSystem(mnm::audio::SystemSoundCue::enemyWizardDeath, -400);
    } else if (before.playerWizardAlive && !after.playerWizardAlive) {
      playedSpeciesDeath =
          playSystem(mnm::audio::SystemSoundCue::friendlyWizardDeath, -400);
    } else {
      for (std::uint32_t sp = 1; sp < before.aliveBySpecies.size(); ++sp) {
        if (before.aliveBySpecies[sp] > after.aliveBySpecies[sp]) {
          if (playSpecies(sp, mnm::audio::SpeciesSoundAction::death, false, -450)) {
            playedSpeciesDeath = true;
            break;
          }
        }
      }
    }
    if (!playedSpeciesDeath)
      play(BattleAudioCue::creatureDeath, -450);
  }
  if (after.hits > before.hits) {
    play(BattleAudioCue::meleeHit, -650);
  }

  if (after.regeneration > before.regeneration)
    play(BattleAudioCue::manaPulse, -850);
}

} // namespace mnm::shell
